// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/drives.hpp"
#include "core/log.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>
#include <switch.h>
#include <usbhsfs.h>

namespace nxd {

namespace {
const char* formatName(u8 t) {
    switch (t) {
        case UsbHsFsDeviceFileSystemType_FAT12: return "FAT12";
        case UsbHsFsDeviceFileSystemType_FAT16: return "FAT16";
        case UsbHsFsDeviceFileSystemType_FAT32: return "FAT32";
        case UsbHsFsDeviceFileSystemType_exFAT: return "exFAT";
        case UsbHsFsDeviceFileSystemType_NTFS: return "NTFS";
        case UsbHsFsDeviceFileSystemType_EXT2: return "EXT2";
        case UsbHsFsDeviceFileSystemType_EXT3: return "EXT3";
        case UsbHsFsDeviceFileSystemType_EXT4: return "EXT4";
        default: return "?";
    }
}
std::string keyOf(const UsbHsFsDevice& d) { return std::to_string(d.usb_if_id) + "/" + std::to_string(d.lun) + "/" + std::to_string(d.fs_idx) + "/" + d.name; }
// What the maker wrote into it, without the spaces and signs that are often there, too.
std::string nameOf(const UsbHsFsDevice& d) {
    std::string n = d.product_name;
    if (const std::string m = d.manufacturer; !m.empty() && m.size() + n.size() < 28 && !n.starts_with(m) && m != "USB" && m != "Generic") n = m + " " + n;
    std::string o;
    for (const char c : n) if (u8(c) >= 32 && c != '/' && c != '\\' && c != ':' && !(c == ' ' && (o.empty() || o.back() == ' '))) o += c;
    while (!o.empty() && o.back() == ' ') o.pop_back();
    if (o.size() > 40) o.resize(40);
    while (!o.empty() && (u8(o.back()) & 0xC0) == 0x80) o.pop_back();              // not in the middle of a letter
    if (!o.empty() && u8(o.back()) >= 0xC0) o.pop_back();
    return o;
}
}

struct DriveWatch::Impl {
    Volumes& v;
    std::vector<UsbHsFsDevice> now;
    std::mutex m;
    UEvent stop;
    std::atomic<bool> stopping{false};
    std::thread th;
    explicit Impl(Volumes& x) : v(x) {}

    void look() {
        std::vector<UsbHsFsDevice> d(usbHsFsGetMountedDeviceCount() + 4);
        d.resize(usbHsFsListMountedDevices(d.data(), u32(d.size())));
        std::vector<UsbHsFsDevice> old;
        { std::lock_guard g(m); old = now; now = d; }
        auto in = [](const std::vector<UsbHsFsDevice>& l, const UsbHsFsDevice& x) { return std::any_of(l.begin(), l.end(), [&](const UsbHsFsDevice& y) { return keyOf(x) == keyOf(y); }); };
        for (const UsbHsFsDevice& x : old) if (!in(d, x)) v.unplug(keyOf(x));
        for (const UsbHsFsDevice& x : d) {
            if (in(old, x)) continue;
            Volume n;
            n.key = keyOf(x);
            n.disk = std::to_string(x.usb_if_id);
            n.name = nameOf(x);
            n.format = formatName(x.fs_type);
            n.readOnly = x.write_protect || (x.flags & UsbHsFsMountFlags_ReadOnly);
            const bool fat = x.fs_type >= UsbHsFsDeviceFileSystemType_FAT12 && x.fs_type <= UsbHsFsDeviceFileSystemType_FAT32;
            n.fs = std::make_shared<PosixFs>(x.name, fat, n.readOnly, x.capacity);
            logLine("drive: %04x:%04x, %llu MB", x.vid, x.pid, (unsigned long long)(x.capacity >> 20));
            v.plug(std::move(n));
        }
        if (old.empty() && d.empty()) logLine("drive: something happened at the USB port, but nothing there can be read");
    }

    bool eject(const Volume& x) {
        UsbHsFsDevice d;
        {
            std::lock_guard g(m);
            const auto i = std::find_if(now.begin(), now.end(), [&](const UsbHsFsDevice& y) { return keyOf(y) == x.key; });
            if (i == now.end()) return true;                                       // gone already
            d = *i;
        }
        const bool ok = usbHsFsUnmountDevice(&d, false);
        logLine("drive: %s ejected, %d", x.path().c_str(), ok);
        if (ok) look();
        return ok;
    }

    void run() {
        threadSetup("drives");
        // Not "update access times": reading would write to the drive. A Windows that is only asleep on an NTFS drive stays as it is.
        usbHsFsSetFileSystemMountFlags(UsbHsFsMountFlags_ShowHiddenFiles | UsbHsFsMountFlags_ReplayJournal | UsbHsFsMountFlags_IgnoreFileReadOnlyAttribute);
        Result rc = usbHsFsInitialize(0);
        if (R_FAILED(rc)) logLine("drive: USB drives can't be used, %x", rc);      // another program holds the port
        while (R_FAILED(rc) && !stopping) {
            waitSingle(waiterForUEvent(&stop), 5'000'000'000);
            if (!stopping) rc = usbHsFsInitialize(0);
        }
        if (R_FAILED(rc)) return;
        logLine("drive: ready for USB drives");
        UEvent* const change = usbHsFsGetStatusChangeUserEvent();
        while (!stopping) {
            s32 i = -1;
            if (R_SUCCEEDED(waitMulti(&i, -1, waiterForUEvent(change), waiterForUEvent(&stop))) && i == 0) look();
        }
        for (const Volume& x : v.all()) v.unplug(x.key);
        usbHsFsExit();                                                             // writes what is still waiting, and stops the drives
    }
};

DriveWatch::DriveWatch(Volumes& v) : i_(std::make_unique<Impl>(v)) {
#ifndef NXD_EMULATOR
    ueventCreate(&i_->stop, false);
    v.eject = [p = i_.get()](const Volume& x) { return p->eject(x); };
    i_->th = std::thread([p = i_.get()] { p->run(); });
#endif
}
DriveWatch::~DriveWatch() {
#ifndef NXD_EMULATOR
    i_->stopping = true;
    ueventSignal(&i_->stop);
    i_->th.join();
    i_->v.eject = nullptr;
#endif
}

}  // namespace nxd
