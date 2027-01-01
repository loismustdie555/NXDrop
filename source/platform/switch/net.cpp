// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/net.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "platform/platform.hpp"
#include "platform/switch/sdfs.hpp"
#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <sys/socket.h>
#include <switch.h>

namespace nxd {

void randomBytes(void* d, size_t n) { randomGet(d, n); }

namespace {
std::mutex g_netMutex;
bool g_net = false;
}

bool network(std::string* why) {
    std::lock_guard g(g_netMutex);
    if (g_net) return true;
    SocketInitConfig c = *socketGetDefaultInitConfig();
    c.tcp_tx_buf_size = 64 * 1024;
    c.tcp_rx_buf_size = 64 * 1024;
    c.tcp_tx_buf_max_size = 256 * 1024;
    c.tcp_rx_buf_max_size = 256 * 1024;
    c.sb_efficiency = 6;
    c.num_bsd_sessions = 8;                 // as many calls can wait at the same time
    c.bsd_service_type = BsdServiceType_Auto;   // bsd:s first: bsd:u doesn't give out port 80, and then the address needs a ":8080"
    Result rc = socketInitialize(&c);
    if (R_FAILED(rc)) { logLine("bsd: %x, smaller", rc); rc = socketInitializeDefault(); }
    g_net = R_SUCCEEDED(rc);
    if (!g_net) { logLine("bsd: %x", rc); *why = "The network can't be used"; }
    return g_net;
}
void networkExit() { std::lock_guard g(g_netMutex); if (g_net) socketExit(); g_net = false; }

// Only looks whether the console is connected. NXDrop never asks it to connect.
u32 SwitchWeb::address() {
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return 0;
    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)) || ip == htonl(0x7F000001)) ip = 0;
    nifmExit();
    return ip;
}

bool SwitchWeb::flightMode() {
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return false;
    bool on = true;
    nifmIsWirelessCommunicationEnabled(&on);
    nifmExit();
    return !on;
}

std::vector<u8> SwitchWeb::page(const std::string& n) { return plat::asset(n == "index.html" ? "web/index.html" : "appicon.png"); }

// ---- Nintendo's servers ----

namespace {
// The names that the NH Switch Guide blocks [switch.hacks.guide, "Blocking Nintendo servers"]. The last two are the
// connection test: without an answer the console calls the Wi-Fi broken, so they lead to the server of 90DNS.
constexpr const char* kList =
    "\n# Nintendo's servers, blocked by NXDrop. To undo: delete these lines, then restart the console.\n"
    "127.0.0.1 *nintendo.com\n127.0.0.1 *nintendo.net\n127.0.0.1 *nintendo.jp\n127.0.0.1 *nintendo.co.jp\n127.0.0.1 *nintendo.co.uk\n127.0.0.1 *nintendo-europe.com\n"
    "127.0.0.1 *nintendowifi.net\n127.0.0.1 *nintendo.es\n127.0.0.1 *nintendo.co.kr\n127.0.0.1 *nintendo.tw\n127.0.0.1 *nintendo.com.hk\n127.0.0.1 *nintendo.com.au\n"
    "127.0.0.1 *nintendo.co.nz\n127.0.0.1 *nintendo.at\n127.0.0.1 *nintendo.be\n127.0.0.1 *nintendods.cz\n127.0.0.1 *nintendo.dk\n127.0.0.1 *nintendo.de\n"
    "127.0.0.1 *nintendo.fi\n127.0.0.1 *nintendo.fr\n127.0.0.1 *nintendo.gr\n127.0.0.1 *nintendo.hu\n127.0.0.1 *nintendo.it\n127.0.0.1 *nintendo.nl\n127.0.0.1 *nintendo.no\n"
    "127.0.0.1 *nintendo.pt\n127.0.0.1 *nintendo.ru\n127.0.0.1 *nintendo.co.za\n127.0.0.1 *nintendo.se\n127.0.0.1 *nintendo.ch\n127.0.0.1 *nintendo.pl\n"
    "127.0.0.1 *nintendoswitch.com\n127.0.0.1 *nintendoswitch.com.cn\n127.0.0.1 *nintendoswitch.cn\n"
    "95.216.149.205 *conntest.nintendowifi.net\n95.216.149.205 *ctest.cdn.nintendo.net\n";

// The system's facts; from 65000 on Atmosphere's own, 0 without it.
u64 atmosphere(u32 item) { u64 v = 0; if (R_FAILED(splInitialize())) return 0; if (R_FAILED(splGetConfig(SplConfigItem(item), &v))) v = 0; splExit(); return v; }

bool blocked(const char* host) {
    addrinfo want{}, *got = nullptr;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, nullptr, &want, &got) != 0 || !got) return false;
    bool all = true;
    for (const addrinfo* a = got; a; a = a->ai_next) {
        const u32 ip = ntohl(reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr.s_addr);
        all &= ip == 0 || (ip >> 24) == 127;
    }
    freeaddrinfo(got);
    return all;
}
}

