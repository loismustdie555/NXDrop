// NXDrop: USB drives on the screens: what is there, choosing one, letting go of it.
// SPDX-License-Identifier: GPL-2.0-only
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/text.hpp"
#include <algorithm>

namespace nxd {

bool Screens::driveAt(const std::string& path, Volume* out) {
    const int s = Volumes::slotOf(path);
    for (const Volume& v : drives_) if (s && v.slot == s) { if (out) *out = v; return true; }
    return false;
}

std::string Screens::placeText(const std::string& path) {
    Volume v;
    if (Volumes::slotOf(path)) return (driveAt(path, &v) ? tr(v.name.c_str()) : tr("USB Drive")) + path.substr(6);
    return tr("SD Card") + (path == "/" ? "" : path);
}

void Screens::pickPlace(const std::string& title, std::function<void(std::string)> then) {
    if (drives_.empty()) return then("");
    auto m = std::make_unique<Menu>();
    m->title = title;
    m->items.push_back({"hard-drive", tr("SD Card") + (c_.sdTotal ? ", " + trf("{} free", sizeText(c_.sdFree)) : ""), [then] { then(""); }, false});
    for (const Volume& v : drives_) m->items.push_back({"usb", tr(v.name.c_str()) + (v.total ? ", " + trf("{} free", sizeText(v.free)) : ""), [this, then, v] {
        if (v.readOnly) return message(tr("That didn't work"), trText(errText(Err::ReadOnly)));
        then(v.path());
    }, false});
    menu_ = std::move(m);
}

// A drive that is plugged in says hello, as on a computer. One that was there from the start needs no words.
void Screens::driveNews() {
    Volumes::News n;
    while (c_.volumes.takeNews(&n)) {
        if (!n.came) {
            if (n.volume.disk == ejected_) { ejected_.clear(); message(tr("You can unplug the drive now"), tr(n.volume.name.c_str())); return; }
            continue;
        }
        if (t_ - firstAt_ < 6 || !driveAt(n.volume.path())) continue;
        const bool first = std::none_of(drives_.begin(), drives_.end(), [&](const Volume& v) { return v.disk == n.volume.disk && v.slot < n.volume.slot; });
        if (!first || (page_ == Files && dir_ == "/")) continue;                 // its second part, or it can be seen anyway
        Dialog d;
        d.title = tr("USB drive connected");
        d.text = tr(n.volume.name.c_str()) + ", " + n.volume.format + "\n" + tr("You find it at the top of \"Files\". Games and saves can be backed up to it, too.") + "\n" + tr("Before you pull the drive out: Files, X, \"Eject\".");
        d.buttons = {{tr("OK"), [] {}}, {tr("Show in Files"), [this, p = n.volume.path()] { go(Files); openFolder(p); inside_ = true; }}};
        d.focus = 1;
        d.since = t_;
        dialogs_.push_back(std::move(d));
        return;
    }
}

void Screens::eject(const Volume& v) {
    if (v.fs->life->open > 0 || c_.installer.working()) return message(tr("The drive is in use"), tr("Something is still being read or written. Wait until it is done."));
    if (!c_.volumes.eject || !c_.volumes.eject(v)) return message(tr("That didn't work"), trText(errText(Err::DriveIo)));
    ejected_ = v.disk;
}

void Screens::driveHelp() {
    Dialog d;
    d.title = tr("Use a USB Drive");
    d.text = tr("1. Plug the drive into the dock, or into the console's own port with a USB-C adapter (OTG).\n2. It shows up at the top of this list by itself.\n3. Open it with A. Install from it, or copy, move and back up in both directions.") + "\n" +
            tr("It must be formatted as exFAT, FAT32, NTFS or EXT. Large drives may need their own power.\nThe console's port takes the PC cable or the drive, one at a time. Wi-Fi works with both.");
    d.buttons = {{tr("OK"), [] {}}};
    d.steps = true;
    dialogs_.push_back(std::move(d));
}

}  // namespace nxd
