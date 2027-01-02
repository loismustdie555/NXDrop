// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace nxd {

using plat::Input;

namespace {
constexpr float W = 1280, H = 720, kTop = 88, kFoot = 647, kSide = 410;
constexpr float kRow = 64;                      // a line in Files
constexpr float kItemTop = kTop + 14, kItem = 76;   // the list on the left
const Rect kPage{kSide + 56, kTop + 20, W - kSide - 56 - 62, kFoot - kTop - 36};

const char* iconFor(const Entry& e) {
    if (e.dir) return "folder";
    const std::string n = lower(e.name);
    auto is = [&](std::initializer_list<const char*> x) { return std::any_of(x.begin(), x.end(), [&](const char* s) { return n.ends_with(s); }); };
    if (is({".nro"})) return "gamepad-2";
    if (is({".nsp", ".nsz", ".xci", ".xcz"})) return "package";
    if (is({".jpg", ".jpeg", ".png", ".gif", ".bmp"})) return "file-image";
    if (is({".mp3", ".ogg", ".wav", ".flac"})) return "file-music";
    if (is({".mp4", ".mkv", ".avi"})) return "file-video-camera";
    if (is({".zip", ".7z", ".rar"})) return "file-archive";
    if (is({".txt", ".ini", ".json", ".md", ".cfg", ".log"})) return "file-text";
    return "file";
}
float smooth(float x) { x = std::clamp(x, 0.f, 1.f); return x * x * (3 - 2 * x); }
}

Screens::~Screens() {
    if (qIcon_) SDL_DestroyTexture(qIcon_);
    for (auto& [app, t] : gameIcons_) if (t.first) SDL_DestroyTexture(t.first);
}

// ---- one picture ----

void Screens::frame(const Input& in) {
    t_ = nowSeconds();
    if (t_ - statusAt_ > 1) {
        statusAt_ = t_;
        status_ = plat::status();
        systemDark_ = plat::darkTheme();
    }
    const bool dark = c_.settings.theme == Settings::Dark || (c_.settings.theme == Settings::System && systemDark_);
    l_ = dark ? Look{{45, 45, 45}, {50, 50, 50}, {255, 255, 255}, {165, 165, 165}, {77, 77, 77}, {0, 255, 204}, {61, 61, 61}, {25, 138, 198}, {137, 241, 242}, {70, 70, 70}, {93, 220, 130}, {255, 110, 100}, {255, 196, 77}, {85, 85, 85}, true}
              : Look{{235, 235, 235}, {240, 240, 240}, {45, 45, 45}, {120, 120, 120}, {205, 205, 205}, {50, 80, 240}, {251, 251, 251}, {13, 182, 213}, {80, 239, 217}, {240, 240, 240}, {30, 150, 80}, {210, 45, 40}, {185, 110, 0}, {214, 214, 214}, false};

    // Buttons: held directions repeat.
    now_ = in.pressed;
    held_ = in.held;
    constexpr u32 kRepeat = plat::Up | plat::Down | plat::Left | plat::Right | plat::L | plat::R;
    if (now_ & kRepeat) { repeat_ = now_ & kRepeat; repeatAt_ = t_ + 0.4; }
    else if (!(held_ & repeat_)) repeat_ = 0;
    else if (t_ >= repeatAt_) { now_ |= repeat_ & held_; repeatAt_ = t_ + 0.075; }

    // Touch: a tap counts when the finger lifts, unless it has moved.
    tap_ = false;
    dragV_ = 0;
    if (in.touchStart) { touching_ = true; dragging_ = false; startX_ = in.x; startY_ = dragY_ = in.y; }
    if (touching_ && in.touching) {
        if (!dragging_ && std::hypot(in.x - startX_, in.y - startY_) > 14) dragging_ = true;
        if (dragging_) dragV_ = dragY_ - in.y;
        dragY_ = in.y;
    }
    if (touching_ && in.touchEnd) {
        tap_ = !dragging_;
        tapX_ = startX_;
        tapY_ = startY_;
        touching_ = false;
    }
    oldHints_.swap(hints_);
    hints_.clear();
    if (tap_) for (const auto& [r, b] : oldHints_) if (r.has(tapX_, tapY_)) { now_ |= b; tap_ = false; break; }

    if (!firstAt_) firstAt_ = t_;
    drives_ = c_.volumes.all();
    if (const u32 g = c_.volumes.generation(); g != drivesSeen_) {
        drivesSeen_ = g;
        std::erase_if(clip_, [&](const std::string& p) { return Volumes::slotOf(p) && !driveAt(p); });
        c_.saves.reload();
        if (!dir_.empty()) reload();
    }

    // Which layer is on top? Only that one gets the buttons.
    size_t waiting = 0;
    const FileJobs::View work = c_.jobs->view();
    if (jobSeen_ && !work.running) {
        jobSeen_ = false;
        reload();
        if (const std::string e = c_.jobs->takeError(); !e.empty()) message(tr("That didn't work"), e);
    }
    c_.afterLink();
    if (askedFor_) if (const u32 now = c_.web.view().ask.id; now != askedFor_) {          // the device has given up, or got in with the code
        std::erase_if(dialogs_, [&](const Dialog& d) { return d.tag == askedFor_; });
        askedFor_ = 0;
    }
    if (dialogs_.empty() && !menu_ && !work.running) { wifiNews(); if (dialogs_.empty()) saveNews(); if (dialogs_.empty()) driveNews(); }
    if (dialogs_.empty() && !menu_ && !work.running && !saveBusy() && !linkOn() && c_.packer.view().step == Packer::Off && !c_.installer.working()) {
        Question other;
        if (Updater::View v; !c_.installer.question(&other, &waiting) && c_.update.takeNews(&v)) updateNews(v);
    }
    const bool dlg = !dialogs_.empty(), menu = menu_ && !dlg, files = work.running && !dlg && !menu;
    const bool saving = saveBusy() && !dlg && !menu && !files, linked = linkOn() && !dlg && !menu && !files && !saving;
    const bool packs = c_.packer.view().step != Packer::Off && !dlg && !menu && !files && !saving && !linked;
    const bool updating = c_.update.view().state == Updater::Loading && !dlg && !menu && !files && !saving && !linked && !packs;
    const bool busy = files || saving || linked || packs || updating;
    Question q = q_;
    const bool ask = !dlg && !menu && !busy && c_.installer.question(&q, &waiting);
    if (ask && q.id != q_.id) {
        q_ = q;
        qFocus_ = q.onCard ? 2 : 1;
        qAll_ = false;
        qSince_ = t_;
    }
    if (!ask && !dlg && !menu && !busy) q_.id = 0;
    const bool page = !dlg && !menu && !busy && !ask;
    const u32 real = now_;
    const bool realTap = tap_;
    if (!page) { now_ = 0; tap_ = false; }

    if (page) {
        if (hit(plat::Plus)) tryClose();
        else if (!inside_) {
            if (hit(plat::Up) && page_ > 0) go(Page(page_ - 1));
            else if (hit(plat::Down) && page_ + 1 < kPages) go(Page(page_ + 1));
            else if ((hit(plat::A) || hit(plat::Right)) && canEnter_) { inside_ = true; now_ = 0; }
        }
        for (int i = 0; i < kPages; i++) if (tapped({0, kItemTop + float(i) * kItem, kSide, 72})) { go(Page(i)); tap_ = false; }
    }
    if (page_ == Files && dir_.empty()) openFolder("/");

    if (const u32 now = languageChanges(); now != spoken_) { 
        spoken_ = now;
        // A console without the fonts for this language would show nothing but question marks.
        if (!g_.canWrite(tr("Language") + tr("Settings") + tr("Files") + tr("Game Saves"))) { logLine("language: no font for %s, going on in English", language().c_str()); setLanguage("en"); }
        g_.fontsFor(language());
    }
    g_.begin(l_.back);
    header();
    sidebar(page && !inside_);
    hintX_ = W - 62;
    if (page) hint("+", tr("Close"), plat::Plus);
    const bool active = page && inside_;
    canEnter_ = true;
    if (page_ == Usb) usbPage(kPage, active);
    else if (page_ == Wifi) wifiPage(kPage, active);
    else if (page_ == SavesPage) savesPage(kPage, active);
    else if (page_ == GamesPage) gamesPage(kPage, active);
    else if (page_ == Files) filesPage(kPage, active);
    else if (page_ == Options) settingsPage(kPage, active);
    else aboutPage(kPage, active);
    if (page && !inside_ && canEnter_) hint("A", tr("OK"), plat::A);
    footer();

    now_ = real;
    tap_ = realTap;
    if (page) now_ = 0, tap_ = false;
    if (ask) {
        if (t_ - qSince_ < 0.6) { now_ = 0; tap_ = false; }      // it came by itself: whoever was pressing A didn't mean this
        q_ = q;
        shade();
        questionBox(waiting);
    }
    if (files) { jobSeen_ = true; shade(); workBox(); }
    if (saving) { shade(); saveBox(); }
    if (linked) { shade(); linkBox(); }
    if (packs) { shade(); packBox(); }
    if (updating) { shade(); updateBox(); }
    if (menu) { shade(); menuBox(); }
    if (dlg) { shade(); dialogBox(); }
    g_.end();
}

