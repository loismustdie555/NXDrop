// NXDrop: saves through the console's own services (fs, acc), and the ways to another console (ldn, Wi-Fi).
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "saves/link.hpp"

namespace nxd {

std::unique_ptr<SaveSystem> openSaves();

std::unique_ptr<Nearby> openNearby(bool direct, std::string* why);
std::string consoleName();              // as set in System Settings
#ifdef NXD_EMULATOR
void testSaves();
#endif
std::string openedWith();               // the game that was started with R held, or "the Album"

}  // namespace nxd
