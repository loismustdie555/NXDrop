// NXDrop: the page "Game Saves", and everything that asks or tells about saves.
// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace nxd {

namespace {
constexpr float W = 1280, H = 720, kSaveRow = 76;
std::string saveCount(size_t n) { return trn("{} save|{} saves", n); }
// "Everybody" and "nobody knows" come from the save's own notes; real names stay as they are.
std::string who(const std::string& s) { return s == "All users" ? tr("All users") : s == "Unknown user" ? tr("Unknown user") : s; }
std::string stampWords(const std::string& s) { return s.size() == 15 ? dateText(s, true) : ""; }
std::string dayOf(const std::string& stamp) { return stamp.substr(0, 8); }
std::string shortDate(const std::string& s) {
    if (s.size() != 15) return "";
    return dateText(s, false);
}
}

bool Screens::saveBusy() { const Saves::View v = c_.saves.view(); return v.running && v.kind != Saves::None; }
bool Screens::linkOn() { return otherGame_ || c_.link.view().step != SaveLink::Off; }

// The icons come out of JPEG files: one for each picture on the screen, so that nothing stutters.
SDL_Texture* Screens::gameIcon(u64 app) {
    const auto it = gameIcons_.find(app);
    if (it != gameIcons_.end()) { it->second.second = t_; return it->second.first; }
    static double last = -1;
    if (last == t_) return nullptr;
    last = t_;
    if (gameIcons_.size() > 80) {
        auto old = std::min_element(gameIcons_.begin(), gameIcons_.end(), [](const auto& a, const auto& b) { return a.second.second < b.second.second; });
        if (old->second.first) SDL_DestroyTexture(old->second.first);
        gameIcons_.erase(old);
    }
    std::vector<u8> pic = c_.saves.icon(app);
    if (pic.empty()) pic = c_.packer.icon(app);
    if (pic.empty() && (c_.saves.loading() || c_.packer.loading())) return nullptr;     // it may still come
    SDL_Texture* t = pic.empty() ? nullptr : g_.decode(pic);
    gameIcons_[app] = {t, t_};
    return t;
}

std::vector<SaveKey> Screens::chosenSaves() {
    std::vector<SaveKey> r;
    for (const Saves::Row& x : saves_) if (saveMarks_.count(x.key)) r.push_back(x.key);
    if (r.empty() && saveCur_ >= 0 && saveCur_ < int(saves_.size())) r.push_back(saves_[size_t(saveCur_)].key);
    return r;
}

// ---- the page ----

