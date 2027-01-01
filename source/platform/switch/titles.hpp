// NXDrop: installing titles through the console's own services (ncm, ns, es).
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "install/nsp.hpp"

namespace nxd {

void titlesInit();                              // also removes what an interrupted installation left behind
void titlesExit();
// Name, icon (JPEG) and description of an installed title.
bool titleData(u64 app, std::string* name, std::vector<u8>* icon, std::vector<u8>* nacp);
bool cardToDownload(u8* head, const u8 key[32]);   // the start of a part, 0x400 bytes; false: it isn't one
Err openTarget(bool toSystemMemory, std::unique_ptr<Target>& out, std::string* why);

}  // namespace nxd
