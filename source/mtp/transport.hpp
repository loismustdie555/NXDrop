// NXDrop: the USB cable as the file protocol sees it.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"

namespace nxd {

enum class Io {
    Ok,
    Woken,         // wake() was called while waiting for a command
    Cancelled,     // the PC cancelled what is going on
    Disconnected,  // cable out, PC asleep, ...
    Stopped,       // stop() was called
};

struct Transport {
    virtual ~Transport() = default;
    virtual Io waitConnected() = 0;
    virtual u32 packetSize() = 0;                                  // 512 (USB 2) or 1024 (USB 3)
    // Waits for the next command. The buffer stays valid until the next call.
    virtual Io readCommand(const u8** data, u32* got) = 0;
    // After a transfer that ended exactly at a packet's edge the PC may send one empty packet.
    // Being ready for it before answering avoids that both sides wait for each other.
    virtual void expectCommand() = 0;
    // buf: 4096-aligned; n: a multiple of packetSize(), at most kBlock. Ends early at a short packet.
    virtual Io read(void* buf, u32 n, u32* got) = 0;
    virtual Io write(const void* buf, u32 n) = 0;                  // n = 0 sends an empty packet
    virtual void event(const void* data, u32 n) = 0;               // never waits
    virtual void cancelHandled() = 0;                              // cleaned up after Io::Cancelled
    virtual void wake() = 0;                                       // from any thread
    virtual void stop() = 0;                                       // from any thread
};

}  // namespace nxd
