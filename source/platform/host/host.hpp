// NXDrop on a PC: only for tests and pictures of the screens.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include "web/web.hpp"

namespace nxd {

struct HostFs : RawFs {
    explicit HostFs(std::string r) : root(std::move(r)) {}
    std::string root;
    u64 freeSpace = 64ull << 30, maxPlain = ~0ull, failAfter = ~0ull;   // imitate a full, FAT32 or broken card
    int slowMs = 0, bigFiles = 0;
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override;
    std::string date(const std::string& path) override;
    Err mkdir(const std::string& path) override;
    Err removeFile(const std::string& path) override;
    Err removeTree(const std::string& path) override;
    Err rename(const std::string& from, const std::string& to, bool dir) override;
    Err space(u64* total, u64* free) override;
    Err create(const std::string& path, u64 size, bool big) override;
    Err open(const std::string& path, bool write, std::unique_ptr<RawFile>& out) override;
};

// The tests' console: reached at 127.0.0.1.
struct HostWeb : WebHost {
    std::string pages = "../romfs";
    std::atomic<u32> ip{0x0100007F};
    std::atomic<int> state{WebHost::Open};
    std::string error;                      // what block() says; empty: it works
    bool flight = false;
    bool network(std::string*) override { return true; }
    u32 address() override { return ip; }
    std::vector<u8> page(const std::string& name) override;
    bool flightMode() override { return flight; }
    Nintendo nintendo() override { return Nintendo(state.load()); }
    bool block(std::string* why) override { if (!error.empty()) { *why = error; return false; } state = Blocked; return true; }
};

}  // namespace nxd
