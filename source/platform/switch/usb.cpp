// NXDrop. The descriptors (how the console introduces itself to the PC) are the ones Atmosphere's haze has proven
// with Windows, macOS and Linux. New here: cancelling from the PC, and pulling the cable at any moment.
// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/usb.hpp"
#include "core/log.hpp"
#include <algorithm>
#include <cstring>

namespace nxd {

SwitchUsb::SwitchUsb(Hub& hub) : hub_(hub) {
    ueventCreate(&wake_, true);
    ueventCreate(&stop_, false);
}

SwitchUsb::~SwitchUsb() { exit(); }

bool SwitchUsb::pause(u64 ns) { return R_SUCCEEDED(waitSingle(waiterForUEvent(&stop_), ns)); }

Result SwitchUsb::init(const char* serial) {
#ifdef NXD_EMULATOR
    return MAKERESULT(140, 1);
#endif
    if (!stopFlag_) ueventClear(&stop_);                        // after restart()
    restart_ = false;
    Result rc = usbDsInitialize();
    if (R_FAILED(rc)) return rc;
    up_ = true;
    auto step = [&](Result r) { if (R_SUCCEEDED(rc)) rc = r; return R_SUCCEEDED(rc); };

    static const u16 english = 0x0409;
    u8 maker = 0, product = 0, number = 0, mtp = 0;
    step(usbDsAddUsbLanguageStringDescriptor(nullptr, &english, 1));
    step(usbDsAddUsbStringDescriptor(&maker, "Nintendo"));
    step(usbDsAddUsbStringDescriptor(&product, "Nintendo Switch"));
    step(usbDsAddUsbStringDescriptor(&number, serial));

    usb_device_descriptor dev = {};
    dev.bLength = USB_DT_DEVICE_SIZE;
    dev.bDescriptorType = USB_DT_DEVICE;
    dev.bcdUSB = 0x0200;
    dev.bMaxPacketSize0 = 0x40;
    dev.idVendor = 0x057e;
    dev.idProduct = 0x201d;
    dev.bcdDevice = 0x0100;
    dev.iManufacturer = maker;
    dev.iProduct = product;
    dev.iSerialNumber = number;
    dev.bNumConfigurations = 1;
    step(usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed_High, &dev));
    dev.bcdUSB = 0x0300;
    dev.bMaxPacketSize0 = 9;                                   // USB 3 counts in powers of two: 512
    step(usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed_Super, &dev));
    static const u8 bos[0x16] = {5, USB_DT_BOS, 0x16, 0, 2,
                                 7, USB_DT_DEVICE_CAPABILITY, 2, 2, 0, 0, 0,
                                 10, USB_DT_DEVICE_CAPABILITY, 3, 0, 0x0c, 0, 3, 0, 0, 0};
    step(usbDsSetBinaryObjectStore(bos, sizeof bos));

    if (step(usbDsRegisterInterface(&iface_))) {
        step(usbDsAddUsbStringDescriptor(&mtp, "MTP"));
        usb_interface_descriptor i = {};
        i.bLength = USB_DT_INTERFACE_SIZE;
        i.bDescriptorType = USB_DT_INTERFACE;
        i.bInterfaceNumber = iface_->interface_index;
        i.bNumEndpoints = 3;
        i.bInterfaceClass = 6;                                 // still image: this is what MTP hides behind
        i.bInterfaceSubClass = 1;
        i.bInterfaceProtocol = 1;
        i.iInterface = mtp;
        auto endpoint = [](u8 address, u8 kind, u16 packet, u8 interval) {
            usb_endpoint_descriptor e = {};
            e.bLength = USB_DT_ENDPOINT_SIZE;
            e.bDescriptorType = USB_DT_ENDPOINT;
            e.bEndpointAddress = address;
            e.bmAttributes = kind;
            e.wMaxPacketSize = packet;
            e.bInterval = interval;
            return e;
        };
        const u8 n = i.bInterfaceNumber;
        const u8 aIn = u8(USB_ENDPOINT_IN + n + 1), aOut = u8(USB_ENDPOINT_OUT + n + 1), aIntr = u8(USB_ENDPOINT_IN + n + 2);
        usb_ss_endpoint_companion_descriptor burst = {}, plain = {};
        burst.bLength = plain.bLength = sizeof burst;
        burst.bDescriptorType = plain.bDescriptorType = USB_DT_SS_ENDPOINT_COMPANION;
        burst.bMaxBurst = 0x0f;
        auto append = [&](UsbDeviceSpeed s, const void* d, size_t k) { step(usbDsInterface_AppendConfigurationData(iface_, s, d, k)); };
        for (const UsbDeviceSpeed s : {UsbDeviceSpeed_High, UsbDeviceSpeed_Super}) {
            const bool super = s == UsbDeviceSpeed_Super;
            const u16 packet = super ? 1024 : 512;
            const auto eIn = endpoint(aIn, USB_TRANSFER_TYPE_BULK, packet, 0), eOut = endpoint(aOut, USB_TRANSFER_TYPE_BULK, packet, 0),
                       eIntr = endpoint(aIntr, USB_TRANSFER_TYPE_INTERRUPT, 0x18, 6);
            append(s, &i, USB_DT_INTERFACE_SIZE);
            append(s, &eIn, USB_DT_ENDPOINT_SIZE);
            if (super) append(s, &burst, USB_DT_SS_ENDPOINT_COMPANION_SIZE);
            append(s, &eOut, USB_DT_ENDPOINT_SIZE);
            if (super) append(s, &burst, USB_DT_SS_ENDPOINT_COMPANION_SIZE);
            append(s, &eIntr, USB_DT_ENDPOINT_SIZE);
            if (super) append(s, &plain, USB_DT_SS_ENDPOINT_COMPANION_SIZE);
        }
        step(usbDsInterface_RegisterEndpoint(iface_, &in_, aIn));
        step(usbDsInterface_RegisterEndpoint(iface_, &out_, aOut));
        step(usbDsInterface_RegisterEndpoint(iface_, &intr_, aIntr));
        step(usbDsInterface_EnableInterface(iface_));
    }
    step(usbDsEnable());
    if (R_FAILED(rc)) exit();
    logLine("usb: started, result %x", rc);
    return rc;
}

