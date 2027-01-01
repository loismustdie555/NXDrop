// SPDX-License-Identifier: GPL-2.0-only
#include "saves/link.hpp"
#include "core/lang.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace nxd {

namespace {
constexpr u32 kMagic = 0x3153584E;                      // "NXS1"
constexpr u16 kFindPort = 28821;
constexpr size_t kMostPeers = 24;
constexpr u32 kMostMessage = 4 * 1024 * 1024;
enum Type : u16 { Hello = 1, Yes, No, Offers, Choice, File, Data, FileEnd, Answer, Bye };

struct Out {
    std::vector<u8> b;
    template <class T> void num(T v) { for (size_t i = 0; i < sizeof v; i++) b.push_back(u8(u64(v) >> (8 * i))); }
    void str(const std::string& s) { const size_t n = std::min<size_t>(s.size(), 1000); num(u16(n)); b.insert(b.end(), s.begin(), s.begin() + long(n)); }
};
struct In {
    const u8* p;
    size_t n;
    bool ok = true;
    template <class T> T num() { if (n < sizeof(T)) { ok = false; n = 0; return T(0); } u64 v = 0; for (size_t i = 0; i < sizeof(T); i++) v |= u64(p[i]) << (8 * i); p += sizeof(T); n -= sizeof(T); return T(v); }
    std::string str() { const size_t k = num<u16>(); if (k > n) { ok = false; n = 0; return {}; } std::string s(reinterpret_cast<const char*>(p), k); p += k; n -= k; for (char& c : s) if (u8(c) < 32) c = ' '; return s; }
};
bool nonBlocking(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) == 0; }
}

std::vector<u8> Beacon::pack() const {
    Out o;
    o.num(kMagic); o.num(port); o.num(saves); o.num(id);
    o.str(name.substr(0, 60)); o.str(opened.substr(0, 100));
    return std::move(o.b);
}
bool Beacon::parse(const u8* d, size_t n) {
    In i{d, n};
    if (i.num<u32>() != kMagic) return false;
    port = i.num<u16>(); saves = i.num<u16>(); id = i.num<u32>();
    name = i.str(); opened = i.str();
    return i.ok && port;
}

// ---- the same Wi-Fi ----

WifiNearby::~WifiNearby() { if (fd_ >= 0) close(fd_); }

Err WifiNearby::host(const Beacon& b, std::string* why) {
    message_ = b.pack();
    fd_ = socket(AF_INET, SOCK_DGRAM, 0);
    const int on = 1;
    if (fd_ < 0 || setsockopt(fd_, SOL_SOCKET, SO_BROADCAST, &on, sizeof on) != 0) { *why = "The network can't be used (" + std::to_string(errno) + ")"; return Err::Io; }
    tick();
    return Err::Ok;
}

void WifiNearby::tick() {
    if (fd_ < 0 || message_.empty() || nowSeconds() - told_ < 0.8) return;
    told_ = nowSeconds();
    std::vector<u32> to = also_;
    to.push_back(0xFFFFFFFF);
    for (const u32 a : to) {
        sockaddr_in s{};
        s.sin_family = AF_INET;
        s.sin_port = htons(kFindPort);
        s.sin_addr.s_addr = a;
        sendto(fd_, message_.data(), message_.size(), 0, reinterpret_cast<sockaddr*>(&s), sizeof s);
    }
}

