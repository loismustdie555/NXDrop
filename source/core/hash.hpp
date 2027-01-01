// NXDrop: check sums, and the encryption that the parts of a title have.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"

namespace nxd {

u32 crc32(u32 crc, const void* data, size_t n);

// SHA-256, done by the processor's own instructions on the console (platform/).
struct Sha256 {
    Sha256();
    ~Sha256();
    void update(const void* data, size_t n);
    void finish(u8 out[32]);
    struct Impl;
    std::unique_ptr<Impl> p;
};

// AES-128 in counter mode. seek() goes to a place in the stream; encrypting and decrypting are the same.
struct AesCtr {
    AesCtr(const u8 key[16], const u8 counter[16]);     // the first 8 bytes count, the rest is the position / 16
    ~AesCtr();
    void seek(u64 offset);
    void run(void* data, size_t n);
    struct Impl;
    std::unique_ptr<Impl> p;
};

}  // namespace nxd
