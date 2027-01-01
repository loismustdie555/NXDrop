#include "fake_nx.hpp"
#include <chrono>
namespace {
std::mutex m; std::condition_variable cv;
struct Urb { u32 id; u8* p; u32 n, got; };
struct Seg { std::vector<u8> d; size_t at; };
struct Ep : UsbDsEndpoint { std::deque<Urb> posted; std::deque<UsbDsReportEntry> done; std::deque<Seg> wire; u64 put = 0, taken = 0; };
Ep in_, out_, intr_, ctlIn_, ctlOut_;
UsbDsInterface iface_{};
Event state_; UsbState now_ = UsbState_Detached; u32 packet_ = 512, next_ = 1;
bool up_ = false, enabled_ = false, plugged_ = false, stalled_ = false;
u8 setup_[8]; std::vector<u8> ctlData_;
std::vector<std::vector<u8>> events_; std::vector<std::vector<u8>> desc_[2];
nxd::FakeNx* host_ = nullptr;
bool sig(const Waiter& w) { return w.e ? w.e->on : w.u->on; }
void finish(Ep& e, u32 status, Event* ev = nullptr) { Urb u = e.posted.front(); e.posted.pop_front(); if (e.done.size() == 8) e.done.pop_front(); e.done.push_back({u.id, u.n, u.got, status}); (ev ? ev : &e.CompletionEvent)->on = true; cv.notify_all(); }
void pumpOut() { while (!out_.posted.empty() && !out_.wire.empty()) { Urb& u = out_.posted.front(); Seg& s = out_.wire.front(); const size_t k = std::min<size_t>(u.n - u.got, s.d.size() - s.at); memcpy(u.p + u.got, s.d.data() + s.at, k); u.got += u32(k); s.at += k; const bool end = s.at == s.d.size(), brief = end && (s.d.empty() || s.d.size() % packet_); if (end) { out_.wire.pop_front(); out_.taken++; } if (brief || u.got == u.n) finish(out_, 3); } cv.notify_all(); }
void drop(Ep& e, u32 status) { while (!e.posted.empty()) finish(e, status); e.wire.clear(); e.taken = e.put; }
Result post(Ep& e, void* p, size_t n, u32* id, bool checkSize) { if (reinterpret_cast<uintptr_t>(p) & 4095) host_->misuse++; if (checkSize && n % packet_) host_->misuse++; *id = next_++; e.posted.push_back({*id, static_cast<u8*>(p), u32(n), 0}); return 0; }
}
void ueventCreate(UEvent* u, bool a) { *u = {false, a}; }
void ueventSignal(UEvent* u) { std::lock_guard g(m); u->on = true; cv.notify_all(); }
void ueventClear(UEvent* u) { std::lock_guard g(m); u->on = false; }
Waiter waiterForUEvent(UEvent* u) { return {nullptr, u}; }
Waiter waiterForEvent(Event* e) { return {e, nullptr}; }
Result waitObjects(s32* idx, const Waiter* w, s32 n, u64 ns) {
    std::unique_lock g(m);
    auto ready = [&] { for (s32 i = 0; i < n; i++) if (sig(w[i])) { *idx = i; return true; } return false; };
    if (ns == UINT64_MAX) cv.wait(g, ready); else if (!cv.wait_for(g, std::chrono::nanoseconds(ns), ready)) return 0xEA01;
    if (w[*idx].u && w[*idx].u->autoclear) w[*idx].u->on = false;
    return 0;
}
Result waitSingle(Waiter w, u64 ns) { s32 i; return waitObjects(&i, &w, 1, ns); }
Result eventClear(Event* e) { std::lock_guard g(m); e->on = false; return 0; }
Result eventWait(Event* e, u64 ns) { return waitSingle(waiterForEvent(e), ns); }
Result usbDsInitialize() { std::lock_guard g(m); up_ = true; return 0; }
void usbDsExit() { std::lock_guard g(m); up_ = enabled_ = false; now_ = UsbState_Detached; for (Ep* e : {&in_, &out_, &intr_}) { e->posted.clear(); e->done.clear(); } cv.notify_all(); }
Event* usbDsGetStateChangeEvent() { return &state_; }
Result usbDsGetState(UsbState* s) { std::lock_guard g(m); *s = now_; return 0; }
Result usbDsGetSpeed(UsbDeviceSpeed* s) { *s = packet_ == 1024 ? UsbDeviceSpeed_Super : UsbDeviceSpeed_High; return 0; }
Result usbDsAddUsbLanguageStringDescriptor(u8*, const u16*, u16) { return 0; }
Result usbDsAddUsbStringDescriptor(u8* i, const char*) { static u8 n = 0; *i = ++n; return 0; }
Result usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed s, usb_device_descriptor* d) { const u8* p = reinterpret_cast<u8*>(d); desc_[s == UsbDeviceSpeed_Super].push_back({p, p + 18}); return 0; }
Result usbDsSetBinaryObjectStore(const void*, size_t) { return 0; }
Result usbDsRegisterInterface(UsbDsInterface** i) { iface_ = {}; iface_.initialized = true; *i = &iface_; return 0; }
Result usbDsInterface_AppendConfigurationData(UsbDsInterface*, UsbDeviceSpeed s, const void* d, size_t n) { const u8* p = static_cast<const u8*>(d); desc_[s == UsbDeviceSpeed_Super].push_back({p, p + n}); return 0; }
Result usbDsInterface_RegisterEndpoint(UsbDsInterface*, UsbDsEndpoint** e, u8 a) { *e = a == 0x81 ? &in_ : a == 0x01 ? &out_ : &intr_; (*e)->CompletionEvent.on = false; return a == 0x81 || a == 1 || a == 0x82 ? 0 : 0x123; }
Result usbDsInterface_EnableInterface(UsbDsInterface*) { return 0; }
Result usbDsEnable() { std::lock_guard g(m); enabled_ = true; if (plugged_) { now_ = UsbState_Configured; state_.on = true; } cv.notify_all(); return 0; }
Result usbDsEndpoint_Cancel(UsbDsEndpoint* x) { std::lock_guard g(m); Ep& e = *static_cast<Ep*>(x); while (!e.posted.empty()) finish(e, 4); return 0; }
Result usbDsEndpoint_PostBufferAsync(UsbDsEndpoint* x, void* p, size_t n, u32* id) {
    std::lock_guard g(m);
    Ep& e = *static_cast<Ep*>(x);
    if (now_ != UsbState_Configured && now_ != UsbState_Suspended) return 0x3228C;
    if (&e == &out_ && !out_.posted.empty()) host_->misuse++;      // two buffers at once: the program never means to
    post(e, p, n, id, &e == &out_);
    if (&e == &out_) pumpOut();
    if (&e == &in_) { const u8* q = static_cast<const u8*>(p); in_.wire.push_back({{q, q + n}, 0}); }
    if (&e == &intr_) { const u8* q = static_cast<const u8*>(p); events_.push_back({q, q + n}); intr_.posted.front().got = u32(n); finish(intr_, 3); }
    cv.notify_all();
    return 0;
}
static void report(Ep& e, UsbDsReportData* r) { std::lock_guard g(m); r->report_count = u32(e.done.size()); size_t i = 0; for (auto& d : e.done) r->report[i++] = d; e.done.clear(); }
Result usbDsEndpoint_GetReportData(UsbDsEndpoint* x, UsbDsReportData* r) { report(*static_cast<Ep*>(x), r); return 0; }
Result usbDsParseReportData(UsbDsReportData* r, u32 id, u32*, u32* got) { for (u32 i = 0; i < r->report_count; i++) if (r->report[i].id == id) { if (r->report[i].urb_status != 3) return 0x828c; if (got) *got = r->report[i].transferredSize; return 0; } return 0x559; }
Result usbDsInterface_GetSetupPacket(UsbDsInterface*, void* b, size_t n) { std::lock_guard g(m); memcpy(b, setup_, n); return 0; }
Result usbDsInterface_StallCtrl(UsbDsInterface*) { std::lock_guard g(m); stalled_ = true; cv.notify_all(); return 0; }
Result usbDsInterface_CtrlInPostBufferAsync(UsbDsInterface*, void* p, size_t n, u32* id) { std::lock_guard g(m); post(ctlIn_, p, n, id, false); const u8* q = static_cast<const u8*>(p); ctlData_.assign(q, q + n); finish(ctlIn_, 3, &iface_.CtrlInCompletionEvent); ctlIn_.put++; return 0; }
Result usbDsInterface_CtrlOutPostBufferAsync(UsbDsInterface*, void* p, size_t n, u32* id) { std::lock_guard g(m); post(ctlOut_, p, n, id, false); finish(ctlOut_, 3, &iface_.CtrlOutCompletionEvent); ctlOut_.put++; return 0; }
Result usbDsInterface_GetCtrlInReportData(UsbDsInterface*, UsbDsReportData* r) { report(ctlIn_, r); return 0; }
Result usbDsInterface_GetCtrlOutReportData(UsbDsInterface*, UsbDsReportData* r) { report(ctlOut_, r); return 0; }

