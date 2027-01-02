// SPDX-License-Identifier: GPL-2.0-only
#include "saves/saves.hpp"
#include "core/volumes.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace nxd {

namespace {
constexpr u64 kCluster = 0x4000;                        // a save hands out its room in pieces of 16 KB
constexpr u64 kMostSave = 4ull << 30;                   // larger than that of any game; small files can claim to be huge
constexpr const char* kJksv = ".nx_save_meta.bin";      // an extra file in backups made by JKSV
constexpr const char* kMark = "/switch/NXDrop/Saves/.replacing";
u64 up(u64 n) { return (n + kCluster - 1) / kCluster * kCluster; }

bool hexNumber(std::string_view s, u64* v) {
    if (s.size() != 16) return false;
    *v = 0;
    for (char c : s) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        *v = *v << 4 | u64(d);
    }
    return true;
}
// The number of a game somewhere in a file or folder name: 16 signs, all of them begin with 01.
u64 appIn(const std::string& s) {
    u64 v = 0;
    for (size_t i = 0; i + 16 <= s.size(); i++)
        if ((!i || !isxdigit(u8(s[i - 1]))) && (i + 16 == s.size() || !isxdigit(u8(s[i + 16]))) && hexNumber(std::string_view(s).substr(i, 16), &v) && v >> 56 == 1) return v;
    return 0;
}
// Folders around the save that don't belong to it: an emulator's "01007EF00011E000" or "0".
std::string wrapping(const std::vector<ZipItem>& items) {
    std::string at;
    for (int depth = 0; depth < 4; depth++) {
        std::string top;
        for (const ZipItem& i : items) {
            if (i.name.size() <= at.size()) continue;                                    // the folder itself
            const std::string rest = i.name.substr(at.size());
            const size_t slash = rest.find('/');
            if (slash == std::string::npos || (!top.empty() && top != rest.substr(0, slash))) return at;
            top = rest.substr(0, slash);
        }
        u64 v;
        if (!(top == "0" || hexNumber(top, &v) || (top.size() == 32 && hexNumber(top.substr(0, 16), &v)))) return at;
        at += top + "/";
    }
    return at;
}
// Some emulators note the size of a save in a hidden file beside the game's own ones.
bool sizeNote(std::string_view name) { return name.starts_with(".") && name.ends_with("_save_size"); }
struct Content { std::string path; const ZipItem* item; };
std::vector<Content> contents(const std::vector<ZipItem>& items, bool ours) {
    std::string cut = ours ? "" : wrapping(items);
    // A save's whole folder from an emulator that keeps two states. What counts is in "0".
    if (!ours && std::any_of(items.begin(), items.end(), [&](const ZipItem& i) { return i.name == cut + "ExtraData0"; }) && std::any_of(items.begin(), items.end(), [&](const ZipItem& i) { return i.name.starts_with(cut + "0/"); })) cut += "0/";
    std::vector<Content> r;
    for (const ZipItem& i : items) {
        if (i.name.size() <= cut.size() || !i.name.starts_with(cut) || (!ours && (baseName(i.name) == kJksv || sizeNote(baseName(i.name))))) continue;
        r.push_back({"/" + i.name.substr(cut.size()), &i});
        if (i.dir()) r.back().path.pop_back();
    }
    // folders before what is in them
    std::sort(r.begin(), r.end(), [](const Content& a, const Content& b) { return a.path < b.path; });
    return r;
}
Err crcOf(RawFs& fs, const std::string& path, u64 size, u32* crc) {
    std::unique_ptr<RawFile> f;
    if (const Err e = fs.open(path, false, f); e != Err::Ok) return e;
    if (f->size() != size) return Err::Damaged;
    std::vector<u8> b(size_t(std::min<u64>(std::max<u64>(size, 1), kBlock)));
    *crc = 0;
    for (u64 at = 0; at < size;) {
        size_t got = 0;
        if (const Err e = f->read(at, b.data(), size_t(std::min<u64>(b.size(), size - at)), &got); e != Err::Ok) return e;
        if (!got) return Err::Damaged;
        *crc = nxd::crc32(*crc, b.data(), got);
        at += got;
    }
    return Err::Ok;
}
}

std::string hex16(u64 v) { char b[20]; snprintf(b, sizeof b, "%016llX", (unsigned long long)v); return b; }

std::string stampText(const std::string& s) {
    if (s.size() != 15) return "";
    static const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    auto n = [&](size_t at, size_t k) { return atoi(s.substr(at, k).c_str()); };
    const int m = n(4, 2), h = n(9, 2);
    if (m < 1 || m > 12) return "";
    return std::string(months[m - 1]) + " " + std::to_string(n(6, 2)) + ", " + s.substr(0, 4) + ", " + std::to_string(h % 12 ? h % 12 : 12) + ":" + s.substr(11, 2) + (h < 12 ? " AM" : " PM");
}

