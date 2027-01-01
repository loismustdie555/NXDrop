// NXDrop: whole folders and many files as one ZIP, made while it is being sent. Nothing is written to the card for it,
// and its size is known before the first byte, so that the browser can show how far it is.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/store.hpp"

namespace nxd {

// What is inside a folder, all the way down.
struct Inside { u64 files = 0, folders = 0, bytes = 0; };
Err lookInside(Store& s, const std::string& dir, const std::atomic<bool>& stop, Inside& out);

class Bundle {
public:
    static constexpr size_t kMost = 200000;             // files and folders in one ZIP
    std::string name;                                   // of the ZIP
    // names: files and folders in dir.
    Err gather(Store& s, const std::string& dir, const std::vector<std::string>& names, const std::atomic<bool>& stop);
    u64 files() const { return in_.files; }
    u64 bytes() const { return in_.bytes; }
    u64 size() const;                                   // of the finished ZIP, to the byte
    // out() returns false if the other side has gone. If a file can't be read any more, bad says which.
    bool send(const std::function<bool(const void*, size_t)>& out, const std::function<void(u64)>& progress, std::string* bad) const;
private:
    struct Item { std::string name; u64 size; bool dir; };   // name: in the ZIP; folders end with a slash
    Store* s_ = nullptr;
    std::string dir_;
    std::vector<Item> items_;
    Inside in_;
};

}  // namespace nxd
