// NXDrop: everything behind the screens, put together.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "app/update.hpp"
#include "core/volumes.hpp"
#include "core/worker.hpp"
#include "install/pack.hpp"
#include "mtp/responder.hpp"
#include "saves/drive.hpp"
#include "saves/link.hpp"
#include "web/web.hpp"

namespace nxd {

#ifndef NXDROP_VERSION
#define NXDROP_VERSION "0.0.0"
#endif

struct Settings {
    enum Theme { System, Light, Dark } theme = System;
    bool toSystemMemory = false;     // where titles go
    bool check = true;               // read copied files again
    bool protect = true;             // keep system folders safe
    bool askForNsp = true;           // ask when a title file arrives on the SD card
    bool wifi = true;                // files over Wi-Fi as soon as that page is open
    bool updates = true;             // look for a newer NXDrop once a day
    std::string language;            // "de", "zh-Hans"; empty: the one of the console
    bool ownBackups = false;         // has agreed: backups only of own games, never shared
    bool overWifi = false;           // saves to another console: over the router instead of directly
    void load(RawFs& fs);
    Err save(RawFs& fs) const;       // keeps the old file until the new one is complete
};

// Copying, moving and deleting from the Files page, in the background.
class FileJobs {
public:
    enum Kind { Copy, Move, Delete };
    std::atomic<bool> check{true};   // moving to another drive: compare before the original goes
    FileJobs(SdStore& sd, std::function<void(const std::string&)> changed) : sd_(sd), changed_(std::move(changed)) {}
    ~FileJobs() { cancel(); wait(); }
    bool start(Kind k, std::vector<std::string> from, std::string to);
    struct View { bool running = false; Kind kind = Copy; std::string current, error; bool checking = false; u64 done = 0, total = 0; int count = 0, of = 0; };
    View view();
    void cancel() { cancel_ = true; }
    std::string takeError();         // once, after the end
    void wait() { if (th_.joinable()) th_.join(); }
private:
    void run(Kind k, std::vector<std::string> from, std::string to);
    SdStore& sd_;
    std::function<void(const std::string&)> changed_;
    std::mutex m_;
    View v_;
    std::atomic<bool> cancel_{false};
    std::thread th_;
};

struct Core {
    Core(RawFs& fs, std::function<Err(bool toSystem, std::unique_ptr<Target>&, std::string*)> target, SaveSystem& saveSystem, SaveLink::Maker nearby, WebHost& webHost, Packer::Maker shelf);
    ~Core();
    RawFs& fs;                       // only the SD card
    Volumes volumes;                 // the SD card and the USB drives
    Settings settings;
    Hub hub;
    Checker checker;
    SdStore sd;
    Installer installer;
    InstallStore drop;
    Packer packer;
    Saves saves;
    SaveLink link;
    SaveStore saveDrive;
    std::vector<std::unique_ptr<VolumeStore>> usbDrives;     // for the page in the browser
    WebHost& webHost;
    WebServer web;
    Updater update;
    Beacon me;                       // how other consoles see this one
    std::unique_ptr<FileJobs> jobs;
    Responder* mtp = nullptr;        // set while the USB part runs
    std::mutex mtpMutex;
    std::atomic<bool> toSystem{false}, askNsp{true};
    std::string pcName = "Nintendo Switch";   // what File Explorer shows

    std::atomic<u64> sdFree{0}, sdTotal{0};   // measured in the background: a large card can take seconds

    void apply();                    // settings -> parts
    void stopFiles();                // ends whatever still reads or writes files
    void measureNow();               // the free space, soon
    void changed(const std::string& dir);     // something in this folder changed on the console: tell the PC
    void beforeLink(bool direct);    // saves go to another console: local wireless and Wi-Fi can't work at the same time
    void afterLink();
    void checkNintendo(bool block = false);   // in the background; block: first set it up
    std::atomic<int> nintendo{WebHost::Checking};
    std::atomic<bool> checking{false};
    std::string blockError();        // once, after checkNintendo(true) failed
private:
    std::mutex spaceMutex_;
    std::condition_variable spaceCv_;
    bool stop_ = false, soon_ = false;
    std::thread space_, guard_;
    std::mutex guardMutex_;
    std::string blockError_;
    bool webPaused_ = false;
};

}  // namespace nxd