void Screens::savesPage(Rect r, bool active) {
    if (const u32 g = c_.saves.generation(); g != savesSeen_) {
        savesSeen_ = g;
        const SaveKey at = saveCur_ >= 0 && saveCur_ < int(saves_.size()) ? saves_[size_t(saveCur_)].key : SaveKey{};
        saves_ = c_.saves.rows();
        backups_ = c_.saves.backups();
        for (size_t i = 0; i < saves_.size(); i++) if (at.app && saves_[i].key == at) saveCur_ = int(i);
        std::erase_if(saveMarks_, [&](const auto& m) { return std::none_of(saves_.begin(), saves_.end(), [&](const Saves::Row& x) { return x.key == m.first; }); });
    }
    if (allBackups_) return backupList(r, active);
    const int n = int(saves_.size());
    saveCur_ = std::clamp(saveCur_, -2, std::max(-1, n - 1));

    // two large fields: what most people come for
    const float half = (r.w - 14) / 2;
    const std::pair<const char*, std::pair<std::string, std::string>> top[2] = {
        {"archive", {tr("Back Up All"), c_.saves.loading() && !n ? tr("Looking for saves...") : n ? !drives_.empty() ? saveCount(size_t(n)) : trn("{} save to the SD card|{} saves to the SD card", size_t(n)) : tr("No saves on this console")}},
        {"radio-tower", {tr("Send or Receive"), tr("To another console nearby")}}};
    int press = -9;                                            // nothing
    const Rect list{r.x, r.y + 134, r.w, r.h - 130};
    if (active) {
        if (saveCur_ < 0) {
            if (hit(plat::Left)) { if (saveCur_ == -1) saveCur_ = -2; else inside_ = false; }
            else if (hit(plat::Right)) saveCur_ = -1;
            else if (hit(plat::Down) && n) saveCur_ = 0;
        } else {
            const int page = int(list.h / kSaveRow);
            if (hit(plat::Up)) saveCur_ = saveCur_ ? saveCur_ - 1 : -2;
            else if (hit(plat::Down)) saveCur_ = std::min(n - 1, saveCur_ + 1);
            else if (hit(plat::L)) saveCur_ = std::max(0, saveCur_ - page);
            else if (hit(plat::R)) saveCur_ = std::min(n - 1, saveCur_ + page);
            else if (hit(plat::Left)) inside_ = false;
            else if (hit(plat::Y)) {
                const SaveKey k = saves_[size_t(saveCur_)].key;
                if (!saveMarks_.erase(k)) saveMarks_[k] = true;
                saveCur_ = std::min(n - 1, saveCur_ + 1);
            }
        }
        if (now_ && saveCur_ >= 0) saveScroll_ = std::clamp(saveScroll_, std::max(0.f, kSaveRow * float(saveCur_ + 1) - list.h + 8), kSaveRow * float(saveCur_));
        if (hit(plat::A)) press = saveCur_;
        else if (hit(plat::X)) moreMenu();
        else if (hit(plat::B)) { if (saveMarks_.empty()) inside_ = false; else saveMarks_.clear(); }
    }
    for (int i = 0; i < 2; i++) {
        const Rect b{r.x + float(i) * (half + 14), r.y, half, 84};
        g_.round(b, 8, l_.field);
        g_.icon(top[i].first, b.x + 44, b.y + 42, 36, l_.accent);
        g_.fit(top[i].second.first, b.x + 80, b.y + 30, 23, l_.text, Align::Left, half - 92);
        g_.fit(top[i].second.second, b.x + 80, b.y + 59, 17, l_.dim, Align::Left, half - 92);
        if (active && saveCur_ == i - 2) focusRing(b, 8);
        if (tapped(b)) { press = saveCur_ = i - 2; inside_ = true; }
    }
    const float y = r.y + 112;
    g_.fit(saveMarks_.empty() ? tr("On this console") : trn("{} save selected|{} saves selected", saveMarks_.size()), r.x + 2, y, 19, saveMarks_.empty() ? l_.dim : l_.accent, Align::Left, r.w / 2 - 12);
    if (!backups_.empty()) g_.fit(drives_.empty() ? trn("{} backup on the SD card|{} backups on the SD card", backups_.size()) : trn("{} backup|{} backups", backups_.size()), r.x + r.w - 2, y, 19, l_.dim, Align::Right, r.w / 2 - 12);
    g_.rect({r.x, y + 18, r.w, 1}, l_.line);

    dragList({list.x, list.y, list.w, list.h}, saveScroll_, kSaveRow * float(n) + 8);
    if (!n) {
        const bool wait = c_.saves.loading();
        g_.icon("save", r.x + r.w / 2, list.y + 130, 64, l_.dim.fade(0.6f));
        g_.fit(wait ? tr("Looking for saves...") : tr("No saves on this console yet"), r.x + r.w / 2, list.y + 190, 22, l_.dim, Align::Center, r.w - 20);
        if (!wait) g_.fit(tr("Restore one with X, or get them from another console"), r.x + r.w / 2, list.y + 222, 18, l_.dim, Align::Center, r.w - 20);
    }
    const Rect clip{list.x - 14, list.y - 3, list.w + 28, list.h + 6};
    g_.clip(&clip);
    for (int i = std::max(0, int(saveScroll_ / kSaveRow)); i < n; i++) {
        const Rect q{list.x, list.y + 2 + kSaveRow * float(i) - saveScroll_, list.w, kSaveRow};
        if (q.y > list.y + list.h) break;
        const Saves::Row& x = saves_[size_t(i)];
        const float m = q.y + kSaveRow / 2;
        const bool marked = saveMarks_.count(x.key) != 0;
        if (marked) g_.round({q.x + 2, q.y + 2, q.w - 4, q.h - 4}, 6, l_.accent.fade(l_.dark ? 0.18f : 0.12f));
        const Rect pic{q.x + 12, m - 28, 56, 56};
        if (SDL_Texture* t = gameIcon(x.key.app)) g_.image(t, pic);
        else { g_.round(pic, 4, l_.bar); g_.icon("gamepad-2", pic.x + 28, m, 30, l_.dim); }
        if (marked) { g_.round({pic.x + 34, pic.y + 34, 28, 28}, 14, l_.accent); g_.icon("check", pic.x + 48, pic.y + 48, 20, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}); }
        const std::string last = x.last.empty() ? tr("Not backed up") : dayOf(x.last) == dayOf(clockStamp()) ? tr("Backed up today") : trf("Backed up {}", shortDate(x.last));
        const float w = g_.fit(last, q.x + q.w - 14, m + 14, 16, x.last.empty() ? l_.warn : l_.dim, Align::Right, 300);
        g_.text(x.game, q.x + 86, m - 13, 21, l_.text, Align::Left, q.w - 104);
        g_.text(who(x.user) + (x.busy ? ", " + tr("the game is open") : x.ready ? ", " + sizeText(x.bytes) : ""), q.x + 86, m + 14, 17, x.busy ? l_.warn : l_.dim, Align::Left, q.w - 120 - w);
        g_.rect({q.x + 86, q.y + q.h - 1, q.w - 86, 1}, l_.line.fade(0.7f));
        if (active && i == saveCur_) focusRing({q.x + 4, q.y + 4, q.w - 8, q.h - 9});
    }
    g_.clip(nullptr);
    scrollbar({list.x, list.y + 4, list.w, list.h - 8}, saveScroll_, kSaveRow * float(n) + 8);
    if (tap_ && list.has(tapX_, tapY_)) {
        const int i = int((tapY_ - list.y - 2 + saveScroll_) / kSaveRow);
        if (i >= 0 && i < n) { press = saveCur_ = i; inside_ = true; }
    }
    if (active) {
        hint("A", saveCur_ >= 0 ? tr("Choose") : tr("OK"), plat::A);
        hint("B", saveMarks_.empty() ? tr("Back") : tr("Cancel"), plat::B);
        hint("X", tr("More"), plat::X);
        if (saveCur_ >= 0) hint("Y", tr("Select"), plat::Y);
    }
    if (press == -2) {
        std::vector<SaveKey> all;
        for (const Saves::Row& x : saves_) all.push_back(x.key);
        if (!all.empty()) pickPlace(tr("Back up to"), [this, all](std::string place) { c_.saves.startBackup(all, place); });
    } else if (press == -1) transferMenu();
    else if (press >= 0 && press < n) saveMenu();
}

