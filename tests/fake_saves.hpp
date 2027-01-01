// Stands in for the console's saves, with the same limits: a fixed size handed out in pieces of 16 KB, a journal that
// holds only so much between two commits, and nothing that counts before a commit.
#pragma once
#include "saves/link.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cstring>

namespace nxd {

struct FakeSave {
    std::map<std::string, std::vector<u8>> files;
    std::vector<std::string> dirs;
    SaveSize size;
    bool operator==(const FakeSave& o) const { return files == o.files && dirs == o.dirs; }
};

struct FakeSaves : SaveSystem {
    std::map<SaveKey, FakeSave> all;
    std::vector<User> people{{{1, 2}, "Jonas"}};
    std::map<u64, std::string> names;
    std::map<u64, SaveSize> installed;
    std::map<u64, std::vector<u8>> icons;
    std::vector<u64> running;                 // games that are open
    int openNow = 0, commits = 0, misuse = 0;
    int failWriteAfter = -1;                  // so many writes, then faults
    std::string failAt;
    std::mutex m;

    static u64 up(u64 n) { return (n + 0x3FFF) / 0x4000 * 0x4000; }
    static u64 weight(const FakeSave& s) { u64 n = 0x4000; for (auto& [p, d] : s.files) n += up(d.size()) + 128; n += s.dirs.size() * 0x4000; return n; }

    struct Dir : SaveFs {
        FakeSaves& o; SaveKey k; bool w; FakeSave now; u64 journal = 0; int writers = 0;
        Dir(FakeSaves& f, const SaveKey& key, bool write) : o(f), k(key), w(write), now(f.all.at(key)) { o.openNow++; }
        ~Dir() override { std::lock_guard g(o.m); o.openNow--; }
        Err change(u64 n) { if (!w) { o.misuse++; return Err::Protected; } if (journal + n > now.size.journal) return Err::Full; journal += n; return Err::Ok; }
        bool isDir(const std::string& p) { return p == "/" || std::find(now.dirs.begin(), now.dirs.end(), p) != now.dirs.end(); }
        Err list(const std::string& d, std::vector<Entry>& out) override {
            if (!isDir(d)) return Err::NotFound;
            for (auto& x : now.dirs) if (parentPath(x) == d) out.push_back({baseName(x), true, 0});
            for (auto& [p, v] : now.files) if (parentPath(p) == d) out.push_back({baseName(p), false, v.size()});
            return Err::Ok;
        }
        Err stat(const std::string& p, Entry& e) override { if (isDir(p)) { e = {baseName(p), true, 0}; return Err::Ok; } auto i = now.files.find(p); if (i == now.files.end()) return Err::NotFound; e = {baseName(p), false, i->second.size()}; return Err::Ok; }
        std::string date(const std::string&) override { return ""; }
        Err mkdir(const std::string& p) override { if (isDir(p)) return Err::Exists; if (!isDir(parentPath(p))) return Err::NotFound; if (Err e = change(0x4000); e != Err::Ok) return e; now.dirs.push_back(p); std::sort(now.dirs.begin(), now.dirs.end()); return Err::Ok; }
        Err removeFile(const std::string& p) override { if (Err e = change(0x200); e != Err::Ok) return e; return now.files.erase(p) ? Err::Ok : Err::NotFound; }
        Err removeTree(const std::string& p) override { if (Err e = change(0x200); e != Err::Ok) return e; std::erase_if(now.files, [&](auto& x) { return x.first.starts_with(p + "/"); }); std::erase_if(now.dirs, [&](auto& x) { return x == p || x.starts_with(p + "/"); }); return Err::Ok; }
        Err rename(const std::string&, const std::string&, bool) override { return Err::Unsupported; }
        Err space(u64* t, u64* f) override { *t = now.size.data; *f = now.size.data - std::min(now.size.data, weight(now)); return Err::Ok; }
        Err create(const std::string& p, u64 n, bool) override {
            if (now.files.count(p) || isDir(p)) return Err::Exists;
            if (!isDir(parentPath(p))) return Err::NotFound;
            if (weight(now) + up(n) + 128 > now.size.data) return Err::Full;
            if (Err e = change(0x4000); e != Err::Ok) return e;
            now.files[p].assign(n, 0);
            return Err::Ok;
        }
        struct File : RawFile {
            Dir& d; std::string p; bool w;
            File(Dir& x, std::string q, bool write) : d(x), p(std::move(q)), w(write) { d.writers += w; }
            ~File() override { d.writers -= w; }
            u64 size() override { return d.now.files.at(p).size(); }
            Err read(u64 off, void* b, size_t n, size_t* got) override { auto& v = d.now.files.at(p); if (d.o.failAt == "read") return Err::Io; *got = off >= v.size() ? 0 : std::min<size_t>(n, v.size() - off); memcpy(b, v.data() + off, *got); return Err::Ok; }
            Err write(u64 off, const void* b, size_t n) override {
                auto& v = d.now.files.at(p);
                if (d.o.failWriteAfter == 0) return Err::Io;
                if (d.o.failWriteAfter > 0) d.o.failWriteAfter--;
                if (off + n > v.size()) { d.o.misuse++; return Err::Io; }
                if (Err e = d.change(up(n)); e != Err::Ok) return e;
                memcpy(v.data() + off, b, n);
                return Err::Ok;
            }
            Err flush() override { return Err::Ok; }
        };
        Err open(const std::string& p, bool write, std::unique_ptr<RawFile>& out) override { if (!now.files.count(p)) return Err::NotFound; if (write && !w) { o.misuse++; return Err::Protected; } out = std::make_unique<File>(*this, p, write); return Err::Ok; }
        Err commit() override { if (writers) { o.misuse++; return Err::Io; } if (o.failAt == "commit") return Err::Io; std::lock_guard g(o.m); o.commits++; journal = 0; auto& x = o.all.at(k); const SaveSize s = x.size; x = now; x.size = s; x.size.time++; return Err::Ok; }
    };

