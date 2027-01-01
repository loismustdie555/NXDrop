// Stands in for the console's own list of installed titles, and builds NSP files for the tests.
#pragma once
#include "core/text.hpp"
#include "install/pack.hpp"
#include <cstring>
#include <random>
#include <thread>
#include <zlib.h>
#include <zstd.h>

namespace nxd {

struct FakeConsole {
    std::map<ContentId, std::vector<u8>> installed;
    std::map<std::pair<u64, u32>, std::vector<u8>> records;   // id, version
    std::map<u64, std::string> home;
    std::map<std::pair<u64, u32>, MetaKey> keys;              // the same titles, for the list
    std::map<LicenceId, std::pair<std::vector<u8>, std::vector<u8>>> licences;
    int tickets = 0, unmarked = 0, open = 0;                                // open: unfinished parts
    u32 system = 0x160100;                                    // 22.1.0
    u64 freeSpace = 1ull << 40;
    std::string failAt;                                       // name of the step that shall go wrong
    u64 inflate = 1;                                          // the large part looks that much larger (pictures)
    std::vector<std::pair<MetaKey, std::vector<u8>>> card;    // records of what is on the game card in the slot
    std::map<ContentId, std::vector<u8>> cardParts;
    int slow = 0;                                             // ms for each read
    std::mutex m;
};

struct FakeTarget : Target {
    explicit FakeTarget(FakeConsole& c) : c(c) {}
    ~FakeTarget() override { std::lock_guard g(c.m); c.open -= int(parts.size()); }   // on the console they would stay: count them
    FakeConsole& c;
    std::map<ContentId, std::vector<u8>> parts;
    bool bad(const char* s) { return c.failAt == s; }
    std::string storageName() override { return "SD Card"; }
    Err space(u64* t, u64* f) override { *t = 1ull << 40; *f = c.freeSpace; return Err::Ok; }
    u32 systemVersion() override { return c.system; }
    Err createPart(const ContentId& id, u64 n) override { if (bad("create")) return Err::Io; std::lock_guard g(c.m); if (!parts.count(id)) c.open++; parts[id].assign(n, 0); return Err::Ok; }
    Err writePart(const ContentId& id, u64 off, const void* d, size_t n) override {
        if (bad("write") && off) return Err::Io;
        auto& p = parts.at(id);
        if (off + n > p.size()) return Err::Io;
        memcpy(p.data() + off, d, n);
        return Err::Ok;
    }
    void dropPart(const ContentId& id) override { std::lock_guard g(c.m); if (parts.erase(id)) c.open--; }
    Err unmarkCard(u8* head) override {
        if (bad("mark")) return Err::Io;
        if (memcmp(head + 0x200, "NCA3", 4) == 0) { if (head[0x204] > 1) return Err::Damaged; std::lock_guard g(c.m); if (head[0x204]) c.unmarked++; head[0x204] = 0; }
        return Err::Ok;
    }
    bool refusedChanged() override { return bad("meta"); }
    Err readMeta(const ContentId& id, std::vector<u8>& o) override { if (bad("meta")) return Err::Io; o = parts.at(id); return Err::Ok; }
    Err readControl(const ContentId& id, u64, std::vector<u8>& n, std::vector<u8>& icon) override {
        if (bad("control")) return Err::Io;
        n = parts.at(id);
        icon = {0xFF, 0xD8};
        return Err::Ok;
    }
    Err installedVersion(const MetaKey& k, bool* there, u32* v) override {
        std::lock_guard g(c.m);
        *there = false;
        for (auto& [r, x] : c.records) if (r.first == k.id) { *there = true; *v = r.second; }
        return Err::Ok;
    }
    Err importTicket(const std::vector<u8>& t, const std::vector<u8>& ce) override { if (bad("ticket") || t.empty() || ce.empty()) return Err::Io; c.tickets++; if (ticketSize(t)) { LicenceId id; memcpy(id.data(), t.data() + 0x2A0, 16); c.licences[id] = {t, ce}; } return Err::Ok; }
    Err commitPart(const ContentId& id) override { if (bad("commit")) return Err::Io; std::lock_guard g(c.m); c.installed[id] = std::move(parts.at(id)); parts.erase(id); c.open--; return Err::Ok; }
    Err putRecord(const MetaKey& k, const std::vector<u8>& r) override { if (bad("record")) return Err::Io; std::lock_guard g(c.m); c.records[{k.id, k.version}] = r; c.keys[{k.id, k.version}] = k; return Err::Ok; }
    Err showOnHome(u64 app, const MetaKey&) override { if (bad("home")) return Err::Io; c.home[app] = "x"; return Err::Ok; }
    void removeOlder(const MetaKey& k, const std::vector<ContentId>& keep) override {
        std::lock_guard g(c.m);
        for (auto it = c.records.begin(); it != c.records.end();) {
            if (it->first.first != k.id || it->first.second == k.version) { ++it; continue; }
            const auto& r = it->second;                       // header 8, extra part, contents
            const u16 ext = u16(r[0] | r[1] << 8), n = u16(r[2] | r[3] << 8);
            for (int i = 0; i < n; i++) {
                ContentId id;
                memcpy(id.data(), r.data() + 8 + ext + i * 0x18, 16);
                if (std::find(keep.begin(), keep.end(), id) == keep.end()) c.installed.erase(id);
            }
            it = c.records.erase(it);
        }
    }
    std::string nameOf(u64) override { return ""; }
    std::string lastError() override { return "2005-0001"; }
};

// The same console as the page "Back Up Games" sees it.
struct FakeShelf : Shelf {
    explicit FakeShelf(FakeConsole& c) : c(c) {}
    FakeConsole& c;
    bool bad(const char* s) { return c.failAt == s; }
    Err titles(std::vector<Owned>& out) override {
        if (bad("list")) return Err::Io;
        std::lock_guard g(c.m);
        std::vector<std::pair<MetaKey, std::vector<u8>>> all;
        for (const auto& [k, r] : c.records) all.push_back({c.keys.at(k), r});
        const size_t installed = all.size();
        all.insert(all.end(), c.card.begin(), c.card.end());
        for (size_t at = 0; at < all.size(); at++) {
            const auto& r = all[at].second;
            Owned t;
            t.key = all[at].first;
            t.onCard = at >= installed;
            const u16 ext = u16(r[0] | r[1] << 8), n = u16(r[2] | r[3] << 8);
            if (t.key.type == kApplication) t.application = t.key.id; else memcpy(&t.application, r.data() + 8, 8);
            for (int i = 0; i < n; i++) { ContentInfo x; memcpy(static_cast<void*>(&x), r.data() + 8 + ext + i * 0x18, 0x18); if (x.type == kProgram && c.inflate > 1) { const u64 n = x.size() * c.inflate; x.sizeLow = u32(n); x.sizeHigh = u8(n >> 32); } t.parts.push_back(x); }
            out.push_back(std::move(t));
        }
        return Err::Ok;
    }
    std::vector<u8> picture;
    bool describe(u64 app, std::string* name, std::string* version, std::vector<u8>* icon) override {
        std::lock_guard g(c.m);
        std::vector<std::pair<MetaKey, std::vector<u8>>> all;
        for (const auto& [k, r] : c.records) all.push_back({c.keys.at(k), r});
        all.insert(all.end(), c.card.begin(), c.card.end());
        auto parts = c.installed;
        parts.insert(c.cardParts.begin(), c.cardParts.end());
        for (const u64 id : {app + 0x800, app}) for (const auto& [k, r] : all) {
            if (k.id != id) continue;
            const u16 ext = u16(r[0] | r[1] << 8), n = u16(r[2] | r[3] << 8);
            for (int i = 0; i < n; i++) { ContentInfo x; memcpy(static_cast<void*>(&x), r.data() + 8 + ext + i * 0x18, 0x18); TitleInfo t; if (x.type == kControl && parts.count(x.id) && parseControl(parts.at(x.id), t)) { *name = t.name; *version = t.version; *icon = picture; return true; } }
        }
        return false;
    }
    int reads = 0;
    Err read(const Owned& t, const ContentId& id, u64 off, void* d, size_t n) override {
        if (bad("read") || (bad("read later") && off)) return Err::Io;
        if (c.slow) std::this_thread::sleep_for(std::chrono::milliseconds(c.slow));
        std::lock_guard g(c.m);
        auto& from = t.onCard ? c.cardParts : c.installed;
        const auto i = from.find(id);
        if (i != from.end() && c.inflate > 1 && off) { memset(d, 7, n); return Err::Ok; }
        if (i != from.end() && c.inflate > 1) { memset(d, 7, n); n = std::min(n, i->second.size()); }
        if (i == from.end() || off + n > i->second.size()) return Err::NotFound;
        memcpy(d, i->second.data() + off, n);
        return Err::Ok;
    }
    Err headOf(const u8* head, LicenceId& id, bool& mark) override { if (bad("head")) return Err::Damaged; id = {}; mark = false; if (!memcmp(head + 0x200, "NCA3", 4)) { memcpy(id.data(), head + 0x230, 16); mark = head[0x204] == 1; } return Err::Ok; }
    Err markCard(u8* head) override { if (bad("mark")) return Err::Damaged; if (!memcmp(head + 0x200, "NCA3", 4)) head[0x204] = 1; return Err::Ok; }
    Err licence(const LicenceId& id, std::vector<u8>& t, std::vector<u8>& ce) override {
        std::lock_guard g(c.m);
        const auto i = c.licences.find(id);
        if (i == c.licences.end() || !commonTicket(i->second.first, id)) return Err::NotFound;
        t = i->second.first; ce = i->second.second;
        return Err::Ok;
    }
    std::string lastError() override { return "2005-0002"; }
};

// ---- building an NSP ----
struct NspMaker {
    u64 id = 0x0500123400000000ull;
    u32 version = 0, needs = 0;
    u8 type = kApplication;
    std::string name = "Test Title", publisher = "LMD555", shown = "1.0.0";
    bool ticket = false, delta = false, packedNames = false, metaFirst = false;
    size_t programSize = 3000000;
    int seed = 1;
    bool card = false;                         // the program carries the mark of a game card
    bool real = false;                         // every part has a head like a real one, with its mark
    bool bareMeta = false;                     // real, from a card, but the description has no mark
    int licence = 0;                           // real: 0 none, 1 for everybody, 2 for one console only
    int addon = 1;                             // which add-on
    std::string breakIt;                       // "hash", "cut", "missing", "metaname", "magic", "overlap"