void Screens::saveMenu() {
    const auto what = chosenSaves();
    if (what.empty()) return;
    auto m = std::make_unique<Menu>();
    auto add = [&](const char* icon, std::string text, std::function<void()> f, bool danger = false) { m->items.push_back({icon, std::move(text), std::move(f), danger}); };
    Saves::Row r;
    const bool one = what.size() == 1 && c_.saves.find(what[0], &r);
    m->title = one ? r.game + (what[0].user ? ", " + who(r.user) : "") : saveCount(what.size());
    add("archive", tr("Back Up"), [this, what] { pickPlace(tr("Back up to"), [this, what](std::string place) { if (c_.saves.startBackup(what, place)) saveMarks_.clear(); }); });
    if (one && !c_.saves.backups(what[0]).empty()) add("archive-restore", tr("Restore a Backup"), [this, r] { pickBackup(r); });
    add("send", tr("Send to Another Console"), [this, what] { sendSaves(what); });
    if (one) add("info", tr("Details"), [this, r] {
        SaveSize s;
        std::string t = r.game + "\n" + (r.key.user ? trf("Belongs to: {}", who(r.user)) : tr("One save for all users")) + "\n" + trn("{} file|{} files", r.files) + ", " + sizeText(r.bytes);
        if (!r.stamp.empty()) t += "\n" + trf("Last saved: {}", dateText(r.stamp, true));
        t += "\n" + (r.last.empty() ? tr("No backup yet") : trf("Last backup: {}", dateText(r.last, true)));
        message(tr("Save"), t);
    });
    menu_ = std::move(m);
}

void Screens::moreMenu() {
    auto m = std::make_unique<Menu>();
    m->title = tr("Game Saves");
    auto add = [&](const char* icon, std::string text, std::function<void()> f) { m->items.push_back({icon, std::move(text), std::move(f), false}); };
    add("history", tr("All Backups"), [this] { allBackups_ = true; backupCur_ = 0; backupScroll_ = 0; inside_ = true; });
    add("radio-tower", tr("Send or Receive"), [this] { transferMenu(); });
    if (!saves_.empty()) {
        const bool all = saveMarks_.size() == saves_.size();
        add("check", all ? tr("Select Nothing") : tr("Select All"), [this, all] { saveMarks_.clear(); if (!all) for (const Saves::Row& x : saves_) saveMarks_[x.key] = true; if (saveCur_ < 0) saveCur_ = 0; });
    }
    add("loader-circle", tr("Look Again"), [this] { c_.saves.reload(); });
    menu_ = std::move(m);
}

void Screens::transferMenu() {
    auto m = std::make_unique<Menu>();
    m->title = tr("Both consoles need NXDrop");
    auto add = [&](const char* icon, std::string text, std::function<void()> f) { m->items.push_back({icon, std::move(text), std::move(f), false}); };
    std::vector<SaveKey> marked, all;
    for (const Saves::Row& x : saves_) { all.push_back(x.key); if (saveMarks_.count(x.key)) marked.push_back(x.key); }
    if (!marked.empty()) add("send", trn("Send {} Selected Save|Send {} Selected Saves", marked.size()), [this, marked] { sendSaves(marked); });
    if (!all.empty()) add("send", trn("Send the Save|Send All {} Saves", all.size()), [this, all] { sendSaves(all); });
    if (marked.empty() && !all.empty()) add("check", tr("Choose Saves to Send"), [this] {
        inside_ = true;
        saveCur_ = 0;
        message(tr("Choose saves"), trf("Select each save with Y, then press A and choose \"{}\".", tr("Send to Another Console")));
    });
    add("download", tr("Receive Saves"), [this] { linkStep_ = 0; c_.beforeLink(!c_.settings.overWifi); c_.link.receive(c_.me, !c_.settings.overWifi); });
    add(c_.settings.overWifi ? "wifi" : "radio-tower", trf("Connection: {}", c_.settings.overWifi ? tr("Same Wi-Fi") : tr("Local Wireless")), [this] {
        c_.settings.overWifi = !c_.settings.overWifi;
        c_.settings.save(c_.fs);
        const int at = int(menu_ ? menu_->items.size() : 0);
        transferMenu();
        menu_->focus = int(menu_->items.size()) - 1;
        (void)at;
    });
    menu_ = std::move(m);
}

void Screens::sendSaves(std::vector<SaveKey> what) {
    linkStep_ = 0;
    Beacon b = c_.me;
    b.saves = u16(std::min<size_t>(what.size(), 9999));
    c_.beforeLink(!c_.settings.overWifi);
    c_.link.send(std::move(what), b, !c_.settings.overWifi);
    saveMarks_.clear();
}

// ---- backups ----

void Screens::pickBackup(const Saves::Row& r) {
    auto m = std::make_unique<Menu>();
    m->title = trf("Which backup of {}?", r.game);
    for (const Backup& b : c_.saves.backups(r.key)) {
        std::string t = dateText(b.note.stamp, true);
        if (b.note.key.user != r.key.user) t += ", " + who(b.note.user);
        if (b.note.before) t += " (" + tr("automatic") + ")";
        if (Volume v; driveAt(b.path, &v)) t += ", " + tr(v.name.c_str());
        m->items.push_back({b.note.before ? "history" : "archive-restore", t, [this, b, k = r.key] { askRestore(b, k); }, false});
    }
    if (!m->items.empty()) menu_ = std::move(m);
}

void Screens::askRestore(const Backup& b, const SaveKey& to) {
    Dialog d;
    d.title = tr("Restore this backup?");
    const bool there = c_.saves.find(to, nullptr);
    d.text = b.note.game + "\n" + stampWords(b.note.stamp) + (to.user ? "\n" + trf("For {}", who(c_.saves.userName(to.user))) : "") + "\n" +
             (there ? tr("The present save is backed up first, then replaced.") : tr("There is no save of this game yet."));
    d.buttons = {{tr("Cancel"), [] {}}, {tr("Restore"), [this, b, to] { c_.saves.startRestore({{b.path, to, false}}); }}};
    d.focus = 1;
    dialogs_.push_back(std::move(d));
}

