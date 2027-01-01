// SPDX-License-Identifier: GPL-2.0-only
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>

namespace nxd {

WriteBehind::WriteBehind(Sink& s) : sink_(s) {
    for (auto& p : piece_) p = std::make_unique<AlignedBuffer>(kPiece);
    th_ = std::thread([this] { threadSetup("write"); run(); });
}

WriteBehind::~WriteBehind() {
    { std::lock_guard g(m_); stop_ = true; }
    cv_.notify_all();
    th_.join();
}

Err WriteBehind::push(const void* d, size_t n) {
    const u8* p = static_cast<const u8*>(d);
    while (n) {
        {
            std::unique_lock g(m_);
            cv_.wait(g, [&] { return in_ - out_ < u32(kPieces) || err_ != Err::Ok; });
            if (err_ != Err::Ok) return err_;
        }
        const u32 i = in_ % kPieces;
        const size_t k = std::min(n, kPiece - used_[i]);
        memcpy(piece_[i]->data() + used_[i], p, k);
        used_[i] += k;
        p += k;
        n -= k;
        if (used_[i] == kPiece) {
            std::lock_guard g(m_);
            in_++;
            cv_.notify_all();
        }
    }
    return Err::Ok;
}

Err WriteBehind::drain() {
    std::unique_lock g(m_);
    cv_.wait(g, [&] { return in_ - out_ < u32(kPieces) || err_ != Err::Ok; });
    if (err_ == Err::Ok && used_[in_ % kPieces]) { in_++; cv_.notify_all(); }
    cv_.wait(g, [&] { return in_ == out_ || err_ != Err::Ok; });
    return err_;
}

void WriteBehind::run() {
    std::unique_lock g(m_);
    for (;;) {
        cv_.wait(g, [&] { return in_ != out_ || stop_; });
        if (stop_) return;
        const u32 i = out_ % kPieces;
        g.unlock();
        const Err e = sink_.write(piece_[i]->data(), used_[i]);
        g.lock();
        if (e != Err::Ok) { err_ = e; cv_.notify_all(); return; }
        used_[i] = 0;
        out_++;
        cv_.notify_all();
    }
}

ReadAhead::ReadAhead(RawFile& f, u64 size, size_t headRoom) : f_(f), size_(size), head_(headRoom) {
    for (auto& p : piece_) p = std::make_unique<AlignedBuffer>(kBlock);
    th_ = std::thread([this] { threadSetup("read"); run(); });
}

ReadAhead::~ReadAhead() {
    { std::lock_guard g(m_); stop_ = true; }
    cv_.notify_all();
    th_.join();
}

u8* ReadAhead::next(size_t* n) {
    std::unique_lock g(m_);
    if (holding_) { holding_ = false; out_++; cv_.notify_all(); }
    cv_.wait(g, [&] { return in_ != out_ || end_; });
    if (in_ == out_) return nullptr;
    holding_ = true;
    *n = used_[out_ % kPieces];
    return piece_[out_ % kPieces]->data();
}

void ReadAhead::run() {
    u64 at = 0;
    bool first = true;
    std::unique_lock g(m_);
    while (!stop_ && (at < size_ || first)) {
        cv_.wait(g, [&] { return in_ - out_ < u32(kPieces) || stop_; });
        if (stop_) break;
        const u32 i = in_ % kPieces;
        g.unlock();
        size_t fill = first ? head_ : 0;
        first = false;
        Err e = Err::Ok;
        while (fill < kBlock && at < size_ && e == Err::Ok) {
            size_t got = 0;
            e = f_.read(at, piece_[i]->data() + fill, size_t(std::min<u64>(kBlock - fill, size_ - at)), &got);
            if (e == Err::Ok && !got) e = Err::CutOff;
            fill += got;
            at += got;
        }
        g.lock();
        if (e != Err::Ok) { err_ = e; break; }
        used_[i] = fill;
        in_++;
        cv_.notify_all();
    }
    end_ = true;
    cv_.notify_all();
}

}  // namespace nxd