void SwitchUsb::exit() {
    if (!up_) return;
    usbDsExit();                                               // also takes back everything set up above
    iface_ = nullptr;
    in_ = out_ = intr_ = nullptr;
    up_ = cmdPending_ = evPending_ = cancelled_ = false;
    events_.clear();
}

// ---- waiting ----

Io SwitchUsb::wait(UsbDsEndpoint* ep, bool wakeable, u64 timeout) {
    for (;;) {
        if (stopFlag_ || restart_) return Io::Stopped;
        if (cancelled_) return Io::Cancelled;
        Waiter w[6];
        s32 n = 0, iWake = -1, iIntr = -1;
        w[n++] = waiterForUEvent(&stop_);
        w[n++] = waiterForEvent(usbDsGetStateChangeEvent());
        w[n++] = waiterForEvent(&iface_->SetupEvent);
        if (ep) w[n++] = waiterForEvent(&ep->CompletionEvent);
        if (evPending_) { iIntr = n; w[n++] = waiterForEvent(&intr_->CompletionEvent); }
        if (wakeable) { iWake = n; w[n++] = waiterForUEvent(&wake_); }
        s32 i = -1;
        const Result rc = waitObjects(&i, w, n, timeout);
        if (R_FAILED(rc)) return timeout == UINT64_MAX ? Io::Disconnected : Io::Woken;
        if (i == 0) return Io::Stopped;
        if (i == 1) {
            eventClear(usbDsGetStateChangeEvent());
            UsbState s = UsbState_Detached;
            usbDsGetState(&s);
            logLine("usb: state %d", int(s));
            if (!ep) return Io::Woken;
            // "Suspended" is only the PC taking a nap; it goes on from there without starting anew.
            if (s != UsbState_Configured && s != UsbState_Suspended) return Io::Disconnected;
            continue;
        }
        if (i == 2) { setupRequest(); continue; }
        if (ep && i == 3) return Io::Ok;
        if (i == iIntr) {
            UsbDsReportData r;
            eventClear(&intr_->CompletionEvent);
            usbDsEndpoint_GetReportData(intr_, &r);
            evPending_ = false;
            sendNextEvent();
            continue;
        }
        if (i == iWake) return Io::Woken;
    }
}

