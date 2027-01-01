// Making files from installed titles: what comes out must be what went in, byte for byte, and must install again.
// SPDX-License-Identifier: GPL-2.0-only
#include "fake_target.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/worker.hpp"
#include "platform/host/host.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace nxd;
namespace fs = std::filesystem;
static int g_checks = 0, g_bad = 0;
#define CHECK(x) do { g_checks++; if (!(x)) { g_bad++; std::cout << "  WRONG, line " << __LINE__ << ": " #x "\n"; } } while (0)
#define SAME(a, b) do { g_checks++; if (!((a) == (b))) { g_bad++; std::cout << "  WRONG, line " << __LINE__ << ": " #a " is " << (a) << ", not " << (b) << "\n"; } } while (0)

using Files = NspMaker::Files;

struct Bench {
    std::string dir = "/tmp/nxd-pack";
    HostFs card{dir};
    FakeConsole home;
    SdStore sd{card, nullptr};
    int told = 0;
    std::unique_ptr<Packer> p;
    Bench() {
        fs::remove_all(dir);
        fs::create_directories(dir);
        p = std::make_unique<Packer>([this](std::unique_ptr<Shelf>& s, std::string* why) { if (home.failAt == "open") { *why = "The console doesn't show its titles right now"; return Err::Io; } s = std::make_unique<FakeShelf>(home); return Err::Ok; }, sd);
        p->onCardChanged = [this](const std::string& d) { told += d == Packer::kDir; };
    }
    std::string installAll(const std::vector<u8>& file, FakeConsole& to) {
        NspSink s(std::make_unique<FakeTarget>(to), file.size());
        Err e = Err::Ok;
        for (size_t at = 0; at < file.size() && e == Err::Ok; at += 700001) e = s.write(file.data() + at, std::min<size_t>(700001, file.size() - at));
        if (e == Err::Ok) e = s.finish();
        if (e == Err::Ok) e = s.install();
        return e == Err::Ok ? "" : s.note().empty() ? "?" : s.note();
    }
    void put(const NspMaker& m, bool asCard = false) { NspMaker x = m; const std::string why = installAll(asCard ? NspMaker::cardImage(x.files(), false, 0) : x.make(), home); g_checks++; if (!why.empty()) { g_bad++; std::cout << "  WRONG: not installed: " << why << "\n"; } }
    void list() { p->reload(); while (p->loading()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    Packer::View till(std::initializer_list<Packer::Step> s) { for (int i = 0; i < 20000; i++) { const auto v = p->view(); if (std::find(s.begin(), s.end(), v.step) != s.end()) return v; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } std::cout << "  WRONG: hangs\n"; exit(1); }
    Packer::View look(size_t i = 0) { list(); p->look(p->games().at(i).id); return till({Packer::Choose, Packer::Failed, Packer::Off}); }
    Packer::View make(Wanted w, size_t i = 0) {
        const auto v = look(i);
        if (v.step != Packer::Choose) return v;
        const u64 size = p->fileSize(w);
        CHECK(p->start(w));
        const auto r = till({Packer::Done, Packer::Failed, Packer::Off});
        if (r.step == Packer::Done) { SAME(fs::file_size(dir + r.path), size + (r.path.ends_with(".xci") && !w.card ? fs::file_size(dir + r.path) - size : 0)); SAME(fs::file_size(dir + r.path), r.total); }
        return r;
    }
    std::vector<u8> file(const Packer::View& v) { std::ifstream f(dir + v.path, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
    size_t left() { size_t n = 0; for (auto& x : fs::recursive_directory_iterator(dir)) n += x.is_regular_file(); return n; }     // files on the card
};

// The parts of a file, read by the letter of the format.
static std::map<std::string, std::vector<u8>> open(const std::vector<u8>& f) {
    auto r32 = [&](size_t a) { u32 v; memcpy(&v, f.data() + a, 4); return v; };
    auto r64 = [&](size_t a) { u64 v; memcpy(&v, f.data() + a, 8); return v; };
    auto sum = [&](size_t a, size_t n) { Sha256 s; s.update(f.data() + a, n); std::array<u8, 32> r; s.finish(r.data()); return r; };
    std::map<std::string, std::vector<u8>> out;
    auto list = [&](size_t at, size_t entry, bool card) {
        std::map<std::string, std::pair<u64, u64>> x;
        const u32 n = r32(at + 4), names = r32(at + 8);
        const size_t text = at + 16 + n * entry, data = text + names;
        u64 end = 0;
        for (u32 i = 0; i < n; i++) {
            const size_t e = at + 16 + i * entry;
            const u64 off = r64(e), size = r64(e + 8);
            CHECK(off >= end && data + off + size <= f.size());
            end = off + size;
            if (card) { const u32 k = r32(e + 20); CHECK(k && k <= size && !memcmp(sum(data + off, k).data(), f.data() + e + 32, 32)); }
            x[reinterpret_cast<const char*>(f.data()) + text + r32(e + 16)] = {data + off, size};
        }
        return x;
    };
    std::map<std::string, std::pair<u64, u64>> x;
    if (!memcmp(f.data(), "PFS0", 4)) x = list(0, 24, false);
    else {
        CHECK(!memcmp(f.data() + 0x100, "HEAD", 4));
        const size_t root = r64(0x130);
        CHECK(!memcmp(f.data() + root, "HFS0", 4) && !memcmp(sum(root, r64(0x138)).data(), f.data() + 0x140, 32));
        SAME((u64(r32(0x118)) + 1) * 0x200, f.size());
        const auto areas = list(root, 0x40, true);
        SAME(areas.size(), size_t(3)); CHECK(areas.count("update") && areas.count("normal"));
        SAME(u64(r32(0x104)) * 0x200, areas.at("secure").first);
        x = list(areas.at("secure").first, 0x40, true);
    }
    for (auto& [n, a] : x) out[n].assign(f.begin() + long(a.first), f.begin() + long(a.first + a.second));
    return out;
}
// Everything that makes up the title in the original file.
static std::map<std::string, std::vector<u8>> parts(std::initializer_list<NspMaker> m) { std::map<std::string, std::vector<u8>> r; for (NspMaker x : m) for (auto& [n, d] : x.files()) if (n.size() > 30) r[n] = d; return r; }

static void roundTrip() {
    Bench b;
    NspMaker g, u, a1, a2;
    for (NspMaker* m : {&g, &u, &a1, &a2}) m->real = true;
    g.name = "Hazelfield: Patinée/Café?"; g.licence = 1;
    u.type = kPatch; u.version = 2 << 16; u.seed = 5; u.licence = 1; u.delta = true; u.shown = "1.2.0"; u.name = g.name;
    a1.type = a2.type = kAddOn; a1.seed = 6; a2.seed = 7; a2.addon = 2; a1.licence = 1; a1.programSize = 90000; a2.programSize = 5000001;
    for (auto* m : {&g, &u, &a1, &a2}) b.put(*m);
    NspMaker o; o.id = 0x0100777000000000; o.name = "another"; o.real = true; o.seed = 30;
    b.put(o);
    b.list();
    const auto games = b.p->games();
    SAME(games.size(), size_t(2));
    SAME(games[0].name, std::string("another")); SAME(games[1].name, g.name); SAME(games[1].version, std::string("1.2.0")); SAME(games[1].addons.size(), size_t(2));
    const auto v = b.look(1);
    SAME(int(v.step), int(Packer::Choose)); SAME(v.parts.count, 1); SAME(v.update.count, 1); SAME(v.addons.count, 2); SAME(v.addons.locked, 0);
    CHECK(!v.parts.fromCard && !v.update.fromCard && !v.addons.fromCard && v.parts.size + v.update.size + v.addons.size == games[1].size());
    b.p->close();
    const auto before = b.home.installed;
    for (const bool card : {false, true}) for (int mask = 1; mask < 8; mask++) {
        const auto r = b.make({(mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0, card}, 1);
        SAME(int(r.step), int(Packer::Done));
        if (r.step != Packer::Done) { std::cout << "  " << r.note << "\n"; continue; }
        const bool newest = mask & 2;
        const std::string want = std::string("Hazelfield Patinée Café") + (newest ? " 1.2.0" : "") + " [0500123400000000]";
        CHECK(baseName(r.path).starts_with(want) && r.path.ends_with(card ? ".xci" : ".nsp"));
        const auto f = b.file(r);
        auto is = open(f), should = parts({});
        if (mask & 1) should.merge(parts({g}));
        if (mask & 2) should.merge(parts({u}));
        if (mask & 4) should.merge(parts({a1, a2}));
        CHECK(is == should);
        // and it installs again, on an empty console, as the same titles
        FakeConsole other;
        SAME(b.installAll(f, other), std::string());
        SAME(other.records.size(), size_t((mask & 1) + (mask >> 1 & 1) + (mask & 4 ? 2 : 0)));
        for (auto& [id, d] : other.installed) CHECK(b.home.installed.at(id) == d);
        for (auto& [k, rec] : other.records) CHECK(b.home.records.at(k) == rec);
        SAME(other.unmarked, 0);
        if (mask == 7) { fs::create_directories("build/pack-sample"); std::ofstream(card ? "build/pack-sample/all.xci" : "build/pack-sample/all.nsp", std::ios::binary).write(reinterpret_cast<const char*>(f.data()), long(f.size())); }
        b.p->close();
    }
    CHECK(b.home.installed == before);                                       // nothing on the console has changed
    SAME(b.left(), size_t(14)); SAME(b.told, 14);                            // every one got a name of its own
    // nothing chosen: nothing happens
    b.look(1);
    CHECK(!b.p->start({false, false, false, false}) && b.p->view().step == Packer::Choose);
}

// Installed from a card file: the changed marks are set back, and only an XCI is offered.
static void fromCard() {
    for (const bool bare : {false, true}) {
        Bench b;
        NspMaker g, u;
        g.real = u.real = true; g.card = true; g.bareMeta = bare;
        u.type = kPatch; u.version = 1 << 16; u.seed = 9; u.licence = 1;
        b.put(g, true); b.put(u);
        CHECK(b.home.unmarked > 2);
        const auto v = b.look();
        SAME(v.parts.fromCard, !bare); CHECK(!v.update.fromCard);
        CHECK(Packer::onlyCard(v, {}) == !bare && !Packer::onlyCard(v, {false, true, true, false}));
        b.p->close();
        for (const bool card : {true, false}) {                              // NSP was asked for: it becomes an XCI all the same
            const auto r = b.make({true, true, true, card});
            SAME(int(r.step), int(Packer::Done));
            CHECK(r.path.ends_with(".xci"));
            const auto f = b.file(r);
            CHECK(open(f) == parts({g, u}));
            FakeConsole other;
            SAME(b.installAll(f, other), std::string());
            CHECK(other.installed == b.home.installed);
            b.p->close();
        }
        const auto r = b.make({false, true, true, false});                   // the update alone can be an NSP
        CHECK(r.step == Packer::Done && r.path.ends_with(".nsp") && open(b.file(r)) == parts({u}));
        b.p->close();
        SAME(b.left(), size_t(3));
    }
}

// A game card in the slot, alone and together with what is installed.
static void gameCard() {
    Bench b;
    NspMaker g, u, a, old;
    for (NspMaker* m : {&g, &u, &a, &old}) m->real = true;
    g.card = true; g.name = "Cardfield";
    u.type = kPatch; u.version = 2 << 16; u.seed = 5; u.licence = 1; u.shown = "1.2.0"; u.name = g.name;
    a.type = kAddOn; a.seed = 6;
    old.type = kPatch; old.version = 1 << 16; old.seed = 8; old.card = true; old.name = g.name;       // an older update on the card itself
    b.list();
    CHECK(b.p->games().empty() && b.p->listError().empty());
    putCard(b.home, {g, old});
    b.list();
    SAME(b.p->games().size(), size_t(1)); CHECK(b.p->games().at(0).game.at(0).onCard); SAME(b.p->games().at(0).name, g.name);
    const auto v = b.look();
    CHECK(v.step == Packer::Choose && v.parts.fromCard && v.parts.onCard && v.update.fromCard && Packer::onlyCard(v, {}));
    b.p->close();
    for (const bool card : {true, false}) {                                 // whatever was asked for: an XCI
        const auto r = b.make({true, true, true, card});
        CHECK(r.step == Packer::Done && r.path.ends_with(".xci") && open(b.file(r)) == parts({g, old}));
        FakeConsole other;
        SAME(b.installAll(b.file(r), other), std::string());
        SAME(other.records.size(), size_t(2)); CHECK(other.unmarked > 4);
        b.p->close();
    }
    // a newer update and an add-on are installed: one file with all of it
    b.put(u); b.put(a);
    const auto r = b.make({});
    CHECK(r.step == Packer::Done && r.path.ends_with(".xci") && open(b.file(r)) == parts({g, u, a}));
    FakeConsole other;
    SAME(b.installAll(b.file(r), other), std::string());
    SAME(other.records.size(), size_t(3));
    b.p->close();
    // the same game installed from the shop for this console only: the card has the original, and that one is used
    NspMaker shop = g; shop.card = false; shop.licence = 2;
    b.put(shop);
    const auto w = b.look();
    CHECK(w.step == Packer::Choose && w.parts.open() && w.parts.onCard && w.parts.count == 1);
    b.p->close();
    // taken out before, and in the middle
    const size_t files = b.left();
    { std::lock_guard k(b.home.m); b.home.records.clear(); }
    b.list();
    b.p->look(b.p->games().at(0).id);
    b.till({Packer::Choose});
    b.home.failAt = "read later";
    CHECK(b.p->start({}));
    const auto x = b.till({Packer::Done, Packer::Failed});
    CHECK(x.step == Packer::Failed && x.note == "The game card can't be read any more (2005-0002)");
    std::cout << "    taken out: \"" << x.note << "\"\n";
    b.p->close();
    b.home.failAt = "read";
    b.p->look(b.p->games().at(0).id);
    const auto y = b.till({Packer::Choose, Packer::Failed});
    CHECK(y.step == Packer::Failed && y.note == "The game card can't be read. Take it out and put it in again");
    SAME(b.left(), files);
    b.home.failAt.clear();
    b.p->close();
    putCard(b.home, {});
    b.list();
    CHECK(b.p->games().empty());
}

// Licences for one console only never get into a file.
static void bound() {
    Bench b;
    NspMaker g, u, a1, a2;
    for (NspMaker* m : {&g, &u, &a1, &a2}) m->real = true;
    g.licence = 2; u.type = kPatch; u.version = 1 << 16; u.seed = 3; u.licence = 1; a1.type = a2.type = kAddOn; a2.addon = 2; a1.seed = 4; a2.seed = 5; a1.licence = 2;
    for (auto* m : {&g, &u, &a1, &a2}) b.put(*m);
    const auto v = b.look();
    SAME(int(v.step), int(Packer::Choose));
    CHECK(!v.parts.open() && v.update.open() && v.addons.open()); SAME(v.addons.locked, 1);
    SAME(v.parts.why, std::string("Bought for this console only"));
    b.p->close();
    const auto r = b.make({});
    SAME(int(r.step), int(Packer::Done));
    const auto f = open(b.file(r));
    CHECK(f == parts({u, a2}));
    for (auto& [n, d] : f) if (endsWith(n, ".tik")) CHECK(d[0x281] == 0);
    b.p->close();
    // only the game: nothing can leave
    Bench c;
    c.put(g);
    const auto w = c.look();
    SAME(int(w.step), int(Packer::Failed)); SAME(w.note, std::string("Bought for this console only"));
    CHECK(w.bound);
    c.p->close();
    SAME(c.left(), size_t(0));
    // a licence that is gone altogether
    c.home.licences.clear();
    SAME(int(c.look().step), int(Packer::Failed));
}

static void trouble() {
    NspMaker g;
    g.real = true; g.programSize = 30000000;
    auto refused = [&](const char* what, std::function<void(Bench&)> f, const char* note) {
        Bench b;
        b.put(g);
        f(b);
        b.list();
        Packer::View r;
        if (!b.p->games().empty()) { b.p->look(b.p->games()[0].id); r = b.till({Packer::Choose, Packer::Failed}); if (r.step == Packer::Choose) { b.p->start({}); r = b.till({Packer::Done, Packer::Failed, Packer::Off}); } }
        else r.note = b.p->listError(), r.step = Packer::Failed;
        g_checks++;
        const bool ok = r.step == Packer::Failed && r.note.find(note) != std::string::npos && b.left() == 0;
        if (!ok) g_bad++;
        std::cout << (ok ? "    " : "  WRONG: ") << what << ": \"" << r.note << "\"" << (ok ? "" : ", files left: " + std::to_string(b.left())) << "\n";
    };
    auto program = [](Bench& b) -> std::vector<u8>& { for (auto& [id, d] : b.home.installed) if (d.size() == 30000000) return d; abort(); };
    refused("a byte is different", [&](Bench& b) { program(b)[20000000] ^= 1; }, "changed on this console");
    refused("the head was changed", [&](Bench& b) { program(b)[0x250] ^= 1; }, "changed on this console");
    refused("the description was changed", [&](Bench& b) { for (auto& [id, d] : b.home.installed) if (d.size() == 0x600) d[0x40] ^= 1; }, "Was changed on this console");
    refused("a part is gone", [&](Bench& b) { for (auto i = b.home.installed.begin(); i != b.home.installed.end(); ++i) if (i->second.size() == 30000000) { b.home.installed.erase(i); break; } }, "Can't be read");
    refused("reading fails", [&](Bench& b) { b.home.failAt = "read"; }, "Can't be read");
    refused("reading fails later", [&](Bench& b) { b.home.failAt = "read later"; }, "can't be read (2005-0002)");
    refused("no list", [&](Bench& b) { b.home.failAt = "list"; }, "list of titles can't be read");
    refused("no service", [&](Bench& b) { b.home.failAt = "open"; }, "doesn't show its titles");
    refused("full card", [&](Bench& b) { b.card.freeSpace = 1000000; }, "Needs 28.7 MB, but the SD Card has only 977 KB free");
    refused("the card breaks", [&](Bench& b) { b.card.failAfter = 9000000; }, "Writing to the SD Card failed");
    {   // cancelled: nothing stays
        Bench b;
        b.put(g);
        b.look();
        b.home.slow = 20;
        CHECK(b.p->start({}));
        while (b.p->view().done < 5000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        b.p->cancel();
        b.till({Packer::Off});
        SAME(b.left(), size_t(0));
        // while it looks
        b.list();
        b.p->look(b.p->games()[0].id);
        b.p->close();
        b.till({Packer::Off, Packer::Choose});
        b.p->close();
        // NXDrop is closed in the middle
        b.look();
        CHECK(b.p->start({}));
        while (b.p->view().done < 5000000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        b.p.reset();
        SAME(b.left(), size_t(0));
    }
    {   // without checking, and with a skipped check: the file stays
        Bench b;
        b.put(g);
        b.p->check = false;
        CHECK(b.make({}).step == Packer::Done);
        SAME(b.left(), size_t(1));
    }
}

static void tickets() {
    std::vector<u8> d(0x1000);
    SAME(ticketSize(d), size_t(0)); SAME(certSize(d), size_t(0)); SAME(ticketSize({}), size_t(0)); SAME(certSize({1, 2}), size_t(0));
    NspMaker m; m.real = true; m.licence = 1;
    for (auto& [n, f] : m.files()) {
        if (endsWith(n, ".tik")) { auto x = f; x.resize(0x1000); SAME(ticketSize(x), size_t(0x2C0)); x[0x2B4] = 0x40; SAME(ticketSize(x), size_t(0x300)); LicenceId id; memcpy(id.data(), x.data() + 0x2A0, 16); CHECK(commonTicket(x, id)); x[0x281] = 1; CHECK(!commonTicket(x, id)); x[0x281] = 0; id[3] ^= 1; CHECK(!commonTicket(x, id)); }
        if (endsWith(n, ".cert")) { auto x = f; x.resize(0x4000); SAME(certSize(x), size_t(0x700)); x.resize(0x6FF); SAME(certSize(x), size_t(0x400)); }
    }
    std::mt19937 r(1);
    for (int i = 0; i < 20000; i++) { std::vector<u8> x(r() % 0x900); for (u8& b : x) b = u8(r() % 4 ? 0 : r()); if (x.size() > 4) { x[0] = u8(r() % 7); x[1] = 0; x[2] = 1; } CHECK(ticketSize(x) <= x.size() && certSize(x) <= x.size()); }
}

int main() {
    struct { const char* n; void (*f)(); } all[] = {{"tickets", tickets}, {"there and back", roundTrip}, {"from a card file", fromCard}, {"a game card", gameCard}, {"bound to the console", bound}, {"trouble", trouble}};
    for (auto& t : all) { const int b = g_bad; std::cout << t.n << "\n"; t.f(); if (g_bad != b) { std::cout << "  FAULTS\n"; for (auto& l : takeLog()) std::cout << "    " << l << "\n"; } else takeLog(); }
    std::cout << "pack: " << g_checks << " checks, " << g_bad << " wrong\n";
    return g_bad ? 1 : 0;
}
