// A USB cable made of memory. Both sides wait for each other exactly as on a real one: a transfer only ends when
// the other side has taken it, and a transfer that ends at a packet's edge isn't over until something short follows.
#pragma once
#include "mtp/transport.hpp"
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace nxd {

struct HostSide {                                        // what the PC can do with the cable
    virtual ~HostSide() = default;
    virtual void plug() = 0;
    virtual void unplug() = 0;
    virtual void cancel() = 0;
    virtual bool hostOut(const void* d, size_t n) = 0;
    virtual long hostIn(void* b, size_t n) = 0;
    virtual std::vector<std::vector<u8>> takeEvents() = 0;
    virtual u32 packetSize() = 0;
    int misuse = 0, hangs = 0;
};

class FakeUsb : public Transport, public HostSide {
public:
    explicit FakeUsb(u32 packet = 512) : packet_(packet) {}
    // ---- the console's side ----
    Io waitConnected() override {
        std::unique_lock g(m_);
        cv_.wait(g, [&] { return plugged_ || stop_; });
        return stop_ ? Io::Stopped : Io::Ok;
    }
    u32 packetSize() override { return packet_; }
    void expectCommand() override { std::lock_guard g(m_); takeCommand_ = true; pump(); cv_.notify_all(); }
    Io readCommand(const u8** d, u32* got) override {
        std::unique_lock g(m_);
        if (!cmdReady_) takeCommand_ = true;
        pump();
        cv_.notify_all();
        cv_.wait(g, [&] { return cmdReady_ || bad() || woken_; });
        if (bad()) return why();
        if (!cmdReady_) { woken_ = false; return Io::Woken; }
        cmdReady_ = false;
        cur_ = cmd_;
        *d = cur_.data();
        *got = u32(cur_.size());
        return Io::Ok;
    }
    Io read(void* b, u32 n, u32* got) override {
        if (reinterpret_cast<uintptr_t>(b) & 4095 || n % packet_ || n > kBlock) { misuse++; }
        std::unique_lock g(m_);
        if (takeCommand_) misuse++;                       // a command buffer lies in the way
        *got = 0;
        u8* p = static_cast<u8*>(b);
        for (;;) {
            cv_.wait(g, [&] { return !out_.empty() || bad(); });
            if (bad()) return why();
            Seg& s = out_.front();
            const u32 k = u32(std::min<size_t>(n - *got, s.d.size() - s.at));
            memcpy(p + *got, s.d.data() + s.at, k);
            *got += k;
            s.at += k;
            const bool end = s.at == s.d.size(), shortEnd = end && (s.d.empty() || s.d.size() % packet_);
            // An empty packet right behind a full buffer belongs to the next read.
            if (end) { out_.pop_front(); taken_++; cv_.notify_all(); }
            if (shortEnd || *got == n) return Io::Ok;
        }
    }
    Io write(const void* b, u32 n) override {
        if (reinterpret_cast<uintptr_t>(b) & 4095 || n > kBlock) misuse++;
        std::unique_lock g(m_);
        if (bad()) return why();
        const u8* p = static_cast<const u8*>(b);
        in_.push_back({{p, p + n}, 0});
        const u64 mine = ++inPut_;
        cv_.notify_all();
        cv_.wait(g, [&] { return inTaken_ >= mine || bad(); });
        return bad() ? why() : Io::Ok;
    }
    void event(const void* d, u32 n) override { std::lock_guard g(m_); const u8* p = static_cast<const u8*>(d); events.push_back({p, p + n}); }
    void cancelHandled() override { std::lock_guard g(m_); cancel_ = false; out_.clear(); in_.clear(); taken_ = outPut_; inTaken_ = inPut_; takeCommand_ = false; cmdReady_ = false; cv_.notify_all(); }
    void wake() override { std::lock_guard g(m_); woken_ = true; cv_.notify_all(); }
    void stop() override { std::lock_guard g(m_); stop_ = true; cv_.notify_all(); }

    // ---- the PC's side ----
    void plug() override { std::lock_guard g(m_); clear(); plugged_ = true; cv_.notify_all(); }
    void unplug() override { std::lock_guard g(m_); plugged_ = false; clear(); cv_.notify_all(); }
    void cancel() override { std::unique_lock g(m_); cancel_ = true; cv_.notify_all(); cv_.wait_for(g, std::chrono::seconds(5), [&] { return !cancel_; }); if (cancel_) hangs++; }
    // false: the console didn't take it within ten seconds, or the cable is out
    bool hostOut(const void* d, size_t n) override {
        std::unique_lock g(m_);
        const u8* p = static_cast<const u8*>(d);
        out_.push_back({{p, p + n}, 0});
        const u64 mine = ++outPut_;
        pump();
        cv_.notify_all();
        const bool ok = cv_.wait_for(g, std::chrono::seconds(20), [&] { return taken_ >= mine || !plugged_ || cancel_; }) && plugged_ && !cancel_;
        if (!ok && plugged_ && !cancel_) hangs++;
        return ok;
    }
    long hostIn(void* b, size_t n) override {
        std::unique_lock g(m_);
        size_t got = 0;
        for (;;) {
            if (!cv_.wait_for(g, std::chrono::seconds(20), [&] { return !in_.empty() || !plugged_ || cancel_; })) { hangs++; return -1; }
            if (!plugged_ || cancel_) return -1;
            Seg& s = in_.front();
            const size_t k = std::min(n - got, s.d.size() - s.at);
            memcpy(static_cast<u8*>(b) + got, s.d.data() + s.at, k);
            got += k;
            s.at += k;
            const bool end = s.at == s.d.size(), shortEnd = end && (s.d.empty() || s.d.size() % packet_);
            if (end) { in_.pop_front(); inTaken_++; cv_.notify_all(); }
            if (shortEnd || got == n) return long(got);
        }
    }
    std::vector<std::vector<u8>> takeEvents() override { std::lock_guard g(m_); return std::exchange(events, {}); }
private:
    struct Seg { std::vector<u8> d; size_t at; };
    bool bad() const { return stop_ || !plugged_ || cancel_; }
    Io why() const { return stop_ ? Io::Stopped : !plugged_ ? Io::Disconnected : Io::Cancelled; }
    void clear() { out_.clear(); in_.clear(); taken_ = outPut_; inTaken_ = inPut_; takeCommand_ = cmdReady_ = cancel_ = false; events.clear(); }
    void pump() {                                       // the waiting command buffer takes what comes
        if (!takeCommand_ || out_.empty()) return;
        Seg& s = out_.front();
        const size_t k = std::min<size_t>(packet_, s.d.size() - s.at);
        cmd_.assign(s.d.begin() + long(s.at), s.d.begin() + long(s.at + k));
        s.at += k;
        if (s.at == s.d.size()) { out_.pop_front(); taken_++; }
        takeCommand_ = false;
        cmdReady_ = true;
    }
    const u32 packet_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Seg> out_, in_;
    std::vector<std::vector<u8>> events;
    std::vector<u8> cmd_, cur_;
    u64 outPut_ = 0, taken_ = 0, inPut_ = 0, inTaken_ = 0;
    bool plugged_ = false, stop_ = false, cancel_ = false, woken_ = false, takeCommand_ = false, cmdReady_ = false;
};

}  // namespace nxd