Io SwitchUsb::waitConnected() {
    UsbState first = UsbState_Detached;                        // tidying up takes a moment: say it before
    if (R_SUCCEEDED(usbDsGetState(&first)) && first != UsbState_Configured) hub_.setLink(first == UsbState_Detached ? Link::NoCable : Link::Waiting);
    clearEndpoint(in_);
    clearEndpoint(out_);
    clearEndpoint(intr_);
    cmdPending_ = evPending_ = cancelled_ = false;
    events_.clear();
    int fails = 0;
    for (;;) {
        UsbState s = UsbState_Detached;
        const Result rc = usbDsGetState(&s);
        if (R_FAILED(rc) && ++fails > 20) { logLine("usb: no state, %x", rc); fails = 0; }
        if (R_SUCCEEDED(rc) && s == UsbState_Configured) {
            UsbDeviceSpeed sp = UsbDeviceSpeed_High;
            if (hosversionAtLeast(8, 0, 0)) usbDsGetSpeed(&sp);
            packet_ = sp == UsbDeviceSpeed_Super ? 1024 : 512;
            hub_.setLink(Link::Connected, sp == UsbDeviceSpeed_Super ? 3 : 2);
            logLine("usb: connected, speed %d", int(sp));
            return Io::Ok;
        }
        hub_.setLink(s == UsbState_Detached ? Link::NoCable : Link::Waiting);
        if (wait(nullptr, false, 500'000'000) == Io::Stopped) return Io::Stopped;
        cancelled_ = false;
    }
}

// ---- moving data ----

void SwitchUsb::clearEndpoint(UsbDsEndpoint* ep) {
    if (!ep) return;
    usbDsEndpoint_Cancel(ep);
    eventWait(&ep->CompletionEvent, 50'000'000);
    eventClear(&ep->CompletionEvent);
    UsbDsReportData r;
    usbDsEndpoint_GetReportData(ep, &r);
}

Io SwitchUsb::transfer(UsbDsEndpoint* ep, void* buf, u32 n, u32* got) {
    u32 urb = 0;
    *got = 0;
    if (cancelled_) return Io::Cancelled;
    Result rc = usbDsEndpoint_PostBufferAsync(ep, buf, n, &urb);
    if (R_SUCCEEDED(rc)) {
        if (const Io io = wait(ep, false, UINT64_MAX); io != Io::Ok) return io;
        eventClear(&ep->CompletionEvent);
        UsbDsReportData r;
        rc = usbDsEndpoint_GetReportData(ep, &r);
        if (R_SUCCEEDED(rc)) rc = usbDsParseReportData(&r, urb, nullptr, got);
    }
    if (R_SUCCEEDED(rc)) return Io::Ok;
    logLine("usb: transfer of %u bytes failed, %x", unsigned(n), rc);
    // Usually the cable. A moment's rest, so that a fault that stays doesn't keep the console busy.
    return pause(50'000'000) ? Io::Stopped : Io::Disconnected;
}

Io SwitchUsb::read(void* buf, u32 n, u32* got) { return transfer(out_, buf, n, got); }

Io SwitchUsb::write(const void* buf, u32 n) {
    u32 got = 0;
    return transfer(in_, const_cast<void*>(buf), n, &got);
}

void SwitchUsb::expectCommand() {
    if (cmdPending_ || cancelled_) return;
    cmdPending_ = R_SUCCEEDED(usbDsEndpoint_PostBufferAsync(out_, cmd_.data(), packet_, &cmdUrb_));
}