namespace nxd {
FakeNx::FakeNx(u32 p) { reset(); packet_ = p; host_ = this; }
void FakeNx::reset() { std::lock_guard g(m); in_ = {}; out_ = {}; intr_ = {}; ctlIn_ = {}; ctlOut_ = {}; iface_ = {}; state_ = {}; now_ = UsbState_Detached; up_ = enabled_ = plugged_ = stalled_ = false; events_.clear(); desc_[0].clear(); desc_[1].clear(); }
u32 FakeNx::packetSize() { return packet_; }
std::vector<std::vector<u8>> FakeNx::descriptors(bool s) { std::lock_guard g(m); return desc_[s]; }
void FakeNx::plug() { std::lock_guard g(m); plugged_ = true; if (enabled_) { now_ = UsbState_Configured; state_.on = true; } cv.notify_all(); }
void FakeNx::unplug() { std::lock_guard g(m); plugged_ = false; now_ = UsbState_Detached; for (Ep* e : {&in_, &out_, &intr_}) drop(*e, 5); state_.on = true; cv.notify_all(); }
bool FakeNx::sleepAndWake() { { std::lock_guard g(m); now_ = UsbState_Suspended; state_.on = true; cv.notify_all(); } std::this_thread::sleep_for(std::chrono::milliseconds(80)); std::lock_guard g(m); now_ = UsbState_Configured; state_.on = true; cv.notify_all(); return true; }
static bool request(u8 type, u8 req, u16 len, std::vector<u8>* answer) {
    std::unique_lock g(m);
    setup_[0] = type; setup_[1] = req; memset(setup_ + 2, 0, 4); setup_[6] = u8(len); setup_[7] = 0;
    const u64 a = ctlIn_.put, b = ctlOut_.put;
    ctlData_.clear();
    iface_.SetupEvent.on = true;
    cv.notify_all();
    const bool ok = cv.wait_for(g, std::chrono::seconds(5), [&] { return ctlIn_.put > a && (type == 0x21 && !len ? true : ctlOut_.put > b); });
    if (answer) *answer = ctlData_;
    return ok;
}
// As Windows: ask to stop, throw away what is under way, then ask until the console says it is ready again.
void FakeNx::cancel() {
    if (!request(0x21, 0x64, 6, nullptr)) { hangs++; return; }
    { std::lock_guard g(m); out_.wire.clear(); out_.taken = out_.put; cv.notify_all(); }
    for (int i = 0; i < 100; i++) {
        std::vector<u8> a;
        if (!request(0xA1, 0x67, 32, &a) || a.size() != 4) { hangs++; return; }
        if (a[2] == 0x01 && a[3] == 0x20) { std::lock_guard g(m); in_.wire.clear(); in_.taken = in_.put; return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    hangs++;
}
bool FakeNx::hostOut(const void* d, size_t n) {
    std::unique_lock g(m);
    if (!cv.wait_for(g, std::chrono::seconds(5), [] { return now_ == UsbState_Configured || !plugged_; }) || !plugged_) return false;
    const u8* p = static_cast<const u8*>(d);
    out_.wire.push_back({{p, p + n}, 0});
    const u64 mine = ++out_.put;
    pumpOut();
    if (!cv.wait_for(g, std::chrono::seconds(20), [&] { return out_.taken >= mine || !plugged_; })) { hangs++; return false; }
    return plugged_;
}
long FakeNx::hostIn(void* b, size_t n) {
    std::unique_lock g(m);
    size_t got = 0;
    for (;;) {
        if (!cv.wait_for(g, std::chrono::seconds(20), [] { return !in_.wire.empty() || !plugged_; })) { hangs++; return -1; }
        if (!plugged_) return -1;
        Seg& s = in_.wire.front();
        const size_t k = std::min(n - got, s.d.size() - s.at);
        memcpy(static_cast<u8*>(b) + got, s.d.data() + s.at, k);
        got += k; s.at += k;
        const bool end = s.at == s.d.size(), brief = end && (s.d.empty() || s.d.size() % packet_);
        if (end) { in_.wire.pop_front(); in_.taken++; if (!in_.posted.empty()) { in_.posted.front().got = in_.posted.front().n; finish(in_, 3); } }
        if (brief || got == n) return long(got);
    }
}
std::vector<std::vector<u8>> FakeNx::takeEvents() { std::lock_guard g(m); return std::exchange(events_, {}); }
}