void Screens::go(Page p) {
    if (p != page_) pageSince_ = t_;
    page_ = p;
    inside_ = false;
    if (p == Files && !dir_.empty()) reload();
    if (p == GamesPage) c_.packer.reload();
}

void Screens::tryClose() {
    if (c_.saves.view().running || c_.link.view().step == SaveLink::Moving) { message(tr("Saves are being copied"), tr("Please wait until it is done.")); return; }
    if (c_.packer.working()) { message(tr("A game is being backed up"), tr("Please wait until it is done.")); return; }
    if (c_.installer.working()) { message(tr("A title is being installed"), tr("Please wait until it is done.")); return; }
    if (c_.hub.busy() || c_.jobs->view().running) {
        Dialog d;
        d.title = tr("Files are still being copied");
        d.text = tr("If you close NXDrop now, the file that is being copied is lost. Files that are finished stay.");
        d.buttons = {{tr("Keep Copying"), [] {}}, {tr("Close Anyway"), [this] { closing_ = true; }, true}};
        dialogs_.push_back(std::move(d));
        return;
    }
    closing_ = true;
}

void Screens::message(std::string title, std::string text) {
    Dialog d;
    d.title = std::move(title);
    d.text = std::move(text);
    d.buttons = {{tr("OK"), [] {}}};
    dialogs_.push_back(std::move(d));
}

// ---- the frame around everything ----

void Screens::header() {
    g_.picture("appicon", {58, 24, 44, 44});
    g_.text("NXDrop", 122, 46, 28, l_.text);
    float x = W - 62;
    if (status_.battery >= 0) {
        const Rect b{x - 38, 36, 34, 20};
        g_.ring(b, 4, 2, l_.text);
        g_.round({b.x + b.w + 1, b.y + 6, 3, 8}, 1, l_.text);
        const float w = std::max(2.f, (b.w - 8) * float(status_.battery) / 100);
        g_.round({b.x + 4, b.y + 4, w, b.h - 8}, 1, status_.charging ? l_.good : status_.battery <= 15 ? l_.bad : l_.text);
        x = b.x - 12;
        x -= g_.text(std::to_string(status_.battery) + "%", x, 46, 20, l_.text, Align::Right) + 26;
    }
    g_.text(status_.clock, x, 46, 22, l_.text, Align::Right);
    g_.rect({30, kTop - 1, W - 60, 1}, l_.text);
}

void Screens::sidebar(bool active) {
    g_.rect({0, kTop, kSide, kFoot - kTop}, l_.side);
    const std::pair<const char*, std::string> items[kPages] = {{"usb", tr("USB Transfer")}, {"wifi", tr("Wi-Fi Transfer")}, {"save", tr("Game Saves")}, {"gamepad-2", tr("Back Up Games")}, {"folder", tr("Files")}, {"settings", tr("Settings")}, {"info", tr("About")}};
    for (int i = 0; i < kPages; i++) {
        const Rect r{40, kItemTop + float(i) * kItem, kSide - 80, 72};
        const bool on = i == page_;
        if (on) g_.rect({r.x + 8, r.y + 10, 4, r.h - 20}, l_.accent);
        g_.icon(items[i].first, r.x + 46, r.y + r.h / 2, 30, on ? l_.accent : l_.text);
        g_.fit(items[i].second, r.x + 78, r.y + r.h / 2, 22, on ? l_.accent : l_.text, Align::Left, r.w - 84);
        if (on && active) focusRing(r);
    }
}

void Screens::footer() {
    g_.rect({30, kFoot, W - 60, 1}, l_.text);
    u64 total = c_.sdTotal, free = c_.sdFree;
    Volume v;
    const bool drive = page_ == Files && driveAt(dir_, &v);
    if (drive) { total = v.total; free = v.free; }
    if (!total) return;
    g_.icon(drive ? "usb" : "hard-drive", 76, kFoot + 36, 24, l_.dim);
    g_.fit(drive ? trf("{} free on {}", sizeText(free), v.name) : trf("{} free on the SD Card", sizeText(free)), 98, kFoot + 36, 20, free < (1ull << 30) ? l_.bad : l_.dim, Align::Left, std::min(kSide + 40, hintX_) - 98);
}

void Screens::hint(const char* b, const std::string& text, u32 press) {
    const float w = g_.textWidth(text, 21), y = kFoot + 36, x = hintX_ - w;
    g_.text(text, x, y, 21, l_.text);
    const Rect c{x - 38, y - 14, 28, 28};
    g_.round(c, 14, l_.text);
    g_.text(b, c.x + 14, y, b[0] == '+' ? 24 : 19, l_.back, Align::Center);
    hints_.push_back({{c.x - 10, kFoot, hintX_ - c.x + 20, H - kFoot}, press});
    hintX_ = c.x - 30;
}

void Screens::focusRing(Rect r, float radius) {
    const float p = 0.5f + 0.5f * float(std::sin(t_ * 5));
    g_.ring(r.grow(5), radius + 5, 5, Color::mix(l_.focusA, l_.focusB, p));
}

void Screens::shade() { g_.layer(); g_.clip(nullptr); g_.rect({0, 0, W, H}, {0, 0, 0, 128}); }

void Screens::scrollbar(Rect r, float scroll, float content) {
    if (content <= r.h + 1) return;
    const float h = std::max(40.f, r.h * r.h / content), y = r.y + (r.h - h) * std::clamp(scroll / (content - r.h), 0.f, 1.f);
    g_.round({r.x + r.w + 18, y, 5, h}, 2.5f, l_.dim.fade(0.6f));
}

void Screens::dragList(Rect r, float& scroll, float content) {
    if (dragging_ && r.grow(20).has(startX_, startY_)) scroll += dragV_;
    scroll = std::clamp(scroll, 0.f, std::max(0.f, content - r.h));
}

// ---- USB ----

void Screens::usbPage(Rect r, bool active) {
    const Hub::View v = c_.hub.view(Hub::kKeep);
    if (v.link == Link::Connected || !v.running.empty()) connectedView(r, v, active);
    else {
        // The last results stay in view after the cable has been pulled.
        waitingView(r, v);
        canEnter_ = false;
        if (active) inside_ = false;
    }
}

