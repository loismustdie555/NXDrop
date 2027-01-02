// NXDrop: basic types and the list of things that can go wrong.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;

namespace nxd {

// One transfer block. A multiple of every USB packet size, and large enough that the SD card
// is written in big, aligned pieces.
constexpr size_t kBlock = 1024 * 1024;

enum class Err {
    Ok, NotFound, Exists, Full, Protected, Unsupported, BadName, TooLarge, Busy, Damaged,
    CutOff, Cancelled, TooNew, OlderVersion, SystemTitle, Io,
    Gone, DriveIo, Fat32, ReadOnly,             // only USB drives
};

// Short sentence for the screen.
const char* errText(Err e);

}  // namespace nxd