void Screens::pickUser(const std::string& title, const SaveNote& n, std::function<void(SaveKey)> then) {
    SaveKey k = n.key;
    const std::vector<User> users = c_.saves.users();
    if (k.type == kDeviceSave) { k.user = {}; then(k); return; }
    if (users.empty()) { message(tr("There is no user on this console"), tr("Make one in System Settings first.")); return; }
    if (users.size() == 1) { k.user = users[0].id; then(k); return; }
    auto m = std::make_unique<Menu>();
    m->title = title;
    for (const User& u : users) {
        if (u.id == n.key.user || (u.name == n.user && !m->focus)) m->focus = int(m->items.size());
        SaveKey x = k;
        x.user = u.id;
        m->items.push_back({"user-round", u.name, [then, x] { then(x); }, false});
    }
    menu_ = std::move(m);
}

void Screens::backupMenu(const Backup& b) {
    auto m = std::make_unique<Menu>();
    m->title = b.note.game + ", " + shortDate(b.note.stamp);
    m->items.push_back({"archive-restore", tr("Restore"), [this, b] { pickUser(tr("Who shall get this save?"), b.note, [this, b](SaveKey k) { askRestore(b, k); }); }, false});
    m->items.push_back({"info", tr("Details"), [this, b] {
        message(tr("Backup"), b.note.game + "\n" + (b.note.user.empty() ? "" : who(b.note.user) + ", ") + stampWords(b.note.stamp) + "\n" + (b.note.before ? tr("Made by itself before something was restored") : tr("Made by you")) + "\n" + sizeText(b.bytes) + "\n" + trf("In: {}", placeText(parentPath(b.path))));
    }, false});
    m->items.push_back({"trash-2", tr("Delete"), [this, b] {
        Dialog d;
        d.title = tr("Delete this backup?");
        d.text = b.note.game + "\n" + stampWords(b.note.stamp) + "\n" + tr("The save on the console stays.");
        d.buttons = {{tr("Cancel"), [] {}}, {tr("Delete"), [this, b] { if (const Err e = c_.saves.removeBackup(b.path); e != Err::Ok) message(tr("That didn't work"), trText(errText(e))); }, true}};
        dialogs_.push_back(std::move(d));
    }, true});
    menu_ = std::move(m);
}

void Screens::backupList(Rect r, bool active) {
    const int n = int(backups_.size());
    backupCur_ = std::clamp(backupCur_, 0, std::max(0, n - 1));
    g_.icon("history", r.x + 14, r.y + 14, 24, l_.dim);
    g_.fit(drives_.empty() ? tr("All backups on the SD card") : tr("All backups on the SD card and on USB drives"), r.x + 36, r.y + 14, 20, l_.dim, Align::Left, r.w - 40);
    g_.rect({r.x, r.y + 34, r.w, 1}, l_.line);
    const Rect list{r.x, r.y + 40, r.w, r.h - 36};
    int press = -1;
    if (active) {
        const int page = int(list.h / kSaveRow);
        if (hit(plat::Up)) backupCur_ = std::max(0, backupCur_ - 1);
        if (hit(plat::Down)) backupCur_ = std::min(std::max(0, n - 1), backupCur_ + 1);
        if (hit(plat::L)) backupCur_ = std::max(0, backupCur_ - page);
        if (hit(plat::R)) backupCur_ = std::min(std::max(0, n - 1), backupCur_ + page);
        if (now_) backupScroll_ = std::clamp(backupScroll_, std::max(0.f, kSaveRow * float(backupCur_ + 1) - list.h + 8), kSaveRow * float(backupCur_));
        if (hit(plat::A) && n) press = backupCur_;
        if (hit(plat::B)) allBackups_ = false;
        if (hit(plat::Left)) inside_ = false;
        if (n) hint("A", tr("Choose"), plat::A);
        hint("B", tr("Back"), plat::B);
    }
    dragList(list, backupScroll_, kSaveRow * float(n) + 8);
    if (!n) {
        g_.icon("archive", r.x + r.w / 2, list.y + 170, 64, l_.dim.fade(0.6f));
        g_.fit(tr("No backups yet"), r.x + r.w / 2, list.y + 230, 22, l_.dim, Align::Center, r.w - 20);
    }
    const Rect clip{list.x - 14, list.y - 3, list.w + 28, list.h + 6};
    g_.clip(&clip);
    for (int i = std::max(0, int(backupScroll_ / kSaveRow)); i < n; i++) {
        const Rect q{list.x, list.y + 2 + kSaveRow * float(i) - backupScroll_, list.w, kSaveRow};
        if (q.y > list.y + list.h) break;
        const Backup& b = backups_[size_t(i)];
        Volume v;
        const bool drive = driveAt(b.path, &v);
        const float m = q.y + kSaveRow / 2;
        const Rect pic{q.x + 12, m - 28, 56, 56};
        if (SDL_Texture* t = gameIcon(b.note.key.app)) g_.image(t, pic);
        else { g_.round(pic, 4, l_.bar); g_.icon("gamepad-2", pic.x + 28, m, 30, l_.dim); }
        const float w = g_.text(sizeText(b.bytes), q.x + q.w - 14, m + 14, 17, l_.dim, Align::Right);
        g_.text(b.note.game, q.x + 86, m - 13, 21, l_.text, Align::Left, q.w - 104);
        g_.text((b.note.user.empty() ? "" : who(b.note.user) + ", ") + stampWords(b.note.stamp) + (b.note.before ? ", " + tr("automatic") : "") + (drive ? ", " + tr(v.name.c_str()) : ""), q.x + 86, m + 14, 17, l_.dim, Align::Left, q.w - 120 - w);
        g_.rect({q.x + 86, q.y + q.h - 1, q.w - 86, 1}, l_.line.fade(0.7f));
        if (active && i == backupCur_) focusRing({q.x + 4, q.y + 4, q.w - 8, q.h - 9});
    }
    g_.clip(nullptr);
    scrollbar({list.x, list.y + 4, list.w, list.h - 8}, backupScroll_, kSaveRow * float(n) + 8);
    if (tap_ && list.has(tapX_, tapY_)) {
        const int i = int((tapY_ - list.y - 2 + backupScroll_) / kSaveRow);
        if (i >= 0 && i < n) { press = backupCur_ = i; inside_ = true; }
    }
    if (press >= 0) backupMenu(backups_[size_t(press)]);
}