std::string SaveNote::text() const {
    auto line = [](std::string s) { for (char& c : s) if (u8(c) < 32) c = ' '; return s + "\n"; };
    return "NXDrop save 1\n" + line("game=" + game) + "app=" + hex16(key.app) + "\ntype=" + std::to_string(key.type) + "\nindex=" + std::to_string(key.index) + "\n" + line("user=" + user) +
        "uid=" + hex16(key.user.a) + hex16(key.user.b) + "\nstamp=" + stamp + "\n" + line("console=" + console) + "data=" + std::to_string(size.data) + "\njournal=" + std::to_string(size.journal) +
        "\nowner=" + hex16(size.owner) + "\nbefore=" + (before ? "1" : "0") + "\n";
}

bool SaveNote::parse(const std::string& s) {
    if (!s.starts_with("NXDrop save ")) return false;
    auto value = [&](const char* k) -> std::string {
        const std::string key_ = "\n" + std::string(k) + "=";
        const size_t at = s.find(key_);
        return at == std::string::npos ? "" : s.substr(at + key_.size(), std::min<size_t>(s.find('\n', at + 1) - at - key_.size(), 200));      // nobody's name is longer
    };
    game = value("game"); user = value("user"); stamp = value("stamp"); console = value("console");
    const std::string uid = value("uid");
    if (!hexNumber(value("app"), &key.app) || !key.app) return false;
    if (uid.size() == 32) { hexNumber(uid.substr(0, 16), &key.user.a); hexNumber(uid.substr(16), &key.user.b); }
    key.type = u8(atoi(value("type").c_str()));
    key.index = u16(atoi(value("index").c_str()));
    if (key.type != kAccountSave && key.type != kDeviceSave) return false;
    size.data = strtoull(value("data").c_str(), nullptr, 10);
    size.journal = strtoull(value("journal").c_str(), nullptr, 10);
    hexNumber(value("owner"), &size.owner);
    before = value("before") == "1";
    return true;
}

Err readTree(RawFs& fs, Tree& t) {
    std::vector<std::string> todo{"/"};
    while (!todo.empty()) {
        const std::string dir = todo.back();
        todo.pop_back();
        std::vector<Entry> kids;
        if (const Err e = fs.list(dir, kids); e != Err::Ok) return e;
        for (const Entry& k : kids) {
            const std::string p = joinPath(dir, k.name);
            if (k.dir) { t.folders.push_back(p); todo.push_back(p); }
            else { t.files.push_back({p, k.size}); t.bytes += k.size; }
        }
        if (t.files.size() + t.folders.size() > 60000) return Err::TooLarge;
    }
    std::sort(t.folders.begin(), t.folders.end());
    std::sort(t.files.begin(), t.files.end());
    return Err::Ok;
}