void Screens::waitingView(Rect r, const Hub::View& v) {
    const bool cable = v.link == Link::Waiting;
    const float y = r.y + 14, mid = y + 66;
    g_.picture("console", {r.x, y, 284, 124});
    g_.picture("pc", {r.x + r.w - 178, y, 178, 124});
    // the cable between them
    const float a = r.x + 284, b = r.x + r.w - 170, gap = cable ? 0 : 34 + 10 * smooth(0.5f + 0.5f * float(std::sin(t_ * 2.4)));
    const Color wire = l_.dark ? Color{150, 155, 170} : Color{95, 102, 120};
    g_.round({a - 2, mid - 9, 24, 18}, 4, wire);
    g_.rect({a + 20, mid - 3, (b - a) / 2 - 20 - gap, 6}, wire);
    g_.rect({(a + b) / 2 + gap, mid - 3, (b - a) / 2 - gap, 6}, wire);
    if (!cable) {
        g_.round({(a + b) / 2 - gap - 4, mid - 11, 22, 22}, 4, wire);
        g_.rect({(a + b) / 2 - gap + 18, mid - 6, 9, 12}, l_.dim);
        g_.round({(a + b) / 2 + gap - 6, mid - 11, 24, 22}, 4, wire);
    } else {
        for (int i = 0; i < 4; i++) {
            const float p = std::fmod(float(t_) * 0.45f + float(i) / 4, 1.f);
            g_.round({a + 24 + (b - a - 40) * p - 6, mid - 6, 12, 12}, 6, l_.accent.fade(std::min(1.f, 5 * std::min(p, 1 - p))));
        }
    }
    const std::string title = v.link == Link::Failed ? tr("USB can't be used right now") : cable ? tr("Waiting for the PC...") : v.link == Link::Starting ? tr("Starting USB...") : tr("Connect this console to your PC");
    g_.fit(title, r.x + r.w / 2, y + 172, 30, v.link == Link::Failed ? l_.bad : l_.text, Align::Center, r.w);
    if (v.link == Link::Failed) {
        g_.paragraph(trText(v.linkNote), r.x + 40, y + 214, r.w - 80, 21, 32, l_.dim, Align::Center);
        return;
    }
    const std::string steps[3] = {tr("Plug a USB cable into the console and the PC"), trf("On the PC, open File Explorer and click \"{}\"", c_.pcName), tr("Drag files in and out, like on a USB stick")};
    for (int i = 0; i < 3; i++) {
        const Rect box{r.x, y + 212 + float(i) * 72, r.w, 62};
        g_.round(box, 6, l_.field);
        const bool done = i == 0 && cable;
        g_.round({box.x + 18, box.y + 14, 34, 34}, 17, done ? l_.good : l_.accent);
        if (done) g_.icon("check", box.x + 35, box.y + 31, 22, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255});
        else g_.text(std::to_string(i + 1), box.x + 35, box.y + 31, 21, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}, Align::Center);
        g_.fit(steps[i], box.x + 72, box.y + 31, 21, l_.text, Align::Left, r.w - 92);
    }
    g_.fit(cable ? tr("Nothing happens? Try another cable. Some can only charge.") : tr("The cable must be able to carry data. Some can only charge."), r.x + r.w / 2, y + 452, 18, l_.dim, Align::Center, r.w);
    if (v.filesFailed) g_.fit(trn("{} file not copied. Connect again to see the list.|{} files not copied. Connect again to see the list.", v.filesFailed), r.x + r.w / 2, y + 484, 18, l_.bad, Align::Center, r.w);
}

void Screens::connectedView(Rect r, const Hub::View& v, bool active) {
    const Rect top{r.x, r.y, r.w, 138};
    g_.round(top, 8, l_.field);
    if (v.running.empty()) {
        g_.round({top.x + 28, top.y + 39, 60, 60}, 30, l_.good.fade(0.16f));
        g_.icon("check", top.x + 58, top.y + 69, 38, l_.good);
        g_.fit(tr("Connected. Ready for your files"), top.x + 112, top.y + 50, 27, l_.text, Align::Left, r.w - 136);
        g_.fit(trf("On the PC, open File Explorer and click \"{}\"", c_.pcName), top.x + 112, top.y + 90, 20, l_.dim, Align::Left, r.w - 136);
    } else {
        const Job& j = v.running.back();                           // the one that started first
        const bool end = j.state == JobState::Finishing;
        const std::string what = j.kind == JobKind::ToPC ? tr("Copying to the PC") : j.kind == JobKind::ToConsole ? tr("Copying to this console") : c_.installer.working() ? tr("Installing") : tr("Receiving a title");
        g_.icon(j.kind == JobKind::Install ? "package" : j.kind == JobKind::ToPC ? "upload" : "download", top.x + 44, top.y + 33, 30, l_.accent);
        g_.fit(what, top.x + 74, top.y + 33, 20, l_.accent, Align::Left, r.w - 220);
        if (v.running.size() > 1) g_.fit(trf("+{} more", v.running.size() - 1), top.x + r.w - 24, top.y + 33, 18, l_.dim, Align::Right);
        g_.text(j.name, top.x + 28, top.y + 68, 24, l_.text, Align::Left, r.w - 56);
        const float f = j.total && j.totalKnown ? float(double(j.done) / double(j.total)) : 0;
        const Rect bar{top.x + 28, top.y + 91, r.w - 56, 10};
        g_.round(bar, 5, l_.bar);
        if (end) {                                                  // no number to show: something that moves
            const float p = std::fmod(float(t_) * 0.8f, 1.4f) - 0.2f, x0 = std::clamp(p, 0.f, 1.f), x1 = std::clamp(p + 0.2f, 0.f, 1.f);
            if (x1 > x0) g_.round({bar.x + bar.w * x0, bar.y, bar.w * (x1 - x0), bar.h}, 5, l_.accent);
        } else if (f > 0) g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, f)), bar.h}, 5, l_.accent);
        std::string left = j.totalKnown ? trf("{} of {}", sizeText(j.done), sizeText(j.total)) : sizeText(j.done), right;
        if (end) left = j.note.empty() || j.kind == JobKind::Install ? tr("Almost done") : trText(j.note);
        else if (v.speed > 1000) {
            right = sizeText(u64(v.speed)) + "/s";
            if (j.totalKnown && j.total > j.done && t_ - j.started > 2) right = trf("{} left", timeText(double(j.total - j.done) / v.speed)) + ", " + right;
        }
        g_.fit(left, bar.x, top.y + 119, 18, l_.dim, Align::Left, r.w * 0.42f);
        g_.fit(right, bar.x + bar.w, top.y + 119, 18, l_.dim, Align::Right, r.w * 0.48f);
    }
    // the drives
    const float third = (r.w - 28) / 3;
    const std::pair<const char*, std::pair<std::string, std::string>> drives[3] = {{"hard-drive", {tr("SD Card"), tr("All your files")}}, {"package-plus", {tr("Install Games"), tr("Asks first")}}, {"save", {tr("Game Saves"), tr("For the PC")}}};
    for (int i = 0; i < 3; i++) {
        const Rect b{r.x + float(i) * (third + 14), r.y + 150, third, 78};
        g_.round(b, 8, l_.field);
        g_.icon(drives[i].first, b.x + 38, b.y + 39, 32, l_.accent);
        g_.fit(drives[i].second.first, b.x + 68, b.y + 27, 21, l_.text, Align::Left, third - 76);
        g_.fit(drives[i].second.second, b.x + 68, b.y + 54, 17, l_.dim, Align::Left, third - 76);
    }
    // what has happened so far
    const float y = r.y + 258;
    g_.fit(tr("Since NXDrop was opened"), r.x + 2, y, 19, l_.dim, Align::Left, r.w * 0.5f);
    if (v.filesDone || v.filesFailed) {
        std::string s = trn("{} file|{} files", v.filesDone) + ", " + sizeText(v.bytesDone);
        if (v.filesFailed) s += ", " + trn("{} failed|{} failed", v.filesFailed);
        g_.fit(s, r.x + r.w - 2, y, 19, v.filesFailed ? l_.bad : l_.dim, Align::Right, r.w * 0.46f);
    }
    g_.rect({r.x, y + 18, r.w, 1}, l_.line);
    const Rect list{r.x, y + 22, r.w, r.y + r.h - y - 22};
    if (v.recent.empty()) {
        g_.fit(tr("Nothing yet"), r.x + r.w / 2, list.y + list.h / 2 - 6, 20, l_.dim, Align::Center, r.w);
        canEnter_ = false;
        if (active) inside_ = false;
        return;
    }
    const float row = 58, content = row * float(v.recent.size());
    history_ = std::clamp(history_, 0, int(v.recent.size()) - 1);
    if (active) {
        if (hit(plat::Up)) history_ = std::max(0, history_ - 1);
        if (hit(plat::Down)) history_ = std::min(int(v.recent.size()) - 1, history_ + 1);
        if (hit(plat::B) || hit(plat::Left)) inside_ = false;
        if (now_) historyScroll_ = std::clamp(historyScroll_, row * float(history_ + 1) - list.h, row * float(history_));
        hint("B", tr("Back"), plat::B);
    }
    dragList(list, historyScroll_, content);
    const Rect clip{list.x - 12, list.y, list.w + 24, list.h + 6};
    g_.clip(&clip);
    for (size_t i = 0; i < v.recent.size(); i++) {
        const Rect q{list.x, list.y + row * float(i) - historyScroll_, list.w, row};
        if (q.y + q.h < list.y || q.y > list.y + list.h) continue;
        jobRow(q, v.recent[i]);
        if (active && int(i) == history_) focusRing({q.x + 6, q.y + 6, q.w - 12, q.h - 12});
    }
    g_.clip(nullptr);
    scrollbar(list, historyScroll_, content);
}

