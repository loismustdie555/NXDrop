// SPDX-License-Identifier: GPL-2.0-only
#include "app/core.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace nxd {

namespace { constexpr const char* kDir = "/switch/NXDrop"; constexpr const char* kFile = "/switch/NXDrop/settings.ini"; constexpr const char* kNew = "/switch/NXDrop/settings.new"; }

void Settings::load(RawFs& fs) {
    std::unique_ptr<RawFile> f;
    if (fs.open(kFile, false, f) != Err::Ok && fs.open(kNew, false, f) != Err::Ok) return;
    std::string s(size_t(std::min<u64>(f->size(), 4096)), '\0');
    size_t got = 0;
    if (s.empty() || f->read(0, s.data(), s.size(), &got) != Err::Ok) return;
    s.resize(got);
    auto value = [&](const char* key, int now, int max) {
        const size_t at = ("\n" + s).find("\n" + std::string(key) + "=");
        if (at == std::string::npos) return now;
        const int v = atoi(s.c_str() + at + strlen(key) + 1);
        return v < 0 || v > max ? now : v;
    };
    theme = Theme(value("theme", theme, 2));
    toSystemMemory = value("install_to_system_memory", toSystemMemory, 1);
    check = value("check_copied_files", check, 1);
    protect = value("protect_system_folders", protect, 1);
    askForNsp = value("ask_to_install_nsp", askForNsp, 1);
    wifi = value("wifi_transfer", wifi, 1);
    updates = value("look_for_updates", updates, 1);
    overWifi = value("save_transfer_over_wifi", overWifi, 1);
    ownBackups = value("only_own_backups_no_piracy", ownBackups, 1);
    if (const size_t at = ("\n" + s).find("\nlanguage="); at != std::string::npos) {
        const std::string code = s.substr(at + 9, s.find_first_of("\r\n", at) - at - 9);
        for (const Language& l : languages()) if (code == l.code) language = code;             // anything else: the console's
    }
}

Err Settings::save(RawFs& fs) const {
    char b[400];
    const int n = snprintf(b, sizeof b, "theme=%d\ninstall_to_system_memory=%d\ncheck_copied_files=%d\nprotect_system_folders=%d\nask_to_install_nsp=%d\nwifi_transfer=%d\nlook_for_updates=%d\nsave_transfer_over_wifi=%d\nonly_own_backups_no_piracy=%d\nlanguage=%s\n",
                           int(theme), toSystemMemory, check, protect, askForNsp, wifi, updates, overWifi, ownBackups, language.c_str());
    fs.mkdir("/switch");
    fs.mkdir(kDir);
    fs.removeFile(kNew);
    Err e = fs.create(kNew, u64(n), false);
    std::unique_ptr<RawFile> f;
    if (e == Err::Ok) e = fs.open(kNew, true, f);
    if (e == Err::Ok) e = f->write(0, b, size_t(n));
    if (e == Err::Ok) e = f->flush();
    f.reset();
    if (e == Err::Ok) { fs.removeFile(kFile); e = fs.rename(kNew, kFile, false); }
    if (e != Err::Ok) logLine("settings: not saved, %s", errText(e));
    return e;
}

// ---- Files page ----

bool FileJobs::start(Kind k, std::vector<std::string> from, std::string to) {
    {
        std::lock_guard g(m_);
        if (v_.running) return false;
        v_ = {};
        v_.running = true;
        v_.kind = k;
        v_.of = int(from.size());
    }
    wait();
    cancel_ = false;
    th_ = std::thread([this, k, from = std::move(from), to = std::move(to)] { threadSetup("files"); run(k, from, to); });
    return true;
}

FileJobs::View FileJobs::view() { std::lock_guard g(m_); return v_; }
std::string FileJobs::takeError() { std::lock_guard g(m_); return v_.running ? "" : std::exchange(v_.error, {}); }

