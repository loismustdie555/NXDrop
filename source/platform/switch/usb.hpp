// NXDrop: the console's USB port, set up so that a PC sees a phone-like device with files.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/hub.hpp"
#include "core/worker.hpp"
#include "mtp/transport.hpp"
#include <switch.h>

namespace nxd {

class SwitchUsb : public Transport {
public:
    explicit SwitchUsb(Hub& hub);
    ~SwitchUsb() override;
    Result init(const char* serial);            // may be tried again after a failure
    void exit();
    bool stopping() const { return stopFlag_; }
    void restart() { restart_ = true; ueventSignal(&stop_); }   // run() ends, then init() starts afresh
    bool pause(u64 ns);                         // waits; true if stop() was called

    Io waitConnected() override;
    u32 packetSize() override { return packet_; }
    Io readCommand(const u8** data, u32* got) override;
    void expectCommand() override;
    Io read(void* buf, u32 n, u32* got) override;
    Io write(const void* buf, u32 n) override;
    void event(const void* data, u32 n) override;
    void cancelHandled() override;
    void wake() override { ueventSignal(&wake_); }
    void stop() override { stopFlag_ = true; ueventSignal(&stop_); }

private:
    Io wait(UsbDsEndpoint* ep, bool wakeable, u64 timeout);   // until ep has finished
    Io transfer(UsbDsEndpoint* ep, void* buf, u32 n, u32* got);
    void setupRequest();
    bool control(bool in, void* buf, u32 n);
    void clearEndpoint(UsbDsEndpoint* ep);
    void sendNextEvent();

    Hub& hub_;
    UsbDsInterface* iface_ = nullptr;
    UsbDsEndpoint *in_ = nullptr, *out_ = nullptr, *intr_ = nullptr;
    UEvent wake_, stop_;
    AlignedBuffer cmd_{4096}, cur_{4096}, evBuf_{4096}, ctl_{4096};
    std::deque<std::vector<u8>> events_;
    u32 packet_ = 512, cmdUrb_ = 0, evUrb_ = 0;
    bool up_ = false, cmdPending_ = false, evPending_ = false, cancelled_ = false;
    std::atomic<bool> stopFlag_{false}, restart_{false};
};

}  // namespace nxd
