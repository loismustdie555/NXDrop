// NXDrop: a log kept in memory. The app writes it to the SD card now and then, never while drawing.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"
#include <utility>

namespace nxd {

double nowSeconds();  // platform: a clock that only goes forward
void logLine(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::vector<std::string> takeLog();
std::string withoutUser(const std::string& line);     // the names of saves hold the user's: "Game, Anna [0100...].zip"

}  // namespace nxd
