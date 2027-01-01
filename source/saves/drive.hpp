// NXDrop: the drive "Game Saves" in File Explorer. Every save on the console is there as one ZIP file, fresh each time
// it is copied. A ZIP file dropped there is checked; then the console asks where to put it. For emulators on the PC,
// and for everybody who wants a save outside the console.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/store.hpp"
#include "saves/saves.hpp"

namespace nxd {

class SaveStore : public Store {
public:
    SaveStore(Saves& s, SdStore& card) : saves_(s), card_(card) {}
    std::string label() override { return "Game Saves"; }
    Err space(u64* total, u64* free) override { return card_.space(total, free); }
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override;
    std::string date(const std::string& path) override;
    Err mkdir(const std::string&) override { return Err::Unsupported; }
    Err remove(const std::string& path) override;
    Err rename(const std::string&, const std::string&) override { return Err::Unsupported; }
    Err open(const std::string& path, std::unique_ptr<RawFile>& out) override;
    Err create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) override;
private:
    friend class SaveDropSink;
    struct Item { std::string name; Saves::Row row; SaveNote note; u64 size; };
    struct Known { std::string stamp; u64 bytes, files, zip; SaveSize size; };
    struct Made;
    std::vector<Item> items();
    Err measure(Item& i);
    bool hidden(const std::string& path);
    std::map<SaveKey, Known> known_;            // opening every save each time would take seconds
    std::shared_ptr<Made> last_;                // the PC may ask for the same file piece by piece
    Saves& saves_;
    SdStore& card_;
    std::mutex m_;
    std::map<std::string, Entry> dropped_;      // so that File Explorer finds again what it has just copied
    std::atomic<u32> number_{0};
    std::map<std::string, double> hidden_;      // "replaced" on the PC: out of sight for a moment, so that the new one can come
};

}  // namespace nxd
