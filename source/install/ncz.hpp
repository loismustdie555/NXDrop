// NXDrop: unpacks a compressed part of a title (NCZ, in NSZ and XCZ files) while it arrives.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/hash.hpp"
#include <functional>

struct ZSTD_DCtx_s;

namespace nxd {

class NczReader {
public:
    static constexpr size_t kHead = 0x4000;             // the start of a part is never compressed
    // begin: called once, with the size after unpacking, before the first bytes.
    NczReader(std::function<Err(u64 size)> begin, std::function<Err(const u8*, size_t)> out);
    ~NczReader();
    Err feed(const u8* d, size_t n);
    Err finish();                                       // everything there?
    const std::string& why() const { return why_; }     // empty: begin() or out() has failed
private:
    struct Section { u64 off, size, crypto; u8 key[16], counter[16]; };
    Err bad(const char* why);
    Err table();                                        // table_ is complete up to need_: read on
    Err body(const u8* d, size_t n);
    Err inflate(const u8* d, size_t n);
    Err stored(const u8* d, size_t n);
    std::function<Err(u64)> begin_;
    std::function<Err(const u8*, size_t)> out_;
    std::string why_;
    enum { Head, Count, Sections, Magic, BlockHead, BlockList, Body } step_ = Head;
    std::vector<u8> table_;                             // what is being collected
    size_t need_ = kHead;
    std::vector<u8> head_;
    std::vector<Section> sections_;
    size_t cur_ = 0;
    std::unique_ptr<AesCtr> aes_;
    u64 total_ = 0, at_ = 0;                            // of the unpacked part
    // solid: one stream. In blocks: each on its own, some not compressed.
    bool blocks_ = false;
    u64 blockSize_ = 0, blockOut_ = 0;
    std::vector<u32> list_;
    size_t block_ = 0;
    u64 blockLeft_ = 0;                                 // compressed bytes of this block still to come
    bool raw_ = false, frameOpen_ = false;
    ZSTD_DCtx_s* z_ = nullptr;
    std::vector<u8> buf_;
    size_t fill_ = 0;
    Err startBlock();
    Err flush();
};

}  // namespace nxd
