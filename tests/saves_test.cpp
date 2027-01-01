// Tests for saves: backing up, putting back, faults, other tools' files, from console to console.
#include "core/log.hpp"
#include "fake_saves.hpp"
#include "platform/host/host.hpp"
#include "saves/drive.hpp"
#include <arpa/inet.h>
#include <poll.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
using namespace nxd;
namespace fs = std::filesystem;
static int g_checks = 0, g_bad = 0;
#define CHECK(x) do { g_checks++; if (!(x)) { g_bad++; std::cout << "  WRONG: line " << __LINE__ << ": " #x "\n"; } } while (0)
#define SAME(a, b) do { g_checks++; const auto x_ = (a); const auto y_ = (b); if (!(x_ == y_)) { g_bad++; std::cout << "  WRONG: line " << __LINE__ << ": " #a " is " << x_ << ", not " << y_ << "\n"; } } while (0)
constexpr u64 A = 0x01007EF00011E000, B = 0x0100000000010000, C = 0x01006F8002326000;
const Uid U{1, 2}, V{3, 4};
static void snooze(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Box {
    std::string dir;
    HostFs card;
    FakeSaves sys;
    std::unique_ptr<Saves> s;
    explicit Box(const std::string& n = "a") : dir("/tmp/nxd-saves-" + n), card(dir) { fs::remove_all(dir); fs::create_directories(dir); }
    void go() { s = std::make_unique<Saves>(card, sys); s->reload(); quiet(); }
    void quiet() { for (int i = 0; i < 2000 && (s->loading() || s->view().running); i++) snooze(5); }
    Saves::View done() { for (int i = 0; i < 6000 && !s->view().ended; i++) snooze(5); quiet(); const auto v = s->view(); s->forget(); return v; }
    size_t strays() { size_t n = 0; for (auto& e : fs::recursive_directory_iterator(dir)) { const std::string f = e.path().filename(); n += f[0] == '.' || f.ends_with(".part"); } return n; }
};
static SaveKey key(u64 app, Uid u = U) { return {app, u, u8(u ? kAccountSave : kDeviceSave), 0}; }

static void zipFiles() {
    HostFs h("/tmp");
    std::mt19937 r(1);
    for (const bool pack : {false, true}) for (int round = 0; round < 20; round++) {
        std::vector<std::pair<std::string, std::vector<u8>>> f;
        for (int i = 0; i < 1 + round; i++) { std::vector<u8> v(r() % (round == 5 ? 5000000 : 70000)); const bool same = i % 3 == 0; for (u8& b : v) b = same ? 7 : u8(r()); f.push_back({"d/file " + std::to_string(i) + " é日本", v}); }
        if (round == 7) f.push_back({"zeros", std::vector<u8>(30000000)});
        f.push_back({"empty", {}});
        h.removeFile("/nxd-t.zip");
        h.create("/nxd-t.zip", 0, false);
        std::unique_ptr<RawFile> o;
        CHECK(h.open("/nxd-t.zip", true, o) == Err::Ok);
        ZipWriter z(*o, pack, "20261230T024500");
        CHECK(z.folder("d") == Err::Ok);
        std::vector<std::pair<std::string, u64>> sizes{{"d/", 0}};
        for (auto& [n, v] : f) { CHECK(z.begin(n) == Err::Ok); for (size_t at = 0; at < v.size();) { const size_t k = std::min<size_t>(v.size() - at, 1 + r() % 900000); CHECK(z.write(v.data() + at, k) == Err::Ok); at += k; } CHECK(z.end() == Err::Ok); sizes.push_back({n, v.size()}); }
        CHECK(z.finish("a comment\n") == Err::Ok);
        const u64 size = o->size();
        o.reset();
        if (!pack) SAME(size, ZipWriter::plainSize(sizes, 10));
        CHECK(system("unzip -tqq /tmp/nxd-t.zip > /dev/null") == 0);                         // somebody else's program agrees
        CHECK(h.open("/nxd-t.zip", false, o) == Err::Ok);
        ZipReader q;
        CHECK(q.open(*o) == Err::Ok);
        SAME(q.items().size(), f.size() + 1); SAME(q.comment(), std::string("a comment\n"));
        for (size_t i = 0; i < f.size(); i++) { std::vector<u8> v; CHECK(q.read(q.items()[i + 1], [&](const u8* d, size_t n) { v.insert(v.end(), d, d + n); return Err::Ok; }) == Err::Ok); CHECK(v == f[i].second); }
        // broken files are found out and never read outside themselves
        std::ifstream in("/tmp/nxd-t.zip", std::ios::binary);
        std::vector<char> all{std::istreambuf_iterator<char>(in), {}};
        if (all.size() < 400000) for (int k = 0; k < 40; k++) {
            auto x = all;
            if (k % 2) x[r() % x.size()] ^= char(1 + r() % 255); else x.resize(r() % x.size());
            std::ofstream("/tmp/nxd-t2.zip", std::ios::binary).write(x.data(), long(x.size()));
            std::unique_ptr<RawFile> g;
            h.open("/nxd-t2.zip", false, g);
            ZipReader p;
            if (p.open(*g) == Err::Ok) for (auto& i : p.items()) if (!i.dir()) { u64 n = 0; if (p.read(i, [&](const u8*, size_t m) { n += m; return Err::Ok; }) == Err::Ok) CHECK(n == i.size); }
        }
    }
    // names that lead out of the folder
    for (const char* bad : {"../x", "/x", "a/../../x", "c:/x", "a//b"}) {
        h.removeFile("/nxd-t.zip"); h.create("/nxd-t.zip", 0, false);
        std::unique_ptr<RawFile> o;
        h.open("/nxd-t.zip", true, o);
        ZipWriter z(*o, false, ""); z.begin(bad); z.write("x", 1); z.end(); z.finish("");
        ZipReader q;
        CHECK(q.open(*o) == Err::BadName);
    }
}

static void backUpAndRestore() {
    Box b;
    b.sys.make(A, "The Legend of Zebra: Breath of the Wild\xE2\x84\xA2", U, 1, 40, 300000);
    b.sys.make(B, "Tiny", U, 2, 1, 100);
    b.sys.make(C, "Animal: Island", {}, 3, 12, 6000000, 0, 0x80000);        // one save for the whole console, a small journal
    b.go();
    SAME(b.s->rows().size(), size_t(3));
    for (auto& r : b.s->rows()) CHECK(r.ready && r.files && r.bytes && r.last.empty());
    const auto first = b.sys.all;
    CHECK(b.s->startBackup({key(A), key(B), key(C, {})}));
    CHECK(!b.s->startBackup({key(A)}));                                      // one thing at a time
    auto v = b.done();
    SAME(v.results.size(), size_t(3));
    for (auto& r : v.results) { CHECK(r.ok); if (!r.ok) std::cout << r.name << ": " << r.note << "\n"; }
    CHECK(b.sys.all == first && b.strays() == 0);
    auto bk = b.s->backups(key(A));
    SAME(bk.size(), size_t(1));
    std::cout << "    " << bk[0].path << "\n    " << b.s->backups(key(C, {}))[0].path << "\n";
    CHECK(!b.s->rows()[0].last.empty());
    // play on, then go back
    b.sys.make(A, "The Legend of Zebra: Breath of the Wild\xE2\x84\xA2", U, 99, 7, 90000);
    const FakeSave later = b.sys.all[key(A)];
    CHECK(b.s->startRestore({{bk[0].path, key(A)}}));
    v = b.done();
    CHECK(v.results.size() == 1 && v.results[0].ok);
    CHECK(b.sys.all[key(A)] == first.at(key(A)) && b.sys.misuse == 0 && b.strays() == 0);
    // what was there before is kept
    bk = b.s->backups(key(A));
    SAME(bk.size(), size_t(2));
    CHECK(bk[0].note.before);
    CHECK(b.s->startRestore({{bk[0].path, key(A)}}) && b.done().results[0].ok && b.sys.all[key(A)] == later);
    // large files through a small journal
    b.sys.all[key(C, {})].files.clear();
    b.sys.all[key(C, {})].files["/x"] = {1};
    CHECK(b.s->startRestore({{b.s->backups(key(C, {}))[0].path, key(C, {})}}) && b.done().results[0].ok);
    CHECK(b.sys.all[key(C, {})] == first.at(key(C, {})) && b.sys.misuse == 0);
    // copies made by themselves don't pile up, those of the user stay
    for (int i = 0; i < 9; i++) { b.s->startRestore({{b.s->backups(key(A)).back().path, key(A)}}); CHECK(b.done().results.at(0).ok); }
    int before = 0, own = 0;
    for (auto& x : b.s->backups(key(A))) (x.note.before ? before : own)++;
    SAME(before, Saves::kKeepBefore); SAME(own, 1);
    CHECK(b.s->removeBackup(b.s->backups(key(B))[0].path) == Err::Ok && b.s->backups(key(B)).empty());
}

// The things that make other tools fail: a save that is too small for the backup, journals of every size, many files,
// no save yet, a game that isn't installed, another user.
static void anyGame() {
    Box b;
    b.sys.people.push_back({V, "Anna"});
    b.sys.make(A, "Grown", U, 5, 60, 900000);
    b.go();
    b.s->startBackup({key(A)});
    CHECK(b.done().results[0].ok);
    const std::string zip = b.s->backups()[0].path;
    const FakeSave full = b.sys.all[key(A)];
    for (const u64 journal : {0x10000ull, 0x14000ull, 0x20000ull, 0x50000ull, 0x100000ull, 0x4000000ull}) for (const u64 data : {0x20000ull, 0x400000ull, 0x8000000ull}) {
        FakeSave small;
        small.size = {data, journal, A, 1};
        small.files["/old.sav"] = std::vector<u8>(50, 1);
        b.sys.all[key(A)] = small;
        b.s->startRestore({{zip, key(A)}});
        const auto v = b.done();
        CHECK(v.results[0].ok && b.sys.all[key(A)] == full && b.sys.misuse == 0);
        if (!v.results[0].ok) std::cout << "    journal " << journal << " data " << data << ": " << v.results[0].note << "\n";
    }
    // no save there: with the game's own sizes, and without the game
    b.sys.installed[A] = {0x2000000, 0x200000, A, 0};
    b.s->startRestore({{zip, key(A, V)}});
    CHECK(b.done().results[0].ok && b.sys.all[key(A, V)] == full && b.sys.all[key(A, V)].size.data == 0x2000000);
    b.sys.installed.clear();
    b.sys.all.erase(key(A, V));
    b.s->startRestore({{zip, key(A, V)}});
    CHECK(b.done().results[0].ok && b.sys.all[key(A, V)] == full && b.sys.misuse == 0);
    // thousands of small files
    b.sys.make(B, "Many", U, 6, 4000, 900, 0, 0x40000);
    b.s->reload(); b.quiet();
    const FakeSave many = b.sys.all[key(B)];
    b.s->startBackup({key(B)});
    CHECK(b.done().results[0].ok);
    b.sys.make(B, "Many", U, 7, 3000, 900, 0, 0x40000);
    b.s->startRestore({{b.s->backups(key(B))[0].path, key(B)}});
    CHECK(b.done().results[0].ok && b.sys.all[key(B)] == many);
    // names that are nonsense must not stop anything
    b.sys.make(C, std::string("\xFF\xFE\x01\x80 bad \xC3"), U, 8, 3, 100);
    b.s->reload(); b.quiet();
    b.s->startBackup({key(C)});
    CHECK(b.done().results[0].ok);
    // a random crowd
    std::mt19937 r(9);
    for (int i = 0; i < 40; i++) {
        const u64 app = 0x0100500000000000 + u64(i) * 0x2000, journal = 0x4000ull * (4 + r() % 100);
        b.sys.make(app, "G" + std::to_string(i), U, r(), int(1 + r() % 30), 1 + r() % 400000, 0, journal);
        const FakeSave was = b.sys.all[key(app)];
        b.s->startBackup({key(app)}); CHECK(b.done().results.at(0).ok);
        b.sys.make(app, "G" + std::to_string(i), U, r(), int(1 + r() % 30), 1 + r() % 400000, 0, 0x4000ull * (4 + r() % 100));
        b.s->startRestore({{b.s->backups(key(app)).at(0).path, key(app)}});
        CHECK(b.done().results.at(0).ok && b.sys.all[key(app)] == was);
    }
    SAME(b.sys.misuse, 0); SAME(b.strays(), size_t(0));
}

static void faults() {
    Box b;
    b.sys.make(A, "Game", U, 1, 20, 100000);
    b.go();
    b.s->startBackup({key(A)});
    CHECK(b.done().results[0].ok);
    const std::string zip = b.s->backups()[0].path;
    b.sys.make(A, "Game", U, 2, 9, 100000);
    const FakeSave now = b.sys.all[key(A)];
    auto refused = [&](const char* what) {
        b.s->startRestore({{zip, key(A)}});
        const auto v = b.done();
        const bool ok = v.results.size() == 1 && !v.results[0].ok && !v.results[0].note.empty() && b.sys.all[key(A)] == now;
        g_checks++;
        if (!ok) { g_bad++; std::cout << "  WRONG: " << what << "\n"; }
        std::cout << "    " << what << ": \"" << (v.results.empty() ? "?" : v.results[0].note) << "\"\n";
    };
    b.sys.running = {A}; refused("game is open");
    b.s->startBackup({key(A)});
    { const auto v = b.done(); CHECK(!v.results[0].ok); std::cout << "    backing up an open game: \"" << v.results[0].note << "\"\n"; }
    b.sys.running.clear();
    b.sys.failAt = "commit"; refused("commit fails"); b.sys.failAt.clear();
    b.card.removeFile("/switch/NXDrop/Saves/.replacing");
    // writing breaks off in the middle, then works again: the earlier save must be back
    for (int n : {0, 1, 5, 12}) { b.sys.failWriteAfter = n; b.s->startRestore({{zip, key(A)}}); std::thread t([&] { while (b.sys.failWriteAfter != 0) std::this_thread::yield(); while (b.sys.openNow == 0 && b.s->view().running) std::this_thread::yield(); snooze(1); b.sys.failWriteAfter = -1; }); const auto v = b.done(); t.join(); if (v.results[0].ok) { CHECK(b.s->startRestore({{b.s->backups(key(A))[0].path, key(A)}})); b.done(); } b.sys.failWriteAfter = -1; }
    b.sys.all[key(A)] = now;
    // full card
    b.card.freeSpace = 1000000;
    b.s->startBackup({key(A)});
    { const auto v = b.done(); CHECK(!v.results[0].ok); std::cout << "    full card: \"" << v.results[0].note << "\"\n"; }
    refused("full card, restoring");
    b.card.freeSpace = 64ull << 30;
    // damaged backup: nothing is touched
    { std::fstream f(b.dir + zip, std::ios::in | std::ios::out | std::ios::binary); f.seekp(3000); f.put(char(0x5A)); f.put(char(0xA5)); }
    refused("damaged backup");
    fs::remove(b.dir + zip); refused("backup is gone");
    SAME(b.strays(), size_t(0));
    // the battery ran out in the middle
    b.s->startBackup({key(A)}); CHECK(b.done().results[0].ok);
    b.s->startRestore({{b.s->backups()[0].path, key(A)}}); CHECK(b.done().results[0].ok);
    Saves::Put p; SaveNote n;
    CHECK(!b.s->interrupted(&p, &n));
    const std::string safe = b.s->backups()[0].path;
    std::ofstream(b.dir + "/switch/NXDrop/Saves/.replacing") << safe << "\n" << b.s->backups()[0].note.text();
    b.sys.all[key(A)].files.clear();
    CHECK(b.s->interrupted(&p, &n) && p.zip == safe && p.to == key(A) && n.game == "Game");
    b.s->startRestore({p}); CHECK(b.done().results[0].ok && b.sys.all[key(A)] == now);
    CHECK(!b.s->interrupted(&p, &n));
    // cancelled
    b.sys.make(A, "Game", U, 2, 30, 9000000);
    b.s->startBackup({key(A), key(A), key(A)}); snooze(30); b.s->cancel();
    b.done();
    SAME(b.strays(), size_t(0));
}

static void spill(const std::string& p, const std::vector<u8>& v) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(v.data()), long(v.size())); }
static std::vector<u8> slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