void Screens::jobRow(Rect r, const Job& j) {
    const float y = r.y + r.h / 2;
    const bool bad = j.state == JobState::Failed || j.state == JobState::Damaged, off = j.state == JobState::Cancelled;
    g_.icon(j.kind == JobKind::Install ? "package" : j.kind == JobKind::ToPC ? "upload" : "download", r.x + 28, y, 24, l_.dim);
    const char* sign = bad ? "circle-x" : off ? "ban" : j.state == JobState::Asking ? "circle-help" : j.state == JobState::Checked ? "shield-check" : "circle-check";
    g_.icon(sign, r.x + r.w - 26, y, 26, bad ? l_.bad : off ? l_.dim : j.state == JobState::Asking ? l_.warn : l_.good);
    float w = r.w - 110;
    if (!bad && !off && j.total) w -= g_.text(sizeText(j.done ? j.done : j.total), r.x + r.w - 54, y, 18, l_.dim, Align::Right) + 14;
    std::string note = trText(j.note);
    if (note.empty()) note = j.state == JobState::Asking ? tr("Checked. Waiting for your answer") : j.state == JobState::Checked ? tr("Copied and checked") : j.kind == JobKind::ToPC ? tr("Copied to the PC") : tr("SD Card") + (j.where == "/" ? "" : j.where);
    g_.text(j.name, r.x + 56, y - 11, 20, l_.text, Align::Left, w);
    g_.fit(note, r.x + 56, y + 13, 16, bad ? l_.bad : l_.dim, Align::Left, w);
}

// ---- files ----

void Screens::openFolder(const std::string& p, const std::string& select) {
    std::vector<Entry> now;
    Err e = c_.sd.list(p, now);
    std::string path = p;
    if (e == Err::Gone) { path = "/"; now.clear(); e = c_.sd.list(path, now); }      // the drive was pulled out
    while (e == Err::NotFound && path != "/") {                     // it was deleted: go up to what is still there
        path = parentPath(path);
        now.clear();
        e = c_.sd.list(path, now);
    }
    std::sort(now.begin(), now.end(), [](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        const std::string x = lower(a.name), y = lower(b.name);
        return x != y ? x < y : a.name < b.name;
    });
    // The USB drives stand above everything on the SD card.
    if (path == "/") { std::vector<Entry> top; for (const Volume& v : c_.volumes.all()) top.push_back({v.path().substr(1), true, 0}); now.insert(now.begin(), top.begin(), top.end()); }
    std::vector<std::string> marks;
    if (path == dir_) for (size_t i = 0; i < list_.size(); i++) if (marked_[i]) marks.push_back(list_[i].name);
    const bool same = path == dir_;
    dir_ = path;
    list_ = std::move(now);
    marked_.assign(list_.size(), false);
    listError_ = e == Err::Ok ? "" : trText(errText(e));
    int at = same ? cur_ : 0;
    for (size_t i = 0; i < list_.size(); i++) {
        if (!select.empty() && list_[i].name == select) at = int(i);
        if (std::find(marks.begin(), marks.end(), list_[i].name) != marks.end()) marked_[i] = true;
    }
    cur_ = std::clamp(at, 0, std::max(0, int(list_.size()) - 1));
    if (!same) scroll_ = std::max(0.f, kRow * float(cur_) - 200);
}

std::vector<std::string> Screens::chosen() {
    std::vector<std::string> r;
    for (size_t i = 0; i < list_.size(); i++) if (marked_[i]) r.push_back(joinPath(dir_, list_[i].name));
    if (r.empty() && cur_ < int(list_.size()) && !isDriveRow(size_t(cur_))) r.push_back(joinPath(dir_, list_[size_t(cur_)].name));
    return r;
}

void Screens::activate(int i) {
    if (i < 0 || i >= int(list_.size())) return;
    cur_ = i;
    const Entry e = list_[size_t(i)];
    const std::string p = joinPath(dir_, e.name);
    if (e.dir) { lastIn_[dir_] = e.name; openFolder(p, lastIn_[p]); }
    else if (isTitleFile(e.name)) c_.installer.askAboutFile(p);
    else if (endsWith(e.name, ".nro") && driveAt(p)) message(tr("Programs start only from the SD card"), tr("Copy this file to the SD card first."));
    else if (endsWith(e.name, ".nro")) {
        Dialog d;
        d.title = tr("Start this program?");
        d.text = e.name + "\n" + tr("NXDrop closes, and the USB connection with it.");
        d.buttons = {{tr("Cancel"), [] {}}, {tr("Start"), [this, p] { startAfter = p; tryClose(); }}};
        d.focus = 1;
        dialogs_.push_back(std::move(d));
    } else details();
}

void Screens::details() {
    if (cur_ >= int(list_.size())) return;
    const Entry e = list_[size_t(cur_)];
    const std::string p = joinPath(dir_, e.name);
    if (Volume v; isDriveRow(size_t(cur_)) && driveAt(p, &v)) return message(v.name, trf("Format: {}", v.format) + (v.total ? "\n" + trf("Size: {}", sizeText(v.total)) + "\n" + trf("Free: {}", sizeText(v.free)) : "") + (v.readOnly ? "\n" + trText(errText(Err::ReadOnly)) : ""));
    const std::string d = c_.sd.date(p);
    std::string t = e.name + "\n";
    if (!e.dir) t += trf("Size: {}", sizeText(e.size)) + "\n";
    if (d.size() == 15) t += trf("Changed: {}", dateText(d, true)) + "\n";
    t += trf("In: {}", placeText(dir_));
    message(e.dir ? tr("Folder") : tr("File"), t);
}

void Screens::askDelete() {
    const auto what = chosen();
    if (what.empty()) return;
    Dialog d;
    d.title = what.size() == 1 ? tr("Delete this?") : trn("Delete {} item?|Delete {} items?", what.size());
    const bool folder = std::any_of(list_.begin(), list_.end(), [&](const Entry& e) { return e.dir && std::find(what.begin(), what.end(), joinPath(dir_, e.name)) != what.end(); });
    d.text = (what.size() == 1 ? baseName(what[0]) + "\n" : std::string()) + (folder ? what.size() == 1 ? tr("Everything in this folder goes too.") : tr("Everything in the folders goes too.") : std::string()) + (folder ? "\n" : "") + tr("This can't be undone.");
    d.buttons = {{tr("Cancel"), [] {}}, {tr("Delete"), [this, what] { c_.jobs->start(FileJobs::Delete, what, ""); }, true}};
    dialogs_.push_back(std::move(d));
}

void Screens::rename() {
    const Entry e = list_[size_t(cur_)];
    std::string n;
    if (!plat::keyboard(tr("New name"), e.name, &n) || n == e.name) return;
    if (!nameAllowed(n)) { message(tr("This name can't be used"), trf("These signs are not allowed: {}", "\\ / : * ? \" < > |") + "\n" + tr("A name can't end with a dot or a space.")); return; }
    const Err r = c_.sd.rename(joinPath(dir_, e.name), joinPath(dir_, n));
    if (r != Err::Ok) message(tr("That didn't work"), trText(errText(r)));
    else c_.changed(dir_);
    openFolder(dir_, r == Err::Ok ? n : e.name);
}

void Screens::newFolder() {
    std::string n;
    if (!plat::keyboard(tr("Name of the new folder"), tr("New Folder"), &n)) return;
    const Err r = nameAllowed(n) ? c_.sd.mkdir(joinPath(dir_, n)) : Err::BadName;
    if (r != Err::Ok) message(tr("That didn't work"), trText(errText(r)));
    else c_.changed(dir_);
    openFolder(dir_, n);
}

