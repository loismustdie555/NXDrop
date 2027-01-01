// NXDrop: looks for a newer NXDrop on its page at GitHub, puts it in the place of this one, and keeps the one before, to go back
// to. Nothing is replaced without a yes.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include "web/web.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace nxd {

class Updater {
public:
    enum State { Idle, Looking, Newest, Found, Loading, Ready, Failed, Kept };      // Kept: a copy from the folder "NXDrop Versions" was opened
    struct View { State state = Idle; bool loading = false, back = false; std::string version, older, why; u64 done = 0, total = 0; };
    Updater(RawFs& fs, WebHost& host, std::string own) : fs_(fs), host_(host), own_(std::move(own)) {}
    ~Updater() { stop(); }

    // At the start: keeps a copy of this version. Then, if wanted, waits for a connection and looks once a day; says nothing if
    // nothing is new.
    void byItself(bool lookToo);
    bool look();                             // now. false: something is running already
    bool load();                             // the version that was found, over this one
    bool back();                             // the older version that was kept
    std::string home();                      // the file that is opened from the Homebrew Menu
    std::string file;                        // where this NXDrop lies ("/switch/NXDrop.nro"); empty: not known
    void cancel() { stop_ = true; cv_.notify_all(); }
    void stop() { cancel(); std::lock_guard g(start_); if (th_.joinable()) th_.join(); }
    View view() { std::lock_guard g(m_); return v_; }
    // Once after each of them: what the screen has to say.
    bool takeNews(View* v);

    static constexpr const char* kPage = "https://github.com/Loismustdie555/NXDrop/releases/";
    static constexpr const char* kFile = "NXDrop.nro";
    static constexpr u64 kMost = 128 * 1024 * 1024;
    static constexpr const char* kPart = "/switch/NXDrop/update.part";
    static constexpr const char* kOld = "/switch/NXDrop/update.old";
    // Both versions lie here, where the Homebrew Menu shows them as a folder. With one file it would show a second NXDrop
    // instead: as long as there is only one version, its copy waits beside the settings.
    static constexpr const char* kVersions = "/switch/NXDrop Versions";
    static constexpr const char* kNotes = "/switch/NXDrop/versions.txt";
    double patience = 60;                    // seconds to wait for a connection at the start
    std::function<s64()> today;              // for the tests

    static bool parse(const std::string& s, int out[3]);                // "0.3.7", nothing else
    static bool newer(const std::string& a, const std::string& b);      // is a newer than b?
    static std::string versionIn(const std::vector<std::string>& hops); // ".../releases/download/v0.3.7/..." -> "0.3.7"
    static std::string sumFor(const std::string& list, const std::string& file);
private:
    struct Notes { std::string day, skip, current, file; };                // current: the version that was open last; file: where it lay
    Notes notes();
    void note(const Notes& n);
    static std::string shown(const std::string& version) { return std::string(kVersions) + "/NXDrop " + version + ".nro"; }
    static std::string aside(const std::string& version) { return "/switch/NXDrop/NXDrop " + version + ".copy"; }
    std::string copyOf(const std::string& version);      // where it lies; empty: nowhere
    bool isCopy() const { return file.starts_with(std::string(kVersions) + "/"); }
    std::vector<std::string> kept();         // versions of which there is a copy, the newest first
    void keep();
    std::string copy(const std::string& from, const std::string& to);
    std::string swap(const std::string& path);
    bool begin(State s, std::function<void()> job);
    bool find(bool quiet);
    std::string fetch();
    void end(State s, const std::string& why = {});
    s64 day() const;
    RawFs& fs_;
    WebHost& host_;
    std::string own_, sum_;
    std::mutex m_, start_;
    std::condition_variable cv_;
    View v_;
    bool running_ = false, news_ = false;
    std::atomic<bool> stop_{false}, waiting_{false};
    std::thread th_;
};

}  // namespace nxd
