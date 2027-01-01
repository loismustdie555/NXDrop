// NXDrop: moving data on two threads at once, so the cable never waits for the SD card or the other way round.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/store.hpp"
#include <cstdlib>

namespace nxd {

void threadSetup(const char* name);   // platform: lets the thread use every processor core

class AlignedBuffer {
public:
    explicit AlignedBuffer(size_t n) : p_(static_cast<u8*>(aligned_alloc(4096, n))), n_(n) { if (!p_) abort(); }
    ~AlignedBuffer() { free(p_); }
    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;
    u8* data() { return p_; }
    size_t size() const { return n_; }
private:
    u8* p_;
    size_t n_;
};

// Bytes go in from the USB thread; a second thread writes them to the sink in large pieces.
class WriteBehind {
public:
    static constexpr size_t kPiece = 4 * kBlock;
    static constexpr int kPieces = 4;
    explicit WriteBehind(Sink& s);
    ~WriteBehind();
    Err push(const void* d, size_t n);   // Err: writing has failed, no use in sending more
    Err drain();                         // waits until everything is written
private:
    void run();
    Sink& sink_;
    std::unique_ptr<AlignedBuffer> piece_[kPieces];
    size_t used_[kPieces] = {};
    u32 in_ = 0, out_ = 0;               // counts of pieces handed over / written
    std::mutex m_;
    std::condition_variable cv_;
    Err err_ = Err::Ok;
    bool stop_ = false;
    std::thread th_;
};

// The other direction: reads ahead from the SD card.
class ReadAhead {
public:
    static constexpr int kPieces = 4;
    ReadAhead(RawFile& f, u64 size, size_t headRoom);   // headRoom: free bytes at the start of the first block
    ~ReadAhead();
    // The next block, kBlock bytes except for the last one; n includes the head room. nullptr at the end or on a fault.
    u8* next(size_t* n);
    Err error() { std::lock_guard g(m_); return err_; }
private:
    void run();
    RawFile& f_;
    u64 size_;
    size_t head_;
    std::unique_ptr<AlignedBuffer> piece_[kPieces];
    size_t used_[kPieces] = {};
    u32 in_ = 0, out_ = 0;
    bool holding_ = false, end_ = false, stop_ = false;
    std::mutex m_;
    std::condition_variable cv_;
    Err err_ = Err::Ok;
    std::thread th_;
};

}  // namespace nxd