std::string modelName() {
    switch (atmosphere(SplConfigItem_HardwareType)) {
        case 0: return "Switch";
        case 2: return "Switch Lite";
        case 3: return "Switch (2019)";
        case 5: return "Switch OLED";
        default: return "another model";
    }
}

std::string atmosphereText() {
    const u64 v = atmosphere(65000);
    if (!v) return "no Atmosphere";
    char b[64];
    snprintf(b, sizeof b, "Atmosphere %u.%u.%u, %s", unsigned(v >> 56 & 255), unsigned(v >> 48 & 255), unsigned(v >> 40 & 255), atmosphere(65007) ? "emuMMC" : "system memory");
    return b;
}

WebHost::Nintendo SwitchWeb::nintendo() {
    std::string why;
    if (!network(&why)) return Open;
    // The shop, updates, accounts, reports of faults, and the plain names.
    for (const char* h : {"sun.hac.lp1.d4c.nintendo.net", "atumn.hac.lp1.d4c.nintendo.net", "dauth-lp1.ndas.srv.nintendo.net", "receive-lp1.dg.srv.nintendo.net", "receive-lp1.er.srv.nintendo.net",
                          "accounts.nintendo.com", "ecs-lp1.hac.shop.nintendo.net", "nintendo.com", "nintendo.net", "nintendo.co.jp", "nintendo-europe.com", "nintendoswitch.com"})
        if (!blocked(h)) { logLine("nintendo: %s is not blocked", h); return Open; }
    // From firmware 23 the system asks for names in a new way, which Atmosphere redirects only since 1.12.1 [its changelog].
    const u64 v = atmosphere(65000);
    return hosversionAtLeast(23, 0, 0) && v && (v >> 40) < (1u << 16 | 12u << 8 | 1u) ? Outdated : Blocked;
}

bool SwitchWeb::block(std::string* why) {
    if (!network(why)) return false;
    if (!atmosphere(65000)) { *why = "This works only with Atmosphere"; return false; }
    SdFs fs;
    const std::string dir = "/atmosphere/hosts", file = dir + (atmosphere(65007) ? "/emummc.txt" : "/sysmmc.txt"), fresh = dir + "/nxdrop.new";
    auto read = [&](const std::string& p, std::string& s) {
        std::unique_ptr<RawFile> f;
        if (fs.open(p, false, f) != Err::Ok) return false;
        s.resize(size_t(std::min<u64>(f->size(), 0x10000)));
        size_t got = 0;
        if (!s.empty() && f->read(0, s.data(), s.size(), &got) != Err::Ok) return false;
        s.resize(got);
        return true;
    };
    auto write = [&](const std::string& p, const std::string& s) {
        fs.removeFile(p);
        std::unique_ptr<RawFile> f;
        Err e = fs.create(p, s.size(), false);
        if (e == Err::Ok) e = fs.open(p, true, f);
        if (e == Err::Ok) e = f->write(0, s.data(), s.size());
        if (e == Err::Ok) e = f->flush();
        f.reset();
        std::string back;
        return e == Err::Ok && read(p, back) && back == s;
    };
    std::string now;
    Entry e;
    const bool there = fs.stat(file, e) == Err::Ok;
    if (there && (e.dir || e.size > 0x6000 || !read(file, now))) { *why = "The file " + file + " can't be read"; return false; }
    if (now.find(kList + 1) == std::string::npos) {
        if (now.size() + strlen(kList) >= 0x7000) { *why = "The file " + file + " is too long"; return false; }      // Atmosphere stops at 0x8000
        fs.mkdir("/atmosphere");
        fs.mkdir(dir);
        if (there && !write(file + ".before-nxdrop", now)) { *why = "The SD card can't be written"; return false; }
        if (!write(fresh, now + kList)) { fs.removeFile(fresh); *why = "The SD card can't be written"; return false; }
        if (there) fs.removeFile(file);
        if (fs.rename(fresh, file, false) != Err::Ok) { *why = "The SD card can't be written"; return false; }
        logLine("nintendo: wrote %s", file.c_str());
    }
    // Atmosphere reads the list when the console starts, and when it is asked to.
    Service s;
    Result rc = smGetService(&s, "sfdnsres");
    if (R_SUCCEEDED(rc)) { rc = serviceDispatch(&s, 65000); serviceClose(&s); }
    logLine("nintendo: list read again, %x", rc);
    if (R_SUCCEEDED(rc) && nintendo() != Open) return true;
    *why = "The list is in place. Restart the console, then look here again";
    return false;
}

}  // namespace nxd
