// NXDrop: what the screens need from the console.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"

namespace nxd::plat {

struct Status { int battery = -1; bool charging = false; std::string clock; };   // clock: "9:45 PM"
Status status();
bool darkTheme();                                     // the console's own setting
bool docked();
u32 gameCard();                                       // another number each time a game card is put in, 0: none
std::string systemVersion();
std::string systemLanguage();                         // "en-US", "zh-Hant"; empty if not known
bool keyboard(const std::string& title, const std::string& start, std::string* out);
std::string ownFile();                                // "/switch/NXDrop.nro"; empty: not opened from the SD card
bool startProgram(const std::string& path);           // after NXDrop has closed
void stayAwake(bool on);
std::vector<std::vector<u8>> systemFonts();           // the first one is the normal one; may be empty
std::vector<u8> asset(const std::string& name);       // from the program file itself

enum Button : u32 { A = 1, B = 2, X = 4, Y = 8, L = 16, R = 32, Plus = 64, Up = 128, Down = 256, Left = 512, Right = 1024 };
struct Input {
    u32 pressed = 0, held = 0;
    bool touching = false, touchStart = false, touchEnd = false;
    float x = 0, y = 0;                               // 1280 x 720
};
Input input();

}  // namespace nxd::plat
