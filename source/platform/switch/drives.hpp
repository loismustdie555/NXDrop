// NXDrop: USB drives at the console's port or at the dock, through libusbhsfs by DarkMatterCore.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/volumes.hpp"
#include <thread>
#include <vector>

namespace nxd {

// Tells the Volumes what is plugged in and what is gone, from a thread of its own.
class DriveWatch {
public:
    explicit DriveWatch(Volumes& v);
    ~DriveWatch();
private:
    struct Impl;
    std::unique_ptr<Impl> i_;
};

}  // namespace nxd
