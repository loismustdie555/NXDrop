// NXDrop: the console's side of what the screens need.
// SPDX-License-Identifier: GPL-2.0-only
#include "platform/platform.hpp"
#include "core/hash.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "saves/saves.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include "platform/switch/console.hpp"
#include "platform/switch/titles.hpp"
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <map>
#include <switch.h>
#include <sys/stat.h>

extern "C" { extern int __system_argc; extern char** __system_argv; }

namespace nxd {

double nowSeconds() { return double(armTicksToNs(armGetSystemTick())) / 1e9; }

void threadSetup(const char*) {
    u64 cores = 0;
    if (R_SUCCEEDED(svcGetInfo(&cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, u32(cores));
}

struct Sha256::Impl { Sha256Context c; };            // done by the processor's own instructions
Sha256::Sha256() : p(std::make_unique<Impl>()) { sha256ContextCreate(&p->c); }
Sha256::~Sha256() = default;
void Sha256::update(const void* d, size_t n) { sha256ContextUpdate(&p->c, d, n); }
void Sha256::finish(u8 out[32]) { sha256ContextGetHash(&p->c, out); }

struct AesCtr::Impl { Aes128CtrContext c; u8 counter[16]; };
AesCtr::AesCtr(const u8 key[16], const u8 counter[16]) : p(std::make_unique<Impl>()) {
    memcpy(p->counter, counter, 16);
    aes128CtrContextCreate(&p->c, key, p->counter);
    seek(0);
}
AesCtr::~AesCtr() = default;
void AesCtr::seek(u64 off) {
    for (int i = 0; i < 8; i++) p->counter[8 + i] = u8(off >> 4 >> (56 - 8 * i));
    aes128CtrContextResetCtr(&p->c, p->counter);
    u8 skip[16] = {};
    if (off & 15) aes128CtrCrypt(&p->c, skip, skip, off & 15);
}
void AesCtr::run(void* d, size_t n) { aes128CtrCrypt(&p->c, d, d, n); }

namespace {
PadState g_pad;
bool g_psm = false, g_set = false, g_pl = false, g_awake = false;
std::map<std::string, std::vector<u8>> g_assets;
bool g_touch = false;
float g_x = 0, g_y = 0;

void readAll(const std::string& dir, const std::string& name) {     // both end with a slash or are empty
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string p = dir + e->d_name, n = name + e->d_name;
        struct stat s;
        if (e->d_name[0] == '.' || stat(p.c_str(), &s)) continue;
        if (S_ISDIR(s.st_mode)) { readAll(p + "/", n + "/"); continue; }
        if (FILE* f = fopen(p.c_str(), "rb")) {
            std::vector<u8> b(size_t(s.st_size));
            if (fread(b.data(), 1, b.size(), f) == b.size()) g_assets[n] = std::move(b);
            fclose(f);
        }
    }
    closedir(d);
}
}

void consoleInit() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    hidInitializeTouchScreen();
    g_psm = R_SUCCEEDED(psmInitialize());
    g_set = R_SUCCEEDED(setsysInitialize());
#ifndef NXD_EMULATOR
    g_pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
#endif
    // Everything out of the program file at once, then let go of it. So a newer NXDrop.nro can be copied over
    // the cable while this one runs.
    if (R_SUCCEEDED(romfsInit())) { readAll("romfs:/", ""); romfsExit(); }
    logLine("console: %u.%u.%u, %s, %zu assets", unsigned(hosversionGet() >> 16 & 255), unsigned(hosversionGet() >> 8 & 255), unsigned(hosversionGet() & 255),
            appletGetAppletType() == AppletType_Application || appletGetAppletType() == AppletType_SystemApplication ? "application" : "applet", g_assets.size());
}

void consoleExit() {
    plat::stayAwake(false);
    if (g_pl) plExit();
    if (g_set) setsysExit();
    if (g_psm) psmExit();
    g_pl = g_set = g_psm = false;
}

std::string clockStamp() {
    u64 t = 0;
    TimeCalendarTime k = {};
    TimeCalendarAdditionalInfo more;
    if (R_FAILED(timeGetCurrentTime(TimeType_Default, &t)) || R_FAILED(timeToCalendarTimeWithMyRule(t, &k, &more))) return "20260101T000000";
    char b[40];
    snprintf(b, sizeof b, "%04u%02u%02uT%02u%02u%02u", unsigned(k.year), unsigned(k.month), unsigned(k.day), unsigned(k.hour), unsigned(k.minute), unsigned(k.second));
    return b;
}

std::string serialNumber() {
    SetSysSerialNumber s = {};
    return g_set && R_SUCCEEDED(setsysGetSerialNumber(&s)) && s.number[0] ? std::string(s.number, strnlen(s.number, sizeof s.number)) : "NXDROP";
}

namespace plat {

Status status() {
    Status s;
    u32 percent = 0;
    PsmChargerType c = PsmChargerType_Unconnected;
    if (g_psm && R_SUCCEEDED(psmGetBatteryChargePercentage(&percent))) s.battery = int(percent);
    if (g_psm && R_SUCCEEDED(psmGetChargerType(&c))) s.charging = c != PsmChargerType_Unconnected;
    u64 t = 0;
    TimeCalendarTime k = {};
    TimeCalendarAdditionalInfo more;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &t)) && R_SUCCEEDED(timeToCalendarTimeWithMyRule(t, &k, &more))) {
        s.clock = clockText(k.hour, int(k.minute));
    }
    return s;
}