void FileJobs::run(Kind k, std::vector<std::string> from, std::string to) {
    std::function<u64(const std::string&)> weigh = [&](const std::string& p) -> u64 {
        Entry e;
        if (cancel_ || sd_.stat(p, e) != Err::Ok) return 0;
        if (!e.dir) return e.size;
        std::vector<Entry> kids;
        sd_.list(p, kids);
        u64 n = 0;
        for (const Entry& x : kids) n += x.dir ? weigh(joinPath(p, x.name)) : x.size;
        return n;
    };
    std::string error;
    const auto across = [&](const std::string& p) { return k == Move && Volumes::slotOf(p) != Volumes::slotOf(to); };      // from one drive to another
    const bool compare = check;
    u64 need = 0, all = 0;
    for (const std::string& p : from) if (k == Copy || across(p)) { const u64 n = weigh(p); need += n; all += n + (k == Move && compare ? n : 0); }
    { std::lock_guard g(m_); v_.total = all; }
    u64 total = 0, free = 0;
    if (need && sd_.spaceAt(to, &total, &free) == Err::Ok && need > free) {       // say so now, not after an hour
        error = trf("Needs {}, but there is only {} free.", sizeText(need), sizeText(free));
        from.clear();
    }
    for (const std::string& p : from) {
        if (cancel_) break;
        { std::lock_guard g(m_); v_.current = baseName(p); v_.count++; }
        Err e = Err::Ok;
        std::string name = baseName(p);
        if (k == Delete) e = sd_.remove(p);
        else if (k == Move && !across(p)) e = parentPath(p) == to ? Err::Ok : sd_.rename(p, joinPath(to, name));
        else {
            Entry there;
            if (parentPath(p) == to) {                               // a copy beside the original gets its own name
                const size_t dot = name.rfind('.');
                const std::string stem = dot == std::string::npos || dot == 0 ? name : name.substr(0, dot), end = name.substr(stem.size());
                for (int i = 1; sd_.stat(joinPath(to, name), there) == Err::Ok && i < 1000; i++) name = stem + (" " + tr("- Copy") + (i == 1 ? "" : " (" + std::to_string(i) + ")")) + end;
            }
            const std::string target = joinPath(to, name);
            const bool existed = sd_.stat(target, there) == Err::Ok;
            e = sd_.copy(p, target, [&](u64 n) { std::lock_guard g(m_); v_.done += n; return !cancel_; });
            if (e == Err::Ok && k == Move && compare) {
                { std::lock_guard g(m_); v_.checking = true; }
                e = sd_.same(p, target, [&](u64 n) { std::lock_guard g(m_); v_.done += n; return !cancel_; });
                std::lock_guard g(m_);
                v_.checking = false;
            }
            if (e != Err::Ok && !existed) sd_.remove(target);        // no half copies
            if (e == Err::Ok && k == Move) e = sd_.remove(p);        // the original goes only now
        }
        if (e != Err::Ok && e != Err::Cancelled) {
            error = "\"" + baseName(p) + "\": " + trText(errText(e));
            logLine("files: %s: %s", p.c_str(), errText(e));
            break;
        }
        if (k != Copy) changed_(parentPath(p));
    }
    if (k != Delete) changed_(to);
    std::lock_guard g(m_);
    v_.error = error;
    v_.running = false;
}

// ---- all together ----