    static std::string hex(const u8* p, size_t n) { std::string s; char b[3]; for (size_t i = 0; i < n; i++) { snprintf(b, 3, "%02x", p[i]); s += b; } return s; }
    static std::array<u8, 32> sha(const std::vector<u8>& d) { Sha256 s; s.update(d.data(), d.size()); std::array<u8, 32> r; s.finish(r.data()); return r; }
    template <class T> static void put(std::vector<u8>& v, size_t at, T x) { memcpy(v.data() + at, &x, sizeof x); }

    std::vector<std::pair<std::string, std::vector<u8>>> files() {
        std::vector<std::pair<std::string, std::vector<u8>>> f;
        std::vector<Meta::Part> parts;
        LicenceId rights{};
        for (int i = 0; i < 8; i++) rights[size_t(i)] = u8((type == kPatch ? id + 0x800 : type == kAddOn ? id + 0x1000 + u64(addon) : id) >> (56 - 8 * i));
        rights[15] = 5;
        auto top = [&](std::vector<u8>& d, bool mark, bool locked) { memcpy(d.data() + 0x200, "NCA3", 4); d[0x204] = mark; memset(d.data() + 0x230, 0, 16); if (locked) memcpy(d.data() + 0x230, rights.data(), 16); };
        auto add = [&](std::vector<u8> d, u8 kind, bool store) {
            if (real) top(d, card, licence && kind == kProgram);
            Meta::Part p;
            p.hash = sha(d);
            memcpy(p.info.id.data(), p.hash.data(), 16);
            p.info.sizeLow = u32(d.size());
            p.info.type = kind;
            parts.push_back(p);
            if (store) f.push_back({hex(p.info.id.data(), 16) + ".nca", std::move(d)});
        };
        std::vector<u8> prog(programSize), html(70000);
        u32 r = u32(seed) * 2654435761u;
        for (u8& b : prog) { r = r * 1664525 + 1013904223; b = u8(r >> 24); }
        if (card) { memcpy(prog.data() + 0x200, "NCA3\x01", 5); }
        for (size_t i = prog.size() / 3; i < prog.size() / 2; i++) prog[i] = u8(i >> 9);      // something that can be compressed
        for (u8& b : html) { r = r * 1664525 + 1013904223; b = u8(r >> 24); }
        add(prog, kProgram, true);
        std::vector<u8> nacp(0x4000);
        if (!packedNames) { memcpy(nacp.data() + 0x300, name.data(), name.size()); memcpy(nacp.data() + 0x500, publisher.data(), publisher.size()); }
        else {
            std::vector<u8> t(0x300 * 32), o(0x3000);
            memcpy(t.data(), name.data(), name.size()); memcpy(t.data() + 0x200, publisher.data(), publisher.size());
            z_stream z{}; z.next_in = t.data(); z.avail_in = uInt(t.size()); z.next_out = o.data() + 2; z.avail_out = 0x2FFE;
            deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY); deflate(&z, Z_FINISH); deflateEnd(&z);
            put(o, 0, u16(z.total_out)); memcpy(nacp.data(), o.data(), o.size()); nacp[0x3215] = 1;
        }
        memcpy(nacp.data() + 0x3060, shown.data(), shown.size());
        nacp[0x3FFF] = u8(seed);
        add(nacp, kControl, true);
        add(html, 4, breakIt != "missing");
        if (delta) add(std::vector<u8>(1000, 7), kDeltaFragment, false);
        const u16 ext = 0x18;
        std::vector<u8> m(0x20 + ext + parts.size() * 0x38 + 0x20);
        put(m, 0, type == kPatch ? id + 0x800 : type == kAddOn ? id + 0x1000 + u64(addon) : id);
        put(m, 8, version); m[0xC] = type; put(m, 0xE, ext); put(m, 0x10, u16(parts.size())); m[0x14] = 5;
        put(m, 0x20, type == kApplication ? id + 0x800 : id);
        put(m, 0x28, needs);
        for (size_t i = 0; i < parts.size(); i++) { memcpy(m.data() + 0x38 + i * 0x38, parts[i].hash.data(), 32); memcpy(m.data() + 0x38 + i * 0x38 + 32, &parts[i].info, 0x18); }
        if (real) { m.resize(0x600); top(m, card && !bareMeta, false); }
        auto h = sha(m);
        if (breakIt == "metaname") h[0] ^= 1;
        std::pair<std::string, std::vector<u8>> meta{hex(h.data(), 16) + ".cnmt.nca", m};
        if (breakIt == "hash") f[0].second[programSize / 2] ^= 1;
        if (metaFirst) f.insert(f.begin(), meta); else f.push_back(meta);
        if (ticket) { f.push_back({"0500123400000000000000000000000a.tik", std::vector<u8>(0x2C0, 1)}); f.push_back({"0500123400000000000000000000000a.cert", std::vector<u8>(0x700, 2)}); }
        if (real && licence) {
            std::vector<u8> t(0x2C0), ce(0x700);
            put(t, 0, u32(0x10004)); t[0x281] = licence == 2; memcpy(t.data() + 0x2A0, rights.data(), 16);
            for (size_t i = 0x180; i < 0x200; i++) t[i] = u8(i * 7);
            ce[1] = 1; ce[3] = 0; ce[0x240 + 0x43] = 1;                                   // RSA-4096 over an RSA-2048 key, then RSA-2048 over another
            ce[0x401] = 1; ce[0x403] = 1; ce[0x400 + 0x140 + 0x43] = 1;
            f.push_back({hex(rights.data(), 16) + ".tik", t}); f.push_back({hex(rights.data(), 16) + ".cert", ce});
        }
        f.push_back({"readme.xml", std::vector<u8>(33, 'x')});
        f.push_back({"empty.txt", {}});
        return f;
    }
    static std::vector<u8> pack(const std::vector<std::pair<std::string, std::vector<u8>>>& f, const std::string& breakIt = "") {
        std::string names;
        std::vector<u8> h(16 + f.size() * 24);
        u64 off = 0;
        for (size_t i = 0; i < f.size(); i++) {
            put(h, 16 + i * 24, breakIt == "overlap" && i ? off - 5 : off);
            put(h, 24 + i * 24, u64(f[i].second.size()));
            put(h, 32 + i * 24, u32(names.size()));
            names += f[i].first + '\0';
            off += f[i].second.size();
        }
        while ((h.size() + names.size()) % 32) names += '\0';
        memcpy(h.data(), breakIt == "magic" ? "HFS0" : "PFS0", 4);
        put(h, 4, u32(f.size())); put(h, 8, u32(names.size()));
        h.insert(h.end(), names.begin(), names.end());
        for (auto& x : f) h.insert(h.end(), x.second.begin(), x.second.end());
        if (breakIt == "cut") h.resize(h.size() - 100000);
        return h;
    }
    std::vector<u8> make() { return pack(files(), breakIt); }