void Screens::fileMenu() {
    auto m = std::make_unique<Menu>();
    Volume v;
    if (!list_.empty() && std::none_of(marked_.begin(), marked_.end(), [](bool b) { return b; }) && isDriveRow(size_t(cur_)) && driveAt("/" + list_[size_t(cur_)].name, &v)) {
        m->title = v.name;
        m->items.push_back({"folder", tr("Open"), [this] { activate(cur_); }, false});
        m->items.push_back({"eject", tr("Eject"), [this, v] { eject(v); }, false});
        m->items.push_back({"info", tr("Details"), [this] { details(); }, false});
        menu_ = std::move(m);
        return;
    }
    const auto what = chosen();
    const size_t marks = size_t(std::count(marked_.begin(), marked_.end(), true));
    const bool one = !list_.empty() && marks <= 1;
    m->title = list_.empty() ? tr("Folder") : marks > 1 ? trn("{} item|{} items", marks) : baseName(what.front());
    auto add = [&](const char* icon, std::string text, std::function<void()> f, bool danger = false) { m->items.push_back({icon, std::move(text), std::move(f), danger}); };
    if (one && !list_.empty()) {
        // With one mark, everything is about the marked entry.
        if (marks == 1) for (size_t i = 0; i < list_.size(); i++) if (marked_[i]) cur_ = int(i);
        const Entry& e = list_[size_t(cur_)];
        if (isTitleFile(e.name) && !e.dir) add("package", tr("Install"), [this] { activate(cur_); });
        if (endsWith(e.name, ".nro") && !e.dir) add("rocket", tr("Start"), [this] { activate(cur_); });
    }
    if (!what.empty()) {
        add("copy", tr("Copy"), [this, what] { clip_ = what; clipCut_ = false; marked_.assign(list_.size(), false); });
        add("scissors", tr("Move"), [this, what] { clip_ = what; clipCut_ = true; marked_.assign(list_.size(), false); });
    }
    if (!clip_.empty()) add("clipboard-paste", clip_.size() == 1 ? trf(clipCut_ ? "Move \"{}\" here" : "Paste \"{}\" here", baseName(clip_[0])) : trn(clipCut_ ? "Move {} item here|Move {} items here" : "Paste {} item here|Paste {} items here", clip_.size()), [this] {
        c_.jobs->start(clipCut_ ? FileJobs::Move : FileJobs::Copy, clip_, dir_);
        if (clipCut_) clip_.clear();
    });
    if (one && !list_.empty()) add("pencil", tr("Rename"), [this] { rename(); });
    add("folder-plus", tr("New Folder"), [this] { newFolder(); });
    if (one && !list_.empty()) add("info", tr("Details"), [this] { details(); });
    if (!list_.empty()) add("check", marks && marks == size_t(std::count_if(list_.begin(), list_.end(), [&](const Entry& e) { return dir_ != "/" || !Volumes::isDrive("/" + e.name); })) ? tr("Select Nothing") : tr("Select All"), [this, marks] { marked_.assign(list_.size(), marks != list_.size()); for (size_t i = 0; i < list_.size(); i++) if (isDriveRow(i)) marked_[i] = false; });
    if (driveAt(dir_, &v)) add("eject", tr("Eject"), [this, v] { eject(v); });
    else if (drives_.empty() && dir_ == "/") add("usb", tr("Use a USB Drive"), [this] { driveHelp(); });
    if (!what.empty()) add("trash-2", tr("Delete"), [this] { askDelete(); }, true);
    menu_ = std::move(m);
}

void Screens::filesPage(Rect r, bool active) {
    // Files that came over the cable show up by themselves.
    if (const u32 done = c_.hub.view(0).filesDone; done != filesSeen_ && t_ - reloadedAt_ > 1) { filesSeen_ = done; reloadedAt_ = t_; reload(); }
    g_.icon(Volumes::slotOf(dir_) ? "usb" : "hard-drive", r.x + 14, r.y + 14, 24, l_.dim);
    std::string where = placeText(dir_);
    for (size_t i = 0; (i = where.find('/', i)) != std::string::npos; i += 5) where.replace(i, 1, "  >  ");
    while (g_.textWidth(where, 20) > r.w - 40 && where.find("  >  ", 12) != std::string::npos) where = "...  >  " + where.substr(where.find("  >  ", 8) + 5);   // the end matters most
    g_.fit(where, r.x + 36, r.y + 14, 20, l_.dim, Align::Left, r.w - 40);
    g_.rect({r.x, r.y + 34, r.w, 1}, l_.line);

    const Rect list{r.x, r.y + 40, r.w, r.h - 36};
    const size_t marks = size_t(std::count(marked_.begin(), marked_.end(), true));
    const int n = int(list_.size());
    if (active) {
        const int page = int(list.h / kRow);
        if (hit(plat::Up) && n) cur_ = std::max(0, cur_ - 1);
        if (hit(plat::Down) && n) cur_ = std::min(n - 1, cur_ + 1);
        if (hit(plat::L) && n) cur_ = std::max(0, cur_ - page);
        if (hit(plat::R) && n) cur_ = std::min(n - 1, cur_ + page);
        if (now_ && n) scroll_ = std::clamp(scroll_, std::max(0.f, kRow * float(cur_ + 1) - list.h + 8), kRow * float(cur_));
        if (hit(plat::A)) activate(cur_);
        else if (hit(plat::Y) && n) { marked_[size_t(cur_)] = !marked_[size_t(cur_)] && !isDriveRow(size_t(cur_)); if (cur_ + 1 < n) cur_++; }
        else if (hit(plat::X)) fileMenu();
        else if (hit(plat::Left)) inside_ = false;
        else if (hit(plat::B)) {
            if (marks) marked_.assign(list_.size(), false);
            else if (dir_ == "/") inside_ = false;
            else { const std::string from = baseName(dir_); lastIn_[parentPath(dir_)] = from; openFolder(parentPath(dir_), from); }
        }
    }
    // The list may be a different one now.
    const float full = kRow * float(list_.size());
    dragList({list.x, list.y, list.w, list.h}, scroll_, full + 8);
    if (list_.empty()) {
        g_.icon(listError_.empty() ? "folder" : "triangle-alert", r.x + r.w / 2, list.y + 170, 64, l_.dim.fade(0.6f));
        g_.fit(listError_.empty() ? tr("This folder is empty") : listError_, r.x + r.w / 2, list.y + 230, 22, l_.dim, Align::Center, r.w - 20);
    }
    const Rect clip{list.x - 14, list.y - 5, list.w + 28, list.h + 8};
    g_.clip(&clip);
    for (int i = std::max(0, int(scroll_ / kRow)); i < int(list_.size()); i++) {
        const Rect q{list.x, list.y + 2 + kRow * float(i) - scroll_, list.w, kRow};
        if (q.y > list.y + list.h) break;
        const Entry& e = list_[size_t(i)];
        const float y = q.y + kRow / 2;
        if (marked_[size_t(i)]) g_.round({q.x + 2, q.y + 2, q.w - 4, q.h - 4}, 6, l_.accent.fade(l_.dark ? 0.18f : 0.12f));
        if (marked_[size_t(i)]) { g_.round({q.x + 14, y - 14, 28, 28}, 14, l_.accent); g_.icon("check", q.x + 28, y, 20, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}); }
        else g_.icon(isDriveRow(size_t(i)) ? "usb" : iconFor(e), q.x + 28, y, 28, e.dir ? l_.accent : l_.dim);
        float w = q.w - 74;
        Volume v;
        const bool drive = isDriveRow(size_t(i)) && driveAt("/" + e.name, &v);
        if (drive && v.total) w -= g_.fit(trf("{} free", sizeText(v.free)), q.x + q.w - 46, y, 18, l_.dim, Align::Right, 240) + 50;
        if (!e.dir) w -= g_.text(sizeText(e.size), q.x + q.w - 16, y, 18, l_.dim, Align::Right) + 30;
        else g_.icon("chevron-right", q.x + q.w - 26, y, 22, l_.dim);
        const bool cut = clipCut_ && std::find(clip_.begin(), clip_.end(), joinPath(dir_, e.name)) != clip_.end();
        g_.text(drive ? tr(v.name.c_str()) : e.name, q.x + 58, y, 21, cut ? l_.dim : l_.text, Align::Left, w);
        g_.rect({q.x + 58, q.y + q.h - 1, q.w - 58, 1}, l_.line.fade(0.7f));
        if (active && i == cur_) focusRing({q.x + 4, q.y + 4, q.w - 8, q.h - 9});
    }
    g_.clip(nullptr);
    scrollbar({list.x, list.y + 4, list.w, list.h - 8}, scroll_, full + 8);
    if (tap_ && list.has(tapX_, tapY_)) {
        const int i = int((tapY_ - list.y - 2 + scroll_) / kRow);
        if (i >= 0 && i < int(list_.size())) {
            inside_ = true;
            if (isDriveRow(size_t(i))) activate(i);
            else if (tapX_ < list.x + 52) { marked_[size_t(i)] = !marked_[size_t(i)]; cur_ = i; }      // on its icon: select
            else if (marks) { marked_[size_t(i)] = !marked_[size_t(i)]; cur_ = i; }
            else activate(i);
        }
    }
    if (active) {
        if (cur_ < int(list_.size())) hint("A", list_[size_t(cur_)].dir ? tr("Open") : isTitleFile(list_[size_t(cur_)].name) ? tr("Install") : endsWith(list_[size_t(cur_)].name, ".nro") ? tr("Start") : tr("Details"), plat::A);
        hint("B", marks ? tr("Select Nothing") : tr("Back"), plat::B);
        hint("X", tr("Options"), plat::X);
        if (n && (cur_ >= int(list_.size()) || !isDriveRow(size_t(cur_)))) hint("Y", tr("Select"), plat::Y);
    }
}