    std::vector<User> users() override { return people; }
    Err list(std::vector<SaveKey>& out) override { std::lock_guard g(m); for (auto& [k, s] : all) out.push_back(k); return Err::Ok; }
    bool title(u64 app, std::string* n, std::vector<u8>* i) override { auto x = names.find(app); if (x == names.end()) return false; *n = x->second; if (icons.count(app)) *i = icons[app]; return true; }
    Err sizes(const SaveKey& k, SaveSize* s) override { std::lock_guard g(m); auto i = all.find(k); if (i == all.end()) return Err::NotFound; *s = i->second.size; return Err::Ok; }
    bool wanted(const SaveKey& k, SaveSize* s) override { auto i = installed.find(k.app); if (i == installed.end()) return false; *s = i->second; return true; }
    Err open(const SaveKey& k, bool w, std::unique_ptr<SaveFs>& out) override {
        std::lock_guard g(m);
        if (!all.count(k)) return Err::NotFound;
        if (std::find(running.begin(), running.end(), k.app) != running.end()) return Err::Busy;
        if (openNow) { misuse++; return Err::Busy; }                                        // the console locks a save, too
        out = std::make_unique<Dir>(*this, k, w);
        return Err::Ok;
    }
    Err create(const SaveKey& k, const SaveSize& s) override { std::lock_guard g(m); if (failAt == "create") return Err::Io; if (all.count(k)) return Err::Exists; if (!s.data || !s.journal || s.data % 0x4000 || s.journal % 0x4000 || !s.owner) { misuse++; return Err::Io; } all[k].size = s; return Err::Ok; }
    Err extend(const SaveKey& k, u64 d, u64 j) override { std::lock_guard g(m); if (failAt == "extend") return Err::Io; if (openNow || d % 0x4000 || j % 0x4000) { misuse++; return Err::Io; } all.at(k).size.data = d; all.at(k).size.journal = j; return Err::Ok; }
    Err remove(const SaveKey& k) override { std::lock_guard g(m); return all.erase(k) ? Err::Ok : Err::NotFound; }
    std::string lastError() override { return "2002-0001"; }

    // files: how many, up to how large
    FakeSave& make(u64 app, const std::string& name, Uid user, u32 seed, int count, size_t most, u64 data = 0, u64 journal = 0x100000) {
        names[app] = name;
        FakeSave s;
        u32 r = seed * 2654435761u + 1;
        auto next = [&] { r = r * 1664525 + 1013904223; return r >> 8; };
        for (int i = 0; i < count; i++) {
            std::string d = i % 5 == 4 ? "/slot" + std::to_string(i % 3) : i % 7 == 6 ? "/deep/er/still" : "/";
            for (std::string x = d; x != "/"; x = parentPath(x)) if (std::find(s.dirs.begin(), s.dirs.end(), x) == s.dirs.end()) s.dirs.push_back(x);
            std::vector<u8> v(i % 11 == 10 ? 0 : next() % (most + 1));
            const bool noise = i % 2;
            for (u8& b : v) b = noise ? u8(next()) : u8(i);
            s.files[joinPath(d, "game_data" + std::to_string(i) + ".sav")] = std::move(v);
        }
        std::sort(s.dirs.begin(), s.dirs.end());
        s.size = {std::max(data, up(weight(s) + 0x40000)), journal, app, 1767000000};
        const SaveKey k{app, user, u8(user ? kAccountSave : kDeviceSave), 0};
        return all[k] = std::move(s);
    }
};

}  // namespace nxd
