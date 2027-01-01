// NXDrop: names, paths and sizes as text.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"

namespace nxd {

std::string utf16to8(const u16* s, size_t n);
std::vector<u16> utf8to16(std::string_view s);
u32 nextChar(std::string_view s, size_t& i);      // reads one letter of UTF-8, moves i on
std::string lower(std::string_view s);            // A-Z only
bool endsWith(std::string_view s, std::string_view end);
std::string joinPath(std::string_view dir, std::string_view name);
std::string parentPath(std::string_view p);
std::string baseName(std::string_view p);
std::string sizeText(u64 bytes);                  // "3.42 GB"
std::string timeText(double seconds);             // "2 min 05 s"
bool nameAllowed(std::string_view name);          // can the SD card hold this name?
std::string plainName(const std::string& s, size_t most);   // a name that the SD card and Windows can hold, at most so many bytes

}  // namespace nxd