Err WifiNearby::look(std::vector<Peer>& found, std::string* why) {
    if (fd_ < 0) {
        fd_ = socket(AF_INET, SOCK_DGRAM, 0);
        const int on = 1;
        if (fd_ >= 0) setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        sockaddr_in s{};
        s.sin_family = AF_INET;
        s.sin_port = htons(kFindPort);
        s.sin_addr.s_addr = INADDR_ANY;
        if (fd_ < 0 || bind(fd_, reinterpret_cast<sockaddr*>(&s), sizeof s) != 0 || !nonBlocking(fd_)) { *why = "The network can't be used (" + std::to_string(errno) + ")"; return Err::Io; }
    }
    for (const double until = nowSeconds() + 0.6; nowSeconds() < until;) {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) continue;
        u8 b[1024];
        sockaddr_in from{};
        socklen_t n = sizeof from;
        const ssize_t got = recvfrom(fd_, b, sizeof b, 0, reinterpret_cast<sockaddr*>(&from), &n);
        Peer x;
        if (got <= 0 || !x.beacon.parse(b, size_t(got))) continue;
        char text[32];
        snprintf(text, sizeof text, "%08x:%u", unsigned(ntohl(from.sin_addr.s_addr)), unsigned(x.beacon.port));
        x.key = text;
        const auto it = std::find_if(seen_.begin(), seen_.end(), [&](const Seen& s) { return s.peer.key == x.key || (x.beacon.id && s.peer.beacon.id == x.beacon.id); });
        if (it != seen_.end()) { if (it->peer.key == x.key) *it = {x, from.sin_addr.s_addr, nowSeconds()}; }
        else if (seen_.size() < kMostPeers) seen_.push_back({x, from.sin_addr.s_addr, nowSeconds()});
    }
    std::erase_if(seen_, [](const Seen& s) { return nowSeconds() - s.at > 4; });
    found.clear();
    for (const Seen& s : seen_) found.push_back(s.peer);
    return Err::Ok;
}

Err WifiNearby::join(const Peer& p, u32* address, std::string* why) {
    for (const Seen& s : seen_) if (s.peer.key == p.key) { *address = s.address; return Err::Ok; }
    *why = "The other console is gone";
    return Err::NotFound;
}

// ---- one connection ----

class SaveLink::Wire {
public:
    Wire(int fd, const std::atomic<bool>& stop) : fd_(fd), stop_(stop) { nonBlocking(fd_); const int on = 1; setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on); }
    ~Wire() { close(fd_); }
    // patience: seconds without a single byte
    bool send(u16 type, const std::vector<u8>& b, double patience = 20) {
        Out h;
        h.num(kMagic); h.num(type); h.num(u16(0)); h.num(u32(b.size()));
        return push(h.b.data(), h.b.size(), patience) && push(b.data(), b.size(), patience);
    }
    bool receive(u16* type, std::vector<u8>& b, double patience = 20, const std::function<bool()>& meanwhile = nullptr) {
        u8 h[12];
        if (!pull(h, sizeof h, patience, meanwhile)) return false;
        In i{h, sizeof h};
        const u32 magic = i.num<u32>();
        *type = i.num<u16>();
        i.num<u16>();
        const u32 n = i.num<u32>();
        if (magic != kMagic || n > kMostMessage) { logLine("link: not our language: %08x %u", unsigned(magic), unsigned(n)); errno = EPROTO; return false; }
        b.resize(n);
        return pull(b.data(), n, 20, nullptr);
    }
    // Has the other side hung up?
    bool gone() { pollfd p{fd_, POLLIN, 0}; char c; return poll(&p, 1, 0) > 0 && recv(fd_, &c, 1, MSG_PEEK) <= 0; }
private:
    bool push(const u8* p, size_t n, double patience) {
        double last = nowSeconds();
        while (n) {
            const ssize_t k = ::send(fd_, p, std::min(n, kMostAtOnce), MSG_NOSIGNAL);
            if (k > 0) { p += k; n -= size_t(k); last = nowSeconds(); continue; }
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { logLine("link: send: %d, %d", int(k), errno); return false; }
            if (!wait(POLLOUT, last, patience)) return false;
        }
        return true;
    }
    bool pull(u8* p, size_t n, double patience, const std::function<bool()>& meanwhile) {
        double last = nowSeconds();
        while (n) {
            const ssize_t k = recv(fd_, p, std::min(n, kMostAtOnce), 0);
            if (k > 0) { p += k; n -= size_t(k); last = nowSeconds(); continue; }
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { logLine("link: receive: %d, %d, %d to go", int(k), k ? errno : 0, int(n)); return false; }
            if (meanwhile && !meanwhile()) return false;
            if (!wait(POLLIN, last, patience)) return false;
        }
        return true;
    }
    bool wait(short what, double since, double patience) {
        if (stop_ || nowSeconds() - since > patience) return false;
        pollfd p{fd_, what, 0};
        poll(&p, 1, 100);
        return !stop_;
    }
    static constexpr size_t kMostAtOnce = 16 * 1024;        // goes through the console's own buffers in one piece; the emulator for the tests breaks from 32 KB on
    int fd_;
    const std::atomic<bool>& stop_;
};

