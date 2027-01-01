// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/net.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "platform/platform.hpp"
#include "platform/switch/sdfs.hpp"
#include <arpa/inet.h>
#include <cstring>
#include <curl/curl.h>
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
namespace { bool g_curl = false; }
void networkExit() { std::lock_guard g(g_netMutex); if (g_curl) curl_global_cleanup(); g_curl = false; if (g_net) socketExit(); g_net = false; }

// The console's own service does the encryption and knows whose papers to trust. Without valid ones nothing is taken.
bool SwitchWeb::fetch(const std::string& url, const std::function<bool(const u8*, size_t, u64)>& take, const std::atomic<bool>& stop, Fetched* out, std::string* why) {
    {
        std::lock_guard g(g_netMutex);
        if (!g_net) return false;
        if (!g_curl && curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) { logLine("curl: no start"); return false; }
        g_curl = true;
    }
    CURL* c = curl_easy_init();
    if (!c) return false;
    struct State { CURL* c; const std::function<bool(const u8*, size_t, u64)>& take; const std::atomic<bool>& stop; Fetched* out; } s{c, take, stop, out};
    char fault[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, "NXDrop/" NXDROP_VERSION);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, fault);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, long(CURLPROTO_HTTPS));
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, long(CURLPROTO_HTTPS));
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &s);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, +[](char* d, size_t a, size_t n, void* p) -> size_t {
        std::string l(d, a * n);
        if (lower(l.substr(0, 9)) == "location:") {
            l.erase(0, 9);
            while (!l.empty() && u8(l.back()) <= ' ') l.pop_back();
            while (!l.empty() && l[0] == ' ') l.erase(0, 1);
            static_cast<State*>(p)->out->hops.push_back(l);
        }
        return a * n;
    });
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char* d, size_t a, size_t n, void* p) -> size_t {
        State& s = *static_cast<State*>(p);
        long status = 0;
        curl_off_t total = -1;
        curl_easy_getinfo(s.c, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(s.c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &total);
        if (status != 200) return a * n;                                // a page that says sorry
        return s.take(reinterpret_cast<const u8*>(d), a * n, total > 0 ? u64(total) : 0) ? a * n : 0;
    });
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &s);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, +[](void* p, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int { return static_cast<State*>(p)->stop ? 1 : 0; });
#ifdef NXD_EMULATOR
    if (FILE* f = fopen("sdmc:/selftest/proxy.txt", "r")) { char b[100] = ""; if (fgets(b, sizeof b, f)) { b[strcspn(b, "\r\n")] = 0; curl_easy_setopt(c, CURLOPT_PROXY, b); } fclose(f); }
#endif
    const CURLcode r = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    out->status = int(status);
    curl_easy_cleanup(c);
    if (r == CURLE_OK) return true;
    if (!stop) logLine("curl: %d %s, answer %ld", int(r), fault, status);
    if (r == CURLE_PEER_FAILED_VERIFICATION || r == CURLE_SSL_CONNECT_ERROR || r == CURLE_SSL_CACERT_BADFILE) *why = "No safe connection to GitHub. Check the date and time in System Settings";
    else if (r == CURLE_COULDNT_RESOLVE_HOST) *why = "This console is not connected to the internet";
    return false;
}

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
