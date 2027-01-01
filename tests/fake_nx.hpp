// The PC's end of the imitated USB port in fake_libnx.
#pragma once
#include "fake_usb.hpp"
#include "switch.h"
namespace nxd {
struct FakeNx : HostSide {
    explicit FakeNx(u32 packet);
    void plug() override; void unplug() override; void cancel() override;
    bool hostOut(const void* d, size_t n) override; long hostIn(void* b, size_t n) override;
    std::vector<std::vector<u8>> takeEvents() override; u32 packetSize() override; void reset();
    std::vector<std::vector<u8>> descriptors(bool super);
    bool sleepAndWake();
};
}
