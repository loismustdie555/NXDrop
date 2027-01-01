// NXDrop: the console's network, and Atmosphere's list of blocked names.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "web/web.hpp"

namespace nxd {

bool network(std::string* why);             // opens the sockets, once
void networkExit();
std::string modelName();                    // "Switch Lite"
std::string atmosphereText();               // "Atmosphere 1.11.1, system memory"

class SwitchWeb : public WebHost {
public:
    bool network(std::string* why) override { return nxd::network(why); }
    u32 address() override;
    std::vector<u8> page(const std::string& name) override;
    bool flightMode() override;
    Nintendo nintendo() override;
    bool block(std::string* why) override;
};

}  // namespace nxd