bool darkTheme() {
    ColorSetId c = ColorSetId_Light;
    return g_set && R_SUCCEEDED(setsysGetColorSetId(&c)) && c == ColorSetId_Dark;
}

std::string systemLanguage() {
    if (R_FAILED(setInitialize())) return "";
    u64 code = 0;
    const Result rc = setGetSystemLanguage(&code);
    setExit();
    char b[9] = {};
    memcpy(b, &code, 8);                                 // the letters themselves, "en-US"
    return R_SUCCEEDED(rc) ? b : "";
}

u32 gameCard() { return gameCardNow(); }
bool docked() { return appletGetOperationMode() == AppletOperationMode_Console; }

std::string systemVersion() {
    SetSysFirmwareVersion v = {};
    return g_set && R_SUCCEEDED(setsysGetFirmwareVersion(&v)) ? v.display_version : "?";
}

bool keyboard(const std::string& title, const std::string& start, std::string* out) {
    SwkbdConfig k;
    if (R_FAILED(swkbdCreate(&k, 0))) return false;
    swkbdConfigMakePresetDefault(&k);
    swkbdConfigSetHeaderText(&k, title.c_str());
    swkbdConfigSetInitialText(&k, start.c_str());
    swkbdConfigSetInitialCursorPos(&k, 1);
    swkbdConfigSetStringLenMax(&k, 200);
    std::vector<char> b(1024);
    const Result rc = swkbdShow(&k, b.data(), b.size());
    swkbdClose(&k);
    padUpdate(&g_pad);                                // the press that closed the keyboard isn't meant for us
    if (R_FAILED(rc) || !b[0]) return false;
    *out = b.data();
    return true;
}

std::string ownFile() {
#ifdef NXD_EMULATOR
    return "/switch/NXDrop/NXDrop.nro";                     // the emulator for the tests doesn't say
#endif
    const std::string p = envHasArgv() && __system_argc > 0 && __system_argv[0] ? __system_argv[0] : "";
    return p.starts_with("sdmc:/") && lower(p).ends_with(".nro") ? p.substr(5) : "";
}

bool startProgram(const std::string& path) {
    const std::string p = "sdmc:" + path;
    return envHasNextLoad() && R_SUCCEEDED(envSetNextLoad(p.c_str(), ("\"" + p + "\"").c_str()));
}

void stayAwake(bool on) {
    if (on == g_awake) return;
    g_awake = on;
    appletSetAutoSleepDisabled(on);
}

std::vector<std::vector<u8>> systemFonts() {
    std::vector<std::vector<u8>> r;
    for (const PlSharedFontType t : {PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified, PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional, PlSharedFontType_KO, PlSharedFontType_NintendoExt}) {
        PlFontData f;
        if (!g_pl) break;
        if (R_FAILED(plGetSharedFontByType(&f, t)) || !f.address || !f.size) { logLine("console: font %u is missing", unsigned(t)); r.emplace_back(); continue; }       // the places count, see Gfx::fontsFor
        const u8* p = static_cast<const u8*>(f.address);
        r.emplace_back(p, p + f.size);
    }
    if (r.empty()) logLine("console: no system fonts, using our own");
    return r;
}

std::vector<u8> asset(const std::string& n) { const auto it = g_assets.find(n); return it == g_assets.end() ? std::vector<u8>{} : it->second; }

Input input() {
    padUpdate(&g_pad);
    const u64 down = padGetButtonsDown(&g_pad), held = padGetButtons(&g_pad);
    static constexpr std::pair<u64, u32> kMap[] = {{HidNpadButton_A, A}, {HidNpadButton_B, B}, {HidNpadButton_X, X}, {HidNpadButton_Y, Y}, {HidNpadButton_L, L}, {HidNpadButton_R, R},
        {HidNpadButton_Plus, Plus}, {HidNpadButton_AnyUp, Up}, {HidNpadButton_AnyDown, Down}, {HidNpadButton_AnyLeft, Left}, {HidNpadButton_AnyRight, Right}};
    Input i;
    for (const auto& [a, b] : kMap) { if (down & a) i.pressed |= b; if (held & a) i.held |= b; }
    HidTouchScreenState t = {};
    const bool on = hidGetTouchScreenStates(&t, 1) && t.count > 0;
    if (on) { g_x = float(t.touches[0].x); g_y = float(t.touches[0].y); }
    i.touching = on;
    i.touchStart = on && !g_touch;
    i.touchEnd = !on && g_touch;
    i.x = g_x;
    i.y = g_y;
    g_touch = on;
    return i;
}

}  // namespace plat
}  // namespace nxd