Err SaveWork::pack(const SaveKey& k, const SaveNote& n, const std::string& to, bool compress, const SaveProgress& p) {
    const std::string part = to + ".part";
    auto cannotRead = [&](Err e) {
        if (e == Err::Busy) return fail(e, "The game is open. Close it, then try again");
        return fail(e, "The save can't be read (" + sys.lastError() + ")");
    };
    Err e;
    std::vector<std::pair<std::string, std::pair<u64, u32>>> sums;
    {
        std::unique_ptr<SaveFs> fs;
        if ((e = sys.open(k, false, fs)) != Err::Ok) return cannotRead(e);
        Tree t;
        if ((e = readTree(*fs, t)) != Err::Ok) return cannotRead(e);
        if (t.files.empty()) return fail(Err::NotFound, "The save is empty");
        u64 total = 0, free = 0;
        if (card.spaceAt(to, &total, &free) == Err::Ok && free < t.bytes + 4 * 1024 * 1024) return fail(Err::Full, (Volumes::slotOf(to) ? "The USB drive is full. The backup needs " : "The SD card is full. The backup needs ") + sizeText(t.bytes));
        card.removeFile(part);
        std::unique_ptr<RawFile> out;
        if ((e = card.create(part, 0, false)) == Err::Ok) e = card.open(part, true, out);
        if (e != Err::Ok) return fail(e, "The backup could not be written (" + std::string(errText(e)) + ")");
        ZipWriter z(*out, compress, n.stamp);
        std::vector<u8> b(kBlock);
        u64 done = 0;
        auto writing = [&] { out.reset(); card.removeFile(part); return fail(e, e == Err::Cancelled ? "Cancelled" : "The backup could not be written (" + std::string(errText(e)) + ")"); };
        for (const std::string& d : t.folders) if ((e = z.folder(d.substr(1))) != Err::Ok) return writing();
        for (const auto& [path, size] : t.files) {
            std::unique_ptr<RawFile> f;
            if ((e = fs->open(path, false, f)) != Err::Ok) { out.reset(); card.removeFile(part); return cannotRead(e); }
            if ((e = z.begin(path.substr(1))) != Err::Ok) return writing();
            u32 crc = 0;
            for (u64 at = 0; at < size;) {
                size_t got = 0;
                e = f->read(at, b.data(), size_t(std::min<u64>(b.size(), size - at)), &got);
                if (e == Err::Ok && !got) e = Err::Damaged;
                if (e != Err::Ok) { out.reset(); card.removeFile(part); return cannotRead(e); }
                crc = nxd::crc32(crc, b.data(), got);
                if ((e = z.write(b.data(), got)) != Err::Ok) return writing();
                at += got; done += got;
                if (p && !p(done, t.bytes)) { e = Err::Cancelled; return writing(); }
            }
            if ((e = z.end()) != Err::Ok) return writing();
            sums.push_back({path.substr(1), {size, crc}});
        }
        if ((e = z.finish(n.text())) != Err::Ok) return writing();
    }
    // Read what is on the card now, all of it.
    {
        std::unique_ptr<RawFile> f;
        ZipReader r;
        e = card.open(part, false, f);
        if (e == Err::Ok) e = r.open(*f);
        size_t files = 0;
        for (const ZipItem& i : r.items()) {
            if (e != Err::Ok) break;
            if (i.dir()) continue;
            if (files >= sums.size() || sums[files].first != i.name || sums[files].second != std::pair{i.size, i.crc}) e = Err::Damaged;
            else e = r.read(i, [](const u8*, size_t) { return Err::Ok; });
            files++;
        }
        if (e == Err::Ok && files != sums.size()) e = Err::Damaged;
    }
    if (e == Err::Ok) { card.removeFile(to); e = card.rename(part, to, false); }
    if (e != Err::Ok) { card.removeFile(part); return fail(e, Volumes::slotOf(to) ? "The backup is not the same as the save. The USB drive may be faulty" : "The backup is not the same as the save. The SD card may be faulty"); }
    return Err::Ok;
}

Err SaveWork::check(const std::string& zip, SaveNote* n, const std::string& name) {
    std::unique_ptr<RawFile> f;
    ZipReader r;
    Err e = card.open(zip, false, f);
    if (e == Err::Ok) e = r.open(*f);
    if (e != Err::Ok) return fail(e, e == Err::Damaged ? "The file is damaged" : e == Err::NotFound ? "The file is gone" : "This ZIP file can't be used");
    SaveNote note;
    const bool ours = note.parse(r.comment());
    if (!ours) {
        note = {};
        note.stamp = card.date(zip);
        for (const ZipItem& i : r.items()) {
            if (baseName(i.name) != kJksv || i.size < 77 || i.size > 4096) continue;
            std::vector<u8> m;
            // "JKSV", 5: the game's number, 37: the kind of save, 61 and 69: its sizes
            if (r.read(i, [&](const u8* d, size_t k) { m.insert(m.end(), d, d + k); return Err::Ok; }) != Err::Ok || memcmp(m.data(), "JKSV", 4) != 0) continue;
            memcpy(&note.key.app, m.data() + 5, 8);
            if (m[37] == kDeviceSave) note.key.type = kDeviceSave;
            memcpy(&note.size.data, m.data() + 61, 8);
            memcpy(&note.size.journal, m.data() + 69, 8);
            if (note.size.data > 1ull << 34 || note.size.journal > 1ull << 34) note.size = {};
        }
        if (!note.key.app) note.key.app = appIn(name.empty() ? baseName(zip) : name);
        for (const ZipItem& i : r.items()) if (!note.key.app) note.key.app = appIn(i.name.substr(0, i.name.find('/')));
    }
    u64 count = 0, all = 0;
    const std::vector<Content> what = contents(r.items(), ours);
    for (const Content& c : what) all += c.item->size;
    if (all > kMostSave) return fail(Err::TooLarge, "This is no save. Unpacked it would need " + sizeText(all));
    for (const Content& c : what) {
        if (c.item->dir()) continue;
        count++;
        if ((e = r.read(*c.item, [](const u8*, size_t) { return Err::Ok; })) != Err::Ok) return fail(e, "The file is damaged (\"" + c.item->name + "\")");
    }
    if (!count) return fail(Err::Damaged, "There is no save in this file");
    if (n) *n = note;
    return Err::Ok;
}

