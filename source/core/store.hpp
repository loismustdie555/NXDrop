// NXDrop: a "drive" as the PC sees it: the SD card, or the place where titles get installed.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/hub.hpp"
#include "core/rawfs.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <set>
#include <thread>

namespace nxd {

// Takes the bytes of one arriving file, in order. If it goes away without finish(), nothing stays behind.
struct Sink {
    virtual ~Sink() = default;
    virtual Err write(const void* data, size_t n) = 0;
    virtual Err finish() = 0;
    virtual std::string note() { return {}; }        // sentence for the screen, also why it failed
    virtual std::string title() { return {}; }       // better name than the file's
    virtual JobState after() { return JobState::Done; }   // what a good finish() means for the list on the screen
    virtual void ended(u32 job) { (void)job; }       // called after a good finish()
};

struct Store {
    virtual ~Store() = default;
    virtual std::string label() = 0;                 // the drive's name in File Explorer
    virtual bool present() { return true; }          // false: nothing is plugged in there
    virtual JobKind kind() { return JobKind::ToConsole; }
    virtual Err space(u64* total, u64* free) = 0;
    virtual Err list(const std::string& dir, std::vector<Entry>& out) = 0;
    virtual Err stat(const std::string& path, Entry& out) = 0;
    virtual std::string date(const std::string& path) { (void)path; return {}; }
    virtual Err mkdir(const std::string& path) = 0;
    virtual Err remove(const std::string& path) = 0;               // folders with everything in them
    virtual Err mayRemove(const std::string& path) { (void)path; return Err::Ok; }     // to know it before anybody is asked
    virtual Err rename(const std::string& from, const std::string& to) = 0;
    virtual Err open(const std::string& path, std::unique_ptr<RawFile>& out) = 0;
    virtual Err create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) = 0;
    // The same, but an existing file gives way once the new one is complete.
    virtual Err replace(const std::string& path, u64 size, std::unique_ptr<Sink>& out) { remove(path); return create(path, size, true, out); }
};

// Reads copied files again when nothing else is going on and compares them with what arrived.
class Checker {
public:
    Checker(RawFs& fs, Hub& hub);
    ~Checker();
    void add(std::string path, u64 size, u32 crc, u32 job);
    void forget(const std::string& path);            // the path or its folder is about to change
    std::atomic<bool> enabled{true};
    std::atomic<double> wait{2.0};                   // seconds of quiet before it starts
private:
    struct Item { std::string path; u64 size; u32 crc, job; };
    void run();
    RawFs& fs_;
    Hub& hub_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Item> todo_;
    std::string current_;
    bool drop_ = false, stop_ = false;
    std::thread th_;
};

class SdStore : public Store {
public:
    static constexpr const char* kPart = ".nxdrop.part";   // an unfinished large file has this name

    SdStore(RawFs& fs, Checker* checker) : fs_(fs), checker_(checker) {}
    std::string label() override { return "SD Card"; }
    Err space(u64* total, u64* free) override { return fs_.space(total, free); }
    // Are both the same, byte for byte? Folders with everything in them.
    Err same(const std::string& a, const std::string& b, const std::function<bool(u64)>& progress);
    Err spaceAt(const std::string& path, u64* total, u64* free) { return fs_.spaceAt(path, total, free); }
    u64 largest(const std::string& path) { return fs_.largest(path); }
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override { return fs_.stat(path, out); }
    std::string date(const std::string& path) override { return fs_.date(path); }
    Err mkdir(const std::string& path) override;
    Err remove(const std::string& path) override;
    Err mayRemove(const std::string& path) override { return isProtected(path) ? Err::Protected : Err::Ok; }
    Err rename(const std::string& from, const std::string& to) override;
    Err open(const std::string& path, std::unique_ptr<RawFile>& out) override { return fs_.open(path, false, out); }
    Err create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) override;
    Err replace(const std::string& path, u64 size, std::unique_ptr<Sink>& out) override;

    // Copy on the card itself, for the Files page. progress() returns false to stop.
    Err copy(const std::string& from, const std::string& to, const std::function<bool(u64)>& progress);

    std::function<void(const std::string&)> onArrived;   // a file came in completely
    std::atomic<bool> protect{true};
    // Folders and files that games and Atmosphere need.
    bool isProtected(const std::string& path) const;
private:
    friend class FileSink;
    Err checkNew(const std::string& path);
    std::string takePart(const std::string& dir);        // a name for an unfinished file that nobody else uses right now
    std::mutex partsMutex_;
    std::set<std::string> parts_;
    RawFs& fs_;
    Checker* checker_;
};

}  // namespace nxd
