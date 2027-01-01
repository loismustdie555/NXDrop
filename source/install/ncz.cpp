// NXDrop. The format is described by its maker in nicoboss/nsz (README, MIT licence): 0x4000 bytes as they are,
// "NCZSECTN" with the list of encrypted ranges, perhaps "NCZBLOCK" with the list of block sizes, then Zstandard data.
// The unpacked bytes are encrypted again, so that the part becomes exactly what it was. Its check sum proves that.
// SPDX-License-Identifier: GPL-2.0-only
#include "install/ncz.hpp"
#include <algorithm>
#include <cstring>
#include <zstd.h>
#include <zstd_errors.h>

namespace nxd {

namespace {
template <class T> T at(const std::vector<u8>& b, size_t off) { T v; memcpy(&v, b.data() + off, sizeof v); return v; }
constexpr size_t kOut = 4 * kBlock;                     // handed on in pieces of this size
constexpr u64 kMost = 1ull << 40;
}

NczReader::NczReader(std::function<Err(u64)> begin, std::function<Err(const u8*, size_t)> out) : begin_(std::move(begin)), out_(std::move(out)) { table_.reserve(kHead); }
NczReader::~NczReader() { ZSTD_freeDCtx(z_); }

Err NczReader::bad(const char* why) { why_ = why; return Err::Damaged; }

Err NczReader::table() {
    switch (step_) {
        case Head:
            head_.swap(table_);
            step_ = Count; need_ = 16;
            break;
        case Count: {
            const u64 n = at<u64>(table_, 8);
            if (memcmp(table_.data(), "NCZSECTN", 8) != 0 || !n || n > 500000) return bad("A compressed part is damaged");
            step_ = Sections; need_ = size_t(n) * 0x40;
            break;
        }
        case Sections: {
            u64 end = 0;
            for (size_t i = 0; i < table_.size(); i += 0x40) {
                Section s{at<u64>(table_, i), at<u64>(table_, i + 8), at<u64>(table_, i + 16), {}, {}};
                memcpy(s.key, table_.data() + i + 0x20, 16);
                memcpy(s.counter, table_.data() + i + 0x30, 16);
                if (s.off > kMost || s.size > kMost || s.off < end) return bad("A compressed part is damaged");
                end = s.off + s.size;
                if (s.size) sections_.push_back(s);
            }
            total_ = end;
            if (total_ < kHead) return bad("A compressed part is damaged");
            step_ = Magic; need_ = 8;
            break;
        }
        case Magic:
            if (memcmp(table_.data(), "NCZBLOCK", 8) == 0) { step_ = BlockHead; need_ = 16; break; }
            step_ = Body;
            break;
        case BlockHead: {                               // version, type, unused, exponent, count, size after unpacking
            const u8 exponent = table_[3];
            const u32 n = at<u32>(table_, 4);
            const u64 size = at<u64>(table_, 8);
            if (table_[0] != 2 || table_[1] != 1) return bad("A compressed part has a kind of blocks that NXDrop doesn't know");
            if (exponent < 14 || exponent > 32 || size > kMost || size < total_ - kHead) return bad("A compressed part is damaged");
            total_ = kHead + size;                      // what comes after the last range isn't encrypted
            blockSize_ = 1ull << exponent;
            if (n != (size + blockSize_ - 1) / blockSize_) return bad("A compressed part is damaged");
            blocks_ = true;
            step_ = BlockList; need_ = size_t(n) * 4;
            break;
        }
        case BlockList:
            list_.resize(table_.size() / 4);
            memcpy(list_.data(), table_.data(), table_.size());
            step_ = Body;
            break;
        case Body: break;
    }
    if (step_ != Body) { table_.clear(); return Err::Ok; }
    if (!(z_ = ZSTD_createDCtx())) return bad("Not enough memory");
    ZSTD_DCtx_setParameter(z_, ZSTD_d_windowLogMax, 27);
    buf_.resize(kOut);
    if (const Err e = begin_(total_); e != Err::Ok) return e;
    if (const Err e = out_(head_.data(), head_.size()); e != Err::Ok) return e;
    at_ = kHead;
    if (blocks_) { table_.clear(); return startBlock(); }
    const std::vector<u8> first = std::move(table_);    // these eight bytes are compressed data already
    table_.clear();
    return body(first.data(), first.size());
}

Err NczReader::feed(const u8* d, size_t n) {
    while (n && step_ != Body) {
        const size_t k = std::min(n, need_ - table_.size());
        table_.insert(table_.end(), d, d + k);
        d += k; n -= k;
        while (step_ != Body && table_.size() == need_) if (const Err e = table(); e != Err::Ok) return e;
    }
    return n ? body(d, n) : Err::Ok;
}

Err NczReader::startBlock() {
    while (block_ < list_.size()) {
        const u64 full = std::min(blockSize_, total_ - kHead - u64(block_) * blockSize_);
        blockLeft_ = list_[block_];
        blockOut_ = full;
        raw_ = blockLeft_ >= full;
        if (raw_ && blockLeft_ != full) return bad("A compressed part is damaged");
        ZSTD_DCtx_reset(z_, ZSTD_reset_session_only);
        frameOpen_ = false;
        if (blockLeft_) return Err::Ok;
        return bad("A compressed part is damaged");
    }
    return Err::Ok;
}

Err NczReader::body(const u8* d, size_t n) {
    if (!blocks_) return inflate(d, n);
    while (n) {
        if (block_ >= list_.size()) return bad("A compressed part is damaged");
        const size_t k = size_t(std::min<u64>(n, blockLeft_));
        const u64 before = at_ + fill_;
        if (const Err e = raw_ ? stored(d, k) : inflate(d, k); e != Err::Ok) return e;
        const u64 got = at_ + fill_ - before;
        if (got > blockOut_) return bad("A compressed part is damaged");
        blockOut_ -= got;
        blockLeft_ -= k;
        d += k; n -= k;
        if (!blockLeft_) {
            if (blockOut_ || frameOpen_) return bad("A compressed part is damaged");
            block_++;
            if (const Err e = startBlock(); e != Err::Ok) return e;
        }
    }
    return Err::Ok;
}

Err NczReader::stored(const u8* d, size_t n) {
    while (n) {
        const size_t k = std::min(n, buf_.size() - fill_);
        memcpy(buf_.data() + fill_, d, k);
        fill_ += k; d += k; n -= k;
        if (fill_ == buf_.size()) if (const Err e = flush(); e != Err::Ok) return e;
    }
    return Err::Ok;
}

Err NczReader::inflate(const u8* d, size_t n) {
    ZSTD_inBuffer in{d, n, 0};
    for (;;) {
        ZSTD_outBuffer out{buf_.data(), buf_.size(), fill_};
        const size_t before = in.pos;
        const size_t rc = ZSTD_decompressStream(z_, &out, &in);
        if (ZSTD_isError(rc)) {
            const ZSTD_ErrorCode c = ZSTD_getErrorCode(rc);
            return bad(c == ZSTD_error_memory_allocation || c == ZSTD_error_frameParameter_windowTooLarge
                ? "Not enough memory to unpack this file. Open the Homebrew Menu by holding R while a game starts" : "The file is damaged (it can't be unpacked)");
        }
        if (in.pos != before || out.pos != fill_) frameOpen_ = rc != 0;      // without new bytes the answer is only about the next frame
        fill_ = out.pos;
        if (at_ + fill_ > total_) return bad("A compressed part is damaged");
        const bool full = fill_ == buf_.size();
        if (full) if (const Err e = flush(); e != Err::Ok) return e;
        if (in.pos == in.size && !full) return Err::Ok;      // nothing left inside
    }
}

Err NczReader::flush() {
    if (!fill_) return Err::Ok;
    size_t done = 0;
    while (done < fill_) {
        const u64 pos = at_ + done;
        while (cur_ < sections_.size() && pos >= sections_[cur_].off + sections_[cur_].size) { cur_++; aes_.reset(); }
        if (cur_ == sections_.size()) break;
        const Section& s = sections_[cur_];
        if (pos < s.off) { done += size_t(std::min<u64>(fill_ - done, s.off - pos)); continue; }     // a gap: not encrypted
        const size_t k = size_t(std::min<u64>(fill_ - done, s.off + s.size - pos));
        if (s.crypto == 3 || s.crypto == 4) {
            if (!aes_) { aes_ = std::make_unique<AesCtr>(s.key, s.counter); aes_->seek(pos); }
            aes_->run(buf_.data() + done, k);
        }
        done += k;
    }
    const size_t n = fill_;
    at_ += n;
    fill_ = 0;
    return out_(buf_.data(), n);
}

Err NczReader::finish() {
    if (step_ != Body) return bad("A compressed part is cut off");
    if (const Err e = flush(); e != Err::Ok) return e;
    if (at_ != total_ || frameOpen_ || (blocks_ && block_ != list_.size())) return bad("A compressed part is cut off");
    return Err::Ok;
}

}  // namespace nxd