    using Files = std::vector<std::pair<std::string, std::vector<u8>>>;
    // A part as NCZ: some ranges encrypted, some not, the first one perhaps beginning inside the uncompressed start.
    // exponent 0: one stream, otherwise blocks of 2^exponent bytes.
    static std::vector<u8> compress(const std::vector<u8>& nca, int exponent, u32 seed, const std::string& breakIt = "") {
        std::mt19937 r(seed);
        std::vector<u8> out(nca.begin(), nca.begin() + 0x4000), plain = nca;
        struct S { u64 off, size, crypto, zero; u8 key[16], counter[16]; };
        std::vector<S> list;
        u64 at = seed % 3 == 0 ? 0x4000 : seed % 3 == 1 ? 0xC00 : 0x4000 + 0x200 * (1 + r() % 9);     // the last: a gap
        while (at < nca.size()) {
            S s{at, std::min<u64>(nca.size() - at, 0x10 * (1 + r() % 20000)), 1 + r() % 4, 0, {}, {}};
            if (list.size() > 30) s.size = nca.size() - at;
            for (u8& b : s.key) b = u8(r());
            for (int i = 0; i < 8; i++) s.counter[i] = u8(r());
            if (s.crypto >= 3) { AesCtr c(s.key, s.counter); c.seek(s.off); c.run(plain.data() + s.off, s.size); }
            list.push_back(s);
            at += s.size;
        }
        auto add = [&](const void* p, size_t n) { const u8* q = static_cast<const u8*>(p); out.insert(out.end(), q, q + n); };
        const u64 count = list.size();
        add(breakIt == "nczmagic" ? "NCZSECTX" : "NCZSECTN", 8); add(&count, 8); add(list.data(), list.size() * sizeof(S));
        const u8* src = plain.data() + 0x4000;
        const size_t n = plain.size() - 0x4000;
        auto press = [](const u8* d, size_t k, int level) { std::vector<u8> z(ZSTD_compressBound(k)); z.resize(ZSTD_compress(z.data(), z.size(), d, k, level)); return z; };
        if (!exponent) { const auto z = press(src, n, 19); add(z.data(), z.size()); }
        else {
            const size_t bs = size_t(1) << exponent;
            std::vector<std::vector<u8>> z;
            std::vector<u32> sizes;
            for (size_t i = 0; i < n; i += bs) { const size_t k = std::min(bs, n - i); auto x = press(src + i, k, 5); if (x.size() >= k) x.assign(src + i, src + i + k); sizes.push_back(u32(x.size())); z.push_back(std::move(x)); }
            const u8 h[4] = {2, 1, 0, u8(exponent)};
            const u32 blocks = u32(z.size());
            const u64 size = n;
            add("NCZBLOCK", 8); add(h, 4); add(&blocks, 4); add(&size, 8); add(sizes.data(), sizes.size() * 4);
            for (auto& x : z) add(x.data(), x.size());
        }
        if (breakIt == "nczcut") out.resize(out.size() - 1000);
        if (breakIt == "nczbit") out[out.size() - 5000] ^= 4;
        if (breakIt == "nczmore") out.insert(out.end(), 700, 9);
        return out;
    }
    // As the tool nsz does it: only the large parts.
    Files packed(int exponent) {
        Files f = files();
        for (auto& [name, d] : f) if (d.size() > 0x5000 && endsWith(name, ".nca")) { d = compress(d, exponent, u32(seed) + u32(d.size()), breakIt); name.back() = 'z'; }
        return f;
    }
    static std::vector<u8> hfs(const Files& f, const std::string& breakIt = "") {
        std::string names;
        std::vector<u8> h(16 + f.size() * 0x40);
        u64 off = 0;
        for (size_t i = 0; i < f.size(); i++) {
            const size_t e = 16 + i * 0x40;
            put(h, e, off); put(h, e + 8, u64(f[i].second.size())); put(h, e + 16, u32(names.size())); put(h, e + 20, u32(std::min<size_t>(0x200, f[i].second.size())));
            names += f[i].first + '\0';
            off += f[i].second.size();
        }
        while ((h.size() + names.size()) % 0x200) names += '\0';
        memcpy(h.data(), breakIt == "hfs" ? "PFS0" : "HFS0", 4);
        put(h, 4, u32(f.size())); put(h, 8, u32(names.size()));
        h.insert(h.end(), names.begin(), names.end());
        for (auto& x : f) h.insert(h.end(), x.second.begin(), x.second.end());
        return h;
    }
    // A game card image. keys: with the 0x1000 bytes in front. padding: unused rest of the card.
    static std::vector<u8> cardImage(const Files& f, bool keys, size_t padding, const std::string& breakIt = "") {
        Files areas{{"update", hfs({{"x.nca", std::vector<u8>(300000, 5)}})}, {"normal", hfs({{"y.nca", {}}})}, {"logo", hfs({{"z", std::vector<u8>(100, 1)}})}};
        if (breakIt != "nosecure") areas.push_back({"secure", hfs(f, breakIt)});
        std::vector<u8> img(keys ? 0x1000 : 0), head(0xF000);
        memcpy(head.data() + 0x100, breakIt == "cardmagic" ? "HAED" : "HEAD", 4);
        put(head, 0x130, u64(breakIt == "cardroot" ? 0x7FFFFFFFFFFFFFFF : 0xF000));
        img.insert(img.end(), head.begin(), head.end());
        const auto root = hfs(areas);
        img.insert(img.end(), root.begin(), root.end());
        img.insert(img.end(), padding, 0xFF);
        if (breakIt == "cardcut") img.resize(img.size() - 200000);
        return img;
    }
};

// Puts a game card into the slot. Its parts lie there as they were made, with their marks.
inline void putCard(FakeConsole& c, std::vector<NspMaker> titles) {
    std::lock_guard g(c.m);
    c.card.clear(); c.cardParts.clear();
    for (NspMaker& m : titles) {
        ContentInfo self;
        Meta meta;
        for (auto& [n, d] : m.files()) {
            if (!endsWith(n, ".nca")) { if (endsWith(n, ".tik")) { LicenceId id; memcpy(id.data(), d.data() + 0x2A0, 16); c.licences[id].first = d; } if (endsWith(n, ".cert")) for (auto& [id, l] : c.licences) if (l.second.empty()) l.second = d; continue; }
            ContentId id;
            for (size_t i = 0; i < 16; i++) id[i] = u8(std::stoi(n.substr(i * 2, 2), nullptr, 16));
            if (endsWith(n, ".cnmt.nca")) { parseMeta(d, meta); self.id = id; self.sizeLow = u32(d.size()); self.type = kMeta; }
            c.cardParts[id] = d;
        }
        c.card.push_back({meta.key, meta.record(self)});
    }
}

}  // namespace nxd
