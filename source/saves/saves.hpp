// NXDrop: saves of any game: backing up, putting back, and the list of what is there.
// Nothing here knows a particular game or its version. A save is taken as what it is for the console: a small file
// system with a fixed size and a journal, and every file in it is copied and compared.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include "core/zip.hpp"
#include <atomic>
#include <compare>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace nxd {

struct Uid {
    u64 a = 0, b = 0;
    auto operator<=>(const Uid&) const = default;
    explicit operator bool() const { return a || b; }
};

enum SaveType : u8 { kAccountSave = 1, kDeviceSave = 3 };       // one per user / one for the whole console

struct SaveKey {
    u64 app = 0;
    Uid user;                               // empty for a device save
    u8 type = kAccountSave;
    u16 index = 0;
    auto operator<=>(const SaveKey&) const = default;
};

struct SaveSize { u64 data = 0, journal = 0, owner = 0, time = 0; };
struct User { Uid id; std::string name; };

// The inside of a save. Changes count only after commit().
struct SaveFs : RawFs {
    virtual Err commit() = 0;
};

// The console's side. The tests use a stand-in with the same limits.
struct SaveSystem {
    virtual ~SaveSystem() = default;
    virtual std::vector<User> users() = 0;
    virtual Err list(std::vector<SaveKey>& out) = 0;
    virtual bool title(u64 app, std::string* name, std::vector<u8>* icon) = 0;
    virtual Err sizes(const SaveKey& k, SaveSize* s) = 0;       // of a save that is there
    virtual bool wanted(const SaveKey& k, SaveSize* s) = 0;     // what the installed game asks for. false: not installed
    virtual Err open(const SaveKey& k, bool write, std::unique_ptr<SaveFs>& out) = 0;   // Err::Busy: the game is running
    virtual Err create(const SaveKey& k, const SaveSize& s) = 0;
    virtual Err extend(const SaveKey& k, u64 data, u64 journal) = 0;
    virtual Err remove(const SaveKey& k) = 0;                   // only for a save that was created a moment ago
    virtual std::string lastError() = 0;
};

std::string clockStamp();                                       // platform: "20261230T024500", the console's clock
std::string stampText(const std::string& stamp);                // "December 30, 2026, 2:45 AM"
std::string hex16(u64 v);

// Written into every backup, as the ZIP file's comment, where it disturbs nobody who unpacks it.
struct SaveNote {
    std::string game, user, stamp, console;
    SaveKey key;
    SaveSize size;
    bool before = false;                    // made by itself before something was put back
    std::string text() const;
    bool parse(const std::string& s);
};

struct Backup {
    std::string path;
    SaveNote note;
    u64 bytes = 0;                          // of the ZIP file
};

struct Tree {
    std::vector<std::string> folders;
    std::vector<std::pair<std::string, u64>> files;
    u64 bytes = 0;
};
Err readTree(RawFs& fs, Tree& out);

// Progress: bytes done of all. Returns false to stop (only possible before anything has been changed).
using SaveProgress = std::function<bool(u64 done, u64 all)>;

struct SaveWork {
    RawFs& card;
    SaveSystem& sys;
    std::string why;                        // sentence for the screen after a fault
    // Copies a save into a new ZIP file and reads that again to compare.
    Err pack(const SaveKey& k, const SaveNote& n, const std::string& to, bool compress, const SaveProgress& p);
    // Is this a usable save? Reads all of it. Finds the note, also for files from other tools (name: what the file was called).
    Err check(const std::string& zip, SaveNote* n, const std::string& name = {});
    // Replaces a save by the contents of a ZIP file. With a safety copy the earlier save comes back after a fault.
    Err unpack(const std::string& zip, const SaveKey& to, const SaveNote& n, const std::string& safety, const SaveProgress& p);
private:
    Err fail(Err e, std::string text) { why = std::move(text); return e; }
    Err empty(SaveFs& fs, const std::string& dir, int& pending);
    Err fill(const std::string& zip, const SaveKey& to, const SaveNote& n, const SaveProgress& p);
};