Core::Core(RawFs& f, std::function<Err(bool, std::unique_ptr<Target>&, std::string*)> target, SaveSystem& saveSystem, SaveLink::Maker nearby, WebHost& host, Packer::Maker shelf)
    : fs(f), volumes(f), checker(volumes, hub), sd(volumes, &checker),
      installer([this, target](std::unique_ptr<Target>& t, std::string* why) { return target(toSystem, t, why); }, sd, hub), drop(installer), packer(std::move(shelf), sd),
      saves(volumes, saveSystem), link(saves, std::move(nearby)), saveDrive(saves, sd), usbDrives([this] { std::vector<std::unique_ptr<VolumeStore>> v; for (int i = 1; i <= Volumes::kMost; i++) v.push_back(std::make_unique<VolumeStore>(sd, volumes, i)); return v; }()),
      webHost(host), web([this] { std::vector<Store*> v = {&sd, &drop, &saveDrive}; for (auto& d : usbDrives) v.push_back(d.get()); return v; }(), hub, f, host), update(f, host, NXDROP_VERSION) {
    settings.load(fs);
    jobs = std::make_unique<FileJobs>(sd, [this](const std::string& d) { changed(d); });
    installer.onCardChanged = [this](const std::string& d) { changed(d); };
    packer.onCardChanged = [this](const std::string& d) { changed(d); };
    sd.onArrived = [this](const std::string& p) { if (askNsp && !Volumes::slotOf(p) && isTitleFile(p)) installer.askAboutFile(p); };
    saves.onChanged = [this] { std::lock_guard g(mtpMutex); if (mtp) mtp->changed(&saveDrive, "/"); };
    web.changed = [this](Store* s, const std::string& d) { std::lock_guard g(mtpMutex); if (mtp) mtp->changed(s, d); };
    web.waits = [this]() -> std::string {
        Question q;
        size_t n = 0;
        Saves::Arrived a;
        if (installer.question(&q, &n)) return trf("Look at the console: it asks whether to install \"{}\".", q.info.name.empty() ? q.file : q.info.name);
        if (installer.working()) return tr("The console is installing. This takes a moment.");
        if (saves.nextArrived(&a)) return trf("Look at the console: it asks who gets the save \"{}\".", a.note.game.empty() ? a.file : a.note.game);
        return "";
    };
    saves.places = [this] { std::vector<std::string> v; for (const Volume& x : volumes.all()) v.push_back(x.path()); return v; };
    saves.reload();
    apply();
    space_ = std::thread([this] {
        threadSetup("space");
        u32 seen = 0;
        bool drives = false;
        std::unique_lock g(spaceMutex_);
        while (!stop_) {
            g.unlock();
            u64 total = 0, free = 0;
            if (sd.space(&total, &free) == Err::Ok) { sdTotal = total; sdFree = free; }
            // A drive only when it has come or something has changed there: counting its free space keeps it busy.
            if (const u32 now = volumes.generation(); drives || now != seen) { seen = now; volumes.measure(); }
            g.lock();
            spaceCv_.wait_for(g, std::chrono::seconds(volumes.generation() != seen ? 0 : 5), [&] { return stop_ || soon_; });
            drives = soon_;
            soon_ = false;
        }
    });
}

Core::~Core() {
    { std::lock_guard g(spaceMutex_); stop_ = true; }
    spaceCv_.notify_all();
    space_.join();
    update.stop();
    if (guard_.joinable()) guard_.join();
    web.stop();
    packer.stop();
    jobs.reset();
    link.stop();
    saves.close();
}

void Core::apply() {
    setLanguage(settings.language.empty() ? consoleLanguage() : settings.language);
    toSystem = settings.toSystemMemory;
    checker.enabled = settings.check;
    packer.check = settings.check;
    jobs->check = settings.check;
    sd.protect = settings.protect;
    askNsp = settings.askForNsp;
}

void Core::beforeLink(bool direct) {
    if (direct) update.stop();
    if (!direct || !web.running()) return;
    web.stop();
    webPaused_ = true;
}
void Core::afterLink() { if (webPaused_ && link.view().step == SaveLink::Off) { webPaused_ = false; web.start(); } }

void Core::checkNintendo(bool block) {
    if (checking.exchange(true)) return;
    if (guard_.joinable()) guard_.join();
    guard_ = std::thread([this, block] {
        threadSetup("guard");
        std::string why;
        if (block && !webHost.block(&why)) { std::lock_guard g(guardMutex_); blockError_ = why; }
        const WebHost::Nintendo n = webHost.nintendo();
        if (n != nintendo) logLine("nintendo: %s", n == WebHost::Blocked ? "blocked" : n == WebHost::Open ? "not blocked" : "blocked, but Atmosphere is too old for this firmware");
        nintendo = n;
        checking = false;
    });
}
std::string Core::blockError() { std::lock_guard g(guardMutex_); return std::exchange(blockError_, {}); }

void Core::stopFiles() {
    jobs->cancel();
    jobs->wait();
    web.stop();
    packer.stop();
    link.stop();
    saves.close();
}
void Core::measureNow() { { std::lock_guard g(spaceMutex_); soon_ = true; } spaceCv_.notify_all(); }

void Core::changed(const std::string& dir) {
    measureNow();
    if (Volumes::slotOf(dir)) return;                            // the PC doesn't see the USB drives: one port, one cable
    std::lock_guard g(mtpMutex);
    if (mtp) mtp->changed(&sd, dir);
}

}  // namespace nxd