Io SwitchUsb::readCommand(const u8** data, u32* got) {
    *got = 0;
    if (cancelled_) return Io::Cancelled;
    expectCommand();
    if (!cmdPending_) return pause(50'000'000) ? Io::Stopped : Io::Disconnected;
    if (const Io io = wait(out_, true, UINT64_MAX); io != Io::Ok) return io;    // stays posted if we were only woken
    cmdPending_ = false;
    eventClear(&out_->CompletionEvent);
    UsbDsReportData r;
    Result rc = usbDsEndpoint_GetReportData(out_, &r);
    if (R_SUCCEEDED(rc)) rc = usbDsParseReportData(&r, cmdUrb_, nullptr, got);
    if (R_FAILED(rc)) { logLine("usb: no command, %x", rc); return pause(50'000'000) ? Io::Stopped : Io::Disconnected; }
    memcpy(cur_.data(), cmd_.data(), *got);
    *data = cur_.data();
    return Io::Ok;
}

void SwitchUsb::cancelHandled() {
    clearEndpoint(in_);
    clearEndpoint(out_);
    cmdPending_ = cancelled_ = false;
}

// ---- notices to the PC ----

void SwitchUsb::event(const void* d, u32 n) {
    const u8* p = static_cast<const u8*>(d);
    if (events_.size() >= 512) return;                          // nobody is listening
    events_.emplace_back(p, p + n);
    sendNextEvent();
}

void SwitchUsb::sendNextEvent() {
    if (evPending_ || events_.empty()) return;
    const u32 n = u32(events_.front().size());
    memcpy(evBuf_.data(), events_.front().data(), n);
    events_.pop_front();
    evPending_ = R_SUCCEEDED(usbDsEndpoint_PostBufferAsync(intr_, evBuf_.data(), n, &evUrb_));
}

// ---- requests outside the normal order: this is how a PC cancels ----

bool SwitchUsb::control(bool in, void* buf, u32 n) {
    u32 urb = 0;
    Event* done = in ? &iface_->CtrlInCompletionEvent : &iface_->CtrlOutCompletionEvent;
    const Result rc = in ? usbDsInterface_CtrlInPostBufferAsync(iface_, buf, n, &urb) : usbDsInterface_CtrlOutPostBufferAsync(iface_, buf, n, &urb);
    if (R_FAILED(rc) || R_FAILED(eventWait(done, 300'000'000))) return false;
    eventClear(done);
    UsbDsReportData r;
    if (in) usbDsInterface_GetCtrlInReportData(iface_, &r);
    else usbDsInterface_GetCtrlOutReportData(iface_, &r);
    return true;
}

void SwitchUsb::setupRequest() {
    eventClear(&iface_->SetupEvent);
    struct { u8 type, request; u16 value, index, length; } s = {};
    static_assert(sizeof s == 8);
    if (R_FAILED(usbDsInterface_GetSetupPacket(iface_, &s, sizeof s))) return;
    logLine("usb: request %02x %02x, %u bytes", s.type, s.request, unsigned(s.length));
    u8* b = ctl_.data();
    if (s.type == 0xA1 && s.request == 0x67) {                  // "how are you?"
        const u16 answer[2] = {4, u16(cancelled_ ? 0x2019 : 0x2001)};
        memcpy(b, answer, 4);
        if (control(true, b, std::min<u32>(4, s.length))) control(false, b, 0);
    } else if (s.type == 0x21 && s.request == 0x64) {           // "stop what you are doing"
        if (s.length) control(false, b, std::min<u32>(s.length, 64));
        control(true, b, 0);
        cancelled_ = true;
    } else if (s.type == 0x21 && s.request == 0x66) {           // "start over"
        control(true, b, 0);
        cancelled_ = true;
    } else {
        usbDsInterface_StallCtrl(iface_);
    }
}

}  // namespace nxd