// ---- what comes by itself ----

void Screens::saveNews() {
    if (linkOn() || saveBusy() || c_.installer.working()) return;
    if (const Saves::View v = c_.saves.view(); v.ended) {
        c_.saves.forget();
        const size_t good = size_t(std::count_if(v.results.begin(), v.results.end(), [](const auto& r) { return r.ok; })), bad = v.results.size() - good;
        const bool back = v.kind == Saves::BackUp;
        std::string t;
        if (good == 1 && !bad) t = v.results[0].name;
        else if (good) t = back ? trn("{} save backed up|{} saves backed up", good) : trn("{} save restored|{} saves restored", good);
        size_t shown = 0;
        for (const auto& r : v.results) if (!r.ok && shown++ < 3) t += (t.empty() ? "" : "\n") + r.name + ": " + trText(r.note);
        if (shown > 3) t += "\n" + trf("and {} more", shown - 3);
        if (v.results.empty()) t = tr("Nothing was changed.");
        message(bad ? (good ? tr("Not everything worked") : tr("That didn't work")) : v.results.empty() ? tr("Stopped") : back ? tr("Backup finished") : tr("Restored"), t);
        return;
    }
    if (!askedInterrupted_ && !c_.saves.loading()) {
        askedInterrupted_ = true;
        Saves::Put p;
        SaveNote n;
        if (c_.saves.interrupted(&p, &n)) {
            Dialog d;
            d.title = tr("Restoring a save was interrupted");
            d.text = n.game + (n.user.empty() ? "" : ", " + who(n.user)) + "\n" + tr("The save may be incomplete. NXDrop kept the one from before. Put it back?");
            d.buttons = {{tr("Leave It"), [this] { c_.saves.interruptedDone(); }}, {tr("Put It Back"), [this, p] { c_.saves.startRestore({p}); }}};
            d.focus = 1;
            d.escape = false;
            dialogs_.push_back(std::move(d));
            return;
        }
    }
    Saves::Arrived a;
    if (!c_.saves.nextArrived(&a)) return;
    // A save came over the cable.
    Saves::Row row;
    if (a.note.game.empty()) for (const Saves::Row& r : c_.saves.rows()) if (r.key.app == a.note.key.app) { a.note.game = r.game; if (r.key.type == kDeviceSave) a.note.key.type = kDeviceSave; }
    if (a.note.game.empty()) { std::vector<u8> pic; c_.saves.system().title(a.note.key.app, &a.note.game, &pic); }
    if (a.note.game.empty()) a.note.game = trf("Game {}", hex16(a.note.key.app));
    Dialog d;
    d.title = tr("Use this save from the PC?");
    d.text = a.note.game + (a.note.stamp.empty() ? "" : "\n" + stampWords(a.note.stamp)) + "\n" + trf("File: {}", a.file) + "\n" + tr("The present save is backed up first.");
    d.buttons = {{tr("Don't Use"), [this] { c_.saves.arrivedDone(false); }}, {tr("Use"), [this, a] {
        const std::string zip = a.zip;
        pickUser(tr("Who shall get this save?"), a.note, [this, zip](SaveKey k) { c_.saves.arrivedDone(true); c_.saves.startRestore({{zip, k, true}}); });
    }}};
    d.focus = 1;
    dialogs_.push_back(std::move(d));
}

// ---- boxes ----

void Screens::saveBox() {
    const Saves::View v = c_.saves.view();
    const float w = 700;
    const bool back = v.kind == Saves::BackUp;
    const Rect b{(W - w) / 2, 220, w, 280};
    g_.round(b, 10, l_.box);
    g_.fit(back ? tr("Backing up...") : tr("Restoring..."), b.x + w / 2, b.y + 48, 26, l_.text, Align::Center, w - 60);
    g_.text(v.current, b.x + w / 2, b.y + 92, 20, l_.dim, Align::Center, w - 90);
    const Rect bar{b.x + 50, b.y + 126, w - 100, 10};
    g_.round(bar, 5, l_.bar);
    const float part = v.all ? float(double(v.done) / double(v.all)) : 0, f = v.of ? (float(v.at ? v.at - 1 : 0) + std::min(1.f, part)) / float(v.of) : 0;
    if (f > 0) g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, f)), bar.h}, 5, l_.accent);
    if (v.of > 1) g_.fit(trf("{} of {}", v.at, v.of), b.x + w / 2, b.y + 162, 18, l_.dim, Align::Center);
    if (back) {
        std::vector<Button> cancel(1);
        cancel[0].text = tr("Cancel");
        if (buttonRow(b, cancel, 0, true) >= 0 || hit(plat::B)) c_.saves.cancel();
    } else {
        g_.icon("triangle-alert", b.x + 172, b.y + b.h - 38, 22, l_.warn);
        g_.fit(tr("Don't turn the console off now"), b.x + 192, b.y + b.h - 38, 20, l_.warn, Align::Left, b.w - 212);
    }
}