// ZIP files made by other programs, and the drive on the PC.
static void otherTools() {
    Box b;
    b.sys.make(A, "Zebra: Wild", U, 1, 20, 100000);
    b.sys.make(C, "Island", {}, 2, 5, 100000);
    b.go();
    const FakeSave was = b.sys.all[key(A)];
    SdStore sd(b.card, nullptr);
    SaveStore d(*b.s, sd);
    std::vector<Entry> l;
    CHECK(d.list("/", l) == Err::Ok);
    SAME(l.size(), size_t(2));
    std::vector<u8> zip;
    for (const Entry& e : l) {
        std::unique_ptr<RawFile> f;
        CHECK(d.open("/" + e.name, f) == Err::Ok && f->size() == e.size);
        std::vector<u8> v(e.size);
        size_t got = 0;
        CHECK(f->read(0, v.data(), v.size(), &got) == Err::Ok && got == v.size());
        if (e.name.find("Wild") != std::string::npos) zip = v;
        std::cout << "    " << e.name << ", " << e.size << "\n";
    }
    // "Replace the file" on the PC: it deletes first. The save stays, and the new file can come.
    { Entry e; const auto n = b.sys.all.size(); CHECK(d.stat("/" + l[0].name, e) == Err::Ok && d.remove("/" + l[0].name) == Err::Ok && d.stat("/" + l[0].name, e) == Err::NotFound && b.sys.all.size() == n); }
    // unpacked by unzip, as an emulator's folder; packed again by zip, in four ways
    const std::string w = "/tmp/nxd-other";
    fs::remove_all(w); fs::create_directories(w);
    spill(w + "/s.zip", zip);
    CHECK(system(("cd " + w + " && unzip -q s.zip -d 01007EF00011E000 && mkdir 0 && cp -r 01007EF00011E000/. 0/").c_str()) == 0);
    CHECK(system(("cd " + w + "/01007EF00011E000 && zip -qr '../plain [01007EF00011E000].zip' .").c_str()) == 0);
    CHECK(system(("cd " + w + " && zip -qr folder.zip 01007EF00011E000 && zip -qr0 'zero 01007ef00011e000.zip' 0 && mkdir -p 0000000000000005 && cp -r 0 0000000000000005/ && zip -qr 'ryu 01007EF00011E000.zip' 0000000000000005").c_str()) == 0);
    // JKSV
    { std::vector<u8> m(86); memcpy(m.data(), "JKSV", 4); const u64 a = A; memcpy(m.data() + 5, &a, 8); m[37] = 1; const u64 sz = 0x1000000, jo = 0x100000; memcpy(m.data() + 61, &sz, 8); memcpy(m.data() + 69, &jo, 8); spill(w + "/01007EF00011E000/.nx_save_meta.bin", m); }
    CHECK(system(("cd " + w + "/01007EF00011E000 && zip -qr ../jksv.zip .").c_str()) == 0);
    for (const char* n : {"plain [01007EF00011E000].zip", "folder.zip", "zero 01007ef00011e000.zip", "ryu 01007EF00011E000.zip", "jksv.zip", "s.zip"}) {
        const auto v = slurp(w + "/" + n);
        std::unique_ptr<Sink> k;
        CHECK(d.create(std::string("/") + n, v.size(), true, k) == Err::Ok && k->write(v.data(), v.size()) == Err::Ok && k->finish() == Err::Ok);
        k->ended(1);
        k.reset();
        Saves::Arrived a;
        CHECK(b.s->nextArrived(&a) && a.note.key.app == A && a.file == n);
        b.sys.all[key(A)].files.clear();
        b.sys.all[key(A)].files["/other"] = {1, 2};
        b.sys.all[key(A)].dirs.clear();
        b.s->startRestore({{a.zip, key(A), true}});
        const auto r = b.done();
        CHECK(r.results[0].ok && b.sys.all[key(A)] == was);
        if (b.sys.all[key(A)] != was) for (auto& [p, x] : b.sys.all[key(A)].files) std::cout << "    " << n << ": " << p << "\n";
        b.s->arrivedDone(false);
    }
    CHECK(!b.s->nextArrived(nullptr));
    // refused
    auto bad = [&](const char* n, const std::vector<u8>& v) { std::unique_ptr<Sink> k; CHECK(d.create(std::string("/") + n, v.size(), true, k) == Err::Ok && k->write(v.data(), v.size()) == Err::Ok && k->finish() != Err::Ok); std::cout << "    " << n << ": \"" << k->note() << "\"\n"; };
    bad("noise.zip", std::vector<u8>(5000, 3));
    CHECK(system(("cd " + w + "/0 && zip -qr ../nameless.zip . && cd .. && printf x > s && zip -q secret.zip -P word s").c_str()) == 0);
    bad("nameless.zip", slurp(w + "/nameless.zip"));
    bad("secret.zip", slurp(w + "/secret.zip"));
    std::unique_ptr<Sink> k;
    CHECK(d.create("/x.txt", 5, true, k) == Err::Unsupported);
    d.~SaveStore(); new (&d) SaveStore(*b.s, sd);
    SAME(b.strays(), size_t(0));
}