// ---- what the screen does ----

SaveLink::View SaveLink::view() { std::lock_guard g(m_); return v_; }

void SaveLink::start(std::function<void()> f) {
    stop();
    { std::lock_guard g(m_); answer_ = -1; picked_.clear(); chosen_ = false; which_.clear(); v_ = {}; stop_ = false; }
    th_ = std::thread([f = std::move(f)] { threadSetup("link"); f(); });
}
void SaveLink::stop() {
    { std::lock_guard g(m_); stop_ = true; }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
    std::lock_guard g(m_);
    v_ = {};
}
void SaveLink::answer(bool yes) { { std::lock_guard g(m_); answer_ = yes; } cv_.notify_all(); }
void SaveLink::pick(const std::string& k) { { std::lock_guard g(m_); picked_ = k; } cv_.notify_all(); }
void SaveLink::choose(std::vector<bool> w, std::vector<Uid> u) { { std::lock_guard g(m_); chosen_ = true; which_ = std::move(w); users_ = std::move(u); } cv_.notify_all(); }

void SaveLink::end(bool failed, std::string why) {
    if (stop_) return;
    logLine("link: %s%s", failed ? "ended early: " : "done", why.c_str());
    if (failed) textSeen(why);
    set([&](View& v) { v.step = Ended; v.failed = failed; v.why = std::move(why); v.current.clear(); });
    if (saves_.onChanged) saves_.onChanged();
}

void SaveLink::send(std::vector<SaveKey> what, Beacon me, bool direct) {
    start([this, what = std::move(what), me, direct] { runSend(what, me, direct); });
    set([&](View& v) { if (v.step == Off) { v.step = Waiting; } v.sending = true; v.direct = direct; v.of = me.saves; });
}
void SaveLink::receive(Beacon me, bool direct) {
    start([this, me, direct] { runReceive(me, direct); });
    set([&](View& v) { if (v.step == Off) v.step = Looking; v.sending = false; v.direct = direct; });
}

// ---- sending ----