Rect Screens::linkFrame(const std::string& title, float h) {
    const float w = 860;
    const Rect b{(W - w) / 2, (H - h) / 2, w, h};
    g_.round(b, 10, l_.box);
    g_.fit(title, b.x + w / 2, b.y + 48, 26, l_.text, Align::Center, w - 80);
    return b;
}

// Numbered steps, one under the other.
void Screens::stepRows(Rect r, const std::vector<std::string>& steps, Color back) {
    for (size_t i = 0; i < steps.size(); i++) {
        const Rect q{r.x, r.y + float(i) * 72, r.w, 62};
        g_.round(q, 6, back);
        g_.round({q.x + 16, q.y + 14, 34, 34}, 17, l_.accent);
        g_.text(std::to_string(i + 1), q.x + 33, q.y + 31, 21, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}, Align::Center);
        g_.fit(steps[i], q.x + 68, q.y + 31, 20, l_.text, Align::Left, q.w - 84);
    }
}

void Screens::linkBox() {
    if (otherGame_) {
        const Rect b = linkFrame(tr("Start both consoles with the same game"), 530);
        auto with = [](const std::string& s) { return s == "the Album" ? tr("the Album") : "\"" + s + "\""; };
        g_.fit(trf("This console: NXDrop was opened with {}", with(c_.me.opened)), W / 2, b.y + 92, 19, l_.dim, Align::Center, b.w - 80);
        g_.fit(trf("The other console: with {}", with(otherGame_->there)), W / 2, b.y + 120, 19, l_.dim, Align::Center, b.w - 80);
        stepRows({b.x + 50, b.y + 152, b.w - 100, 0}, {tr("Close NXDrop on both consoles"), tr("Choose a game that both consoles have"), tr("On both: hold R and start that game, then open NXDrop")}, l_.back);
        g_.fit(trf("No game in common? Use the connection \"{}\" on both.", tr("Same Wi-Fi")), W / 2, b.y + 388, 18, l_.dim, Align::Center, b.w - 80);
        std::vector<Button> one(1);
        one[0].text = tr("OK");
        if (buttonRow(b, one, 0, true) >= 0 || hit(plat::B)) otherGame_.reset();
        return;
    }
    const SaveLink::View v = c_.link.view();
    if (int(v.step) != linkStep_) {                                      // a new step: nothing chosen yet
        linkStep_ = int(v.step);
        linkCur_ = 0;
        linkScroll_ = 0;
        linkFocus_ = v.step == SaveLink::Choosing || v.step == SaveLink::AskSend ? 1 : 0;
        qSince_ = t_;
        if (v.step == SaveLink::Choosing) {
            offerMarks_.assign(v.offers.size(), true);
            // 0: everybody keeps their own, by name. That works only if all of them are here, too.
            const auto users = c_.saves.users();
            linkNames_ = !users.empty();
            for (const auto& o : v.offers) if (o.key.type == kAccountSave && std::none_of(users.begin(), users.end(), [&](const User& u) { return u.name == o.user; })) linkNames_ = false;
            linkUser_ = linkNames_ ? 0 : 1;
        }
    }
    if ((v.step == SaveLink::AskSend || v.step == SaveLink::Choosing) && t_ - qSince_ < 0.6) { now_ = 0; tap_ = false; }
    auto button = [&](Rect b, const std::string& text) { std::vector<Button> one(1); one[0].text = text; return buttonRow(b, one, 0, true) >= 0 || hit(plat::B); };
    auto dots = [&](float x, float y) { for (int i = 0; i < 3; i++) g_.round({x - 26 + float(i) * 20, y - 6, 12, 12}, 6, l_.accent.fade(0.25f + 0.75f * std::max(0.f, float(std::sin(t_ * 5 - i * 0.9))))); };
    const std::string how = v.direct ? tr("Local Wireless") : tr("Same Wi-Fi");
    const float mid = W / 2;

    switch (v.step) {
        case SaveLink::Off: return;
        case SaveLink::Waiting: {
            const Rect b = linkFrame(tr("Waiting for the other console"), 470);
            dots(mid, b.y + 92);
            g_.fit(trn("{} save ready to send|{} saves ready to send", v.of) + ", " + how, mid, b.y + 126, 19, l_.dim, Align::Center, b.w - 80);
            // The same game on both is needed only if this console couldn't get around that rule.
            const std::string open = !v.direct ? tr("Open NXDrop there. Both consoles use the same Wi-Fi") : v.anyGame ? tr("Open NXDrop on the other console") : c_.me.opened == "the Album" ? tr("Open NXDrop there, also through the Album") : trf("Open NXDrop there with the same game: hold R and start {}", c_.me.opened);
            stepRows({b.x + 50, b.y + 156, b.w - 100, 0}, {open, trf("Choose \"{}\", then \"{}\"", tr("Game Saves"), tr("Send or Receive")), trf("Choose \"{}\". Connection: {}", tr("Receive Saves"), how)}, l_.back);
            if (button(b, tr("Cancel"))) c_.link.stop();
            return;
        }
        case SaveLink::AskSend: {
            const Rect b = linkFrame(trn("Send {} save to \"{}\"?|Send {} saves to \"{}\"?", v.of, v.other), 330);
            g_.text(std::to_string(v.code), mid, b.y + 140, 64, l_.accent, Align::Center);
            g_.fit(tr("The other console must show the same number."), mid, b.y + 204, 20, l_.dim, Align::Center, b.w - 80);
            std::vector<Button> two(2);
            two[0].text = tr("Don't Send");
            two[1].text = tr("Send");
            if (hit(plat::Left)) linkFocus_ = 0;
            if (hit(plat::Right)) linkFocus_ = 1;
            int i = buttonRow(b, two, linkFocus_, true);
            if (i < 0 && hit(plat::B)) i = 0;
            if (i >= 0) c_.link.answer(i == 1);
            return;
        }
        case SaveLink::Looking: {
            const Rect b = linkFrame(tr("Which console sends the saves?"), 470);
            const int n = int(v.peers.size());
            linkCur_ = std::clamp(linkCur_, 0, std::max(0, n - 1));
            if (hit(plat::Up)) linkCur_ = std::max(0, linkCur_ - 1);
            if (hit(plat::Down)) linkCur_ = std::min(std::max(0, n - 1), linkCur_ + 1);
            int pick = hit(plat::A) && n ? linkCur_ : -1;
            if (hit(plat::A)) now_ &= ~u32(plat::A);
            if (!n) {
                dots(mid, b.y + 150);
                g_.fit(tr("Looking for consoles nearby..."), mid, b.y + 194, 22, l_.text, Align::Center, b.w - 80);
                g_.paragraph(trf("On the other console: \"{}\", \"{}\", then send.", tr("Game Saves"), tr("Send or Receive")) + "\n" + trf("Connection on both: {}", how), b.x + 60, b.y + 232, b.w - 120, 19, 30, l_.dim, Align::Center);
            }
            for (int i = 0; i < std::min(n, 4); i++) {
                const int k = i + std::max(0, linkCur_ - 3);
                const Rect q{b.x + 50, b.y + 84 + float(i) * 74, b.w - 100, 66};
                g_.round(q, 6, l_.back);
                g_.icon("gamepad-2", q.x + 36, q.y + 33, 30, l_.accent);
                g_.text(v.peers[size_t(k)].beacon.name, q.x + 72, q.y + 33, 22, l_.text, Align::Left, q.w - 220);
                g_.text(saveCount(v.peers[size_t(k)].beacon.saves), q.x + q.w - 20, q.y + 33, 19, l_.dim, Align::Right);
                if (k == linkCur_) focusRing(q, 6);
                if (tapped(q)) pick = k;
            }
            if (pick >= 0) c_.link.pick(v.peers[size_t(pick)].key);
            else {
                std::vector<Button> one(1);
                one[0].text = tr("Cancel");
                if (buttonRow(b, one, -1, true) >= 0 || hit(plat::B)) c_.link.stop();
            }
            return;
        }
        case SaveLink::Joining: {
            const Rect b = linkFrame(v.code ? trf("Waiting for a yes on \"{}\"", v.other) : trf("Connecting to \"{}\"", v.other), 330);
            if (v.code) {
                g_.text(std::to_string(v.code), mid, b.y + 140, 64, l_.accent, Align::Center);
                g_.fit(tr("The other console must show the same number."), mid, b.y + 204, 20, l_.dim, Align::Center, b.w - 80);
            } else dots(mid, b.y + 140);
            if (button(b, tr("Cancel"))) c_.link.stop();
            return;
        }
        case SaveLink::Choosing: {
            const Rect b = linkFrame(trf("Which saves do you want from \"{}\"?", v.other), 610);
            const auto users = c_.saves.users();
            const int n = int(v.offers.size());
            offerMarks_.resize(size_t(n), true);
            const size_t first = linkNames_ ? 0 : 1, choices = users.size() + 1 - first;
            auto next = [&] { linkUser_ = linkUser_ + 1 > users.size() ? first : linkUser_ + 1; };
            if (choices > 1 && hit(plat::X)) next();
            if (linkUser_ > users.size()) linkUser_ = first;
            auto goesTo = [&](const SaveLink::Offer& o) {
                SaveKey k = o.key;
                if (k.type == kDeviceSave) { k.user = {}; return k; }
                k.user = linkUser_ && !users.empty() ? users[linkUser_ - 1].id : Uid{};
                if (!linkUser_) for (const User& u : users) if (u.name == o.user) { k.user = u.id; break; }
                return k;
            };
            // Two saves of one game for the same user: only one of them can be chosen.
            auto alone = [&](int i) { for (int k = 0; k < n; k++) if (k != i && offerMarks_[size_t(k)] && goesTo(v.offers[size_t(k)]) == goesTo(v.offers[size_t(i)])) offerMarks_[size_t(k)] = false; };
            for (int i = 0; i < n; i++) if (offerMarks_[size_t(i)]) alone(i);
            const size_t count = size_t(std::count(offerMarks_.begin(), offerMarks_.end(), true));
            const Rect whoBox{b.x + 40, b.y + 76, b.w - 80, 46};
            g_.round(whoBox, 6, l_.back);
            g_.icon("user-round", whoBox.x + 24, whoBox.y + 23, 22, l_.accent);
            g_.fit(users.empty() ? tr("There is no user on this console") : linkUser_ ? trf("For {}", users[linkUser_ - 1].name) : tr("Everybody keeps their own"), whoBox.x + 46, whoBox.y + 23, 20, l_.text, Align::Left, whoBox.w - 220);
            if (choices > 1) { g_.text("X: " + tr("Change"), whoBox.x + whoBox.w - 16, whoBox.y + 23, 18, l_.dim, Align::Right); if (tapped(whoBox)) next(); }
            const Rect list{b.x + 40, b.y + 130, b.w - 80, b.h - 130 - 80};
            const float row = 62;
            const bool foot = linkFocus_ != 0;                           // the buttons below have the focus
            if (foot) {
                if (hit(plat::Up)) { linkFocus_ = 0; linkCur_ = n - 1; now_ = 0; }
                else if (hit(plat::Left)) linkFocus_ = 2;
                else if (hit(plat::Right)) linkFocus_ = 1;
            } else {
                if (hit(plat::Up)) linkCur_ = std::max(0, linkCur_ - 1);
                if (hit(plat::Down)) { if (linkCur_ + 1 < n) linkCur_++; else linkFocus_ = 1; }
                if (hit(plat::A) && n) { const bool on = offerMarks_[size_t(linkCur_)]; if (!on) alone(linkCur_); offerMarks_[size_t(linkCur_)] = !on; now_ = 0; }
            }
            if (hit(plat::Y)) offerMarks_.assign(size_t(n), count != size_t(n));
            if (!linkFocus_ && n) linkScroll_ = std::clamp(linkScroll_, std::max(0.f, row * float(linkCur_ + 1) - list.h), row * float(linkCur_));
            dragList(list, linkScroll_, row * float(n));
            const Rect clip{list.x - 8, list.y - 2, list.w + 16, list.h + 4};
            g_.clip(&clip);
            for (int i = 0; i < n; i++) {
                const Rect q{list.x, list.y + row * float(i) - linkScroll_, list.w, row};
                if (q.y + q.h < list.y || q.y > list.y + list.h) continue;
                const auto& o = v.offers[size_t(i)];
                const bool on = offerMarks_[size_t(i)];
                const Rect tick{q.x + 14, q.y + 17, 28, 28};
                if (on) { g_.round(tick, 5, l_.accent); g_.icon("check", tick.x + 14, tick.y + 14, 21, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}); }
                else g_.ring(tick, 5, 2, l_.dim);
                const SaveKey mine = goesTo(o);
                const bool there = c_.saves.find(mine, nullptr);
                const std::string whose = !o.key.user ? tr("All users") : !linkUser_ || c_.saves.userName(mine.user) == o.user ? who(o.user) : trf("From {} for {}", who(o.user), who(c_.saves.userName(mine.user)));
                g_.text(o.game, q.x + 58, q.y + 21, 20, l_.text, Align::Left, q.w - 76);
                g_.fit(whose + ", " + sizeText(o.bytes) + ". " + (there ? tr("Yours is backed up first") : tr("New on this console")), q.x + 58, q.y + 44, 16, l_.dim, Align::Left, q.w - 76);
                g_.rect({q.x + 58, q.y + q.h - 1, q.w - 58, 1}, l_.line.fade(0.7f));
                if (!linkFocus_ && i == linkCur_) focusRing({q.x + 4, q.y + 4, q.w - 8, q.h - 9});
                if (tap_ && list.has(tapX_, tapY_) && tapped(q)) { if (!on) alone(i); offerMarks_[size_t(i)] = !on; }
            }
            g_.clip(nullptr);
            scrollbar(list, linkScroll_, row * float(n));
            std::vector<Button> two(2);
            two[0].text = tr("Cancel");
            two[1].text = trn("Receive {} Save|Receive {} Saves", count);
            int i = buttonRow(b, two, linkFocus_ == 0 ? -1 : linkFocus_ == 2 ? 0 : 1, true);
            if (i < 0 && hit(plat::B)) i = 0;
            if (i == 0) c_.link.stop();
            if (i == 1 && count && !(users.empty() && std::any_of(v.offers.begin(), v.offers.end(), [](const auto& o) { return o.key.type == kAccountSave; }))) {
                std::vector<Uid> to;
                for (const auto& o : v.offers) to.push_back(goesTo(o).user);
                c_.link.choose(offerMarks_, to);
            }
            return;
        }
        case SaveLink::Moving: {
            const Rect b = linkFrame(v.sending ? trf("Sending to \"{}\"", v.other) : trf("Receiving from \"{}\"", v.other), 290);
            g_.fit(trText(v.current), mid, b.y + 96, 20, l_.dim, Align::Center, b.w - 90);
            const Rect bar{b.x + 60, b.y + 130, b.w - 120, 10};
            g_.round(bar, 5, l_.bar);
            const float part = v.all ? float(double(v.done) / double(v.all)) : 0, f = v.of && v.at ? (float(v.at - 1) + std::min(1.f, part)) / float(v.of) : 0;
            if (f > 0) g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, f)), bar.h}, 5, l_.accent);
            if (v.at) g_.fit(trf("{} of {}", v.at, v.of), mid, b.y + 166, 18, l_.dim, Align::Center);
            if (button(b, tr("Stop"))) {
                Dialog d;
                d.title = tr("Stop now?");
                d.text = tr("Saves that have arrived already stay.");
                d.buttons = {{tr("Go On"), [] {}}, {tr("Stop"), [this] { c_.link.stop(); c_.saves.reload(); }, true}};
                dialogs_.push_back(std::move(d));
            }
            return;
        }
        case SaveLink::Ended: {
            if (v.otherGame) {
                otherGame_ = std::make_unique<OtherGame>(OtherGame{v.sending, v.otherOpened});
                c_.link.stop();
                return;
            }
            const size_t good = size_t(std::count_if(v.results.begin(), v.results.end(), [](const auto& r) { return r.ok; }));
            std::string t = v.failed ? trText(v.why) : "";
            if (good) t += (t.empty() ? "" : "\n") + (v.sending ? trn("{} save sent|{} saves sent", good) : trn("{} save received|{} saves received", good));
            size_t bad = 0;
            for (const auto& r : v.results) if (!r.ok && bad++ < 3) t += (t.empty() ? "" : "\n") + r.name + ": " + trText(r.note);
            if (bad > 3) t += "\n" + trf("and {} more", bad - 3);
            if (t.empty()) t = tr("No saves were chosen.");
            c_.link.stop();
            message(v.failed || bad ? tr("Not everything worked") : v.sending ? tr("Sent") : tr("Received"), t);
            return;
        }
    }
}

}  // namespace nxd