class Saves {
public:
    static constexpr const char* kDir = "/switch/NXDrop/Saves";
    static std::string dirOn(const std::string& place) { return place.empty() ? kDir : place + "/NXDrop/Saves"; }      // place: "/usb1:", empty: the SD card
    std::function<std::vector<std::string>()> places;       // the USB drives that are there; their backups are shown, too
    static constexpr int kKeepBefore = 5;   // so many copies made by themselves are kept for each save

    Saves(RawFs& card, SaveSystem& sys);
    ~Saves() { close(); }
    void close();                           // finishes what must not be interrupted

    struct Row {
        SaveKey key;
        std::string game, user;
        u64 bytes = 0, files = 0;
        std::string stamp, last;            // changed / last backup, empty if not known
        bool ready = false, busy = false;   // looked into / couldn't be opened
    };
    std::vector<Row> rows();
    std::vector<User> users();
    std::vector<u8> icon(u64 app);          // JPEG
    bool loading() { return loading_; }
    u32 generation() { return generation_; }
    void reload();                          // read everything again, in the background
    std::vector<Backup> backups();          // newest first
    std::vector<Backup> backups(const SaveKey& k);          // only of this save
    bool find(const SaveKey& k, Row* r);
    std::string userName(const Uid& u);
    Err removeBackup(const std::string& path);

    // ---- what takes longer, one after the other in the background ----
    struct Result { std::string name, note; bool ok = false; std::string inLog = {}; };     // inLog: the name without the user's
    enum Kind { None, BackUp, Restore, Other };
    struct View {
        Kind kind = None;
        bool running = false, ended = false;
        std::string current;
        size_t at = 0, of = 0;
        u64 done = 0, all = 0;
        std::vector<Result> results;
    };
    View view();
    void forget();                          // the result has been seen
    void cancel() { cancel_ = true; }
    bool startBackup(std::vector<SaveKey> what, std::string place = {});
    struct Put { std::string zip; SaveKey to; bool deleteAfter = false; };
    bool startRestore(std::vector<Put> what);

    // For the transfer to another console, on its own thread. Both return a sentence.
    Err packFor(const SaveKey& k, const std::string& to, std::string* why, const SaveProgress& p);
    Err putIn(const Put& what, std::string* note, const SaveProgress& p);

    // A save arrived over the cable. The screen asks what shall happen to it.
    struct Arrived { std::string zip, file; SaveNote note; };
    void arrived(Arrived a);
    bool nextArrived(Arrived* a);           // stays until arrivedDone()
    void arrivedDone(bool keepFile);

    // An earlier run was interrupted while a save was being replaced: here is the copy from before.
    bool interrupted(Put* p, SaveNote* n);
    void interruptedDone();

    std::function<void()> onChanged;        // the list is different now
    RawFs& card() { return card_; }
    SaveSystem& system() { return sys_; }
    std::mutex& using_() { return use_; }   // only one opens saves at a time
    void makeFolders(const std::string& place = {});
    std::string folderFor(u64 app, const std::string& game, const std::string& place = {});
private:
    bool start(Kind k, std::function<void()> f);
    void step(const std::string& name, size_t at, size_t of);
    void result(Result r);
    void loop();
    void load();
    void readBackups();
    void look(Row& r);
    std::string backupPath(const SaveNote& n, const std::string& place = {});
    void thinOut(const SaveKey& k);
    SaveNote noteFor(const SaveKey& k);
    RawFs& card_;
    SaveSystem& sys_;
    std::mutex m_, use_;
    std::condition_variable cv_;
    std::vector<Row> rows_;
    std::vector<User> users_;
    std::map<u64, std::string> names_;
    std::map<u64, std::vector<u8>> icons_;
    std::vector<Backup> backups_;
    std::deque<Arrived> arrived_;
    View view_;
    std::function<void()> job_;
    std::atomic<bool> cancel_{false}, loading_{true}, stop_{false};
    std::atomic<u32> generation_{1};
    bool again_ = false;                    // the first list comes with reload()
    std::thread th_;
};

}  // namespace nxd