Err SaveWork::empty(SaveFs& fs, const std::string& dir, int& pending) {
    std::vector<Entry> kids;
    Err e = fs.list(dir, kids);
    for (const Entry& k : kids) {
        if (e != Err::Ok) return e;
        const std::string p = joinPath(dir, k.name);
        if (k.dir) { e = empty(fs, p, pending); if (e == Err::Ok) e = fs.removeTree(p); }
        else e = fs.removeFile(p);
        if (e == Err::Ok && ++pending >= 32) { pending = 0; e = fs.commit(); }              // thousands of files don't fit into one step
    }
    return e;
}

Err SaveWork::fill(const std::string& zip, const SaveKey& to, const SaveNote& n, const SaveProgress& p) {
    std::unique_ptr<RawFile> f;
    ZipReader r;
    Err e = card.open(zip, false, f);
    if (e == Err::Ok) e = r.open(*f);
    if (e != Err::Ok) return fail(e, "The file can't be read");
    SaveNote own;
    const std::vector<Content> what = contents(r.items(), own.parse(r.comment()));
    u64 need = kCluster * 4, all = 0;
    std::vector<std::string> dirs;                                                        // also those that the ZIP file doesn't name
    for (const Content& c : what) {
        if (!c.item->dir()) { need += up(c.item->size) + 256; all += c.item->size; }
        for (std::string d = c.item->dir() ? c.path : parentPath(c.path); d != "/" && (dirs.empty() || dirs.back() != d); d = parentPath(d)) if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) { dirs.push_back(d); need += kCluster; }
    }
    need = up(need);

    // 1. Room. A save has a fixed size. Newer versions of a game often need more than an old save has.
    SaveSize now, wish;
    const bool installed = sys.wanted(to, &wish);
    bool created = false;
    e = sys.sizes(to, &now);
    if (e == Err::NotFound) {
        SaveSize s;
        s.data = up(std::max({wish.data, n.size.data, need}));
        s.journal = up(std::max({wish.journal, n.size.journal, u64(kCluster * 4)}));
        s.owner = installed && wish.owner ? wish.owner : n.size.owner ? n.size.owner : to.app;
        if ((e = sys.create(to, s)) != Err::Ok) return fail(e, "The console could not make a new save (" + sys.lastError() + "). Start the game once, then try again");
        logLine("saves: %016llX created, %llu + %llu", (unsigned long long)to.app, (unsigned long long)s.data, (unsigned long long)s.journal);
        created = true;
        e = sys.sizes(to, &now);
    }
    if (e != Err::Ok) return fail(e, "The save can't be opened (" + sys.lastError() + ")");
    if (need > now.data) {
        const u64 larger = up(need + std::max<u64>(need / 10, 1024 * 1024));
        e = sys.extend(to, larger, up(now.journal));
        logLine("saves: %016llX from %llu to %llu: %s", (unsigned long long)to.app, (unsigned long long)now.data, (unsigned long long)larger, errText(e));
        if (e == Err::Busy) return fail(e, "The game is open. Close it, then try again");
        if (e != Err::Ok) return fail(e, "The console could not make the save larger (" + sys.lastError() + ")");
        if ((e = sys.sizes(to, &now)) != Err::Ok) return fail(e, "The save can't be opened (" + sys.lastError() + ")");
    }

    // 2. Out with the old, in with the new. Between two commits only so much as the journal can hold.
    auto putBack = [&](Err x, std::string text) { if (created) sys.remove(to); return fail(x, std::move(text)); };
    {
        std::unique_ptr<SaveFs> fs;
        if ((e = sys.open(to, true, fs)) != Err::Ok) return putBack(e, e == Err::Busy ? "The game is open. Close it, then try again" : "The save can't be opened (" + sys.lastError() + ")");
        int removed = 0;
        if ((e = empty(*fs, "/", removed)) == Err::Ok) e = fs->commit();
        const u64 limit = std::max<u64>(now.journal * 3 / 4 / kCluster * kCluster, kCluster), piece = std::clamp<u64>(limit / 2 / kCluster * kCluster, kCluster, kBlock);
        u64 pending = 0, done = 0;
        for (const Content& c : what) {
            if (e != Err::Ok) break;
            if (pending && pending + 3 * kCluster > limit) { pending = 0; if ((e = fs->commit()) != Err::Ok) break; }
            pending += 2 * kCluster;
            if (c.item->dir()) { e = fs->mkdir(c.path); if (e == Err::Exists) e = Err::Ok; continue; }
            if (const std::string d = parentPath(c.path); d != "/") {                     // some ZIP files don't list the folders
                std::string made;
                for (size_t i = 1; i <= d.size(); i++) if (i == d.size() || d[i] == '/') { made = d.substr(0, i); Entry there; if (e != Err::Ok || fs->stat(made, there) != Err::NotFound) continue; if (pending + 3 * kCluster > limit) { pending = 0; if ((e = fs->commit()) != Err::Ok) break; } pending += kCluster; e = fs->mkdir(made); }
            }
            if (e == Err::Ok) e = fs->create(c.path, c.item->size, false);
            std::unique_ptr<RawFile> out;
            if (e == Err::Ok && c.item->size) e = fs->open(c.path, true, out);
            u64 at = 0;
            auto step = [&]() -> Err {                                                     // a file must be closed for a commit
                if (Err x = out->flush(); x != Err::Ok) return x;
                out.reset();
                pending = 0;
                if (Err x = fs->commit(); x != Err::Ok) return x;
                return fs->open(c.path, true, out);
            };
            if (e == Err::Ok) e = r.read(*c.item, [&](const u8* d, size_t k) -> Err {
                while (k) {
                    const size_t m = size_t(std::min<u64>(k, piece));
                    if (pending + up(m) > limit && pending) if (Err x = step(); x != Err::Ok) return x;
                    Err x = out->write(at, d, m);
                    if (x == Err::Full) { x = step(); if (x == Err::Ok) x = out->write(at, d, m); }   // less room in the journal than thought
                    if (x != Err::Ok) return x;
                    pending += up(m);
                    at += m; d += m; k -= m; done += m;
                    if (p) p(done, all);
                }
                return Err::Ok;
            });
            if (e == Err::Ok && out) e = out->flush();
        }
        if (e == Err::Ok) e = fs->commit();
        if (e != Err::Ok) { const std::string x = sys.lastError(); fs.reset(); return putBack(e, "The save could not be written (" + (e == Err::Full ? "no room" : x) + ")"); }
    }

    // 3. Open it again and compare every file.
    std::unique_ptr<SaveFs> fs;
    Tree t;
    e = sys.open(to, false, fs);
    if (e == Err::Ok) e = readTree(*fs, t);
    size_t files = 0;
    for (const Content& c : what) {
        if (e != Err::Ok || c.item->dir()) continue;
        u32 crc = 0;
        files++;
        e = crcOf(*fs, c.path, c.item->size, &crc);
        if (e == Err::Ok && crc != c.item->crc) e = Err::Damaged;
    }
    if (e == Err::Ok && files != t.files.size()) e = Err::Damaged;
    fs.reset();
    return e == Err::Ok ? Err::Ok : putBack(e, "The save is not the same as the backup");
}

