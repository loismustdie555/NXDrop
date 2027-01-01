// NXDrop: installing titles through the console's own services (ncm, ns, es).
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "install/pack.hpp"

namespace nxd {

void titlesInit();                              // also removes what an interrupted installation left behind
void titlesExit();
Err openShelf(std::unique_ptr<Shelf>& out, std::string* why);      // the installed titles and the game card, only for reading
u32 gameCardNow();                              // another number each time a card is put in, 0: none
// Name, icon (JPEG) and description of an installed title.
bool titleData(u64 app, std::string* name, std::vector<u8>* icon, std::vector<u8>* nacp);
// The start of a part, 0x400 bytes. False: it isn't one.
bool setCardMark(u8* head, const u8 key[32], u8 mark);      // 1: from a game card, 0: downloaded
bool openHead(const u8* head, const u8 key[32], u8 b[0x200]);   // its second half, readable
Err openTarget(bool toSystemMemory, std::unique_ptr<Target>& out, std::string* why);

}  // namespace nxd
