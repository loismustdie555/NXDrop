// NXDrop: the page "Wi-Fi Transfer".
// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cmath>

namespace nxd {

// A light card with the code, dark on white in both themes: cameras want it that way.
void Screens::codePicture(Rect r, const std::string& text) {
    if (text != qrText_) { qrText_ = text; qr_ = qrCode(text); }
    g_.round(r, 8, {255, 255, 255});
    const int n = int(qr_.size());
    if (!n) return;
    const float cell = std::floor((r.w - 8) / float(n + 6) * 2) / 2, side = cell * float(n), x0 = r.x + (r.w - side) / 2, y0 = r.y + (r.h - side) / 2;
    for (int y = 0; y < n; y++) for (int x = 0; x < n;) {
        int k = x;
        while (k < n && qr_[size_t(y)][size_t(k)]) k++;
        if (k > x) g_.rect({x0 + cell * float(x), y0 + cell * float(y), cell * float(k - x), cell}, {20, 20, 20});     // in one piece: no fine lines between the squares
        x = k + 1;
    }
}

void Screens::wifiPage(Rect r, bool active) {
    const WebServer::View v = c_.web.view();
    const Hub::View jobs = c_.hub.view(1);
    if (t_ - pageSince_ > 0.5 && c_.settings.wifi && !c_.web.running() && !linkOn()) c_.web.start();     // not while somebody only passes by
    if (t_ - nintendoAt_ > (c_.nintendo == WebHost::Blocked ? 60 : 8)) { nintendoAt_ = t_; c_.checkNintendo(); flight_ = c_.webHost.flightMode(); }
    const bool on = v.state == WebServer::On;

    const Rect top{r.x, r.y, r.w, 236};
    g_.round(top, 8, l_.field);
    if (on) {
        // The address comes first: it works with everything. The code is a shortcut for phones.
        const std::string plain = v.address.substr(7);
        const float x = top.x + 32, w = top.w - 268;
        g_.fit(tr("Open this address in your browser"), x, top.y + 46, 22, l_.text, Align::Left, w);
        g_.text(plain, x, top.y + 100, 44, l_.accent, Align::Left, w);
        g_.fit(tr("PC, phone or tablet, on the same Wi-Fi as this console."), x, top.y + 150, 18, l_.dim, Align::Left, w);
        if (!v.name.empty()) g_.fit(trf("Easier to remember, if your network allows it: {}", v.name), x, top.y + 190, 17, l_.dim, Align::Left, w);
        codePicture({top.x + top.w - 196, top.y + 20, 164, 164}, v.address + "/#k=" + v.code);
        g_.fit(tr("or scan with a phone"), top.x + top.w - 114, top.y + 206, 17, l_.dim, Align::Center, 200);
    } else {
        const bool off = !c_.settings.wifi, lost = !off && v.state == WebServer::NoNetwork, bad = v.state == WebServer::Failed && !off;
        g_.icon("wifi", top.x + top.w / 2, top.y + 58, 54, off || lost ? l_.dim : bad ? l_.bad : l_.accent);
        g_.fit(off ? tr("Wi-Fi Transfer is off") : bad ? tr("Wi-Fi can't be used right now") : lost ? (flight_ ? tr("Flight mode is on") : tr("This console isn't connected to Wi-Fi")) : tr("Starting..."), top.x + top.w / 2, top.y + 120, 27, bad ? l_.bad : l_.text, Align::Center, top.w - 60);
        g_.paragraph(off ? tr("Turn it on below to copy files without a cable.") : bad ? trText(v.why) : lost ? (c_.nintendo == WebHost::Open ? tr("Want Nintendo's servers blocked? Do that below first.") + "\n" + tr("Then, on the HOME Menu, open System Settings and Internet.") : tr("On the HOME Menu open System Settings, then Internet.") + "\n" + tr("NXDrop goes on by itself.")) : "", top.x + 50, top.y + 152, top.w - 100, 19, 29, l_.dim, Align::Center, 2);
    }

    // what is going on
    const Rect mid{r.x, top.y + top.h + 12, r.w, 74};
    g_.round(mid, 8, l_.field);
    if (!jobs.running.empty()) {
        const Job& j = jobs.running.back();
        const float f = j.total && j.totalKnown ? std::min(1.f, float(double(j.done) / double(j.total))) : 0;
        g_.icon(j.kind == JobKind::Install ? "package" : j.kind == JobKind::ToPC ? "upload" : "download", mid.x + 36, mid.y + 37, 28, l_.accent);
        std::string right = j.state == JobState::Finishing ? tr("Almost done") : trf("{} of {}", sizeText(j.done), sizeText(j.total));
        if (jobs.speed > 1000 && j.state != JobState::Finishing) right += ", " + sizeText(u64(jobs.speed)) + "/s";
        const float w = g_.fit(right, mid.x + mid.w - 20, mid.y + 25, 17, l_.dim, Align::Right, mid.w * 0.45f);
        g_.text(j.name, mid.x + 68, mid.y + 25, 20, l_.text, Align::Left, mid.w - 110 - w);
        const Rect bar{mid.x + 68, mid.y + 47, mid.w - 88, 8};
        g_.round(bar, 4, l_.bar);
        if (f > 0) g_.round({bar.x, bar.y, std::max(8.f, bar.w * f), bar.h}, 4, l_.accent);
    } else {
        const bool some = !v.devices.empty();
        g_.icon(some ? "circle-check" : "smartphone", mid.x + 36, mid.y + 37, 28, some ? l_.good : l_.dim);
        std::string t = some ? v.devices.size() > 1 ? trf("Connected: {} and {} more", trText(v.devices[0].name), v.devices.size() - 1) : trf("Connected: {}", trText(v.devices[0].name)) : tr("No device is connected");
        g_.fit(t, mid.x + 68, mid.y + 25, 20, some ? l_.text : l_.dim, Align::Left, mid.w - 90);
        g_.fit(some ? tr("Files can be copied in both directions now.") : tr("A new device gets in only with the code or after your yes."), mid.x + 68, mid.y + 51, 17, l_.dim, Align::Left, mid.w - 90);
    }

    // the three things to choose
    const size_t known = c_.web.remembered();
    const int n = c_.nintendo;
    struct Row { const char* icon; std::string name, value; Color color; };
    const Row rows[3] = {
        {"wifi", tr("Wi-Fi Transfer"), c_.settings.wifi ? tr("On") : tr("Off"), c_.settings.wifi ? l_.accent : l_.dim},
        {n == WebHost::Blocked ? "shield-check" : "shield-alert", tr("Nintendo's Servers"), n == WebHost::Checking ? tr("Checking...") : n == WebHost::Blocked ? tr("Blocked") : n == WebHost::Outdated ? tr("Update Atmosphere") : tr("Not blocked"), n == WebHost::Blocked ? l_.good : n == WebHost::Checking ? l_.dim : l_.warn},
        {"smartphone", tr("Always Allowed"), known ? trn("{} device|{} devices", known) : tr("None"), known ? l_.accent : l_.dim},
    };
    if (active) {
        if (hit(plat::Up)) wifiCur_ = std::max(0, wifiCur_ - 1);
        if (hit(plat::Down)) wifiCur_ = std::min(2, wifiCur_ + 1);
        if (hit(plat::B) || hit(plat::Left)) inside_ = false;
        hint("A", wifiCur_ == 0 ? tr("Change") : tr("Open"), plat::A);
        hint("B", tr("Back"), plat::B);
    }
    int act = active && hit(plat::A) ? wifiCur_ : -1;
    for (int i = 0; i < 3; i++) {
        const Rect q{r.x, mid.y + mid.h + 16 + float(i) * 58, r.w, 58};
        if (tapped(q)) { act = wifiCur_ = i; inside_ = true; }
        g_.rect({q.x, q.y, q.w, 1}, l_.line);
        if (i == 2) g_.rect({q.x, q.y + q.h, q.w, 1}, l_.line);
        g_.icon(rows[i].icon, q.x + 30, q.y + 29, 26, i == 1 ? rows[i].color : l_.text);
        g_.fit(rows[i].name, q.x + 60, q.y + 29, 21, l_.text, Align::Left, q.w * 0.5f);
        g_.fit(rows[i].value, q.x + q.w - 18, q.y + 29, 20, rows[i].color, Align::Right, q.w * 0.38f);
        if (active && i == wifiCur_) focusRing({q.x + 5, q.y + 6, q.w - 10, q.h - 11}, 2);
    }
    if (act == 0) {
        c_.settings.wifi = !c_.settings.wifi;
        c_.settings.save(c_.fs);
        if (c_.settings.wifi) c_.web.start(); else if (c_.hub.busy() && v.active) {
            Dialog d;
            d.title = tr("Files are still being copied");
            d.text = tr("If you turn Wi-Fi transfer off now, the file that is being copied is lost.");
            d.buttons = {{tr("Keep It On"), [this] { c_.settings.wifi = true; c_.settings.save(c_.fs); }}, {tr("Turn Off"), [this] { c_.web.stop(); }, true}};
            dialogs_.push_back(std::move(d));
        } else c_.web.stop();
    }
    if (act == 1) nintendoBox();
    if (act == 2) {
        if (!known) { message(tr("No device is always allowed"), trf("When a phone or PC asks to get in, choose \"{}\". Then it isn't asked about again.", tr("Always Allow"))); return; }
        Dialog d;
        d.title = trn("Forget this device?|Forget these devices?", known);
        d.text = tr("NXDrop then asks again at the next connection.");
        d.buttons = {{tr("Cancel"), [] {}}, {tr("Forget"), [this] { c_.web.forgetDevices(); }, true}};
        dialogs_.push_back(std::move(d));
    }
}

void Screens::nintendoBox() {
    const int n = c_.nintendo;
    if (n == WebHost::Checking) return;
    if (n == WebHost::Blocked) {
        message(tr("Nintendo's servers are blocked"), tr("Programs on this console can't reach Nintendo: no eShop, no online play, no updates. This holds only while Atmosphere is running.") + "\n" + trf("To undo it, delete the lines that NXDrop added in the folder \"{}\" on the SD card.", "atmosphere/hosts"));
        return;
    }
    if (n == WebHost::Outdated) {
        message(tr("Update Atmosphere first"), trf("With this system version, Atmosphere blocks Nintendo's servers only from version {} on. Keep this console off Wi-Fi until then.", "1.12.1"));
        return;
    }
    Dialog d;
    d.title = tr("Block Nintendo's servers?");
    d.text = tr("NXDrop adds Nintendo's addresses to Atmosphere's block list on the SD card. The console then can't reach the eShop, online play or updates. You can undo this at any time.");
    d.buttons = {{tr("Cancel"), [] {}}, {tr("Block"), [this] { blocking_ = true; c_.checkNintendo(true); }}};
    d.focus = 1;
    dialogs_.push_back(std::move(d));
}

// Things about Wi-Fi that come up by themselves.
void Screens::wifiNews() {
    if (blocking_ && !c_.checking) {
        blocking_ = false;
        const std::string e = c_.blockError();
        if (!e.empty()) message(tr("Not blocked yet"), trText(e));
        else if (c_.nintendo == WebHost::Open) message(tr("Not blocked yet"), tr("Restart the console, then look here again."));
        else nintendoBox();
        return;
    }
    const WebServer::View v = c_.web.view();
    if (!v.ask.id || v.ask.id == askedFor_) return;
    askedFor_ = v.ask.id;
    Dialog d;
    d.title = trf("Let \"{}\" in?", trText(v.ask.name));
    d.text = trf("It shows the number {}.", v.ask.number) + "\n" + tr("It can then copy, change and delete files on the SD card, and copy your game saves.");
    d.tag = v.ask.id;
    d.since = t_;
    d.focus = 1;
    auto say = [this, id = v.ask.id](WebServer::Answer a) { return [this, id, a] { c_.web.answer(id, a); askedFor_ = 0; }; };
    d.buttons = {{tr("Don't Allow"), say(WebServer::No)}, {tr("Allow"), say(WebServer::Once)}, {tr("Always Allow"), say(WebServer::Always)}};
    dialogs_.push_back(std::move(d));
}

}  // namespace nxd