Err SaveWork::unpack(const std::string& zip, const SaveKey& to, const SaveNote& n, const std::string& safety, const SaveProgress& p) {
    if (const Err e = check(zip, nullptr); e != Err::Ok) return e;                        // before anything is touched
    bool kept = false;
    SaveSize s;
    if (const Err e = sys.sizes(to, &s); e == Err::Ok) {
        SaveNote b = n;
        b.key = to;
        b.size = s;
        b.before = true;
        b.stamp = clockStamp();
        const Err x = pack(to, b, safety, true, nullptr);
        if (x == Err::Busy) return x;
        if (x != Err::Ok && x != Err::NotFound) return fail(x, "Nothing was changed, because the present save could not be backed up: " + why);
        kept = x == Err::Ok;
        if (kept) {                                                                        // if the battery runs out now, the next start knows
            const std::string mark = safety + "\n" + b.text();
            std::unique_ptr<RawFile> f;
            card.removeFile(kMark);
            if (card.create(kMark, mark.size(), false) == Err::Ok && card.open(kMark, true, f) == Err::Ok) { f->write(0, mark.data(), mark.size()); f->flush(); }
        }
    } else if (e != Err::NotFound) {
        return fail(e, e == Err::Busy ? "The game is open. Close it, then try again" : "The save can't be opened (" + sys.lastError() + ")");
    }
    const Err e = fill(zip, to, n, p);
    if (e != Err::Ok && kept) {
        const std::string first = why;
        const Err back = fill(safety, to, n, nullptr);
        logLine("saves: %016llX failed: %s. Earlier save back: %s", (unsigned long long)to.app, first.c_str(), errText(back));
        why = first + (back == Err::Ok ? ". The earlier save is back" : ". The earlier save is among the backups");
        if (back == Err::Ok) card.removeFile(kMark);
        return e;
    }
    card.removeFile(kMark);
    return e;
}

}  // namespace nxd
