// NXDrop: the page "Back Up Games": an NSP or XCI file from a game on this console or on the game card in it.
// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cmath>

namespace nxd {

namespace {
constexpr float W = 1280, H = 720, kGameRow = 76;
}

void Screens::gamesPage(Rect r, bool active) {
    if (const u32 g = c_.packer.generation(); g != gamesSeen_) {
        gamesSeen_ = g;
        const u64 at = gameCur_ < int(games_.size()) ? games_[size_t(gameCur_)].id : 0;
        games_ = c_.packer.games();
        for (size_t i = 0; i < games_.size(); i++) if (at && games_[i].id == at) gameCur_ = int(i);
        std::erase_if(gameIcons_, [](const auto& x) { return !x.second.first; });          // perhaps there is a picture now
    }
    // A card that is put in or taken out shows up by itself, once the console has read it.
    if (t_ - cardAt_ > 1) {
        cardAt_ = t_;
        if (const u32 now = plat::gameCard(); now != cardSeen_) { cardSeen_ = now; cardNew_ = t_ + 1.5; }
    }
    if (cardNew_ > 0 && t_ > cardNew_ && !c_.packer.loading()) { cardNew_ = 0; c_.packer.reload(); }
    const int n = int(games_.size());
    const bool loading = c_.packer.loading();
    gameCur_ = std::clamp(gameCur_, 0, std::max(0, n - 1));
    g_.icon("archive", r.x + 14, r.y + 14, 24, l_.dim);
    const float right = n ? g_.fit(trn("{} game|{} games", size_t(n)), r.x + r.w - 2, r.y + 14, 19, l_.dim, Align::Right, 150) : 0;
    g_.fit(tr("Private backups of games you own, as NSP or XCI"), r.x + 36, r.y + 14, 20, l_.dim, Align::Left, r.w - 56 - right);
    g_.rect({r.x, r.y + 34, r.w, 1}, l_.line);
    const Rect list{r.x, r.y + 40, r.w, r.h - 36};
    int press = -1;
    if (active) {
        const int page = int(list.h / kGameRow);
        if (hit(plat::Up)) gameCur_ = std::max(0, gameCur_ - 1);
        else if (hit(plat::Down)) gameCur_ = std::min(std::max(0, n - 1), gameCur_ + 1);
        else if (hit(plat::L)) gameCur_ = std::max(0, gameCur_ - page);
        else if (hit(plat::R)) gameCur_ = std::min(std::max(0, n - 1), gameCur_ + page);
        else if (hit(plat::B) || hit(plat::Left)) inside_ = false;
        else if (hit(plat::X)) c_.packer.reload();
        if (now_) gameScroll_ = std::clamp(gameScroll_, std::max(0.f, kGameRow * float(gameCur_ + 1) - list.h + 8), kGameRow * float(gameCur_));
        if (hit(plat::A) && n) press = gameCur_;
        if (n) hint("A", tr("Choose"), plat::A);
        hint("B", tr("Back"), plat::B);
        hint("X", tr("Look Again"), plat::X);
    }
    dragList(list, gameScroll_, kGameRow * float(n) + 8);
    if (!n) {
        const std::string why = c_.packer.listError();
        g_.icon(why.empty() ? "gamepad-2" : "triangle-alert", r.x + r.w / 2, list.y + 170, 64, l_.dim.fade(0.6f));
        g_.fit(loading ? tr("Looking for games...") : why.empty() ? tr("No games here yet") : trText(why), r.x + r.w / 2, list.y + 230, 22, l_.dim, Align::Center, r.w - 20);
        if (!loading && why.empty()) g_.fit(tr("Put in a game card, or install a game"), r.x + r.w / 2, list.y + 262, 18, l_.dim, Align::Center, r.w - 20);
    }
    const Rect clip{list.x - 14, list.y - 3, list.w + 28, list.h + 6};
    g_.clip(&clip);
    for (int i = std::max(0, int(gameScroll_ / kGameRow)); i < n; i++) {
        const Rect q{list.x, list.y + 2 + kGameRow * float(i) - gameScroll_, list.w, kGameRow};
        if (q.y > list.y + list.h) break;
        const Game& x = games_[size_t(i)];
        const float m = q.y + kGameRow / 2;
        const Rect pic{q.x + 12, m - 28, 56, 56};
        if (SDL_Texture* t = gameIcon(x.id)) g_.image(t, pic);
        else { g_.round(pic, 4, l_.bar); g_.icon("gamepad-2", pic.x + 28, m, 30, l_.dim); }
        const bool slot = !x.game.empty() && x.game[0].onCard;
        std::string what = x.game.empty() ? "" : slot ? tr("On the game card") : tr("Game");
        auto add = [&](const std::string& s) { what += (what.empty() ? "" : ", ") + s; };
        if (!x.update.empty()) add(tr("Update"));
        if (!x.addons.empty()) add(trn("{} add-on|{} add-ons", x.addons.size()));
        const float w = g_.text(sizeText(x.size()), q.x + q.w - 14, m + 14, 17, l_.dim, Align::Right);
        g_.text(x.name, q.x + 86, m - 13, 21, l_.text, Align::Left, q.w - 104);
        g_.fit(what, q.x + 86, m + 14, 17, slot ? l_.accent : l_.dim, Align::Left, q.w - 120 - w);
        g_.rect({q.x + 86, q.y + q.h - 1, q.w - 86, 1}, l_.line.fade(0.7f));
        if (active && i == gameCur_) focusRing({q.x + 4, q.y + 4, q.w - 8, q.h - 9});
    }
    g_.clip(nullptr);
    scrollbar({list.x, list.y + 4, list.w, list.h - 8}, gameScroll_, kGameRow * float(n) + 8);
    if (tap_ && list.has(tapX_, tapY_)) {
        const int i = int((tapY_ - list.y - 2 + gameScroll_) / kGameRow);
        if (i >= 0 && i < n) { press = gameCur_ = i; inside_ = true; }
    }
    if (press >= 0) askBackup(games_[size_t(press)].id);
}

// Before the first backup everybody has to agree to this. Afterwards it stands in every box, in short.
void Screens::askBackup(u64 game) {
    auto go = [this, game] { wanted_ = {}; packFocus_ = -1; c_.packer.look(game); };
    if (c_.settings.ownBackups) return go();
    Dialog d;
    d.title = tr("Your own games only. Never share.");
    d.text = tr("Back up only games that you bought legally yourself: your own game cards and your own purchases.\nThe backup is for you alone. Never share it. Don't upload it, send it, sell it or give it to anyone, not even once.\nPassing on copies of games is against the law, and NXDrop is not made for it.");
    d.firm = noPiracy();
    d.buttons = {{tr("Cancel"), [] {}}, {tr("I Agree"), [this, go] { c_.settings.ownBackups = true; c_.settings.save(c_.fs); go(); }}};
    dialogs_.push_back(std::move(d));
}

// What shall go into the file? Everything that can is ticked from the start.
void Screens::packChoice(const Packer::View& v) {
    struct Row { std::string text, more, value; bool* on; bool can; };
    std::vector<Row> rows;
    auto add = [&](const Packer::Group& g, std::string text, bool* on) {
        std::string more = g.locked ? g.open() ? trf("{} left out: {}", g.locked, trText(g.why)) : trText(g.why) : g.onCard ? tr("On the game card") : "";
        if (!g.open()) *on = false;
        rows.push_back({std::move(text), std::move(more), g.open() ? sizeText(g.size) : "", on, g.open()});
    };
    if (v.parts.count) add(v.parts, tr("Game"), &wanted_.game);
    else { wanted_.game = false; rows.push_back({tr("Game"), tr("Not here. If you have its game card, put it in"), "", &wanted_.game, false}); }
    if (v.update.count) add(v.update, tr("Update") + (v.game.version.empty() ? "" : " " + v.game.version), &wanted_.update);
    if (v.addons.count) add(v.addons, trn("{} add-on (DLC)|{} add-ons (DLC)", size_t(v.addons.count)), &wanted_.addons);
    const bool onlyCard = Packer::onlyCard(v, wanted_), card = onlyCard || wanted_.card;
    const bool any = (wanted_.game && v.parts.open()) || (wanted_.update && v.update.open()) || (wanted_.addons && v.addons.open());
    Volume drive;
    if (!driveAt(wanted_.place, &drive)) wanted_.place.clear();                 // pulled out in the meantime
    const bool places = !drives_.empty(), usb = !wanted_.place.empty();
    const int n = int(rows.size()), type = n, place = places ? n + 1 : -1, last = places ? n + 1 : n, no = last + 1, yes = last + 2;
    if (packFocus_ < 0) packFocus_ = yes;

    const int bits = wanted_.game | wanted_.update << 1 | wanted_.addons << 2 | card << 3;
    if (packSizeOf_ != std::pair{v.game.id, bits}) { Wanted w = wanted_; w.card = card; packSize_ = any ? c_.packer.fileSize(w) : 0; packSizeOf_ = {v.game.id, bits}; }
    const u64 free = usb ? drive.free : c_.sdFree.load();
    const bool known = usb ? drive.total != 0 : c_.sdTotal != 0, room = !known || packSize_ <= free, fits = packSize_ <= c_.packer.largest(wanted_.place) && !drive.readOnly;
    const std::string noFit = trText(errText(drive.readOnly ? Err::ReadOnly : Err::Fat32));

    int press = -1;
    if (hit(plat::Up)) packFocus_ = packFocus_ >= no ? last : std::max(0, packFocus_ - 1);
    else if (hit(plat::Down)) packFocus_ = packFocus_ >= last ? std::max(packFocus_, yes) : packFocus_ + 1;
    else if (hit(plat::Left) && packFocus_ == yes) packFocus_ = no;
    else if (hit(plat::Right) && packFocus_ == no) packFocus_ = yes;
    else if ((hit(plat::Left) || hit(plat::Right)) && (packFocus_ == type || packFocus_ == place)) press = packFocus_;
    if (hit(plat::A) && packFocus_ < no) press = packFocus_;

    const float w = 820, kLine = places ? 54 : 58, h = 76 + 88 + kLine * float(last + 1) + 34 + 56 + 30 + 72;
    const Rect b{(W - w) / 2, (H - h) / 2, w, h};
    g_.round(b, 10, l_.box);
    g_.fit(tr("Back up this game?"), b.x + w / 2, b.y + 40, 25, l_.text, Align::Center, w - 60);
    g_.rect({b.x + 30, b.y + 72, w - 60, 1}, l_.text.fade(0.18f));
    const Rect pic{b.x + 40, b.y + 86, 64, 64};
    if (SDL_Texture* t = gameIcon(v.game.id)) g_.image(t, pic);
    else { g_.round(pic, 4, l_.bar); g_.icon("gamepad-2", pic.x + 32, pic.y + 32, 34, l_.dim); }
    g_.text(v.game.name, b.x + 124, b.y + 106, 24, l_.text, Align::Left, w - 164);
    g_.fit(tr("Everything is in the backup. Untick what you don't want."), b.x + 124, b.y + 134, 18, l_.dim, Align::Left, w - 164);
    float y = b.y + 162;
    for (int i = 0; i <= last; i++) {
        const Rect q{b.x + 34, y, w - 68, kLine};
        const float m = y + kLine / 2;
        if (i < n) {
            const Row& x = rows[size_t(i)];
            const Rect box{q.x + 14, m - 14, 28, 28};
            if (!x.can) g_.icon("ban", box.x + 14, m, 24, l_.dim);
            else if (*x.on) { g_.round(box, 5, l_.accent); g_.icon("check", box.x + 14, m, 20, l_.dark ? Color{20, 20, 20} : Color{255, 255, 255}); }
            else g_.ring(box, 5, 2, l_.dim);
            const float right = x.value.empty() ? 0 : g_.text(x.value, q.x + q.w - 16, m, 20, l_.dim, Align::Right) + 16;
            g_.fit(x.text, q.x + 62, x.more.empty() ? m : m - 11, 22, x.can ? l_.text : l_.dim, Align::Left, q.w - 90 - right);
            if (!x.more.empty()) g_.fit(x.more, q.x + 62, m + 13, 16, x.can ? l_.dim : l_.warn, Align::Left, q.w - 90 - right);
        } else if (i == place) {
            g_.icon(usb ? "usb" : "hard-drive", q.x + 28, m, 26, l_.dim);
            const float half = (q.w - 62) * 0.45f;
            g_.fit(tr("Goes to"), q.x + 62, m, 22, l_.text, Align::Left, q.w - 90 - half);
            g_.fit(usb ? tr(drive.name.c_str()) : tr("SD Card"), q.x + q.w - 16, m, 22, l_.accent, Align::Right, half);
        } else {
            g_.rect({q.x + 6, q.y, q.w - 12, 1}, l_.text.fade(0.18f));
            g_.icon(card ? "save" : "package", q.x + 28, m, 26, l_.dim);
            const float half = (q.w - 62) * 0.3f;
            g_.fit(tr("File Type"), q.x + 62, m - 11, 22, l_.text, Align::Left, q.w - 90 - half);
            g_.fit(onlyCard ? tr("It comes from a game card, so it stays one") : card ? tr("A game card as a file") : tr("The usual kind for installing"), q.x + 62, m + 13, 16, l_.dim, Align::Left, q.w - 90 - half * 0.6f);
            g_.text(card ? "XCI" : "NSP", q.x + q.w - 16, m, 23, onlyCard ? l_.dim : l_.accent, Align::Right);
        }
        if (i == packFocus_) focusRing({q.x + 4, q.y + 5, q.w - 8, q.h - 10});
        if (tapped(q)) press = packFocus_ = i;
        y += kLine;
    }
    const std::string sum = !any ? tr("Nothing is ticked") : usb ? trf("Size: {}", sizeText(packSize_)) + (known ? ". " + trf("Free: {}", sizeText(free)) : "") : trf("Size: {}. Free on the SD Card: {}", sizeText(packSize_), sizeText(free));
    g_.fit(sum, b.x + w / 2, y + 26, 19, any && room ? l_.dim : l_.bad, Align::Center, w - 80);
    if (any && !fits) g_.fit(noFit, b.x + w / 2, y + 54, 17, l_.bad, Align::Center, w - 80);
    else if (any && !room) g_.fit(tr("Make room first: delete something, or leave something out"), b.x + w / 2, y + 54, 17, l_.bad, Align::Center, w - 80);
    else g_.fit(trf("Goes to {}", usb ? drive.name + "/NXDrop/Games" : Packer::dirOn("").substr(1)), b.x + w / 2, y + 54, 17, l_.dim, Align::Center, w - 80);
    g_.fit(tr("Only for yourself, from a game you own. Never share it."), b.x + w / 2, y + 84, 18, l_.warn, Align::Center, w - 80);

    std::vector<Button> two(2);
    two[0].text = tr("Cancel");
    two[1].text = tr("Back Up");
    const int i = buttonRow(b, two, packFocus_ - no, packFocus_ >= no || tap_);
    if (i == 0 || hit(plat::B)) { c_.packer.close(); return; }
    if (i == 1) {
        if (!any) message(tr("Nothing is ticked"), tr("Tick at least one line."));
        else if (!fits) message(tr("That won't fit on this drive"), noFit);
        else if (!room) message(tr("Not enough free space"), tr("Make room first: delete something, or leave something out"));
        else if (c_.installer.working()) message(tr("A title is being installed"), tr("Please wait until it is done."));
        else { Wanted want = wanted_; want.card = card; c_.packer.start(want); }
        return;
    }
    if (press >= 0 && press == place) {                                            // the next one: SD card, first drive, second drive, SD card
        size_t at = 0;
        for (size_t i = 0; i < drives_.size(); i++) if (drives_[i].path() == wanted_.place) at = i + 1;
        wanted_.place = at < drives_.size() ? drives_[at].path() : "";
    }
    else if (press == type) { if (!onlyCard) wanted_.card = !wanted_.card; }
    else if (press >= 0 && press < n && rows[size_t(press)].can) *rows[size_t(press)].on = !*rows[size_t(press)].on;
}

void Screens::packBox() {
    const Packer::View v = c_.packer.view();
    if (v.step == Packer::Choose) return packChoice(v);
    if (v.step == Packer::Done || v.step == Packer::Failed) {
        Dialog d;
        if (v.step == Packer::Done) {
            d.title = tr("The backup is ready");
            d.text = baseName(v.path) + "\n" + sizeText(v.total) + "\n" + (Volumes::slotOf(v.path) ? trf("It is on the USB drive in {}.", "NXDrop/Games") + "\n" + tr("Before you pull the drive out: Files, X, \"Eject\".") : trf("It is on the SD card in {}. Copy it to the PC with the cable or over Wi-Fi.", std::string(Packer::kDir + 1)));
            d.small = tr("It is for you alone. Never share it, with anyone.");
            d.buttons = {{tr("OK"), [] {}}, {tr("Show in Files"), [this, p = v.path] { go(Files); openFolder(parentPath(p), baseName(p)); inside_ = true; }}};
        } else {
            d.title = tr("This game can't be backed up");
            d.text = v.game.name + "\n" + (v.bound ? tr("It was bought for this console only. The console keeps the licence to itself, so a backup would work nowhere.") : trText(v.note));
            d.buttons = {{tr("OK"), [] {}}};
        }
        c_.packer.close();
        dialogs_.push_back(std::move(d));
        return;
    }
    const float w = 700;
    const Rect b{(W - w) / 2, 210, w, 300};
    g_.round(b, 10, l_.box);
    const bool look = v.step != Packer::Writing && v.step != Packer::Checking, check = v.step == Packer::Checking;
    g_.fit(look ? tr("Looking into the game...") : check ? tr("Checking the backup...") : tr("Backing up the game..."), b.x + w / 2, b.y + 48, 26, l_.text, Align::Center, w - 60);
    g_.text(v.game.name, b.x + w / 2, b.y + 92, 20, l_.dim, Align::Center, w - 90);
    const Rect bar{b.x + 50, b.y + 126, w - 100, 10};
    g_.round(bar, 5, l_.bar);
    if (look) {
        const float p = std::fmod(float(t_) * 0.8f, 1.4f) - 0.2f, x0 = std::clamp(p, 0.f, 1.f), x1 = std::clamp(p + 0.2f, 0.f, 1.f);
        if (x1 > x0) g_.round({bar.x + bar.w * x0, bar.y, bar.w * (x1 - x0), bar.h}, 5, l_.accent);
    } else {
        const float f = v.total ? float(double(v.done) / double(v.total)) : 0;
        if (f > 0) g_.round({bar.x, bar.y, std::max(10.f, bar.w * std::min(1.f, f)), bar.h}, 5, l_.accent);
        const double past = t_ - v.started, speed = past > 0 ? double(v.done) / past : 0;
        std::string s = trf("{} of {}", sizeText(v.done), sizeText(v.total));
        if (past > 3 && speed > 1000 && v.done < v.total) s += ", " + trf("{} left", timeText(double(v.total - v.done) / speed));
        g_.fit(s, b.x + w / 2, b.y + 162, 18, l_.dim, Align::Center, w - 80);
        if (check) g_.fit(tr("The backup is complete. This reads it once more."), b.x + w / 2, b.y + 194, 17, l_.dim, Align::Center, w - 80);
    }
    std::vector<Button> one(1);
    one[0].text = check ? tr("Skip") : tr("Cancel");
    if (buttonRow(b, one, 0, true) >= 0 || hit(plat::B)) { if (v.step == Packer::Looking) c_.packer.close(); else c_.packer.cancel(); }
}

}  // namespace nxd