struct Pair {
    Box a{"send"}, b{"get"};
    std::unique_ptr<SaveLink> x, y;
};
static bool until(const std::function<bool()>& f, int ms = 8000) { for (int i = 0; i < ms / 5; i++) { if (f()) return true; snooze(5); } return false; }

static void consoleToConsole() {
    Pair p;
    p.a.sys.make(A, "Zebra", U, 1, 30, 200000); p.a.sys.make(B, "Tiny", U, 2, 1, 100); p.a.sys.make(C, "Island", {}, 3, 10, 2000000);
    p.b.sys.people = {{V, "Anna"}, {{7, 7}, "Ben"}};
    p.b.sys.make(A, "Zebra", V, 50, 5, 70000);
    const FakeSave hers = p.b.sys.all[key(A, V)];
    p.a.go(); p.b.go();
    // A console has no sockets before its network was switched on, which the maker does: nobody may be at the door yet.
    auto doors = [] { int n = 0; for (u16 k = 0; k < 10; k++) { const int fd = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in s{}; s.sin_family = AF_INET; s.sin_addr.s_addr = htonl(0x7F000001); s.sin_port = htons(u16(SaveLink::kPort + 10 + k)); n += connect(fd, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0; close(fd); } return n; };
    p.x = std::make_unique<SaveLink>(*p.a.s, [doors](bool, std::string*) { SAME(doors(), 0); return std::make_unique<WifiNearby>(std::vector<u32>{htonl(0x7F000001)}); });
    p.y = std::make_unique<SaveLink>(*p.b.s, [](bool, std::string*) { return std::make_unique<WifiNearby>(); });
    auto& x = *p.x; auto& y = *p.y;
    auto meet = [&](std::vector<SaveKey> what) {
        x.send(what, {"Jonas's Switch", "the Album", 0, 0}, true);
        y.receive({"Anna's Switch", "the Album", 0, 0}, true);
        CHECK(until([&] { return !y.view().peers.empty(); }));
        const auto v = y.view();
        CHECK(v.peers.at(0).beacon.name == "Jonas's Switch" && v.peers[0].beacon.saves == what.size());
        y.pick(v.peers[0].key);
        CHECK(until([&] { return x.view().step == SaveLink::AskSend; }));
        CHECK(x.view().other == "Anna's Switch" && x.view().code >= 1000);
        CHECK(until([&] { return y.view().code == x.view().code; }));
    };
    const std::vector<SaveKey> all{key(A), key(B), key(C, {})};
    // no
    meet(all);
    x.answer(false);
    CHECK(until([&] { return y.view().step == SaveLink::Ended; }) && y.view().failed);
    std::cout << "    said no: \"" << y.view().why << "\"\n";
    CHECK(until([&] { return x.view().step == SaveLink::Waiting; }));
    x.stop(); y.stop();
    // yes, two of three
    meet(all);
    x.answer(true);
    CHECK(until([&] { return y.view().step == SaveLink::Choosing; }));
    SAME(y.view().offers.size(), size_t(3)); SAME(y.view().offers[0].game, std::string("Zebra")); SAME(y.view().offers[2].user, std::string("All users"));
    y.choose({true, false, true}, {V, V, V});
    CHECK(until([&] { return x.view().step == SaveLink::Ended && y.view().step == SaveLink::Ended; }));
    for (auto* l : {&x, &y}) { const auto v = l->view(); CHECK(!v.failed && v.results.size() == 2); for (auto& r : v.results) { CHECK(r.ok); if (!r.ok) std::cout << r.note << "\n"; } }
    x.stop(); y.stop();
    p.b.quiet();
    CHECK(p.b.sys.all[key(A, V)] == p.a.sys.all[key(A)] && p.b.sys.all[key(C, {})] == p.a.sys.all[key(C, {})] && !p.b.sys.all.count(key(B, V)));
    // her own is among the backups
    const auto bk = p.b.s->backups(key(A, V));
    CHECK(bk.size() == 1 && bk[0].note.before);
    p.b.s->startRestore({{bk[0].path, key(A, V)}}); CHECK(p.b.done().results[0].ok && p.b.sys.all[key(A, V)] == hers);
    // one that can't be read, one that can't be written: the others still arrive
    p.a.sys.running = {A}; p.b.sys.running = {C};
    meet(all);
    x.answer(true);
    CHECK(until([&] { return y.view().step == SaveLink::Choosing; }));
    y.choose({true, true, true}, {V, V, V});
    CHECK(until([&] { return x.view().step == SaveLink::Ended && y.view().step == SaveLink::Ended; }));
    { const auto v = y.view(); CHECK(v.results.size() == 3 && !v.results[0].ok && v.results[1].ok && !v.results[2].ok); for (auto& r : v.results) std::cout << "    " << r.name << ": \"" << r.note << "\"\n"; }
    x.stop(); y.stop();
    p.b.quiet();
    CHECK(p.b.sys.all[key(A, V)] == hers && p.b.sys.all.count(key(B, V)));
    p.a.sys.running.clear(); p.b.sys.running.clear();
    // two people's saves of the same game, both for one user: one of them wins, never both into the same place
    p.a.sys.make(A, "Zebra", {8, 8}, 77, 9, 50000);
    p.a.s->reload(); p.a.quiet();
    meet({key(A), key(A, {8, 8})});
    x.answer(true);
    CHECK(until([&] { return y.view().step == SaveLink::Choosing; }));
    y.choose({true, true}, {V, V});
    CHECK(until([&] { return y.view().step == SaveLink::Ended; }));
    SAME(y.view().results.size(), size_t(1)); CHECK(p.b.sys.all[key(A, V)] == p.a.sys.all[key(A)]);
    x.stop(); y.stop();
    p.a.sys.all.erase(key(A, {8, 8})); p.a.s->reload(); p.a.quiet(); p.b.sys.all[key(A, V)] = hers;
    // either side walks away at every point
    for (int k = 0; k < 6; k++) {
        meet(all);
        if (k == 0) { y.stop(); CHECK(until([&] { return x.view().step == SaveLink::Waiting; })); x.stop(); continue; }
        if (k == 1) { x.stop(); CHECK(until([&] { return y.view().step == SaveLink::Ended; }) && y.view().failed); y.stop(); continue; }
        x.answer(true);
        CHECK(until([&] { return y.view().step == SaveLink::Choosing; }));
        if (k == 2) { x.stop(); CHECK(until([&] { return y.view().step == SaveLink::Ended; }) && y.view().failed); y.stop(); continue; }
        if (k == 3) { y.stop(); CHECK(until([&] { return x.view().step == SaveLink::Ended; }) && x.view().failed); std::cout << "    walked away: \"" << x.view().why << "\"\n"; x.stop(); continue; }
        y.choose({true, true, true}, {V, V, V});
        snooze(k == 4 ? 3 : 25);
        (k == 4 ? x : y).stop();
        CHECK(until([&] { return (k == 4 ? y : x).view().step == SaveLink::Ended; }));
        x.stop(); y.stop();
        p.b.s->reload(); p.b.quiet();
        const FakeSave& z = p.b.sys.all[key(A, V)];
        CHECK(z == hers || z == p.a.sys.all[key(A)]);                         // never something in between
        if (!(z == hers)) p.b.sys.all[key(A, V)] = hers;
    }
    SAME(p.a.strays(), size_t(0)); SAME(p.b.strays(), size_t(0)); SAME(p.a.sys.misuse + p.b.sys.misuse, 0);
    // nonsense at the door
    x.send(all, {"X", "", 0, 0}, true);
    CHECK(until([&] { return x.view().step == SaveLink::Waiting; }));
    snooze(100);
    std::mt19937 r(4);
    for (int k = 0; k < 30; k++) {
        const int f = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in s{}; s.sin_family = AF_INET; s.sin_port = htons(SaveLink::kPort + 10); s.sin_addr.s_addr = htonl(0x7F000001);
        if (connect(f, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0) { std::vector<u8> n(r() % 3000); for (u8& c : n) c = u8(r()); if (k % 2 && n.size() > 12) { memcpy(n.data(), "NXS1", 4); n[4] = u8(1 + r() % 10); n[5] = 0; } ::send(f, n.data(), n.size(), MSG_NOSIGNAL); }
        close(f);
    }
    y.receive({"Anna's Switch", "", 0, 0}, true);
    CHECK(until([&] { return !y.view().peers.empty(); }));
    y.pick(y.view().peers.at(0).key);
    CHECK(until([&] { return x.view().step == SaveLink::AskSend && x.view().other == "Anna's Switch"; }));
    x.stop(); y.stop();
}

// What somebody does who wants to break it.
static std::vector<u8> zipOf(const std::vector<std::pair<std::string, std::vector<u8>>>& f, const std::string& comment, bool pack = true) {
    HostFs h("/tmp");
    h.removeFile("/nxd-b.zip"); h.create("/nxd-b.zip", 0, false);
    std::unique_ptr<RawFile> o;
    h.open("/nxd-b.zip", true, o);
    ZipWriter z(*o, pack, "");
    for (auto& [n, v] : f) { if (n.back() == '/') { z.folder(n.substr(0, n.size() - 1)); continue; } z.begin(n); z.write(v.data(), v.size()); z.end(); }
    z.finish(comment);
    o.reset();
    return slurp("/tmp/nxd-b.zip");
}
static void onPurpose() {
    Box b;
    b.sys.make(A, "Game", U, 1, 10, 50000);
    const FakeSave was = b.sys.all[key(A)];
    // rubbish in the folder of the backups
    const std::string dir = b.dir + "/switch/NXDrop/Saves/Game [01007EF00011E000]";
    fs::create_directories(dir + "/a folder.zip"); fs::create_directories(b.dir + "/switch/NXDrop/Saves/[]"); fs::create_directories(b.dir + "/switch/NXDrop/Saves/[01007EF00011E000] [01007EF00011E000]");
    spill(dir + "/empty.zip", {}); spill(dir + "/noise.zip", std::vector<u8>(70000, 0x50)); spill(b.dir + "/switch/NXDrop/Saves/loose.zip", {1, 2, 3}); spill(b.dir + "/switch/NXDrop/Saves/.replacing", std::vector<u8>(9000, 'x'));
    b.go();
    CHECK(b.s->backups().empty());
    Saves::Put p; SaveNote n;
    CHECK(!b.s->interrupted(&p, &n));
    SaveNote good; good.game = std::string(50000, 'G') + "\n../../x"; good.user = "U"; good.stamp = "20261230T024500"; good.key = key(A); good.size = {1ull << 60, 1ull << 60, 5, 0};
    auto attempt = [&](const char* what, const std::vector<std::pair<std::string, std::vector<u8>>>& f, bool shouldWork, const std::string& comment) {
        const std::string path = "/switch/NXDrop/Saves/try.zip";
        spill(b.dir + path, zipOf(f, comment));
        b.sys.all[key(A)] = was;
        b.s->startRestore({{path, key(A), true}});
        const auto v = b.done();
        const bool ok = v.results.size() == 1 && v.results[0].ok == shouldWork && (shouldWork || b.sys.all[key(A)] == was) && b.sys.misuse == 0;
        g_checks++;
        if (!ok) { g_bad++; std::cout << "  WRONG: " << what << "\n"; }
        std::cout << "    " << what << ": \"" << (v.results.empty() ? "?" : v.results[0].note) << "\"\n";
    };
    const std::string note = good.text();
    attempt("names and sizes in the note that make no sense", {{"a.sav", {1, 2}}}, true, note);
    attempt("a file and a folder with one name", {{"x", {1}}, {"x/y", {2}}}, false, note);
    attempt("only folders", {{"x/", {}}, {"y/", {}}}, false, note);
    attempt("nothing", {}, false, note);
    { std::string deep; for (int i = 0; i < 60; i++) deep += "d" + std::to_string(i) + "/"; attempt("sixty folders deep", {{deep + "a.sav", {1}}}, true, note); }
    { std::vector<std::pair<std::string, std::vector<u8>>> f; for (int i = 0; i < 9000; i++) f.push_back({"f" + std::to_string(i), {u8(i)}}); attempt("nine thousand files", f, true, note); }
    {   // claims to be 60 GB
        auto z = zipOf({{"big", std::vector<u8>(100)}}, note);
        for (int i = 0; i < 15; i++) { auto more = z; (void)more; }
        const u32 big = 0xF0000000; const size_t at = size_t(std::search(z.begin() + 10, z.end(), std::begin("PK\x01\x02"), std::begin("PK\x01\x02") + 4) - z.begin()); memcpy(&z[at + 24], &big, 4);
        spill(b.dir + "/switch/NXDrop/Saves/try.zip", z); b.sys.all[key(A)] = was;
        b.s->startRestore({{"/switch/NXDrop/Saves/try.zip", key(A)}}); const auto v = b.done(); CHECK(!v.results[0].ok && b.sys.all[key(A)] == was); std::cout << "    claims to be huge: \"" << v.results[0].note << "\"\n";
    }
    {   // small file, a flood of zeros: 5 GB
        HostFs h("/tmp"); h.removeFile("/nxd-bomb.zip"); h.create("/nxd-bomb.zip", 0, false);
        std::unique_ptr<RawFile> o; h.open("/nxd-bomb.zip", true, o);
        ZipWriter z(*o, true, ""); std::vector<u8> zero(1 << 24);
        for (int k = 0; k < 5; k++) { z.begin("z" + std::to_string(k)); for (int i = 0; i < 64; i++) z.write(zero.data(), zero.size()); z.end(); }
        z.finish(note); o.reset();
        fs::rename("/tmp/nxd-bomb.zip", b.dir + "/switch/NXDrop/Saves/try.zip");
        const double t = nowSeconds();
        b.s->startRestore({{"/switch/NXDrop/Saves/try.zip", key(A)}}); const auto v = b.done();
        CHECK(!v.results[0].ok && b.sys.all[key(A)] == was && nowSeconds() - t < 2); std::cout << "    a flood of zeros: \"" << v.results[0].note << "\"\n";
        fs::remove(b.dir + "/switch/NXDrop/Saves/try.zip");
    }
    // a "console" that sends nonsense at every step of the conversation
    SaveLink y(*b.s, [](bool, std::string*) { return std::make_unique<WifiNearby>(); });
    std::mt19937 r(12);
    b.sys.all[key(A)] = was;
    for (int k = 0; k < 60; k++) {
        const int door = socket(AF_INET, SOCK_STREAM, 0), on = 1;
        setsockopt(door, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        sockaddr_in s{}; s.sin_family = AF_INET; s.sin_addr.s_addr = INADDR_ANY; s.sin_port = 0;
        CHECK(bind(door, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0 && listen(door, 1) == 0);
        socklen_t len = sizeof s; getsockname(door, reinterpret_cast<sockaddr*>(&s), &len);
        y.receive({"Me", "", 0, 0}, false);
        WifiNearby loud({htonl(0x7F000001)});
        std::string why;
        loud.host({k % 7 ? "Evil " + std::to_string(k) : std::string(5000, '\x01'), "", ntohs(s.sin_port), 65535, u32(k + 1)}, &why);
        if (!until([&] { loud.tick(); return !y.view().peers.empty(); }, 3000)) { CHECK(false); close(door); continue; }
        std::string pick;
        for (auto& q : y.view().peers) if (q.beacon.port == ntohs(s.sin_port)) pick = q.key;
        if (pick.empty()) { snooze(300); for (auto& q : y.view().peers) if (q.beacon.port == ntohs(s.sin_port)) pick = q.key; }
        y.pick(pick);
        pollfd w{door, POLLIN, 0};
        const int c = poll(&w, 1, 3000) > 0 ? accept(door, nullptr, nullptr) : -1;
        auto say = [&](u16 type, std::vector<u8> d, u32 lie = 0) { std::vector<u8> m{'N', 'X', 'S', '1', u8(type), u8(type >> 8), 0, 0}; const u32 size = lie ? lie : u32(d.size()); for (int i = 0; i < 4; i++) m.push_back(u8(size >> (8 * i))); m.insert(m.end(), d.begin(), d.end()); ::send(c, m.data(), m.size(), MSG_NOSIGNAL); };
        auto noise = [&](size_t most) { std::vector<u8> v(r() % most); for (u8& x : v) x = u8(r()); return v; };
        if (c >= 0) {
            say(1, {0x39, 0x05, 1, 0, 'E'});
            if (k % 5 == 0) say(u16(r() % 12), noise(500)); else say(2, {});
            if (k % 5 == 1) say(4, noise(3000));
            else if (k % 5 == 2) say(4, {0xFF, 0xFF}, 0xFFFFFFF0);
            else {
                std::vector<u8> o{1, 0};
                auto num = [&](u64 v, int n) { for (int i = 0; i < n; i++) o.push_back(u8(v >> (8 * i))); };
                num(A, 8); num(1, 8); num(2, 8); num(1, 1); num(0, 2); num(1000, 8); num(1, 2); o.push_back('G'); num(1, 2); o.push_back('U');
                say(4, o);
                if (until([&] { return y.view().step == SaveLink::Choosing; }, 1500)) {
                    y.choose({true}, {U});
                    snooze(20);
                    std::vector<u8> f; auto fn = [&](u64 v, int n) { for (int i = 0; i < n; i++) f.push_back(u8(v >> (8 * i))); };
                    const auto z = k % 5 == 3 ? noise(4000) : zipOf({{"evil.sav", noise(3000)}}, note);
                    fn(k % 10 == 9 ? 77 : 0, 2); fn(k % 15 == 8 ? 0xFFFFFFFFFFull : z.size(), 8); fn(0, 2);
                    say(6, f);
                    say(7, k % 20 == 4 ? noise(9000) : z);
                    say(8, noise(33));                                   // never the right check sum
                }
            }
        }
        snooze(30);
        if (c >= 0) close(c);
        close(door);
        if (!until([&] { return y.view().step == SaveLink::Ended; }, 4000)) { CHECK(false); std::cout << "    k " << k << " step " << y.view().step << " c " << c << " pick " << pick << "\n"; }
        y.stop();
        CHECK(b.sys.all[key(A)] == was);
    }
    b.quiet();
    SAME(b.sys.misuse, 0);
    fs::remove(b.dir + "/switch/NXDrop/Saves/.replacing");
    SAME(b.strays(), size_t(0));
}

// For the PC helper's test: the ZIP files of the drive "Game Saves" go to a folder; or a ZIP file is dropped there, put in, and what the save holds is written out.
static int forThePc(const std::string& what, const std::string& from, const std::string& to) {
    constexpr u64 X = 0x0100ABCD00010000, Y = 0x0100ABCD00020000;
    Box b;
    b.sys.make(X, "Ze\xC3\xA9lda: Wild", U, 1, 25, 200000); b.sys.make(Y, "Island", {}, 2, 6, 100000);
    b.go();
    SdStore sd(b.card, nullptr);
    SaveStore d(*b.s, sd);
    if (what == "make") {
        std::vector<Entry> l;
        d.list("/", l);
        for (const Entry& e : l) { std::unique_ptr<RawFile> f; std::vector<u8> v(e.size); size_t got = 0; if (d.open("/" + e.name, f) != Err::Ok || f->read(0, v.data(), v.size(), &got) != Err::Ok || got != v.size()) return 1; spill(to + "/" + e.name, v); }
        return l.size() == 2 ? 0 : 1;
    }
    const auto v = slurp(from);
    std::unique_ptr<Sink> k;
    if (d.create("/" + baseName(from), v.size(), true, k) != Err::Ok || k->write(v.data(), v.size()) != Err::Ok || k->finish() != Err::Ok) { std::cout << (k ? k->note() : "") << "\n"; return 1; }
    k->ended(1); k.reset();
    Saves::Arrived a;
    if (!b.s->nextArrived(&a)) return 1;
    SaveKey put = a.note.key;
    if (put.type == kAccountSave) put.user = U;
    b.s->startRestore({{a.zip, put, true}});
    const auto r = b.done();
    if (r.results.size() != 1 || !r.results[0].ok) return 1;
    fs::remove_all(to);
    fs::create_directories(to);
    for (auto& x : b.sys.all[put].dirs) fs::create_directories(to + x);
    for (auto& [p, x] : b.sys.all[put].files) spill(to + p, x);
    std::cout << a.note.game << " / " << a.note.user << " / " << hex16(a.note.key.app) << " / " << a.note.console << "\n";
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 4 && !strcmp(argv[1], "make")) return forThePc("make", "", argv[3]);
    if (argc == 4 && !strcmp(argv[1], "take")) return forThePc("take", argv[2], argv[3]);
    const std::pair<const char*, void (*)()> all[] = {{"ZIP files", zipFiles}, {"back up and restore", backUpAndRestore}, {"any game, any size", anyGame}, {"faults", faults}, {"files from other tools, drive on the PC", otherTools}, {"from console to console", consoleToConsole}, {"breaking it on purpose", onPurpose}};
    for (const auto& [name, f] : all) {
        if (argc > 1 && !strstr(name, argv[1])) continue;
        const int bad = g_bad, n = g_checks;
        const double t = nowSeconds();
        std::cout << name << "\n" << std::flush;
        takeLog();
        f();
        printf("  %s, %d checks, %.1f s\n", g_bad == bad ? "good" : "FAULTS", g_checks - n, nowSeconds() - t);
        fflush(stdout);
        if (g_bad != bad) { auto l = takeLog(); for (size_t i = l.size() > 40 ? l.size() - 40 : 0; i < l.size(); i++) std::cout << "    " << l[i] << "\n"; }
    }
    printf("saves: %d checks, %d wrong\n", g_checks, g_bad);
    return g_bad || !g_checks;
}