// ---- settings, about ----

void Screens::settingsPage(Rect r, bool active) {
    Settings& s = c_.settings;
    auto onOff = [](bool b) { return b ? tr("On") : tr("Off"); };
    struct Row { std::string name, value, text; std::function<void()> act; bool off = false; };
    std::string spoken = tr("Same as the Console");
    for (const Language& l : languages()) if (s.language == l.code) spoken = l.name;
    const Row rows[] = {
        {tr("Language"), spoken, tr("For NXDrop on this console and for its page in the browser."), [&] { languageMenu(); }},
        {tr("Theme"), s.theme == Settings::System ? tr("Same as the Console") : s.theme == Settings::Light ? tr("Light") : tr("Dark"), tr("Light or dark background."), [&] { s.theme = Settings::Theme((s.theme + 1) % 3); }},
        {tr("Install Titles To"), s.toSystemMemory ? tr("System Memory") : tr("SD Card"), tr("Where installed games and programs are kept."), [&] { s.toSystemMemory = !s.toSystemMemory; }},
        {tr("Ask About New Game Files"), onOff(s.askForNsp), tr("Asks whether to install when an NSP, NSZ, XCI or XCZ was copied to the SD Card."), [&] { s.askForNsp = !s.askForNsp; }, !s.askForNsp},
        {tr("Check Copied Files"), onOff(s.check), tr("Reads every new file again while nothing is being copied."), [&] { s.check = !s.check; }, !s.check},
        {tr("Protect System Folders"), onOff(s.protect), tr("Nintendo, atmosphere, bootloader and others can't be deleted by mistake."), [&] { s.protect = !s.protect; }, !s.protect},
        {tr("Look for Updates"), onOff(s.updates), tr("Once a day, if the console is on Wi-Fi. Nothing is replaced without your yes."), [&] { s.updates = !s.updates; }, !s.updates},
    };
    constexpr int n = int(std::size(rows));
    if (active) {
        if (hit(plat::Up)) option_ = std::max(0, option_ - 1);
        if (hit(plat::Down)) option_ = std::min(n - 1, option_ + 1);
        if (hit(plat::B) || hit(plat::Left)) inside_ = false;
        hint("A", tr("Change"), plat::A);
        hint("B", tr("Back"), plat::B);
    }
    int change = active && hit(plat::A) ? option_ : -1;
    for (int i = 0; i < n; i++) {
        const Rect q{r.x, r.y + 3 + float(i) * 75, r.w, 44};
        if (tapped({q.x, q.y, q.w, 73})) { change = option_ = i; inside_ = true; }
        g_.rect({q.x, q.y, q.w, 1}, l_.line);
        g_.rect({q.x, q.y + q.h, q.w, 1}, l_.line);
        const float half = g_.fit(rows[i].value, q.x + q.w - 18, q.y + 22, 21, rows[i].off ? l_.dim : l_.accent, Align::Right, q.w * 0.45f);
        g_.fit(rows[i].name, q.x + 18, q.y + 22, 22, l_.text, Align::Left, q.w - 60 - half);
        g_.fit(rows[i].text, q.x + 18, q.y + 59, 16, l_.dim, Align::Left, r.w - 30);
        if (active && i == option_) focusRing({q.x, q.y, q.w, q.h}, 2);
    }
    if (change >= 0) {
        rows[change].act();
        c_.apply();
        if (const Err e = s.save(c_.fs); e != Err::Ok) message(tr("The settings could not be saved"), trText(errText(e)));
    }
}

// Every language in its own words, so that everybody finds their own.
void Screens::languageMenu() {
    auto m = std::make_unique<Menu>();
    m->title = tr("Language");
    auto add = [&](const std::string& code, std::string name) {
        const bool now = c_.settings.language == code;
        if (now) m->focus = int(m->items.size());
        m->items.push_back({now ? "check" : "languages", std::move(name), [this, code] {
            c_.settings.language = code;
            c_.apply();
            if (const Err e = c_.settings.save(c_.fs); e != Err::Ok) message(tr("The settings could not be saved"), trText(errText(e)));
        }, false});
    };
    add("", tr("Same as the Console"));
    for (const Language& l : languages()) add(l.code, l.name);
    m->scroll = 60.f * float(std::max(0, m->focus - 4));
    menu_ = std::move(m);
}

// The same words everywhere: backups, faults, About, the PC window.
std::string Screens::noPiracy() { return tr("I do not condone or support piracy in any form. I will not help with any errors or issues that occur due to piracy."); }

// How to report a fault. Three steps, one folder.
void Screens::troubleBox() {
    Dialog d;
    d.title = tr("Something went wrong?");
    d.text = trf("1. Connect the console to the PC with the cable, or open \"{}\".\n2. Copy the folder {} from the SD card to the PC.\n3. Open {} on the PC and send it there. Say what you did just before it happened.", tr("Wi-Fi Transfer"), "switch/NXDrop/logs", "github.com/Loismustdie555/NXDrop");
    d.small = trf("The folder holds notes about NXDrop and this console, and names of copied files: no saves and no games. After an error screen of the console, also send the newest file in {}.", "atmosphere/crash_reports");
    d.firm = noPiracy();
    d.steps = true;
    d.buttons = {{tr("OK"), [] {}}};
    dialogs_.push_back(std::move(d));
}

void Screens::aboutPage(Rect r, bool active) {
    const Updater::View up = c_.update.view();
    const std::string news = up.state == Updater::Looking ? tr("Looking...") : up.state == Updater::Found ? trf("Version {} is here", up.version) : up.state == Updater::Ready ? trf("NXDrop {} is ready", up.back ? up.older : up.version)
        : up.state == Updater::Newest ? tr("This is the newest version") : c_.settings.updates ? tr("Looks by itself once a day") : tr("Only when you ask");
    const std::tuple<const char*, std::string, std::string> boxes[] = {{"download", tr("Check for Updates"), news}, {"archive-restore", tr("Go Back"), up.older.empty() ? tr("No older version yet") : trf("Version {} is kept here", up.older)}, {"circle-help", tr("Something went wrong?"), tr("What to send, and where it is")}};
    if (active && hit(plat::Up)) aboutCur_ = std::max(0, aboutCur_ - 1);
    if (active && hit(plat::Down)) aboutCur_ = std::min(2, aboutCur_ + 1);
    int press = active && hit(plat::A) ? aboutCur_ : -1;
    for (int i = 0; i < 3; i++) {
        const Rect b{r.x + r.w - 400, r.y - 4 + float(i) * 58, 400, 52};
        const auto& [icon, name, more] = boxes[i];
        g_.round(b, 8, l_.box);
        g_.icon(icon, b.x + 36, b.y + 26, 26, l_.accent);
        g_.fit(name, b.x + 66, b.y + 17, 19, l_.accent, Align::Left, b.w - 80);
        g_.fit(more, b.x + 66, b.y + 37, 15, i == 0 && (up.state == Updater::Found || up.state == Updater::Ready) ? l_.good : l_.dim, Align::Left, b.w - 80);
        if (active && i == aboutCur_) focusRing(b);
        if (tapped(b)) { press = aboutCur_ = i; inside_ = true; }
    }
    if (active) {
        hint("A", tr("OK"), plat::A);
        hint("B", tr("Back"), plat::B);
        if (hit(plat::B) || hit(plat::Left)) inside_ = false;
    }
    if (press == 2) troubleBox();
    else if (press == 1) askOlder();
    else if (press == 0) {
        if (up.state == Updater::Found || up.state == Updater::Ready) updateNews(up);
        else c_.update.look();
    }
    g_.picture("appicon", {r.x, r.y + 6, 104, 104});
    g_.text("NXDrop", r.x + 132, r.y + 40, 34, l_.text);
    g_.fit(trf("Version {}", NXDROP_VERSION), r.x + 132, r.y + 80, 21, l_.dim, Align::Left, 210);
    const std::pair<std::string, std::string> rows[] = {
        {tr("Made by"), tr("Loismustdie555, built with Claude")},
        {tr("USB part learned from"), trf("{} by {}", "Atmosphere haze", "liamwhite") + ", sys-haze"},
        {tr("In the spirit of"), trf("{} by {}", "3dsDL", "ankushKun")},
        {tr("Built with"), "devkitPro, libnx, SDL2, FreeType, curl, zlib, Zstandard, libusbhsfs, Nayuki QR"},
        {tr("Icons and spare font"), "Lucide, Inter"},
        {tr("Licence"), tr("GNU GPL version 2. The source comes with every version")},
        {tr("This console"), trf("System version {}", plat::systemVersion())},
    };
    float y = r.y + 178;
    for (const auto& [a, b] : rows) {
        g_.rect({r.x, y, r.w, 1}, l_.line);
        g_.fit(a, r.x + 4, y + 20, 18, l_.dim, Align::Left, 222);
        g_.fit(b, r.x + r.w - 4, y + 20, 18, l_.text, Align::Right, r.w - 230);
        y += 40;
    }
    g_.rect({r.x, y, r.w, 1}, l_.line);
    g_.paragraph(noPiracy(), r.x + 4, y + 10, r.w - 8, 17, 23, l_.text, Align::Left, 3);
}

