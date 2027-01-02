// NXDrop: the SD card and the USB drives that are plugged in, as one file system. A drive lies under "/usb1:". No file on a card
// can have a name with ":", so nothing gets mixed up, and everything that handles paths works with drives, too.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include "core/store.hpp"
#include <atomic>
#include <mutex>

namespace nxd {

// A folder tree reached through the ordinary C functions: a USB drive on the console, a folder in the tests.
class PosixFs : public RawFs {
public:
    PosixFs(std::string root, bool fat32 = false, bool readOnly = false, u64 capacity = 0) : root_(std::move(root)), fat32_(fat32), readOnly_(readOnly), capacity_(capacity) {}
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
    bool reserves(const std::string&) override { return false; }
    u64 largest(const std::string&) override { return fat32_ ? 0xFFFFFFFFull : ~0ull; }

    // The drive was pulled out: from now on nothing touches it any more, not even to close a file.
    struct Life { std::atomic<bool> gone{false}; std::atomic<int> open{0}; };
    std::shared_ptr<Life> life = std::make_shared<Life>();
private:
    Err error() const;
    std::string at(const std::string& p) const { return root_ + (p.empty() ? "/" : p); }
    std::string root_;
    bool fat32_, readOnly_;
    u64 capacity_;
};

struct Volume {
    int slot = 0;                               // 1 to Volumes::kMost
    std::string key;                            // tells the platform which one it is
    std::string disk;                           // the same for all parts of one drive
    std::string name;                           // "SanDisk Ultra"
    std::string format;                         // "exFAT"
    bool readOnly = false;
    std::shared_ptr<PosixFs> fs;
    u64 total = 0, free = 0;                    // 0: not measured yet, or not known
    std::string path() const { return "/usb" + std::to_string(slot) + ":"; }
};

class Volumes : public RawFs {
public:
    static constexpr int kMost = 4;
    explicit Volumes(RawFs& card) : card_(card) {}

    // ---- the drives ----
    std::vector<Volume> all();
    bool find(const std::string& path, Volume* v);          // the drive that holds this path. false: the SD card, or not there
    void plug(Volume v);                                    // from the platform; the slot is chosen here
    void unplug(const std::string& key);
    void measure();                                         // free space; can take seconds
    u32 generation() { return generation_; }
    std::function<bool(const Volume&)> eject;               // platform: finish writing and let go of it
    struct News { bool came = false; Volume volume; };
    bool takeNews(News* n);

    static int slotOf(const std::string& path);             // "/usb2:/Games" -> 2, the SD card: 0
    static bool isDrive(const std::string& path) { return slotOf(path) && path.size() == 6; }

    // ---- RawFs ----
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override;
    std::string date(const std::string& path) override;
    Err mkdir(const std::string& path) override;
    Err removeFile(const std::string& path) override;
    Err removeTree(const std::string& path) override;
    Err rename(const std::string& from, const std::string& to, bool dir) override;      // Unsupported: from one to the other
    Err space(u64* total, u64* free) override { return card_.space(total, free); }
    Err spaceAt(const std::string& path, u64* total, u64* free) override;
    Err create(const std::string& path, u64 size, bool big) override;
    Err open(const std::string& path, bool write, std::unique_ptr<RawFile>& out) override;
    bool reserves(const std::string& path) override;
    u64 largest(const std::string& path) override;
private:
    struct Way { std::shared_ptr<PosixFs> hold; RawFs* fs = nullptr; std::string path; };
    Err way(const std::string& path, Way* w);
    RawFs& card_;
    std::mutex m_;
    std::vector<Volume> volumes_;
    std::vector<News> news_;
    std::atomic<u32> generation_{1};
};

// One USB drive for the page in the browser. Empty and out of sight while nothing is in this slot.
class VolumeStore : public Store {
public:
    VolumeStore(SdStore& files, Volumes& v, int slot) : files_(files), v_(v), at_("/usb" + std::to_string(slot) + ":") {}
    std::string label() override { Volume v; return v_.find(at_, &v) ? v.name : ""; }
    bool present() override { return v_.find(at_, nullptr); }
    Err space(u64* total, u64* free) override { return v_.spaceAt(at_, total, free); }
    Err list(const std::string& d, std::vector<Entry>& out) override { return files_.list(in(d), out); }
    Err stat(const std::string& p, Entry& out) override { return files_.stat(in(p), out); }
    std::string date(const std::string& p) override { return files_.date(in(p)); }
    Err mkdir(const std::string& p) override { return files_.mkdir(in(p)); }
    Err remove(const std::string& p) override { return files_.remove(in(p)); }
    Err mayRemove(const std::string& p) override { return files_.mayRemove(in(p)); }
    Err rename(const std::string& a, const std::string& b) override { return files_.rename(in(a), in(b)); }
    Err open(const std::string& p, std::unique_ptr<RawFile>& out) override { return files_.open(in(p), out); }
    Err create(const std::string& p, u64 size, bool known, std::unique_ptr<Sink>& out) override { return files_.create(in(p), size, known, out); }
    Err replace(const std::string& p, u64 size, std::unique_ptr<Sink>& out) override { return files_.replace(in(p), size, out); }
private:
    std::string in(const std::string& p) const { return p == "/" || p.empty() ? at_ : at_ + p; }
    SdStore& files_;
    Volumes& v_;
    std::string at_;
};

}  // namespace nxd