void SaveLink::runSend(std::vector<SaveKey> what, Beacon me, bool direct) {
    std::string why;
    std::vector<Offer> offers;
    for (const SaveKey& k : what) { Saves::Row r; if (saves_.find(k, &r)) offers.push_back({k, r.game, r.user, r.bytes, false}); }
    set([&](View& v) { v.step = Waiting; v.sending = true; v.direct = direct; v.of = offers.size(); });
    std::unique_ptr<Nearby> net = make_(direct, &why);                        // first: before this a console has no sockets at all
    if (!net) return end(true, why);
    const int door = socket(AF_INET, SOCK_STREAM, 0);
    struct Closer { int fd; ~Closer() { if (fd >= 0) close(fd); } } closer{door};
    const int on = 1;
    sockaddr_in s{};
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = INADDR_ANY;
    if (door >= 0) setsockopt(door, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    bool open = false;
    for (u16 k = 0; door >= 0 && k < 10 && !open; k++) {                      // the first one may still be taken from a moment ago
        s.sin_port = htons(u16(port + 10 + k));
        open = bind(door, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0;
    }
    if (!open || listen(door, 2) != 0 || !nonBlocking(door)) return end(true, "The network can't be used (" + std::to_string(errno) + ")");
    me.port = ntohs(s.sin_port);
    me.saves = u16(offers.size());
    me.id = u32(u64(nowSeconds() * 1e6) * 0x9E3779B97F4A7C15ull >> 32) | 1;
    if (net->host(me, &why) != Err::Ok) return end(true, why);
    set([any = net->anyGame()](View& v) { v.anyGame = any; });
    const int code = 1000 + int(u64(nowSeconds() * 1e6) * 2654435761u % 9000);

    std::unique_ptr<Wire> w;
    while (!w) {                                                             // until one of them gets a yes
        while (!stop_) {
            net->tick();
            pollfd p{door, POLLIN, 0};
            if (poll(&p, 1, 100) > 0) if (const int fd = accept(door, nullptr, nullptr); fd >= 0) { w = std::make_unique<Wire>(fd, stop_); break; }
        }
        if (stop_) return;
        u16 type = 0;
        std::vector<u8> b;
        if (!w->receive(&type, b, 5) || type != Hello) { w.reset(); continue; }
        Beacon who;
        if (!who.parse(b.data(), b.size())) { w.reset(); continue; }
        Out h;
        h.num(u16(code)); h.str(me.name);
        if (!w->send(Hello, h.b)) { w.reset(); continue; }
        logLine("link: the other console is here");
        { std::lock_guard g(m_); answer_ = -1; v_.step = AskSend; v_.other = who.name; v_.code = code; }
        int a = -1;
        while (!stop_ && a < 0) {
            net->tick();
            if (w->gone()) break;
            std::unique_lock g(m_);
            cv_.wait_for(g, std::chrono::milliseconds(100), [&] { return stop_ || answer_ >= 0; });
            a = answer_;
        }
        if (stop_) return;
        if (a == 1) break;
        if (a == 0) w->send(No, {});
        w.reset();
        set([&](View& v) { v.step = Waiting; v.other.clear(); });
    }
    if (stop_) return;

    Out o;
    o.num(u16(offers.size()));
    for (const Offer& x : offers) { o.num(x.key.app); o.num(x.key.user.a); o.num(x.key.user.b); o.num(x.key.type); o.num(x.key.index); o.num(x.bytes); o.str(x.game); o.str(x.user); }
    u16 type = 0;
    std::vector<u8> b;
    set([&](View& v) { v.step = Moving; v.current = "The other console is choosing"; });
    const std::string cut = "The connection to the other console was lost";
    if (!w->send(Yes, {}) || !w->send(Offers, o.b) || !w->receive(&type, b, 900)) return end(true, cut);
    if (type != Choice || b.size() != offers.size()) return end(true, type == Bye ? "The other console doesn't want the saves" : cut);
    size_t count = 0, at = 0;
    for (u8 x : b) count += x != 0;
    const std::vector<u8> wanted = b;
    const std::string temp = std::string(Saves::kDir) + "/.sending.zip";
    saves_.makeFolders();
    for (size_t i = 0; i < offers.size(); i++) {
        if (!wanted[i] || stop_) continue;
        at++;
        const std::string name = offers[i].game + (offers[i].key.user ? ", " + offers[i].user : "");
        set([&](View& v) { v.current = offers[i].game; v.at = at; v.of = count; v.done = v.all = 0; });
        Err e = saves_.packFor(offers[i].key, temp, &why, [&](u64, u64) { return !stop_; });
        std::unique_ptr<RawFile> f;
        if (e == Err::Ok && (e = saves_.card().open(temp, false, f)) != Err::Ok) why = errText(e);
        Out h;
        h.num(u16(i)); h.num(u64(e == Err::Ok ? f->size() : 0)); h.str(e == Err::Ok ? "" : why);
        if (!w->send(File, h.b)) { f.reset(); saves_.card().removeFile(temp); return end(true, cut); }
        if (e == Err::Ok) {
            const u64 size = f->size();
            Sha256 sum;
            std::vector<u8> d(256 * 1024);
            bool good = true;
            for (u64 pos = 0; pos < size && good && !stop_;) {
                size_t got = 0;
                d.resize(size_t(std::min<u64>(256 * 1024, size - pos)));
                if (f->read(pos, d.data(), d.size(), &got) != Err::Ok || !got) { good = false; break; }
                d.resize(got);
                sum.update(d.data(), got);
                good = w->send(Data, d);
                pos += got;
                set([&](View& v) { v.done = pos; v.all = size; });
            }
            std::vector<u8> h2(32);
            sum.finish(h2.data());
            f.reset();
            if (!good || !w->send(FileEnd, h2)) { saves_.card().removeFile(temp); return end(true, cut); }
        }
        saves_.card().removeFile(temp);
        if (!w->receive(&type, b, 300) || type != Answer) return end(true, cut);          // the other side puts it in place now
        In r{b.data(), b.size()};
        const bool ok = r.num<u8>() == 1;
        const std::string note = r.str();
        set([&](View& v) { v.results.push_back({name, ok ? "Sent" : note, ok}); });
        textSeen(ok ? "Sent" : note);
    }
    if (stop_) return;
    w->send(Bye, {}, 2);
    end(false, "");
}

// ---- receiving ----

void SaveLink::runReceive(Beacon me, bool direct) {
    std::string why;
    set([&](View& v) { v.step = Looking; v.sending = false; v.direct = direct; });
    std::unique_ptr<Nearby> net = make_(direct, &why);
    if (!net) return end(true, why);
    me.port = 1;
    Peer peer;
    std::unique_ptr<Wire> w;
    u16 type = 0;
    std::vector<u8> b;
    while (!w) {
        for (bool found = false; !found;) {
            std::vector<Peer> peers;
            if (net->look(peers, &why) != Err::Ok) return end(true, why);
            std::unique_lock g(m_);
            v_.peers = peers;
            cv_.wait_for(g, std::chrono::milliseconds(200), [&] { return stop_ || !picked_.empty(); });
            if (stop_) return;
            if (picked_.empty()) continue;
            for (const Peer& p : peers) if (p.key == picked_) { peer = p; found = true; }
            picked_.clear();
        }
        set([&](View& v) { v.step = Joining; v.other = peer.beacon.name; v.why.clear(); v.code = 0; });
        u32 address = 0;
        if (net->join(peer, &address, &why) != Err::Ok) {
            if (net->otherGame()) set([&](View& v) { v.otherGame = true; v.otherOpened = peer.beacon.opened; });
            return end(true, why);
        }
        int fd = -1;
        for (int k = 0; k < 8 && fd < 0 && !stop_; k++) {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0) break;
            sockaddr_in s{};
            s.sin_family = AF_INET;
            s.sin_port = htons(peer.beacon.port);
            s.sin_addr.s_addr = address;
            nonBlocking(fd);
            int e = connect(fd, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0 ? 0 : errno;
            if (e == EINPROGRESS || e == EAGAIN) {
                pollfd p{fd, POLLOUT, 0};
                socklen_t n = sizeof e;
                if (poll(&p, 1, 2000) <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n) != 0) e = ETIMEDOUT;
            }
            if (e) { logLine("link: connect: %d", e); close(fd); fd = -1; for (int m = 0; m < 5 && !stop_; m++) std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
        }
        if (stop_) { if (fd >= 0) close(fd); return; }
        if (fd < 0) return end(true, "The other console doesn't answer");
        w = std::make_unique<Wire>(fd, stop_);
        if (!w->send(Hello, me.pack()) || !w->receive(&type, b, 10) || type != Hello) return end(true, "The other console doesn't answer");
        In h{b.data(), b.size()};
        const int code = h.num<u16>();
        set([&](View& v) { v.code = code; });
        if (!w->receive(&type, b, 600)) return end(true, "The other console has stopped");
        if (type != Yes) return end(true, "The other console said no");
    }
    if (!w->receive(&type, b, 30) || type != Offers) return end(true, "The other console has stopped");
    std::vector<Offer> offers;
    In in{b.data(), b.size()};
    const size_t n = in.num<u16>();
    for (size_t i = 0; i < n && in.ok; i++) {
        Offer x;
        x.key.app = in.num<u64>(); x.key.user.a = in.num<u64>(); x.key.user.b = in.num<u64>(); x.key.type = in.num<u8>(); x.key.index = in.num<u16>();
        x.bytes = in.num<u64>(); x.game = in.str(); x.user = in.str();
        if (x.key.type != kDeviceSave) x.key.type = kAccountSave;
        if (x.key.app >> 56 != 1) in.ok = false;
        offers.push_back(std::move(x));
    }
    if (!in.ok || offers.empty()) return end(true, "The other console sent something that can't be understood");
    set([&](View& v) { v.offers = offers; v.step = Choosing; });
    {
        for (bool wait = true; wait;) {
            if (w->gone()) return end(true, "The other console has stopped");
            std::unique_lock g(m_);
            cv_.wait_for(g, std::chrono::milliseconds(200), [&] { return stop_ || chosen_; });
            if (stop_) { g.unlock(); return; }
            wait = !chosen_;
        }
    }
    std::vector<u8> pickd(offers.size());
    size_t count = 0, at = 0;
    std::vector<SaveKey> to(offers.size());
    {
        std::lock_guard g(m_);
        for (size_t i = 0; i < pickd.size() && i < which_.size(); i++) {
            to[i] = offers[i].key;
            to[i].user = to[i].type == kAccountSave && i < users_.size() ? users_[i] : Uid{};
            // Two saves for the same place: the second would wipe out the first. Only the first one counts.
            bool twice = false;
            for (size_t k = 0; k < i; k++) twice |= pickd[k] && to[k] == to[i];
            pickd[i] = which_[i] && !twice && (to[i].type != kAccountSave || to[i].user);
            count += pickd[i];
        }
    }
    const std::string cut = "The connection to the other console was lost";
    if (!w->send(Choice, pickd)) return end(true, cut);
    set([&](View& v) { v.step = Moving; v.at = 0; v.of = count; });
    saves_.makeFolders();
    const std::string temp = std::string(Saves::kDir) + "/.receiving.zip";
    for (;;) {
        if (!w->receive(&type, b, 600)) { return end(true, cut); }
        if (type == Bye) break;
        if (type != File) return end(true, cut);
        In h{b.data(), b.size()};
        const size_t i = h.num<u16>();
        const u64 size = h.num<u64>();
        const std::string fault = h.str();
        if (!h.ok || i >= offers.size() || !pickd[i] || size > 0xFFFFFFFFull) return end(true, cut);
        const Offer& x = offers[i];
        const std::string name = x.game;
        set([&](View& v) { v.current = name; v.at = ++at; v.done = 0; v.all = size; });
        std::string note = fault;
        bool ok = false;
        if (size) {
            u64 total = 0, free = 0;
            saves_.card().removeFile(temp);
            std::unique_ptr<RawFile> f;
            Err e = saves_.card().space(&total, &free);
            if (e == Err::Ok && free < size + 64 * 1024 * 1024) e = Err::Full;
            if (e == Err::Ok) e = saves_.card().create(temp, size, false);
            if (e == Err::Ok) e = saves_.card().open(temp, true, f);
            Sha256 sum;
            u64 pos = 0;
            while (pos < size) {
                if (!w->receive(&type, b, 60) || type != Data || b.size() > size - pos || b.empty()) { f.reset(); saves_.card().removeFile(temp); return end(true, cut); }
                sum.update(b.data(), b.size());
                if (e == Err::Ok) e = f->write(pos, b.data(), b.size());
                pos += b.size();
                set([&](View& v) { v.done = pos; });
            }
            if (e == Err::Ok) e = f->flush();
            f.reset();
            u8 mine[32];
            sum.finish(mine);
            if (!w->receive(&type, b, 60) || type != FileEnd || b.size() != 32) { saves_.card().removeFile(temp); return end(true, cut); }
            if (e == Err::Ok && memcmp(mine, b.data(), 32) != 0) e = Err::Damaged;
            if (e != Err::Ok) note = errText(e);
            else {
                ok = saves_.putIn({temp, to[i], true}, &note, nullptr) == Err::Ok;
                if (ok) note = "Received";
            }
            saves_.card().removeFile(temp);
        }
        set([&](View& v) { v.results.push_back({name, note, ok}); });
        textSeen(note);
        Out r;
        r.num(u8(ok)); r.str(note);
        if (!w->send(Answer, r.b)) return end(true, cut);
    }
    saves_.reload();
    end(false, "");
}

}  // namespace nxd
