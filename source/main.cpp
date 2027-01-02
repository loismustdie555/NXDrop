// NXDrop: files from the PC to the Switch over the USB cable, and titles from NSP, NSZ, XCI and XCZ files.
// Copyright 2026 Loismustdie555. Built with Claude.
// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "platform/switch/console.hpp"
#include "platform/switch/drives.hpp"
#include "platform/switch/net.hpp"
#include "platform/switch/saves.hpp"
#include "platform/switch/sdfs.hpp"
#include "platform/switch/titles.hpp"
#include "platform/switch/usb.hpp"
#include <cstdio>
#include <switch.h>
#include <sys/stat.h>

using namespace nxd;

namespace {

// Writes the log to the card every two seconds, away from the drawing.
class LogFile {
public:
    LogFile() {
        mkdir("sdmc:/switch", 0777);
        mkdir("sdmc:/switch/NXDrop", 0777);
        mkdir("sdmc:/switch/NXDrop/logs", 0777);                       // a folder of their own: it can be sent without anything else in it
        const std::string dir = "sdmc:/switch/NXDrop/logs/", name = dir + "log.txt";
        struct stat there;
        if (stat(name.c_str(), &there) == 0) remove((dir + "log-4.txt").c_str());                          // this start and the four before it
        for (int i = 3; i >= 1 && stat(name.c_str(), &there) == 0; i--) rename((dir + "log-" + std::to_string(i) + ".txt").c_str(), (dir + "log-" + std::to_string(i + 1) + ".txt").c_str());
        rename(name.c_str(), (dir + "log-1.txt").c_str());
        th_ = std::thread([this, name] {
            size_t size = 0;
            std::unique_lock g(m_);
            for (bool last = false; !last;) {
                last = cv_.wait_for(g, std::chrono::milliseconds(first ? 100 : 2000), [&] { return stop_; });       // the first lines at once: a start can end early
                first = false;
                const auto lines = takeLog();
                if (lines.empty()) continue;
                FILE* f = fopen(name.c_str(), "a");
                if (!f) continue;
                for (const auto& l : lines) {
                    // A log that nobody can send any more helps nobody: after 1 MB only faults.
                    if (size < kMost || ((l.find("ail") != l.npos || l.find("FAIL") != l.npos || l.find("goodbye") != l.npos) && size < kMost * 2)) { size += size_t(std::max(0, fprintf(f, "%s\n", l.c_str()))); if (size >= kMost && !full) { full = true; fputs("too long, from here on only faults\n", f); } }
                }
                fclose(f);
            }
        });
    }
    ~LogFile() { { std::lock_guard g(m_); stop_ = true; } cv_.notify_all(); th_.join(); }
private:
    static constexpr size_t kMost = 1 << 20;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false, full = false, first = true;
    std::thread th_;
};

void usbLoop(Core& core, SwitchUsb& usb) {
    threadSetup("usb");
    const std::string serial = serialNumber();
    Result before = 0;
    while (!usb.stopping()) {
        if (const Result rc = usb.init(serial.c_str()); R_FAILED(rc)) {
            char b[200];
            snprintf(b, sizeof b, "Another program may be using the USB port. NXDrop tries again by itself.\n(2%03u-%04u)", unsigned(R_MODULE(rc)), unsigned(R_DESCRIPTION(rc)));
            core.hub.setLink(Link::Failed, 0, b);
            if (rc != before) logLine("usb: start failed, %x", rc);          // once, not every three seconds
            before = rc;
            usb.pause(3'000'000'000);
            continue;
        }
        Responder mtp(usb, {&core.sd, &core.drop, &core.saveDrive}, core.hub, {"Nintendo Switch", core.pcName, plat::systemVersion(), serial});
        { std::lock_guard g(core.mtpMutex); core.mtp = &mtp; }
        mtp.run();
        { std::lock_guard g(core.mtpMutex); core.mtp = nullptr; }
        usb.exit();
    }
}

// The port is asleep while the console is: start it afresh afterwards.
void onApplet(AppletHookType type, void* usb) {
    if (type != AppletHookType_OnResume) return;
    logLine("woke up");
    static_cast<SwitchUsb*>(usb)->restart();
}

}  // namespace

int main(int, char**) {
    appletLockExit();                                          // when closed from the HOME Menu, finish properly first
    appletSetFocusHandlingMode(AppletFocusHandlingMode_NoSuspend);   // go on copying while the HOME Menu is open
    std::string next;
    {
        LogFile log;
        logLine("NXDrop %s, built %s", NXDROP_VERSION, __DATE__);
        consoleInit();
        titlesInit();
        {
            SdFs fs;
#ifdef NXD_EMULATOR
            testSaves();
#endif
            languageFiles(plat::asset);
            consoleLanguage(plat::systemLanguage());
            logLine("console: system %s, %s, %s, speaks %s, opened from %s", plat::systemVersion().c_str(), atmosphereText().c_str(), modelName().c_str(), consoleLanguage().c_str(), openedWith().c_str());
            const std::unique_ptr<SaveSystem> saveSystem = openSaves();
            SwitchWeb webHost;
            Core core(fs, openTarget, *saveSystem, openNearby, webHost, openShelf);
            { const auto& s = core.settings; logLine("settings: language %s, theme %d, titles to %s, ask %d, check %d, protect %d, Wi-Fi %d", s.language.empty() ? "of the console" : s.language.c_str(), int(s.theme), s.toSystemMemory ? "system memory" : "SD card", s.askForNsp, s.check, s.protect, s.wifi); }
            core.me = {consoleName(), openedWith(), 0, 0};
            core.web.consoleName = core.me.name;
#ifdef NXD_EMULATOR
            if (FILE* f = fopen("sdmc:/selftest/web.txt", "r")) {          // a browser test from outside
                fclose(f);
                core.web.start();
                for (int i = 0; i < 100 && core.web.view().state != WebServer::On; i++) svcSleepThread(100'000'000);
                const auto v = core.web.view();
                logLine("selftest: web %d %s %s %s", int(v.state), v.address.c_str(), v.name.c_str(), v.code.c_str());
            }
#endif
            core.update.file = plat::ownFile();
            logLine("this file: %s", core.update.file.c_str());
            core.update.byItself(core.settings.updates);
            DriveWatch drives(core.volumes);
            SwitchUsb usb(core.hub);
            AppletHookCookie hook;
            appletHook(&hook, onApplet, &usb);
            std::thread usbThread([&] { usbLoop(core, usb); });
            Gfx gfx;
            if (gfx.init(plat::docked() ? 1080 : 720, "NXDrop")) {
                Screens screens(core, gfx);
                while (!screens.closing()) {
                    bool quit = false;
                    for (SDL_Event e; SDL_PollEvent(&e);) quit |= e.type == SDL_QUIT;
                    if (quit) break;
                    screens.frame(plat::input());
                    plat::stayAwake(core.hub.view(0).link == Link::Connected || core.hub.busy() || core.jobs->view().running || core.saves.view().running || core.packer.working() || core.update.view().state == Updater::Loading || core.link.view().step != SaveLink::Off || core.web.view().active);
                }
                next = screens.startAfter;
            }
            logLine("closing");
            appletUnhook(&hook);
            usb.stop();
            usbThread.join();
            gfx.exit();
            core.stopFiles();                                   // before the drives are let go
        }
        if (!next.empty() && !plat::startProgram(next)) logLine("can't start %s", next.c_str());
        networkExit();
        titlesExit();
        consoleExit();
        SDL_Quit();
        logLine("goodbye");
    }
    appletUnlockExit();
    return 0;
}