// ---- boxes on top ----

int Screens::buttonRow(Rect box, const std::vector<Button>& b, int focus, bool active) {
    const float y = box.y + box.h - 72, w = box.w / float(b.size());
    g_.rect({box.x, y, box.w, 1}, l_.text.fade(0.18f));
    int pressed = active && hit(plat::A) ? focus : -1;
    float size = 22;                                                // the same for all of them
    for (const Button& x : b) size = std::min(size, g_.fitSize(x.text, 22, w - 24));
    for (size_t i = 0; i < b.size(); i++) {
        const Rect q{box.x + w * float(i), y + 1, w, 71};
        if (i) g_.rect({q.x, q.y, 1, q.h}, l_.text.fade(0.18f));
        g_.fit(b[i].text, q.x + w / 2, q.y + 36, size, b[i].danger ? l_.bad : l_.accent, Align::Center, w - 24);
        if (int(i) == focus) focusRing({q.x + 6, q.y + 6, q.w - 12, q.h - 12});
        if (active && tapped(q)) pressed = int(i);
    }
    return pressed;
}

void Screens::dialogBox() {
    Dialog& d = dialogs_.back();
    if (d.since && t_ - d.since < 0.6) { now_ = 0; tap_ = false; }
    const float w = 740, inner = w - 110;
    const Align side = d.steps ? Align::Left : Align::Center;
    const float gap = d.steps ? 10 : 0;
    const int lines = g_.paragraph(d.text, 0, 0, inner, 22, 34, l_.text, side, 12, false);
    const int less = d.small.empty() ? 0 : g_.paragraph(d.small, 0, 0, inner, 18, 27, l_.dim, side, 9, false);
    const int firm = d.firm.empty() ? 0 : g_.paragraph(d.firm, 0, 0, inner, 20, 29, l_.accent, side, 6, false);
    const float first = 34 * float(lines), middle = firm ? 14 + 29 * float(firm) : 0;
    const Rect box{(W - w) / 2, 0, w, 128 + first + middle + (less ? 16 + gap + 27 * float(less) : 0) + 72};
    const Rect b{box.x, (H - box.h) / 2, box.w, box.h};
    g_.round(b, 10, l_.box);
    g_.fit(d.title, b.x + b.w / 2, b.y + 54, 26, l_.text, Align::Center, w - 60);
    g_.paragraph(d.text, b.x + 55, b.y + 88, inner, 22, 34, l_.text, side, 12);
    if (firm) g_.paragraph(d.firm, b.x + 55, b.y + 88 + first + 14, inner, 20, 29, l_.accent, side, 6);
    if (less) g_.paragraph(d.small, b.x + 55, b.y + 88 + first + middle + 16, inner, 18, 27, l_.dim, side, 9);
    if (hit(plat::Left)) d.focus = std::max(0, d.focus - 1);
    if (hit(plat::Right)) d.focus = std::min(int(d.buttons.size()) - 1, d.focus + 1);
    int i = buttonRow(b, d.buttons, d.focus, true);
    if (i < 0 && d.escape && hit(plat::B)) i = 0;                    // the first button is always the harmless one
    if (i >= 0) {
        const auto act = d.buttons[size_t(i)].act;
        dialogs_.pop_back();
        act();
    }
}

void Screens::menuBox() {
    Menu& m = *menu_;
    const float row = 60, w = 520, listH = std::min(row * float(m.items.size()), 8.f * row);
    const Rect b{(W - w) / 2, (H - listH - 76) / 2, w, listH + 84};
    g_.round(b, 10, l_.box);
    g_.fit(m.title, b.x + w / 2, b.y + 36, 21, l_.dim, Align::Center, w - 60);
    g_.rect({b.x + 24, b.y + 70, w - 48, 1}, l_.text.fade(0.18f));
    const int n = int(m.items.size());
    if (hit(plat::Up)) m.focus = (m.focus + n - 1) % n;
    if (hit(plat::Down)) m.focus = (m.focus + 1) % n;
    const Rect list{b.x, b.y + 74, w, listH};
    if (now_) m.scroll = std::clamp(m.scroll, row * float(m.focus + 1) - listH, row * float(m.focus));
    dragList(list, m.scroll, row * float(n));
    int pick = hit(plat::A) ? m.focus : -1;
    const Rect clip{b.x, list.y - 3, w, listH + 6};
    g_.clip(&clip);
    for (int i = 0; i < n; i++) {
        const Rect q{b.x + 24, list.y + row * float(i) - m.scroll, w - 48, row};
        if (q.y + q.h < list.y || q.y > list.y + listH) continue;
        const Color c = m.items[size_t(i)].danger ? l_.bad : l_.text;
        g_.icon(m.items[size_t(i)].icon, q.x + 34, q.y + row / 2, 26, c);
        g_.fit(m.items[size_t(i)].text, q.x + 66, q.y + row / 2, 22, c, Align::Left, q.w - 80);
        if (i == m.focus) focusRing({q.x + 4, q.y + 6, q.w - 8, q.h - 12});
        if (tapped(q)) pick = i;
    }
    g_.clip(nullptr);
    scrollbar({list.x, list.y + 4, w - 33, listH - 8}, m.scroll, row * float(n));
    if (pick >= 0) { const auto act = m.items[size_t(pick)].act; menu_.reset(); act(); }
    else if (hit(plat::B) || hit(plat::X) || (tap_ && !b.has(tapX_, tapY_))) menu_.reset();
}

void Screens::workBox() {
    const FileJobs::View v = c_.jobs->view();
    const float w = 700;
    const Rect b{(W - w) / 2, 220, w, 280};
    g_.round(b, 10, l_.box);
    const bool bytes = v.total && v.kind != FileJobs::Delete;
    const std::string what = v.checking ? tr("Checking...") : v.kind == FileJobs::Copy ? tr("Copying...") : v.kind == FileJobs::Move ? tr("Moving...") : tr("Deleting...");
    g_.fit(what, b.x + w / 2, b.y + 48, 26, l_.text, Align::Center, w - 60);
    g_.text(v.current, b.x + w / 2, b.y + 92, 20, l_.dim, Align::Center, w - 90);
    const Rect bar{b.x + 50, b.y + 126, w - 100, 10};
    g_.round(bar, 5, l_.bar);
    const float f = bytes || v.kind == FileJobs::Copy ? (v.total ? float(double(v.done) / double(v.total)) : 0) : v.of ? float(v.count - 1) / float(v.of) : 0;
    if (f > 0) g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, f)), bar.h}, 5, l_.accent);
    if (bytes) g_.fit(trf("{} of {}", sizeText(v.done), sizeText(v.total)), b.x + w / 2, b.y + 162, 18, l_.dim, Align::Center);
    else if (v.of > 1) g_.fit(trf("{} of {}", v.count, v.of), b.x + w / 2, b.y + 162, 18, l_.dim, Align::Center);
    std::vector<Button> cancel(1);
    cancel[0].text = tr("Cancel");
    if (buttonRow(b, cancel, 0, true) >= 0 || hit(plat::B)) c_.jobs->cancel();
}

