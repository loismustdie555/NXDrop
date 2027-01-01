// SPDX-License-Identifier: GPL-2.0-only
#include "saves/saves.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>

namespace nxd {

namespace {
constexpr const char* kMark = "/switch/NXDrop/Saves/.replacing";

// A name that the SD card and Windows can hold.
std::string plain(const std::string& s, size_t most) {
    std::string r;
    for (size_t i = 0; i < s.size();) {
        const size_t from = i;
        const u32 c = nextChar(s, i);
        if (c < 32 || c == 0xFFFD || c == 0x2122 || c == 0xAE || c == 0xA9) continue;     // no (TM) signs
        if (c < 128 && std::string_view("\\/:*?\"<>|").find(char(c)) != std::string_view::npos) { if (!r.empty() && r.back() != ' ') r += ' '; continue; }
        if (r.size() + (i - from) > most) break;
        r.append(s, from, i - from);
    }
    while (!r.empty() && (r.back() == ' ' || r.back() == '.')) r.pop_back();
    while (!r.empty() && r.front() == ' ') r.erase(0, 1);
    return r;
}
}

Saves::Saves(RawFs& card, SaveSystem& sys) : card_(card), sys_(sys), th_([this] { threadSetup("saves"); loop(); }) {}

void Saves::close() {
    { std::lock_guard g(m_); stop_ = true; cancel_ = true; }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

std::vector<Saves::Row> Saves::rows() { std::lock_guard g(m_); return rows_; }
std::vector<User> Saves::users() { std::lock_guard g(m_); return users_; }
std::vector<Backup> Saves::backups() { std::lock_guard g(m_); return backups_; }
std::vector<Backup> Saves::backups(const SaveKey& k) {
    std::lock_guard g(m_);
    std::vector<Backup> r;
    for (const Backup& b : backups_) if (b.note.key.app == k.app && b.note.key.type == k.type && b.note.key.index == k.index) r.push_back(b);
    // the ones of this user first
    std::stable_partition(r.begin(), r.end(), [&](const Backup& b) { return b.note.key.user == k.user; });
    return r;
}
std::vector<u8> Saves::icon(u64 app) { std::lock_guard g(m_); const auto i = icons_.find(app); return i == icons_.end() ? std::vector<u8>{} : i->second; }
bool Saves::find(const SaveKey& k, Row* r) { std::lock_guard g(m_); for (const Row& x : rows_) if (x.key == k) { if (r) *r = x; return true; } return false; }
std::string Saves::userName(const Uid& u) { std::lock_guard g(m_); for (const User& x : users_) if (x.id == u) return x.name; return u ? "Unknown user" : "All users"; }
void Saves::reload() { { std::lock_guard g(m_); again_ = true; loading_ = true; } cv_.notify_all(); }
Saves::View Saves::view() { std::lock_guard g(m_); return view_; }
void Saves::forget() { std::lock_guard g(m_); if (!view_.running) view_ = {}; }

bool Saves::start(Kind k, std::function<void()> f) {
    {
        std::lock_guard g(m_);
        if (view_.running || job_) return false;
        view_ = {};
        view_.kind = k;
        view_.running = true;
        cancel_ = false;
        job_ = std::move(f);
    }
    cv_.notify_all();
    return true;
}
void Saves::step(const std::string& name, size_t at, size_t of) { std::lock_guard g(m_); view_.current = name; view_.at = at; view_.of = of; view_.done = view_.all = 0; }
void Saves::result(Result r) { textSeen(r.note); logLine("saves: %s: %s%s", (r.inLog.empty() ? r.name : r.inLog).c_str(), r.ok ? "" : "FAILED, ", r.note.c_str()); std::lock_guard g(m_); view_.results.push_back(std::move(r)); }

void Saves::loop() {
    std::unique_lock g(m_);
    while (!stop_) {
        if (job_) {
            auto f = std::move(job_);
            job_ = nullptr;
            g.unlock();
            f();
            readBackups();
            g.lock();
            view_.running = false;
            view_.ended = true;
            generation_++;
            again_ = loading_ = true;
        } else if (again_) {
            again_ = false;
            g.unlock();
            load();
            g.lock();
        } else {
            loading_ = false;
            cv_.wait(g);
        }
    }
}

void Saves::load() {
    std::vector<User> users = sys_.users();
    std::vector<SaveKey> keys;
    { std::lock_guard u(use_); if (const Err e = sys_.list(keys); e != Err::Ok) logLine("saves: no list, %s", sys_.lastError().c_str()); }
    std::map<u64, std::string> names;
    std::vector<Row> old = rows(), now;
    readBackups();
    for (const SaveKey& k : keys) {
        if (stop_) return;
        bool known;
        { std::lock_guard g(m_); known = names_.count(k.app); }
        if (!known) {
            std::string n;
            std::vector<u8> pic;
            if (!sys_.title(k.app, &n, &pic) || n.empty()) {
                n.clear();                                                                 // deleted from the console: perhaps a backup knows it
                std::lock_guard g(m_);
                for (const Backup& b : backups_) if (b.note.key.app == k.app && !b.note.game.empty()) { n = b.note.game; break; }
            }
            std::lock_guard g(m_);
            names_[k.app] = n.empty() ? "Game " + hex16(k.app) : n;
            if (!pic.empty()) icons_[k.app] = std::move(pic);
        }
        Row r;
        r.key = k;
        { std::lock_guard g(m_); r.game = names_[k.app]; }
        for (const User& u : users) if (u.id == k.user) r.user = u.name;
        if (r.user.empty()) r.user = k.user ? "Unknown user" : "All users";
        for (const Row& o : old) if (o.key == k) { r.bytes = o.bytes; r.files = o.files; r.stamp = o.stamp; }
        now.push_back(std::move(r));
    }
    std::sort(now.begin(), now.end(), [](const Row& a, const Row& b) { const std::string x = lower(a.game), y = lower(b.game); return x != y ? x < y : a.user != b.user ? a.user < b.user : a.key < b.key; });
    {
        std::lock_guard g(m_);
        rows_ = now;
        users_ = std::move(users);
        for (Row& r : rows_) for (const Backup& b : backups_) if (b.note.key == r.key && !b.note.before) { r.last = b.note.stamp; break; }
        generation_++;
    }
    for (Row& r : now) {                                                                   // the sizes one after the other
        { std::lock_guard g(m_); if (stop_ || job_ || again_) { if (job_) again_ = true; return; } }
        look(r);
        std::lock_guard g(m_);
        for (Row& x : rows_) if (x.key == r.key) { x.bytes = r.bytes; x.files = r.files; x.stamp = r.stamp; x.ready = r.ready; x.busy = r.busy; }
        generation_++;
    }
    if (onChanged) onChanged();
}

void Saves::look(Row& r) {
    std::lock_guard u(use_);
    std::unique_ptr<SaveFs> fs;
    Tree t;
    SaveSize s;
    if (sys_.sizes(r.key, &s) == Err::Ok && s.time) {
        const time_t x = time_t(s.time);
        tm d;
        char b[32];
        if (gmtime_r(&x, &d) && strftime(b, sizeof b, "%Y%m%dT%H%M%S", &d) == 15) r.stamp = b;
    }
    const Err e = sys_.open(r.key, false, fs);
    r.busy = e != Err::Ok;
    if (e != Err::Ok || readTree(*fs, t) != Err::Ok) return;
    r.bytes = t.bytes;
    r.files = t.files.size();
    r.ready = true;
}

void Saves::readBackups() {
    std::vector<Backup> old = backups(), now;
    std::vector<Entry> dirs;
    card_.list(kDir, dirs);
    for (const Entry& d : dirs) {
        if (!d.dir || d.name[0] == '.') continue;
        std::vector<Entry> files;
        const std::string dir = joinPath(kDir, d.name);
        card_.list(dir, files);
        for (const Entry& f : files) {
            if (f.dir || !endsWith(f.name, ".zip")) continue;
            Backup b;
            b.path = joinPath(dir, f.name);
            b.bytes = f.size;
            const auto same = std::find_if(old.begin(), old.end(), [&](const Backup& o) { return o.path == b.path && o.bytes == b.bytes; });
            if (same != old.end()) { now.push_back(*same); continue; }
            std::unique_ptr<RawFile> file;
            ZipReader z;
            if (card_.open(b.path, false, file) != Err::Ok || z.open(*file) != Err::Ok || !b.note.parse(z.comment())) continue;
            now.push_back(std::move(b));
        }
    }
    std::sort(now.begin(), now.end(), [](const Backup& a, const Backup& b) { return a.note.stamp != b.note.stamp ? a.note.stamp > b.note.stamp : a.note.before != b.note.before ? a.note.before : a.path > b.path; });
    std::lock_guard g(m_);
    backups_ = std::move(now);
    for (Row& r : rows_) { r.last.clear(); for (const Backup& b : backups_) if (b.note.key == r.key && !b.note.before) { r.last = b.note.stamp; break; } }
}

Err Saves::removeBackup(const std::string& path) {
    const Err e = card_.removeFile(path);
    std::vector<Entry> left;
    if (e == Err::Ok && card_.list(parentPath(path), left) == Err::Ok && left.empty()) card_.removeTree(parentPath(path));
    { std::lock_guard g(m_); std::erase_if(backups_, [&](const Backup& b) { return b.path == path; });
      for (Row& r : rows_) { r.last.clear(); for (const Backup& b : backups_) if (b.note.key == r.key && !b.note.before) { r.last = b.note.stamp; break; } } }
    generation_++;
    return e;
}

void Saves::makeFolders() { for (const char* d : {"/switch", "/switch/NXDrop", kDir}) { Entry e; if (card_.stat(d, e) == Err::NotFound) card_.mkdir(d); } }

std::string Saves::folderFor(u64 app, const std::string& game) {
    makeFolders();
    const std::string id = "[" + hex16(app) + "]";
    std::vector<Entry> dirs;
    card_.list(kDir, dirs);
    for (const Entry& d : dirs) if (d.dir && endsWith(d.name, id)) return joinPath(kDir, d.name);
    const std::string n = plain(game, 90), dir = joinPath(kDir, (n.empty() ? "Game" : n) + " " + id);
    card_.mkdir(dir);
    return dir;
}

std::string Saves::backupPath(const SaveNote& n) {
    const std::string& s = n.stamp;
    const int h = s.size() == 15 ? atoi(s.substr(9, 2).c_str()) : 0;
    std::string who = plain(n.user, 40);
    std::string name = (who.empty() ? "Save" : who) + (s.size() == 15 ? ", " + s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2) + ", " + std::to_string(h % 12 ? h % 12 : 12) + "." + s.substr(11, 2) + (h < 12 ? " AM" : " PM") : "");
    if (n.key.index) name += ", " + std::to_string(n.key.index);
    if (n.before) name += " (before restoring)";
    const std::string dir = folderFor(n.key.app, n.game);
    Entry e;
    std::string p = joinPath(dir, name + ".zip");
    for (int i = 2; card_.stat(p, e) == Err::Ok && i < 1000; i++) p = joinPath(dir, name + " (" + std::to_string(i) + ").zip");
    return p;
}

SaveNote Saves::noteFor(const SaveKey& k) {
    SaveNote n;
    n.key = k;
    { std::lock_guard g(m_); const auto i = names_.find(k.app); if (i != names_.end()) n.game = i->second; }
    if (n.game.empty()) { std::vector<u8> pic; sys_.title(k.app, &n.game, &pic); }
    n.user = userName(k.user);
    n.stamp = clockStamp();
    sys_.sizes(k, &n.size);
    return n;
}

// The copies made by themselves before restoring: only the newest few stay. Those made by the user are never touched.
void Saves::thinOut(const SaveKey& k) {
    readBackups();
    int n = 0;
    for (const Backup& b : backups()) if (b.note.key == k && b.note.before && ++n > kKeepBefore) card_.removeFile(b.path);
}

Err Saves::packFor(const SaveKey& k, const std::string& to, std::string* why, const SaveProgress& p) {
    std::lock_guard u(use_);
    SaveWork w{card_, sys_, {}};
    const Err e = w.pack(k, noteFor(k), to, true, p);
    *why = w.why;
    return e;
}

Err Saves::putIn(const Put& what, std::string* note, const SaveProgress& p) {
    std::lock_guard u(use_);
    SaveWork w{card_, sys_, {}};
    SaveNote n;
    Err e = w.check(what.zip, &n);
    if (e == Err::Ok) {
        SaveNote here = noteFor(what.to);
        here.size = n.size.data ? n.size : here.size;
        if (here.game.empty() || here.game.starts_with("Game 01")) here.game = n.game;
        SaveNote b = here;
        b.before = true;
        e = w.unpack(what.zip, what.to, here, backupPath(b), p);
        thinOut(what.to);
    }
    if (what.deleteAfter && e == Err::Ok) card_.removeFile(what.zip);
    *note = e == Err::Ok ? "Restored" : w.why;
    return e;
}

bool Saves::startBackup(std::vector<SaveKey> what) {
    return start(BackUp, [this, what = std::move(what)] {
        size_t i = 0;
        for (const SaveKey& k : what) {
            if (cancel_) break;
            const SaveNote n = noteFor(k);
            step(n.game, ++i, what.size());
            std::lock_guard u(use_);
            SaveWork w{card_, sys_, {}};
            const std::string to = backupPath(n);
            const Err e = w.pack(k, n, to, true, [this](u64 d, u64 a) { std::lock_guard g(m_); view_.done = d; view_.all = a; return !cancel_; });
            if (e == Err::Cancelled) break;
            if (e == Err::NotFound && what.size() > 1) continue;                           // an empty save: nothing to keep
            result({n.game + (k.user ? ", " + n.user : ""), e == Err::Ok ? "Backed up" : w.why, e == Err::Ok, n.game});
            if (e == Err::Full) break;
        }
    });
}

bool Saves::startRestore(std::vector<Put> what) {
    return start(Restore, [this, what = std::move(what)] {
        size_t i = 0;
        for (const Put& p : what) {
            if (cancel_) break;
            const SaveNote n = noteFor(p.to);
            step(n.game, ++i, what.size());
            std::string note;
            const Err e = putIn(p, &note, [this](u64 d, u64 a) { std::lock_guard g(m_); view_.done = d; view_.all = a; return true; });
            result({n.game + (p.to.user ? ", " + n.user : ""), note, e == Err::Ok, n.game});
        }
    });
}

void Saves::arrived(Arrived a) { std::lock_guard g(m_); arrived_.push_back(std::move(a)); generation_++; }
bool Saves::nextArrived(Arrived* a) { std::lock_guard g(m_); if (arrived_.empty()) return false; *a = arrived_.front(); return true; }
void Saves::arrivedDone(bool keep) {
    std::string zip;
    { std::lock_guard g(m_); if (arrived_.empty()) return; zip = arrived_.front().zip; arrived_.pop_front(); }
    if (!keep) card_.removeFile(zip);
}

bool Saves::interrupted(Put* p, SaveNote* n) {
    std::unique_ptr<RawFile> f;
    if (card_.open(kMark, false, f) != Err::Ok) return false;
    std::string s(size_t(std::min<u64>(f->size(), 8192)), '\0');
    size_t got = 0;
    Entry e;
    if (s.empty() || f->read(0, s.data(), s.size(), &got) != Err::Ok) return false;
    s.resize(got);
    const size_t line = s.find('\n');
    if (line == std::string::npos || !n->parse(s.substr(line + 1)) || card_.stat(s.substr(0, line), e) != Err::Ok) { f.reset(); card_.removeFile(kMark); return false; }
    *p = {s.substr(0, line), n->key, false};
    return true;
}
void Saves::interruptedDone() { card_.removeFile(kMark); }

}  // namespace nxd