// A newer NXDrop, or what became of the search for one.
void Screens::updateNews(const Updater::View& v) {
    const std::string own = plat::ownFile(), page = "github.com/Loismustdie555/NXDrop";
    if (v.state == Updater::Newest) return message(tr("NXDrop is up to date"), trf("Version {} is the newest one.", NXDROP_VERSION));
    if (v.state == Updater::Failed) return v.loading ? message(v.back ? tr("That didn't work") : tr("The update didn't work"), trText(v.why) + "\n" + tr("This NXDrop is unchanged.")) : message(tr("That didn't work"), trText(v.why));
    Dialog d;
    d.since = t_;
    d.focus = 1;
    if (v.state == Updater::Found) {
        d.title = trf("NXDrop {} is here", v.version);
        d.text = trf("This is version {}. Update now?\nYour settings, saves and backups stay as they are.", NXDROP_VERSION);
        d.small = trf("What is new: {}", page);
        d.buttons = {{tr("Later"), [] {}}, {tr("Update"), [this, own, page] {
            if (own.empty() || !c_.update.load()) message(tr("The update didn't work"), trf("This NXDrop can't replace itself. Get the new one from {} and copy it over the old one.", page));
        }}};
    } else if (v.state == Updater::Ready) {
        c_.changed(parentPath(own));
        d.title = trf("NXDrop {} is ready", v.back ? v.older : v.version);
        d.text = tr("It starts as soon as NXDrop is opened again.");
        d.buttons = {{tr("Later"), [] {}}, {tr("Restart NXDrop"), [this, own] { startAfter = c_.update.home(); tryClose(); }}};
    } else if (v.state == Updater::Kept) {
        d.title = trf("This is the kept NXDrop {}", NXDROP_VERSION);
        d.text = tr("Use it again from now on? It takes the place of the one in the Homebrew Menu.\nYour settings, saves and backups stay as they are.");
        d.buttons = {{tr("Not Now"), [] {}}, {tr("Use This One"), [this] { c_.update.back(); }}};
    } else return;
    dialogs_.push_back(std::move(d));
}

// The version before this one, in case something is wrong with the new one.
void Screens::askOlder() {
    const Updater::View v = c_.update.view();
    if (v.older.empty()) return message(tr("No older version yet"), tr("NXDrop keeps a copy of every version you open, and of the one before it. After the next update you can go back from here."));
    Dialog d;
    d.title = trf("Go back to NXDrop {}?", v.older);
    d.text = trf("Version {} stays on the SD card, so that you can change your mind.\nYour settings, saves and backups stay as they are.", NXDROP_VERSION);
    d.small = trf("If NXDrop ever doesn't open: in the Homebrew Menu, open the folder {}.", "NXDrop Versions");
    d.buttons = {{tr("Cancel"), [] {}}, {tr("Go Back"), [this] { if (!c_.update.back()) message(tr("That didn't work"), tr("Please wait until it is done.")); }}};
    dialogs_.push_back(std::move(d));
}

void Screens::updateBox() {
    const Updater::View v = c_.update.view();
    const float w = 700;
    const Rect b{(W - w) / 2, 220, w, 280};
    g_.round(b, 10, l_.box);
    g_.fit(v.back ? tr("Going back...") : tr("Updating NXDrop..."), b.x + w / 2, b.y + 48, 26, l_.text, Align::Center, w - 60);
    g_.fit(trf("Version {}", v.back ? v.older : v.version), b.x + w / 2, b.y + 92, 20, l_.dim, Align::Center, w - 90);
    const Rect bar{b.x + 50, b.y + 126, w - 100, 10};
    g_.round(bar, 5, l_.bar);
    if (v.total) {
        g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, float(double(v.done) / double(v.total)))), bar.h}, 5, l_.accent);
        g_.fit(trf("{} of {}", sizeText(v.done), sizeText(v.total)), b.x + w / 2, b.y + 162, 18, l_.dim, Align::Center);
    }
    std::vector<Button> cancel(1);
    cancel[0].text = tr("Cancel");
    if (buttonRow(b, cancel, 0, true) >= 0 || hit(plat::B)) c_.update.cancel();
}

void Screens::questionBox(size_t more) {
    const TitleInfo& t = q_.info;
    if (qIconOf_ != q_.id) {
        if (qIcon_) SDL_DestroyTexture(qIcon_);
        qIcon_ = g_.decode(t.icon);
        qIconOf_ = q_.id;
    }
    std::vector<std::pair<std::string, std::string>> facts;
    facts.push_back({tr("Kind"), t.titles > 1 ? trf("{} and {} more in one file", trText(t.kind), t.titles - 1) : trText(t.kind)});
    if (!t.version.empty()) facts.push_back({tr("Version"), t.version});
    facts.push_back({tr("Size"), sizeText(t.size)});
    facts.push_back({tr("Goes to"), c_.settings.toSystemMemory ? tr("System Memory") : tr("SD Card")});
    if (!t.name.empty()) facts.push_back({tr("File"), q_.file});
    const bool note = !t.installed.empty();
    const float extra = q_.onCard || q_.onDrive ? 34 : 0;
    const float w = 820, h = 148 + 34 * float(facts.size()) + (note ? 36 : 0) + extra + (more ? 50 : 0) + 96 + 22;
    const Rect b{(W - w) / 2, (H - h) / 2, w, h};
    g_.round(b, 10, l_.box);
    g_.fit(q_.onCard || q_.onDrive ? tr("Install this file?") : tr("Install this title?"), b.x + w / 2, b.y + 42, 25, l_.text, Align::Center, w - 60);
    g_.rect({b.x + 30, b.y + 76, w - 60, 1}, l_.text.fade(0.18f));
    const Rect pic{b.x + 40, b.y + 102, 168, 168};
    if (qIcon_) g_.image(qIcon_, pic);
    else { g_.round(pic, 8, l_.bar); g_.icon("package", pic.x + 84, pic.y + 84, 84, l_.dim); }
    const float x = pic.x + pic.w + 32, fw = b.x + w - 40 - x;
    float y = b.y + 118;
    g_.text(t.name.empty() ? q_.file : t.name, x, y, 27, l_.text, Align::Left, fw);
    y += 34;
    g_.fit(t.publisher.empty() ? tr("Maker not known") : t.publisher, x, y, 19, l_.dim, Align::Left, fw);
    y += 40;
    for (const auto& [a, v] : facts) {
        g_.fit(a, x, y, 19, l_.dim, Align::Left, 98);
        g_.fit(v, x + 104, y, 19, l_.text, Align::Left, fw - 104);
        y += 34;
    }
    y = std::max(y, pic.y + pic.h + 26);
    if (note) { g_.icon("info", b.x + 54, y + 4, 22, l_.warn); g_.fit(trText(t.installed), b.x + 74, y + 4, 19, l_.warn, Align::Left, w - 110); }
    if (q_.onCard || q_.onDrive) g_.fit(q_.onDrive ? tr("The file stays on the USB drive.") : tr("Only the copy on this SD card is deleted, never the one on your PC."), b.x + w / 2, b.y + h - 72 - (more ? 56 : 0) - 22, 17, l_.dim, Align::Center, w - 60);
    if (more) {
        const Rect all{b.x + 40, b.y + h - 72 - 56, w - 80, 44};
        const Rect tick{all.x + 4, all.y + 9, 26, 26};
        if (qAll_) { g_.round(tick, 5, l_.accent); g_.icon("check", tick.x + 13, tick.y + 13, 20, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}); }
        else g_.ring(tick, 5, 2, l_.dim);
        g_.fit(trn("Same answer for the other file|Same answer for the other {} files", more), all.x + 44, all.y + 22, 20, l_.text, Align::Left, all.w - 90);
        const Rect c{all.x + all.w - 32, all.y + 8, 28, 28};
        g_.round(c, 14, l_.text);
        g_.text("Y", c.x + 14, c.y + 14, 19, l_.box, Align::Center);
        if (hit(plat::Y) || tapped(all)) qAll_ = !qAll_;
    }
    std::vector<Button> buttons(q_.onCard ? 3 : 2);
    buttons.front().text = tr("Don't Install");
    buttons.back().text = q_.onCard ? tr("Install, Delete File") : tr("Install");      // the last one is chosen already
    if (q_.onCard) buttons[1].text = tr("Install, Keep File");
    if (hit(plat::Left)) qFocus_ = std::max(0, qFocus_ - 1);
    if (hit(plat::Right)) qFocus_ = std::min(int(buttons.size()) - 1, qFocus_ + 1);
    int i = buttonRow(b, buttons, qFocus_, true);
    if (i < 0 && hit(plat::B)) i = 0;
    if (i < 0) return;
    const Answer a = i == 0 ? Answer::No : q_.onCard && i == 2 ? Answer::InstallAndDelete : Answer::Install;
    c_.installer.answer(q_.id, a, qAll_ && more);
    if (a != Answer::No) { page_ = Usb; inside_ = false; }           // there the progress is shown
}

}  // namespace nxd
