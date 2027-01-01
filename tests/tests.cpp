// NXDrop's own tests. Run: make -C tests check
#include "app/core.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "fake_saves.hpp"
#include "fake_target.hpp"
#include "fake_nx.hpp"
#include "fake_usb.hpp"
#include "mtp/responder.hpp"
#include "platform/host/host.hpp"
#include "platform/switch/usb.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>

using namespace nxd;
using namespace nxd::ptp;
namespace fs = std::filesystem;

static int g_checks = 0, g_bad = 0;
#define CHECK(x) do { g_checks++; if (!(x)) { g_bad++; std::cout << "  WRONG " << __FILE__ << ":" << __LINE__ << "  " #x "\n"; } } while (0)
#define SAME(a, b) do { g_checks++; const auto va = (a); const auto vb = (b); if (!(va == vb)) { g_bad++; std::cout << "  WRONG " << __LINE__ << "  " #a " = " << va << ", expected " << vb << "\n"; } } while (0)

static std::vector<u8> noise(size_t n, u32 seed = 1) { std::vector<u8> v(n); u32 r = seed * 2654435761u + 7; for (u8& b : v) { r = r * 1664525 + 1013904223; b = u8(r >> 24); } return v; }
static std::vector<u8> slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static void spill(const std::string& p, const std::vector<u8>& d) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), long(d.size())); }

static bool g_real = false;    // true: through the console's own USB code, on an imitation of its USB service

// Everything the console has, on a temporary folder.
struct Console {
    std::string dir;
    HostFs hfs;
    Hub hub;
    Checker checker;
    SdStore sd;
    FakeConsole home;
    Installer installer;
    InstallStore drop;
    FakeUsb plain;
    FakeNx nx;
    std::unique_ptr<SwitchUsb> own;
    HostSide& usb;
    Transport& port;
    Responder mtp;
    std::thread th;
    explicit Console(u32 packet = 512) : dir(fs::temp_directory_path() / ("nxd" + std::to_string(getpid()) + "_" + std::to_string(rand()))), hfs(dir), checker(hfs, hub), sd(hfs, &checker),
        installer([this](std::unique_ptr<Target>& t, std::string*) { t = std::make_unique<FakeTarget>(home); return Err::Ok; }, sd, hub), drop(installer), plain(packet), nx(packet),
        own(g_real ? std::make_unique<SwitchUsb>(hub) : nullptr), usb(g_real ? static_cast<HostSide&>(nx) : plain), port(own ? static_cast<Transport&>(*own) : plain),
        mtp(port, {&sd, &drop}, hub, {"Nintendo Switch", "Test Switch", "22.1.0", "XAJ1"}) {
        fs::create_directories(dir);
        checker.wait = 0.05;
        if (own) CHECK(own->init("XAJ1") == 0);
        th = std::thread([this] { mtp.run(); });
        usb.plug();
    }
    ~Console() {
        port.stop();
        th.join();
        own.reset();
        CHECK(usb.misuse == 0);
        CHECK(usb.hangs == 0);
        fs::remove_all(dir);
    }
    bool leftovers() { for (auto& e : fs::recursive_directory_iterator(dir)) if (e.path().filename().string().starts_with(".nxdrop")) return true; return false; }
};

// A PC that speaks MTP. header: send the 12 bytes by themselves, as some PCs do.
struct Pc {
    struct { HostSide& usb; } c;
    bool splitHeader = false;
    u32 tid = 0;
    u16 rc = 0;
    std::vector<u32> params;
    std::vector<u8> in;
    explicit Pc(Console& x) : c{x.usb} {}
    explicit Pc(HostSide& u) : c{u} {}
    static std::vector<u8> box(u32 len, u16 type, u16 code, u32 id) { Out o; o.u32_(len); o.u16_(type); o.u16_(code); o.u32_(id); return o.b; }
    bool command(u16 op, std::initializer_list<u32> p) {
        Out o;
        o.b = box(u32(12 + 4 * p.size()), 1, op, ++tid);
        for (u32 x : p) o.u32_(x);
        return c.usb.hostOut(o.b.data(), o.b.size());
    }
    bool answer() {                                  // data (if any), then the response
        in.clear();
        rc = 0;
        params.clear();
        std::vector<u8> b(1 << 20);
        for (;;) {
            long n = c.usb.hostIn(b.data(), b.size());
            if (n < 12) return false;
            In h{b.data(), size_t(n)};
            const u32 len = h.get<u32>();
            const u16 type = h.get<u16>(), code = h.get<u16>();
            if (h.get<u32>() != tid) { CHECK(!"transaction number"); return false; }
            if (type == 3) { rc = code; while (h.at + 4 <= size_t(n)) params.push_back(h.get<u32>()); CHECK(len == u32(n)); return true; }
            in.insert(in.end(), b.begin() + 12, b.begin() + n);
            u64 got = u64(n);
            while (n == long(b.size())) {        // a full buffer: more is coming, if only an empty packet
                n = c.usb.hostIn(b.data(), b.size());
                if (n < 0) return false;
                if (in.size() < (64u << 20)) in.insert(in.end(), b.begin(), b.begin() + n);
                got += u64(n);
                if (n % long(b.size()) || n == 0) break;
            }
            lastLen = got;
            if (len != 0xFFFFFFFF) SAME(u64(len), got);
            else CHECK(got > 0xFFFFFFFEull);
        }
    }
    u64 lastLen = 0;
    bool ask(u16 op, std::initializer_list<u32> p = {}) { return command(op, p) && answer(); }
    bool send(u16 op, std::initializer_list<u32> p, const std::vector<u8>& d) { return command(op, p) && data(op, d) && answer(); }
    bool data(u16 op, const std::vector<u8>& d, size_t upTo = ~size_t(0)) {
        const u32 pk = c.usb.packetSize();
        std::vector<u8> all = box(u32(12 + d.size()), 2, op, tid);
        if (splitHeader) { if (!c.usb.hostOut(all.data(), 12)) return false; all.clear(); }
        all.insert(all.end(), d.begin(), d.end());
        const size_t piece = 256 * 1024;
        for (size_t at = 0; at < all.size() && at < upTo; at += piece) if (!c.usb.hostOut(all.data() + at, std::min(piece, all.size() - at))) return false;
        if (upTo != ~size_t(0)) return true;
        return (all.size() && all.size() % pk == 0) ? c.usb.hostOut(nullptr, 0) : true;   // Windows ends with an empty packet
    }
    bool open() { return ask(OpenSession, {1}) && rc == OK; }
    std::vector<u32> list(u32 storage, u32 parent = kRoot) { ask(GetObjectHandles, {storage, 0, parent}); In i{in.data(), in.size()}; std::vector<u32> r; if (rc != OK) return r; for (u32 n = i.get<u32>(); n; n--) r.push_back(i.get<u32>()); CHECK(!i.bad); return r; }
    struct Info { u32 storage, size, parent; u16 format; std::string name, date; };
    Info info(u32 h) { ask(GetObjectInfo, {h}); In i{in.data(), in.size()}; Info r; r.storage = i.get<u32>(); r.format = i.get<u16>(); i.skip(2); r.size = i.get<u32>(); i.skip(26); r.parent = i.get<u32>(); i.skip(10); r.name = i.str(); i.str(); r.date = i.str(); return r; }
    u32 find(u32 storage, u32 parent, const std::string& name) { for (u32 h : list(storage, parent)) if (info(h).name == name) return h; return 0; }
    static std::vector<u8> nameSet(const std::string& n) { Out o; o.u32_(1); o.u32_(0); o.u16_(ObjectFileName); o.u16_(tStr); o.str(n); return o.b; }
    // As Windows does it: SendObjectPropList, then SendObject. Returns the handle.
    u32 put(u32 storage, u32 parent, const std::string& name, const std::vector<u8>& d) {
        if (!send(SendObjectPropList, {storage, parent, kFile, 0, u32(d.size())}, nameSet(name)) || rc != OK) return 0;
        const u32 h = params.size() == 3 ? params[2] : 0;
        return send(SendObject, {}, d) && rc == OK ? h : 0;
    }
    u32 folder(u32 storage, u32 parent, const std::string& name) { return send(SendObjectPropList, {storage, parent, kFolder, 0, 0}, nameSet(name)) && rc == OK && params.size() == 3 ? params[2] : 0; }
    static std::vector<u8> objectInfo(const std::string& name, u32 size, u16 format = kFile) { Out o; o.u32_(0); o.u16_(format); o.u16_(0); o.u32_(size); o.u16_(0); for (int i = 0; i < 7; i++) o.u32_(0); o.u16_(format == kFolder ? 1 : 0); o.u32_(0); o.u32_(0); o.str(name); o.str(""); o.str(""); o.str(""); return o.b; }
};
constexpr u32 SD = 0x10001, INST = 0x20001;

static void basics() {
    Console c;
    spill(c.dir + "/hello.txt", noise(1234));
    fs::create_directories(c.dir + "/switch/NXDrop");
    Pc p(c);
    CHECK(p.ask(GetStorageIDs) && p.rc == SessionNotOpen);
    CHECK(p.ask(GetDeviceInfo) && p.rc == OK);
    { In i{p.in.data(), p.in.size()}; i.skip(8); SAME(i.str(), std::string("microsoft.com: 1.0;")); i.skip(2); for (int k = 0; k < 5; k++) i.skip(i.get<u32>() * 2); SAME(i.str(), std::string("Nintendo")); SAME(i.str(), std::string("Nintendo Switch")); SAME(i.str(), std::string("22.1.0")); SAME(i.str(), std::string("XAJ1")); CHECK(!i.bad && i.at == i.n); }
    CHECK(p.open());
    CHECK(p.ask(GetStorageIDs) && p.in.size() == 12);
    CHECK(p.ask(GetStorageInfo, {SD}) && p.rc == OK);
    CHECK(p.ask(GetStorageInfo, {77}) && p.rc == InvalidStorageID);
    CHECK(p.ask(GetDevicePropValue, {kFriendlyName}) && p.rc == OK);
    { In i{p.in.data(), p.in.size()}; SAME(i.str(), std::string("Test Switch")); }
    SAME(p.list(SD).size(), size_t(2));
    const u32 f = p.find(SD, kRoot, "hello.txt"), sw = p.find(SD, kRoot, "switch");
    CHECK(f && sw);
    const auto i = p.info(f);
    SAME(i.size, 1234u); SAME(i.parent, 0u); SAME(i.storage, SD); SAME(i.date.size(), size_t(15));
    SAME(p.info(sw).format, kFolder);
    CHECK(p.ask(GetObject, {f}) && p.rc == OK && p.in == noise(1234));
    CHECK(p.ask(GetObject, {sw}) && p.rc == InvalidObjectHandle);
    CHECK(p.ask(GetObject, {9999}) && p.rc == InvalidObjectHandle);
    CHECK(p.ask(GetPartialObject, {f, 1000, 5000}) && p.rc == OK && p.params.at(0) == 234 && p.in.size() == 234);
    CHECK(p.ask(GetPartialObject, {f, 5000, 10}) && p.rc == OK && p.in.empty());
    CHECK(p.ask(0x9999) && p.rc == OperationNotSupported);
    for (u16 x : {0xDC01, 0xDC02, 0xDC03, 0xDC04, 0xDC07, 0xDC09, 0xDC0B, 0xDC41}) { CHECK(p.ask(GetObjectPropDesc, {x, kFile}) && p.rc == OK); CHECK(p.ask(GetObjectPropValue, {f, x}) && p.rc == OK); }
    CHECK(p.ask(GetObjectPropDesc, {0xDC99, kFile}) && p.rc == ObjectPropNotSupported);
    // One object, then a folder with everything in it.
    auto walk = [&](size_t objects) { In l{p.in.data(), p.in.size()}; u32 n = l.get<u32>(); SAME(size_t(n), objects * 8); for (; n; n--) { l.skip(6); const u16 t = l.get<u16>(); if (t == tStr) l.str(); else l.skip(size_t(1) << (t - 1) / 2); } CHECK(!l.bad && l.at == l.n); };
    CHECK(p.ask(GetObjectPropList, {f, 0, kAll, 0, 0}) && p.rc == OK); walk(1);
    CHECK(p.ask(GetObjectPropList, {sw, 0, kAll, 0, 1}) && p.rc == OK); walk(2);
    CHECK(p.ask(GetObjectPropList, {sw, 0, kAll, 0, 5}) && p.rc == DepthUnsupported);
    CHECK(p.ask(CloseSession) && p.rc == OK);
    CHECK(p.open() && p.open());                    // twice: the PC was restarted
}

static void sizes(u32 packet, bool split) {
    Console c(packet);
    Pc p(c);
    p.splitHeader = split;
    CHECK(p.open());
    const size_t M = 1 << 20;
    std::vector<size_t> all{0, 1, 499, 500, 501, 512, 1012, 1024, 4096, M - 13, M - 12, M - 11, M, M + 1, 2 * M - 12, 4 * M - 12, 4 * M, 4 * M + 1, 5 * M + 500, 8 * M, 16 * M + 3, 20 * M - 12};
    for (size_t n : all) {
        const auto d = noise(n, u32(n));
        const std::string name = "f" + std::to_string(n);
        const u32 h = p.put(SD, kRoot, name, d);
        CHECK(h);
        CHECK(slurp(c.dir + "/" + name) == d);
        CHECK(p.ask(GetObject, {h}) && p.rc == OK && p.in == d);
    }
    // The older way: SendObjectInfo.
    for (size_t n : {size_t(0), size_t(500), 4 * M + 5}) {
        const auto d = noise(n, 3);
        const std::string name = "o" + std::to_string(n);
        CHECK(p.send(SendObjectInfo, {SD, kRoot}, Pc::objectInfo(name, u32(n))) && p.rc == OK);
        CHECK(p.send(SendObject, {}, d) && p.rc == OK);
        CHECK(slurp(c.dir + "/" + name) == d);
    }
    // An empty file, and the PC doesn't even send the empty data.
    CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, 0, 0}, Pc::nameSet("nothing")) && p.rc == OK);
    CHECK(p.ask(GetStorageIDs) && p.rc == OK);
    CHECK(fs::exists(c.dir + "/nothing"));
    CHECK(!c.leftovers());
    SAME(c.hub.view().filesFailed, 0u);
}

static void names() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    for (const char* n : {"Patinée Café.txt", "ガラスの伝説.nro", "Ärger über Größe.bin", "emoji 🎮.txt", " leading.txt", "a&b #1 (final) [v0].x", ".hidden"}) {
        const u32 h = p.put(SD, kRoot, n, noise(100));
        CHECK(h);
        CHECK(fs::exists(c.dir + "/" + n));
        SAME(p.info(h).name, std::string(n));
    }
    for (const char* n : {"", "a/b", "a:b", "what?", "..", "dot.", "space ", "a\\b"}) CHECK(!p.put(SD, kRoot, n, noise(5)));
    SAME(p.list(SD).size(), size_t(7));
    // rename, also only big and small letters, and what is inside a renamed folder stays reachable
    const u32 dir = p.folder(SD, kRoot, "Games");
    const u32 in = p.put(SD, dir, "x.bin", noise(77));
    CHECK(dir && in);
    auto rename = [&](u32 h, const char* n) { Out o; o.str(n); return p.send(SetObjectPropValue, {h, ObjectFileName}, o.b) ? p.rc : u16(0); };
    SAME(rename(dir, "Spiele für mich"), OK);
    CHECK(p.ask(GetObject, {in}) && p.rc == OK && p.in == noise(77));
    SAME(rename(dir, "spiele Für mich"), OK);
    CHECK(p.ask(GetObject, {in}) && p.rc == OK);
    SAME(rename(in, "a:b"), InvalidObjectPropValue);
    const u32 other = p.put(SD, dir, "y.bin", noise(5));
    SAME(rename(other, "x.bin"), AccessDenied);      // never over another file
    CHECK(slurp(c.dir + "/spiele Für mich/x.bin") == noise(77));
    CHECK(!p.put(SD, dir, "x.bin", noise(9)));      // nor by copying
    // move
    CHECK(p.ask(MoveObject, {in, SD, 0}) && p.rc == OK && fs::exists(c.dir + "/x.bin"));
    CHECK(p.ask(GetObject, {in}) && p.rc == OK && p.in == noise(77));
    CHECK(p.ask(MoveObject, {dir, SD, dir}) && p.rc != OK);
    // delete with everything in it
    CHECK(p.ask(DeleteObject, {dir, 0}) && p.rc == OK && !fs::exists(c.dir + "/spiele Für mich"));
    CHECK(p.ask(GetObjectInfo, {other}) && p.rc == InvalidObjectHandle);
    CHECK(p.ask(DeleteObject, {kAll, 0}) && p.rc == AccessDenied && fs::exists(c.dir + "/x.bin"));
    CHECK(!c.leftovers());
}

static void protection() {
    Console c;
    for (const char* d : {"/Nintendo/Contents/registered", "/Nintendo/Album/2026", "/atmosphere/contents", "/emuMMC/RAW1", "/switch/app", "/mine"}) fs::create_directories(c.dir + d);
    spill(c.dir + "/Nintendo/Contents/registered/a.nca", noise(10));
    spill(c.dir + "/Nintendo/Album/2026/p.jpg", noise(10));
    spill(c.dir + "/hbmenu.nro", noise(10));
    Pc p(c);
    CHECK(p.open());
    auto id = [&](std::initializer_list<const char*> path) { u32 at = kRoot; for (const char* n : path) at = p.find(SD, at, n); return at; };
    auto del = [&](u32 h) { CHECK(h && h != kRoot); p.ask(DeleteObject, {h, 0}); return p.rc; };
    SAME(del(id({"Nintendo"})), ObjectWriteProtected);
    SAME(del(id({"Nintendo", "Contents", "registered", "a.nca"})), ObjectWriteProtected);
    SAME(del(id({"atmosphere"})), ObjectWriteProtected);
    SAME(del(id({"emuMMC", "RAW1"})), ObjectWriteProtected);
    SAME(del(id({"hbmenu.nro"})), ObjectWriteProtected);
    CHECK(!p.put(SD, id({"Nintendo", "Contents"}), "x", noise(3)));
    { Out o; o.str("old"); CHECK(p.send(SetObjectPropValue, {id({"switch"}), ObjectFileName}, o.b) && p.rc == ObjectWriteProtected); }
    CHECK(p.ask(MoveObject, {id({"atmosphere"}), SD, id({"mine"})}) && p.rc == ObjectWriteProtected);
    SAME(del(id({"Nintendo", "Album", "2026"})), OK);       // own pictures
    SAME(del(id({"atmosphere", "contents"})), OK);          // mods
    SAME(del(id({"switch", "app"})), OK);
    CHECK(p.put(SD, id({"switch"}), "new.nro", noise(3)));
    c.sd.protect = false;
    SAME(del(id({"Nintendo"})), OK);
}

static void trouble() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    const auto big = noise(9 << 20);
    // card full: said before anything is sent
    c.hfs.freeSpace = 1000;
    CHECK(!p.put(SD, kRoot, "big", big) && p.rc == StoreFull);
    c.hfs.freeSpace = 64ull << 30;
    // the card fails in the middle: the PC can finish sending, gets the error, and everything goes on
    c.hfs.failAfter = 5 << 20;
    CHECK(!p.put(SD, kRoot, "big", big) && p.rc == GeneralError);
    c.hfs.failAfter = ~0ull;
    CHECK(!c.leftovers() && !fs::exists(c.dir + "/big"));
    CHECK(p.put(SD, kRoot, "big", big));
    // cancelled while sending
    for (size_t upTo : {size_t(300000), size_t(6 << 20)}) {
        CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, 0, u32(big.size())}, Pc::nameSet("gone")) && p.rc == OK);
        CHECK(p.command(SendObject, {}) && p.data(SendObject, big, upTo));
        c.usb.cancel();
        SAME(p.list(SD).size(), size_t(1));
        CHECK(!c.leftovers() && !fs::exists(c.dir + "/gone"));
    }
    // cancelled while receiving
    const u32 h = p.find(SD, kRoot, "big");
    CHECK(p.command(GetObject, {h}));
    { std::vector<u8> b(1 << 20); CHECK(c.usb.hostIn(b.data(), b.size()) > 0); }
    c.usb.cancel();
    CHECK(p.ask(GetObject, {h}) && p.rc == OK && p.in == big);
    // cable pulled out while sending
    CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, 0, u32(big.size())}, Pc::nameSet("gone")) && p.rc == OK);
    CHECK(p.command(SendObject, {}) && p.data(SendObject, big, 3 << 20));
    c.usb.unplug();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!c.leftovers() && !fs::exists(c.dir + "/gone"));
    c.usb.plug();
    CHECK(p.open() && p.put(SD, kRoot, "after", noise(5000)));
    // file announced, never sent
    CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, 0, 5000000}, Pc::nameSet("promise")) && p.rc == OK);
    SAME(p.list(SD).size(), size_t(2));
    CHECK(!c.leftovers());
    CHECK(p.send(SendObject, {}, noise(100)) && p.rc == NoValidObjectInfo);
    // less data than announced
    CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, 0, 5000000}, Pc::nameSet("short")) && p.rc == OK);
    CHECK(p.send(SendObject, {}, noise(4000000)) && p.rc != OK && !fs::exists(c.dir + "/short"));
    CHECK(p.put(SD, kRoot, "still fine", noise(5000)));
    // leftovers of a run that was cut off by an empty battery don't disturb
    spill(c.dir + "/.nxdrop.part", noise(50));
    SAME(p.list(SD).size(), size_t(3));
    CHECK(p.put(SD, kRoot, "big2", big) && !c.leftovers());
}

static void nonsense() {
    Console c;
    spill(c.dir + "/a", noise(10));
    Pc p(c);
    CHECK(p.open());
    std::mt19937 r(5);
    // broken data sets
    for (int i = 0; i < 400; i++) {
        std::vector<u8> d = i % 2 ? Pc::nameSet("n" + std::to_string(i)) : Pc::objectInfo("n" + std::to_string(i), 10);
        for (u32 k = 1 + r() % 4; k; k--) d[r() % d.size()] = u8(r());
        if (r() % 3 == 0) d.resize(r() % (d.size() + 1));
        const u16 op = i % 2 ? SendObjectPropList : i % 4 ? SendObjectInfo : SetObjectPropValue;
        CHECK(p.command(op, {op == SetObjectPropValue ? 1u : SD, op == SetObjectPropValue ? u32(ObjectFileName) : kRoot, kFile, 0, 10}) && p.data(op, d) && p.answer());
    }
    // random requests
    for (int i = 0; i < 2000; i++) {
        const u16 ops[] = {GetStorageInfo, GetNumObjects, GetObjectHandles, GetObjectInfo, GetPartialObject, MoveObject, GetObjectPropDesc, GetObjectPropValue, GetObjectPropList, GetDevicePropDesc, 0x1009, 0x100B, 0x1007};
        const u32 v[] = {0, 1, 2, SD, INST, kAll, 0xDC04, 0xDC07, u32(r()), 5};
        CHECK(p.ask(ops[r() % std::size(ops)], {v[r() % 10], v[r() % 10], v[r() % 10], v[r() % 10], v[r() % 10]}));
    }
    // bytes that are no command at all
    std::vector<u8> junk = noise(500);
    CHECK(c.usb.hostOut(junk.data(), junk.size()));
    CHECK(c.usb.hostOut(junk.data(), 3));
    CHECK(p.ask(GetStorageIDs) && p.rc == OK);
}

static void events() {
    Console c;
    fs::create_directories(c.dir + "/a/b");
    spill(c.dir + "/a/one", noise(5));
    Pc p(c);
    CHECK(p.open());
    const u32 a = p.find(SD, kRoot, "a"), one = p.find(SD, a, "one");
    c.usb.takeEvents();
    fs::remove(c.dir + "/a/one");
    spill(c.dir + "/a/two", noise(5));
    c.mtp.changed(&c.sd, "/a");
    c.mtp.changed(&c.sd, "/a/b");                   // the PC never looked in there: nothing about files
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(p.ask(GetStorageIDs));
    int added = 0, removed = 0, space = 0, rest = 0;
    for (auto& e : c.usb.takeEvents()) {
        In i{e.data(), e.size()};
        SAME(i.get<u32>(), 16u); SAME(i.get<u16>(), u16(4));
        const u16 code = i.get<u16>();
        i.skip(4);
        const u32 h = i.get<u32>();
        if (code == ObjectAdded) { added++; SAME(p.info(h).name, std::string("two")); }
        else if (code == ObjectRemoved) { removed++; SAME(h, one); }
        else if (code == StorageInfoChanged) space++;
        else rest++;
    }
    SAME(added, 1); SAME(removed, 1); SAME(space, 2); SAME(rest, 0);
}

static void checking() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    CHECK(p.put(SD, kRoot, "good", noise(6 << 20)));
    CHECK(p.put(SD, kRoot, "bad", noise(5 << 20)));
    CHECK(p.put(SD, kRoot, "gone", noise(5 << 20)));
    { std::fstream f(c.dir + "/bad", std::ios::in | std::ios::out | std::ios::binary); f.seekp(3000000); f.put('x'); f.put('y'); f.put('z'); }
    fs::remove(c.dir + "/gone");
    for (int i = 0; i < 100; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); int n = 0; for (auto& j : c.hub.view().recent) n += j.state != JobState::Done; if (n == 2) break; }
    for (auto& j : c.hub.view().recent) CHECK(j.state == (j.name == "good" ? JobState::Checked : j.name == "bad" ? JobState::Damaged : JobState::Done));
    CHECK(p.put(SD, kRoot, "x", noise(8 << 20)));
    CHECK(p.ask(DeleteObject, {p.find(SD, kRoot, "x"), 0}) && p.rc == OK);   // deleting something that waits to be checked
}

static void copying() {
    Console c;
    fs::create_directories(c.dir + "/d/e");
    spill(c.dir + "/d/e/f", noise(9 << 20));
    spill(c.dir + "/d/g", noise(3));
    u64 moved = 0;
    CHECK(c.sd.copy("/d", "/copy", [&](u64 n) { moved += n; return true; }) == Err::Ok);
    SAME(moved, u64((9 << 20) + 3));
    CHECK(slurp(c.dir + "/copy/e/f") == noise(9 << 20));
    CHECK(c.sd.copy("/d", "/d/e/x", [](u64) { return true; }) == Err::BadName);
    CHECK(c.sd.copy("/d/e/f", "/stop", [](u64) { return false; }) == Err::Cancelled);
    CHECK(!fs::exists(c.dir + "/stop") && !c.leftovers());
    CHECK(c.sd.copy("/d/g", "/d/e/f", [](u64) { return true; }) == Err::Exists);
}

static void fat32() {
    Console c;
    c.hfs.maxPlain = 0xFFFFFFFF;
    std::unique_ptr<Sink> s;
    CHECK(c.sd.create("/large", 5ull << 30, true, s) == Err::Ok);
    SAME(c.hfs.bigFiles, 1);
    s.reset();
    CHECK(!c.leftovers());
    CHECK(c.sd.create("/small", 3ull << 30, true, s) == Err::Ok);
    SAME(c.hfs.bigFiles, 1);
}

static void hugeFile() {
    Console c(1024);
    Pc p(c);
    CHECK(p.open());
    c.checker.enabled = false;
    const u64 n = (4ull << 30) + 12345;
    CHECK(p.send(SendObjectPropList, {SD, kRoot, kFile, u32(n >> 32), u32(n)}, Pc::nameSet("huge")) && p.rc == OK);
    const u32 h = p.params.at(2);
    CHECK(p.command(SendObject, {}));
    std::vector<u8> b = noise(1 << 20);
    { auto x = Pc::box(0xFFFFFFFF, 2, SendObject, p.tid); CHECK(c.usb.hostOut(x.data(), 12)); }
    u32 crc = 0;
    for (u64 at = 0; at < n;) { const size_t k = size_t(std::min<u64>(b.size(), n - at)); memcpy(b.data(), &at, 8); crc = nxd::crc32(crc, b.data(), k); if (!c.usb.hostOut(b.data(), k)) { CHECK(!"stopped"); return; } at += k; }
    CHECK(p.answer() && p.rc == OK);
    SAME(u64(fs::file_size(c.dir + "/huge")), n);
    SAME(p.info(h).size, 0xFFFFFFFFu);
    CHECK(p.ask(GetObjectPropValue, {h, ObjectSize}) && p.in.size() == 8 && *reinterpret_cast<u64*>(p.in.data()) == n);
    u32 back = 0;
    { std::ifstream f(c.dir + "/huge", std::ios::binary); while (f.read(reinterpret_cast<char*>(b.data()), long(b.size())) || f.gcount()) back = nxd::crc32(back, b.data(), size_t(f.gcount())); }
    SAME(back, crc);
    CHECK(p.ask(GetObject, {h}) && p.rc == OK);
    SAME(p.lastLen, n + 12);
}

static bool waitQuestion(Console& c, Question* q, size_t* w) { for (int i = 0; i < 300; i++) { if (c.installer.question(q, w)) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); } return false; }
static void waitIdle(Console& c) { for (int i = 0; i < 500 && (c.installer.working() || c.installer.open()); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }

static void installing() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    Question q;
    size_t w = 0;
    NspMaker n;
    n.ticket = true;
    // dropped: checked, asked, nothing installed yet
    CHECK(p.put(INST, kRoot, "Test [v0].nsp", n.make()));
    CHECK(waitQuestion(c, &q, &w));
    SAME(q.info.name, std::string("Test Title")); SAME(q.info.publisher, std::string("LMD555")); SAME(q.info.version, std::string("1.0.0")); SAME(q.info.kind, std::string("Game or program"));
    CHECK(!q.onCard && w == 0 && q.info.installed.empty() && !q.info.icon.empty());
    CHECK(c.home.records.empty() && c.home.installed.empty() && c.home.tickets == 0);
    CHECK(c.hub.view().recent.at(0).state == JobState::Asking);
    // no
    c.installer.answer(q.id, Answer::No, false);
    SAME(c.home.open, 0);
    CHECK(c.home.records.empty() && c.hub.view().recent.at(0).state == JobState::Cancelled);
    // yes
    CHECK(p.put(INST, kRoot, "Test2.nsp", n.make()) && waitQuestion(c, &q, &w));
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(1)); SAME(c.home.installed.size(), size_t(4)); SAME(c.home.tickets, 1); SAME(c.home.open, 0); SAME(c.home.home.size(), size_t(1));
    CHECK(c.hub.view().recent.at(0).state == JobState::Done);
    { const auto& r = c.home.records.begin()->second; SAME(r.size(), size_t(8 + 0x18 + 4 * 0x18)); SAME(int(r[2]), 4); SAME(int(r[6]), 5); SAME(int(r[7]), 0); SAME(int(r[8 + 0x18 + 0x16]), 0); }
    // again: says that it is there
    CHECK(p.put(INST, kRoot, "Test3.nsp", n.make()) && waitQuestion(c, &q, &w));
    CHECK(!q.info.installed.empty());
    c.installer.answer(q.id, Answer::No, false);
    SAME(c.home.installed.size(), size_t(4));
    // an update: newer goes in and the old one's files disappear; older is refused
    NspMaker u;
    u.type = kPatch; u.version = 2 << 16; u.seed = 7; u.delta = true; u.packedNames = true; u.metaFirst = true;
    CHECK(p.put(INST, kRoot, "u2.nsp", u.make()) && waitQuestion(c, &q, &w));
    SAME(q.info.kind, std::string("Update")); SAME(q.info.name, std::string("Test Title"));
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(2)); SAME(c.home.installed.size(), size_t(8));
    { const auto& r = c.home.records.rbegin()->second; SAME(int(r[2]), 4); }               // delta left out
    u.version = 3 << 16; u.seed = 8;
    CHECK(p.put(INST, kRoot, "u3.nsp", u.make()) && waitQuestion(c, &q, &w));
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(2)); SAME(c.home.installed.size(), size_t(8));
    u.version = 1 << 16; u.seed = 9;
    CHECK(!p.put(INST, kRoot, "u1.nsp", u.make()));
    SAME(c.hub.view().recent.at(0).note, std::string(errText(Err::OlderVersion)));
    SAME(c.home.installed.size(), size_t(8)); SAME(c.home.open, 0);
}

// The same title in all four kinds of file. What ends up on the console must be the same every time.
static void kinds() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    Question q;
    size_t w = 0;
    std::map<ContentId, std::vector<u8>> plain;
    std::vector<u8> plainRecord;
    int i = 0;
    auto same = [&](const std::vector<u8>& file, const std::string& name, bool card) {
        c.home.records.clear(); c.home.installed.clear(); c.home.home.clear(); c.home.unmarked = 0;
        const bool onCard = i++ % 2;                                              // dropped to install, or copied to the card and asked about there
        if (onCard) { spill(c.dir + "/" + name, file); c.installer.askAboutFile("/" + name); }
        else CHECK(p.put(INST, kRoot, name, file));
        const bool asked = waitQuestion(c, &q, &w);
        CHECK(asked && c.home.records.empty() && c.home.installed.empty());
        if (!asked) { std::cout << "  " << name << ": " << c.hub.view().recent.at(0).note << "\n"; return; }
        SAME(q.info.name, std::string("Test Title")); SAME(q.info.size, plain.empty() ? q.info.size : u64(6000000 + 70000 + 0x4000)); SAME(q.onCard, onCard);
        c.installer.answer(q.id, Answer::Install, false);
        waitIdle(c);
        const auto j = c.hub.view().recent.at(0);
        CHECK(j.state == JobState::Done);
        if (j.state != JobState::Done) std::cout << "  " << name << ": " << j.note << "\n";
        SAME(c.home.open, 0); SAME(c.home.unmarked, card ? 1 : 0); SAME(c.home.installed.size(), size_t(4)); SAME(c.home.records.size(), size_t(1)); SAME(c.home.home.size(), size_t(1));
        auto now = c.home.installed;
        if (card) for (auto& [id, d] : now) if (d.size() > 0x400 && !memcmp(d.data() + 0x200, "NCA3", 5)) d[0x204] = 1;       // the only difference
        if (plain.empty()) { plain = now; plainRecord = c.home.records.begin()->second; }
        CHECK(now == plain && c.home.records.begin()->second == plainRecord);
    };
    NspMaker n;
    n.programSize = 6000000; n.card = true;
    same(n.make(), "a.nsp", false);
    for (int e : {0, 14, 17, 20, 23}) for (int seed = 0; seed < 4; seed++) {
        NspMaker::Files f = n.files();
        for (auto& [name, d] : f) if (d.size() > 0x5000 && endsWith(name, ".nca")) { d = NspMaker::compress(d, e, u32(seed * 7 + e)); name.back() = 'z'; }
        same(NspMaker::pack(f), "s" + std::to_string(e) + "-" + std::to_string(seed) + ".nsz", false);
        same(NspMaker::cardImage(f, seed & 1, seed * 100000), "x" + std::to_string(e) + "-" + std::to_string(seed) + (seed & 1 ? ".XCZ" : ".xcz"), true);
    }
    same(NspMaker::cardImage(n.files(), false, 0), "c.xci", true);
    same(NspMaker::cardImage(n.files(), true, 0), "c2.xci", true);
    same(NspMaker::cardImage(n.files(), false, 30000000), "c3.xci", true);
    same(NspMaker::cardImage(n.files(), true, 1), "c4.xci", true);
    same(n.make(), "wrong-ending.xci", false);                                     // what is inside counts, not the name
    n.metaFirst = true;
    same(NspMaker::pack(n.packed(0)), "m.nsz", false);
    same(NspMaker::pack(n.packed(20)), "m2.nsz", false);
    {   // the description compressed too
        NspMaker::Files f = n.packed(16);
        for (auto& [name, d] : f) if (endsWith(name, ".cnmt.nca")) d.resize(d.size());
        same(NspMaker::pack(f), "m3.nsz", false);
    }
}

// A card with a game, its update and an add-on, and files that need more room than they are large.
static void cards() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    Question q;
    size_t w = 0;
    NspMaker g, u, a;
    u.type = kPatch; u.version = 2 << 16; u.seed = 5; a.type = kAddOn; a.seed = 6;
    auto all = [&](int e) { NspMaker::Files f = e < 0 ? g.files() : g.packed(e); for (NspMaker* m : {&u, &a}) for (auto& x : e < 0 ? m->files() : m->packed(e)) if (x.first.size() > 30) f.push_back(x); return f; };
    CHECK(p.put(INST, kRoot, "card.xcz", NspMaker::cardImage(all(18), false, 5000)) && waitQuestion(c, &q, &w));
    SAME(q.info.titles, 3); SAME(q.info.kind, std::string("Game or program"));
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(3)); SAME(c.home.installed.size(), size_t(12)); SAME(c.home.open, 0);
    // a newer update is there: the card's older one is left out, the rest goes in
    u.version = 5 << 16; u.seed = 9;
    CHECK(p.put(INST, kRoot, "u5.nsz", NspMaker::pack(u.packed(0))) && waitQuestion(c, &q, &w));
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    u.version = 2 << 16; u.seed = 5;
    CHECK(p.put(INST, kRoot, "card.xci", NspMaker::cardImage(all(-1), true, 0)) && waitQuestion(c, &q, &w));
    SAME(q.info.titles, 2); CHECK(q.info.installed.find("newer update") != std::string::npos);
    c.installer.answer(q.id, Answer::Install, false);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(3)); SAME(c.home.installed.size(), size_t(12)); SAME(c.home.open, 0);
    CHECK(c.home.records.count({u.id + 0x800, 5u << 16}) == 1);
    // full
    NspMaker z;
    z.programSize = 20000000; z.id = 0x0500000000990000;
    auto f = z.files();
    std::fill(f[0].second.begin(), f[0].second.end(), 7);
    { NspMaker::Files h = f; h[0].second = NspMaker::compress(f[0].second, 0, 3); h[0].first = h[0].first.substr(0, 32) + ".ncz"; const auto d = NspMaker::pack(h); CHECK(d.size() < 9000000);
      c.home.freeSpace = 9000000;
      CHECK(!p.put(INST, kRoot, "full.nsz", d));
      const auto j = c.hub.view().recent.at(0);
      std::cout << "    full: \"" << j.note << "\"\n";
      CHECK(j.note.find("Needs 19.1 MB") != std::string::npos); SAME(c.home.open, 0); }
    // on the card: found out before the question
    { NspMaker y; y.programSize = 9000000; y.id = 0x0500000000980000; spill(c.dir + "/y.nsz", NspMaker::pack(y.packed(0))); c.home.freeSpace = 9000000; c.installer.askAboutFile("/y.nsz"); waitIdle(c);
      const auto j = c.hub.view().recent.at(0); CHECK(j.state == JobState::Failed && !c.installer.question(&q, &w)); std::cout << "    full, on the card: \"" << j.note << "\"\n"; }
    // a card image that is larger than the free space, but only because of its unused rest
    c.home.freeSpace = 5000000;
    NspMaker x; x.id = 0x0500000000970000;
    CHECK(p.put(INST, kRoot, "rest.xci", NspMaker::cardImage(x.files(), false, 9000000)) && waitQuestion(c, &q, &w));
    c.installer.answer(q.id, Answer::No, false);
    SAME(c.home.open, 0);
}

static void badNsp() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    Question q;
    size_t w = 0;
    int i = 0;
    auto refused = [&](const std::vector<u8>& d, const char* what) {
        const bool r = !p.put(INST, kRoot, "bad" + std::to_string(i++) + ".nsp", d);
        const auto j = c.hub.view().recent.at(0);
        const bool ok = r && j.state == JobState::Failed && !j.note.empty() && c.home.open == 0 && c.home.records.empty() && !c.installer.open();
        g_checks++;
        if (!ok) { g_bad++; std::cout << "  WRONG: " << what << " was not refused cleanly: " << j.note << " open " << c.home.open << "\n"; }
        else std::cout << "    " << what << ": \"" << j.note << "\"\n";
    };
    for (const char* b : {"hash", "cut", "missing", "metaname", "magic", "overlap"}) { NspMaker n; n.breakIt = b; refused(n.make(), b); }
    { NspMaker n; n.needs = 23u << 26 | 5u << 20; refused(n.make(), "too new"); }
    { NspMaker n; n.type = 1; refused(n.make(), "system title"); }
    { NspMaker n; auto f = n.files(); f[0].first = f[0].first.substr(0, 32) + ".ncz"; refused(NspMaker::pack(f), "says it is compressed and isn't"); }
    for (int e : {0, 16, 20}) for (const char* b : {"nczmagic", "nczcut", "nczbit", "nczmore", "hash", "missing"}) { NspMaker n; n.breakIt = b; refused(NspMaker::pack(n.packed(e)), (std::string(b) + " " + std::to_string(e)).c_str()); }
    for (const char* b : {"hfs", "cardmagic", "cardroot", "cardcut", "nosecure"}) refused(NspMaker::cardImage(NspMaker().files(), false, 0, b), b);
    for (const char* b : {"hash", "missing", "metaname"}) { NspMaker n; n.breakIt = b; refused(NspMaker::cardImage(n.files(), true, 77), (std::string("card, ") + b).c_str()); }
    for (const char* s : {"mark", "meta"}) { c.home.failAt = s; refused(NspMaker::cardImage(NspMaker().files(), false, 0), (std::string("card, ") + s + " fails").c_str()); c.home.failAt.clear(); }
    refused(noise(5000000), "noise");
    refused(noise(5), "five bytes");
    c.home.freeSpace = 3000000;
    CHECK(!p.put(INST, kRoot, "full.nsp", NspMaker().make()) && p.rc == StoreFull);
    c.home.freeSpace = 1ull << 40;
    for (const char* s : {"create", "write", "meta"}) { c.home.failAt = s; refused(NspMaker().make(), s); }
    // faults while installing itself
    for (const char* s : {"ticket", "commit", "record", "home"}) {
        c.home.failAt = s;
        NspMaker n; n.ticket = true;
        CHECK(p.put(INST, kRoot, std::string(s) + ".nsp", n.make()) && waitQuestion(c, &q, &w));
        c.installer.answer(q.id, Answer::Install, false);
        waitIdle(c);
        const auto j = c.hub.view().recent.at(0);
        CHECK(j.state == JobState::Failed && c.home.open == 0);
        std::cout << "    " << s << " fails: \"" << j.note << "\"\n";
    }
    c.home.failAt = "control";                       // name can't be read: the file's name is shown instead
    CHECK(p.put(INST, kRoot, "noname.nsp", NspMaker().make()) && waitQuestion(c, &q, &w) && q.info.name.empty() && q.file == "noname.nsp");
    c.installer.answer(q.id, Answer::No, false);
    CHECK(!p.put(INST, kRoot, "x.xci", noise(100)) && !p.put(INST, kRoot, "x.nsz", noise(100000)) && !p.put(INST, kRoot, "x.txt", noise(100)));
    // cancelled and pulled out half way
    c.home.failAt.clear();
    const auto d = NspMaker().make();
    CHECK(p.send(SendObjectPropList, {INST, kRoot, kFile, 0, u32(d.size())}, Pc::nameSet("half.nsp")) && p.rc == OK && p.command(SendObject, {}) && p.data(SendObject, d, 2000000));
    c.usb.cancel();
    CHECK(p.ask(GetStorageIDs) && c.home.open == 0);
    CHECK(p.send(SendObjectPropList, {INST, kRoot, kFile, 0, u32(d.size())}, Pc::nameSet("half.nsp")) && p.rc == OK && p.command(SendObject, {}) && p.data(SendObject, d, 2000000));
    c.usb.unplug();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    SAME(c.home.open, 0);
    // every possible cut of the start, in pieces of odd sizes
    std::mt19937 r(3);
    for (int k = 0; k < 1200; k++) {
        NspMaker n; n.programSize = k % 4 ? 5000 + k * 200 : 5000; n.seed = k;
        auto x = k % 4 == 0 ? n.make() : k % 4 == 1 ? NspMaker::pack(n.packed(k % 8 == 1 ? 0 : 14)) : k % 4 == 2 ? NspMaker::cardImage(n.files(), k % 8 == 2, k) : NspMaker::cardImage(n.packed(15), k % 8 == 3, 0);
        const bool harm = k % 3 == 0;
        if (harm) for (int m = 0; m < 3; m++) x[k % 2 ? r() % x.size() : r() % std::min<size_t>(x.size(), k % 4 == 2 ? 0xF400 : 1200)] = u8(r());
        NspSink s(std::make_unique<FakeTarget>(c.home), x.size());
        Err e = Err::Ok;
        for (size_t at = 0; at < x.size() && e == Err::Ok;) { const size_t m = std::min<size_t>(1 + r() % 700, x.size() - at); e = s.write(x.data() + at, m); at += m; }
        if (e == Err::Ok) e = s.finish();
        if (!harm) CHECK(e == Err::Ok);
    }
    SAME(c.home.open, 0);
}

static void onCard() {
    Console c;
    c.sd.onArrived = [&](const std::string& path) { if (endsWith(path, ".nsp")) c.installer.askAboutFile(path); };
    std::vector<std::string> told;
    c.installer.onCardChanged = [&](const std::string& d) { told.push_back(d); };
    Pc p(c);
    CHECK(p.open());
    Question q;
    size_t w = 0;
    NspMaker a, b, d;
    a.id = 0x0500000000010000; b.id = 0x0500000000020000; b.seed = 2; b.name = "Second"; d.id = 0x0500000000030000; d.seed = 3; d.name = "Third"; d.programSize = 9000000;
    CHECK(p.put(SD, kRoot, "a.nsp", a.make()) && waitQuestion(c, &q, &w));
    CHECK(q.onCard && q.info.name == "Test Title" && c.home.open == 0);
    c.installer.answer(q.id, Answer::No, false);                                   // keep the file
    CHECK(fs::exists(c.dir + "/a.nsp") && c.home.records.empty());
    c.installer.askAboutFile("/a.nsp");
    c.installer.askAboutFile("/a.nsp");
    CHECK(waitQuestion(c, &q, &w) && w == 0);
    c.installer.answer(q.id, Answer::InstallAndDelete, false);
    waitIdle(c);
    CHECK(!fs::exists(c.dir + "/a.nsp") && c.home.records.size() == 1 && told.size() == 1);
    // three at once, one answer for all
    spill(c.dir + "/b.nsp", b.make()); spill(c.dir + "/d.nsp", d.make()); spill(c.dir + "/e.nsp", noise(100));
    for (const char* f : {"/b.nsp", "/e.nsp", "/d.nsp"}) c.installer.askAboutFile(f);
    CHECK(waitQuestion(c, &q, &w) && q.info.name == "Second");
    c.installer.answer(q.id, Answer::Install, true);
    waitIdle(c);
    SAME(c.home.records.size(), size_t(3)); SAME(c.home.open, 0);
    CHECK(fs::exists(c.dir + "/b.nsp") && fs::exists(c.dir + "/d.nsp"));
    CHECK(!c.installer.question(&q, &w));
    // a damaged one on the card is found out while installing, before anything changes
    NspMaker x; x.id = 0x0500000000040000; x.breakIt = "hash";
    spill(c.dir + "/x.nsp", x.make());
    c.installer.askAboutFile("/x.nsp");
    CHECK(waitQuestion(c, &q, &w));
    c.installer.answer(q.id, Answer::InstallAndDelete, false);
    waitIdle(c);
    CHECK(c.home.records.size() == 3 && fs::exists(c.dir + "/x.nsp") && c.hub.view().recent.at(0).state == JobState::Failed && c.home.open == 0);
}

static void texts() {
    SAME(sizeText(0), std::string("0 B")); SAME(sizeText(999), std::string("999 B")); SAME(sizeText(1536), std::string("2 KB")); SAME(sizeText(1000), std::string("1 KB"));
    SAME(sizeText(5u << 20), std::string("5.00 MB")); SAME(sizeText(1023ull << 20), std::string("1.00 GB")); SAME(sizeText(123ull << 30), std::string("123 GB"));
    SAME(timeText(59.7), std::string("1 min 00 s")); SAME(timeText(1), std::string("1 second")); SAME(timeText(3725), std::string("1 h 02 min"));
    SAME(nxd::crc32(0, "123456789", 9), 0xCBF43926u);
    { Sha256 s; s.update("abc", 3); u8 o[32]; s.finish(o); SAME(NspMaker::hex(o, 4), std::string("ba7816bf")); }
    for (const char* t : {"a", "é", "日本", "🎮x"}) { auto w = utf8to16(t); SAME(utf16to8(w.data(), w.size()), std::string(t)); }
    const char broken[] = "\xC3\x28\xFF\xE2\x82";
    CHECK(!utf8to16(broken).empty());
}

static void portItself() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    SAME(int(c.hub.view().link), int(Link::Connected));
    for (int super = 0; super < 2; super++) {
        const auto d = c.nx.descriptors(super);
        SAME(d.size(), size_t(super ? 8 : 5));
        for (const auto& x : d) SAME(size_t(x[0]), x.size());                       // each says its own length
        SAME(int(d[1][5]) << 16 | d[1][6] << 8 | d[1][7], 0x060101);                // MTP
        SAME(int(d[2][4]) | d[2][5] << 8, super ? 1024 : 512);
    }
    CHECK(c.nx.sleepAndWake());                                                     // the PC slept for a moment
    CHECK(p.ask(GetStorageIDs) && p.rc == OK);                                      // the session is still there
    c.usb.unplug();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    SAME(int(c.hub.view().link), int(Link::NoCable));
    for (int i = 0; i < 20; i++) { c.usb.plug(); CHECK(p.open()); CHECK(p.put(SD, kRoot, "n" + std::to_string(i), noise(3000))); c.usb.unplug(); }
    c.usb.plug();
    CHECK(p.open());
}

// The whole program as main.cpp puts it together, with the drive for saves, on imitations of everything around it.
struct Whole {
    std::string dir;
    HostFs hfs;
    FakeConsole home;
    FakeSaves sys;
    FakeUsb usb{512};
    HostWeb web;
    std::unique_ptr<Core> core;
    std::unique_ptr<Responder> mtp;
    std::thread th;
    Whole() : dir("/tmp/nxd-whole-" + std::to_string(getpid())), hfs(dir) { fs::remove_all(dir); fs::create_directories(dir); }
    void start() {
        core = std::make_unique<Core>(hfs, [this](bool, std::unique_ptr<Target>& t, std::string*) { t = std::make_unique<FakeTarget>(home); return Err::Ok; }, sys, [](bool, std::string* why) { *why = "no network"; return std::unique_ptr<Nearby>(); }, web, [this](std::unique_ptr<Shelf>& x, std::string*) { x = std::make_unique<FakeShelf>(home); return Err::Ok; });
        core->web.ports = {u16(20000 + getpid() % 20000)};
        core->web.findable = false;
        core->checker.wait = 0.05;
        mtp = std::make_unique<Responder>(usb, std::vector<Store*>{&core->sd, &core->drop, &core->saveDrive}, core->hub, DeviceNames{"Nintendo Switch", "Nintendo Switch", "22.1.0", "X"});
        { std::lock_guard g(core->mtpMutex); core->mtp = mtp.get(); }
        th = std::thread([this] { mtp->run(); });
        for (int i = 0; i < 1000 && core->saves.loading(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    void end() {
        if (!core) return;
        usb.stop();
        th.join();
        { std::lock_guard g(core->mtpMutex); core->mtp = nullptr; }
        mtp.reset();
        core.reset();
    }
    ~Whole() { end(); CHECK(usb.misuse == 0); CHECK(usb.hangs == 0); fs::remove_all(dir); }
};
constexpr u32 SAVES = 0x30001;

static void savesOverUsb() {
    Whole w;
    constexpr u64 Z = 0x01007EF00011E000;
    w.sys.make(Z, "Zebra", {1, 2}, 1, 15, 60000);
    const SaveKey z{Z, {1, 2}, kAccountSave, 0};
    const FakeSave first = w.sys.all[z];
    w.start();
    w.usb.plug();
    Pc p(w.usb);
    CHECK(p.open());
    SAME(p.list(SAVES).size(), size_t(1));
    const auto i = p.info(p.list(SAVES).at(0));
    SAME(i.name, std::string("Zebra, Jonas [01007EF00011E000].zip"));
    CHECK(p.ask(GetObject, {p.list(SAVES).at(0)}) && p.rc == OK);
    const auto zip = p.in;
    SAME(zip.size(), size_t(i.size));
    // "delete" and the second half of "cut": the save on the console is not touched
    CHECK(p.ask(DeleteObject, {p.list(SAVES).at(0), 0}) && w.sys.all[z] == first);
    // a changed console; the ZIP file from before, dropped with the same name
    w.sys.make(Z, "Zebra", {1, 2}, 9, 8, 90000);
    CHECK(p.put(SAVES, kRoot, i.name, zip));
    Saves::Arrived a;
    CHECK(w.core->saves.nextArrived(&a) && a.note.key == z && w.sys.all[z] != first);      // nothing happens before somebody says yes
    w.core->saves.startRestore({{a.zip, z, true}});
    for (int k = 0; k < 600 && !w.core->saves.view().ended; k++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(w.sys.all[z] == first);
    w.core->saves.arrivedDone(false);
    w.core->saves.forget();
    // things that are no saves
    CHECK(!p.put(SAVES, kRoot, "photo.jpg", noise(5000)));
    CHECK(!p.put(SAVES, kRoot, "a.zip", noise(5000)));
    CHECK(!p.put(SAVES, kRoot, "b [01007EF00011E000].zip", {}));
    { auto cut = zip; cut.resize(cut.size() / 2); CHECK(!p.put(SAVES, kRoot, i.name, cut)); }
    { auto bent = zip; bent[bent.size() / 3] ^= 1; CHECK(!p.put(SAVES, kRoot, i.name, bent)); }
    CHECK(!p.folder(SAVES, kRoot, "folder"));
    CHECK(!w.core->saves.nextArrived(&a) && w.sys.all[z] == first && w.sys.misuse == 0);
    // forty at once: they wait in line, and no wants to be answered only once each
    for (int k = 0; k < 40; k++) CHECK(p.put(SAVES, kRoot, "n" + std::to_string(k) + ".zip", zip));
    int n = 0;
    for (; w.core->saves.nextArrived(&a); n++) w.core->saves.arrivedDone(false);
    SAME(n, 40);
    CHECK(w.sys.all[z] == first);
    w.end();
    for (auto& e : fs::recursive_directory_iterator(w.dir)) CHECK(!e.path().filename().string().starts_with("."));
}

// A file from an installed game, with everything else running: it is there for the PC, and the console doesn't ask whether
// to install what it has just made. Closing NXDrop in the middle leaves nothing behind.
static void madeFiles() {
    Whole w;
    w.start();
    NspMaker m; m.real = true; m.licence = 1; m.programSize = 9000000; m.name = "Hazelfield";
    const auto file = m.make();
    { NspSink s(std::make_unique<FakeTarget>(w.home), file.size()); CHECK(s.write(file.data(), file.size()) == Err::Ok && s.finish() == Err::Ok && s.install() == Err::Ok); }
    auto till = [&](Packer::Step a, Packer::Step b) { for (int i = 0; i < 4000; i++) { const auto v = w.core->packer.view(); if (v.step == a || v.step == b) return v.step; std::this_thread::sleep_for(std::chrono::milliseconds(2)); } return Packer::Off; };
    auto choose = [&] { w.core->packer.reload(); while (w.core->packer.loading()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); w.core->packer.look(w.core->packer.games().at(0).id); return till(Packer::Choose, Packer::Failed) == Packer::Choose; };
    CHECK(choose() && w.core->packer.start({}));
    CHECK(w.core->packer.working());
    CHECK(till(Packer::Done, Packer::Failed) == Packer::Done);
    std::vector<Entry> there;
    CHECK(w.core->sd.list(Packer::kDir, there) == Err::Ok && there.size() == 1 && there[0].size == w.core->packer.view().total);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    Question q; size_t n = 0;
    CHECK(!w.core->installer.open() && !w.core->installer.question(&q, &n));
    w.core->packer.close();
    w.home.slow = 20;
    CHECK(choose() && w.core->packer.start({}));
    for (int i = 0; i < 1000 && w.core->packer.view().done < 1000000; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    w.end();
    size_t files = 0;
    for (auto& x : fs::recursive_directory_iterator(w.dir + Packer::kDir)) files += x.is_regular_file();
    SAME(files, size_t(1));
}

static void badSurroundings() {
    const std::vector<std::vector<u8>> inis = {{}, noise(3000), std::vector<u8>(200000, '='), {'t', 'h', 'e', 'm', 'e', '=', '9', '9', '9', '9', '9', '9', '9', '9', '9', '9', '9', '9', '\n'}, {0, 0, 0, 0}, {'c', 'h', 'e', 'c', 'k', '_', 'c', 'o', 'p', 'i', 'e', 'd', '_', 'f', 'i', 'l', 'e', 's', '=', '-', '5'}};
    for (size_t k = 0; k <= inis.size(); k++) {
        Whole w;
        fs::create_directories(w.dir + "/switch/NXDrop");
        if (k < inis.size()) spill(w.dir + "/switch/NXDrop/settings.ini", inis[k]); else fs::create_directories(w.dir + "/switch/NXDrop/settings.ini/x");     // a folder with its name
        w.sys.people.clear();                                                     // and nobody has a user on this console
        w.start();
        CHECK(w.core->settings.theme >= 0 && w.core->settings.theme <= 2 && w.core->settings.protect);
        CHECK(w.core->saves.rows().empty() && w.core->saves.users().empty());
        w.core->settings.theme = Settings::Dark;
        const Err e = w.core->settings.save(w.hfs);
        if (k < inis.size()) { Settings s; s.load(w.hfs); CHECK(e == Err::Ok && s.theme == Settings::Dark); }
        w.usb.plug();
        Pc p(w.usb);
        CHECK(p.open() && p.list(SAVES).empty() && p.put(SD, kRoot, "a", noise(10)));
    }
    // NXDrop's own folder can't be made: a file has its name
    Whole w;
    fs::create_directories(w.dir + "/switch");
    spill(w.dir + "/switch/NXDrop", {1});
    w.sys.make(0x0100000000010000, "Game", {1, 2}, 1, 3, 1000);
    const auto was = w.sys.all;
    w.start();
    w.core->settings.save(w.hfs);
    w.core->saves.startBackup({w.sys.all.begin()->first});
    for (int k = 0; k < 600 && !w.core->saves.view().ended; k++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto v = w.core->saves.view();
    CHECK(v.results.size() == 1 && !v.results[0].ok && w.sys.all == was);
    std::cout << "    no folder: \"" << v.results.at(0).note << "\"\n";
}

// Deleting after installing: only what lies on this SD card, and only the file that was asked about. MTP has no request
// by which a console could touch a file on the PC; what the PC has sent stays there whatever happens here.
static void onlyTheCard() {
    Console c;
    Pc p(c);
    CHECK(p.open());
    NspMaker n;
    const auto file = n.make();
    fs::create_directories(c.dir + "/Downloads");
    spill(c.dir + "/Downloads/a.nsp", file); spill(c.dir + "/Downloads/a.nsz", noise(10)); spill(c.dir + "/a.nsp", noise(20));
    Question q;
    size_t w = 0;
    c.installer.askAboutFile("/Downloads/a.nsp");
    CHECK(waitQuestion(c, &q, &w) && q.onCard);
    c.installer.answer(q.id, Answer::InstallAndDelete, false);
    waitIdle(c);
    CHECK(!fs::exists(c.dir + "/Downloads/a.nsp") && fs::exists(c.dir + "/Downloads/a.nsz") && fs::exists(c.dir + "/a.nsp") && c.home.records.size() == 1);
    // dropped to install: there is no file on the card, and nothing on it goes away
    c.home.records.clear(); c.home.installed.clear();
    std::vector<u8> onPc = file;
    CHECK(p.put(INST, kRoot, "a.nsp", onPc) && waitQuestion(c, &q, &w) && !q.onCard);
    c.installer.answer(q.id, Answer::InstallAndDelete, false);
    waitIdle(c);
    CHECK(onPc == file && fs::exists(c.dir + "/a.nsp") && fs::exists(c.dir + "/Downloads/a.nsz") && c.home.records.size() == 1);
}

// Two people who do whatever comes to their minds: one at the PC, one at the console.
static void chaos() {
    for (u32 seed = 1; seed <= 6; seed++) {
        Whole w;
        std::vector<SaveKey> keys;
        for (int i = 0; i < 4; i++) { const u64 id = 0x0100000000010000 + u64(i) * 0x10000; w.sys.make(id, "Game " + std::to_string(i), i == 3 ? Uid{} : Uid{1, 2}, u32(i + 1), 6, 30000); keys.push_back({id, i == 3 ? Uid{} : Uid{1, 2}, u8(i == 3 ? kDeviceSave : kAccountSave), 0}); }
        const auto was = w.sys.all;                                               // nobody plays: whatever is backed up and restored is always this
        for (const char* d : {"/Nintendo/Contents", "/atmosphere", "/switch", "/stuff/deep/er"}) fs::create_directories(w.dir + d);
        spill(w.dir + "/Nintendo/Contents/keep.nca", noise(77));
        NspMaker n;
        n.programSize = 300000;
        const auto nsp = n.make();
        w.start();
        w.usb.plug();
        std::atomic<bool> stop{false};
        std::thread person([&] {
            std::mt19937 r(seed * 99);
            while (!stop) {
                Question q; size_t k = 0; Saves::Arrived a;
                auto& c = *w.core;
                switch (r() % 9) {
                    case 0: if (c.installer.question(&q, &k)) c.installer.answer(q.id, Answer(r() % 3), r() % 2); break;
                    case 1: if (c.saves.nextArrived(&a) && !c.saves.view().running) { if (r() % 2) { c.saves.startRestore({{a.zip, a.note.key, true}}); } c.saves.arrivedDone(false); } break;
                    case 2: c.saves.startBackup({keys[r() % 4], keys[r() % 4]}); break;
                    case 3: { const auto b = c.saves.backups(); if (!b.empty()) { const auto& x = b[r() % b.size()]; if (r() % 4) c.saves.startRestore({{x.path, x.note.key}}); else c.saves.removeBackup(x.path); } break; }
                    case 4: if (c.saves.view().ended) c.saves.forget(); break;
                    case 5: c.jobs->start(FileJobs::Kind(r() % 3), {r() % 2 ? "/stuff/f" + std::to_string(r() % 6) : "/stuff/deep"}, r() % 2 ? "/stuff/deep/er" : "/"); break;
                    case 6: c.jobs->cancel(); break;
                    case 7: c.saves.cancel(); break;
                    default: c.saves.reload();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(r() % 6));
            }
        });
        std::mt19937 r(seed);
        const double until = nowSeconds() + 6;
        int did = 0;
        while (nowSeconds() < until) {
            Pc p(w.usb);
            if (!p.open()) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
            for (int i = 0; i < 40; i++, did++) {
                const u32 st = r() % 3 == 0 ? SAVES : r() % 3 == 0 ? INST : SD;
                const auto l = p.list(st);
                const u32 any = l.empty() ? 0 : l[r() % l.size()];
                switch (r() % 8) {
                    case 0: p.put(SD, p.find(SD, kRoot, "stuff"), "f" + std::to_string(r() % 6), noise(r() % 200000, r())); break;
                    case 1: p.put(INST, kRoot, "x" + std::to_string(i) + ".nsp", r() % 3 ? nsp : noise(r() % 5000)); break;
                    case 2: if (any) p.ask(GetObject, {any}); break;
                    case 3: if (any) p.ask(DeleteObject, {any, 0}); break;
                    case 4: if (st == SAVES && any) { p.ask(GetObject, {any}); if (p.rc == OK) { const auto z = p.in; p.put(SAVES, kRoot, "s" + std::to_string(r() % 9) + ".zip", z); } } break;
                    case 5: if (any) { Out o; o.str("n" + std::to_string(r() % 50)); p.send(SetObjectPropValue, {any, ObjectFileName}, o.b); } break;
                    case 6: { const auto d = noise(400000); if (p.send(SendObjectPropList, {SD, kRoot, kFile, 0, u32(d.size())}, Pc::nameSet("half")) && p.rc == OK && p.command(SendObject, {})) p.data(SendObject, d, r() % 400000); w.usb.cancel(); break; }
                    default: if (r() % 6 == 0) { w.usb.unplug(); std::this_thread::sleep_for(std::chrono::milliseconds(r() % 60)); w.usb.plug(); i = 1000; }
                }
            }
        }
        stop = true;
        person.join();
        w.usb.unplug();
        w.end();                                                                  // closed in the middle of whatever is still going on
        CHECK(w.sys.all.size() == was.size());
        for (auto& [k, s] : was) CHECK(w.sys.all.count(k) && w.sys.all[k] == s);
        SAME(w.sys.misuse, 0); SAME(w.sys.openNow, 0); SAME(w.home.open, 0);
        CHECK(slurp(w.dir + "/Nintendo/Contents/keep.nca") == noise(77));
        std::string left;
        for (auto& e : fs::recursive_directory_iterator(w.dir)) if (e.path().filename().string().starts_with(".")) left += " " + e.path().string().substr(w.dir.size());
        SAME(left, std::string());
        std::cout << "    " << did << " steps at the PC\n";
        takeLog();
    }
}

static void tongues() {
    std::string file;
    bool broken = false;
    languageFiles([&](const std::string& n) { const auto d = broken ? std::vector<u8>{'{', '"', 'a'} : slurp("../romfs/" + n); return std::vector<u8>(d.begin(), d.end()); });
    SAME(languageFor("en-US"), "en"); SAME(languageFor("en-GB"), "en"); SAME(languageFor("de"), "de"); SAME(languageFor("fr-CA"), "fr"); SAME(languageFor("es-419"), "es"); SAME(languageFor("pt"), "pt"); SAME(languageFor("pt-BR"), "pt-BR");
    SAME(languageFor("zh-CN"), "zh-Hans"); SAME(languageFor("zh-TW"), "zh-Hant"); SAME(languageFor("zh-Hans"), "zh-Hans"); SAME(languageFor("zh-Hant"), "zh-Hant"); SAME(languageFor("ja"), "ja"); SAME(languageFor("ko"), "ko"); SAME(languageFor("ru"), "ru"); SAME(languageFor("nl"), "nl"); SAME(languageFor("it"), "it");
    SAME(languageFor(""), "en"); SAME(languageFor("pl"), "en"); SAME(languageFor("xx-YY"), "en"); SAME(languageFor("../../x"), "en"); SAME(languageFor("d"), "en"); SAME(languageFor("denmark"), "en");
    SAME(tr("Cancel"), "Cancel"); SAME(trf("{} of {}", 1, 2), "1 of 2"); SAME(trn("{} file|{} files", 1), "1 file"); SAME(trn("{} file|{} files", 0), "0 files"); SAME(sizeText(3670016), "3.50 MB"); SAME(timeText(125), "2 min 05 s"); SAME(dateText("20261230T024500", true), "December 30, 2026, 2:45 AM"); SAME(clockText(0, 5), "12:05 AM"); SAME(clockText(21, 45), "9:45 PM");
    setLanguage("de");
    SAME(language(), "de"); SAME(tr("Cancel"), "Abbrechen"); SAME(tr("no such text"), "no such text"); SAME(trn("{} file|{} files", 1), "1 Datei"); SAME(trn("{} file|{} files", 5), "5 Dateien"); SAME(sizeText(3670016), "3,50 MB"); SAME(dateText("20261230T024500", true), "30. Dezember 2026, 2:45"); SAME(clockText(21, 45), "21:45");
    // notes: what they were made of comes back, names stay as they are
    SAME(trText("Needs 3.42 GB, but the SD Card has only 1.00 GB free"), "Benötigt 3.42 GB, aber frei sind nur 1.00 GB (SD-Karte)");
    SAME(trText("The file is damaged (a part has no proper start). The earlier save is back"), "Die Datei ist beschädigt (ein Teil beginnt falsch). Der vorherige Spielstand ist wieder da");
    SAME(trText("The backup could not be written (Not enough free space)"), "Die Sicherung konnte nicht geschrieben werden (Nicht genug freier Speicher)");
    SAME(trText("Installed on the SD Card. You find it on the HOME Menu. File deleted"), "Installiert: SD-Karte. Du findest ihn im HOME-Menü. Datei gelöscht");
    SAME(trText("Installed on the System Memory"), "Installiert: Systemspeicher"); SAME(trText("The save could not be written (2002-0001). The earlier save is back"), "Der Spielstand konnte nicht geschrieben werden (2002-0001). Der vorherige Spielstand ist wieder da");
    SAME(withoutUser("web: received /Zebra, or not, Anna [0100ABCD00010000].zip, 5 bytes"), "web: received /Zebra, or not, user [0100ABCD00010000].zip, 5 bytes");
    SAME(withoutUser("a /switch/NXDrop/Saves/Kart, 9 [0100ABCD00010000]/Anna, 2027-01-01, 9.45.00 PM.zip b"), "a /switch/NXDrop/Saves/Kart, 9 [0100ABCD00010000]/user, 2027-01-01, 9.45.00 PM.zip b");
    for (const char* x : {"nothing here", "Game [0100ABCD00010000].nsp, 3 bytes", "[0100ABCD00010000].zip", "a [0100ABCD00010000", "x, y/b [0100ABCD00010000].zip", "[", "", "k [0100ABCD00010000]/"}) SAME(withoutUser(x), x);
    for (const char* name : {"Tales of Symphonia", "Legend of Zebra", "Files", "Settings", "Delete", "3 of 4", "Game of Life", "Save", "For Honor", "Stop", "Music (1)", "100 left"}) SAME(trText(name), name);
    for (int i = 0; i <= 15; i++) { const std::string t = errText(Err(i)); CHECK(trText(t) != t); }
    setLanguage("ru");
    for (auto [n, t] : std::initializer_list<std::pair<u64, const char*>>{{0, "0 файлов"}, {1, "1 файл"}, {2, "2 файла"}, {4, "4 файла"}, {5, "5 файлов"}, {11, "11 файлов"}, {12, "12 файлов"}, {14, "14 файлов"}, {21, "21 файл"}, {22, "22 файла"}, {25, "25 файлов"}, {101, "101 файл"}, {111, "111 файлов"}, {1001, "1001 файл"}}) SAME(trn("{} file|{} files", n), t);
    setLanguage("fr"); SAME(trn("{} file|{} files", 0), "0 fichier"); SAME(trn("{} file|{} files", 2), "2 fichiers"); setLanguage("ja"); SAME(trn("{} file|{} files", 7), "ファイル7個"); SAME(dateText("20261230T024500", false), "2026年12月30日");
    setLanguage("ko"); SAME(trf("From {} for {}", "A", "B"), "A → B"); setLanguage("zh-Hant"); SAME(tr("SD Card"), "SD卡");
    // everything in every language can be drawn by pattern, and broken files only mean English
    for (const Language& l : languages()) { setLanguage(l.code); SAME(language(), l.code); CHECK(tr("Cancel").size() > 2); for (u64 n : {0, 1, 2, 5, 21, 1000000}) CHECK(trn("{} file not copied. Connect again to see the list.|{} files not copied. Connect again to see the list.", n).find(std::to_string(n)) != std::string::npos); }
    setLanguage("en"); SAME(tr("Cancel"), "Cancel");
    // while others read, the language changes
    { std::atomic<bool> stop{false}; std::vector<std::thread> th; std::atomic<u32> odd{0}; for (int i = 0; i < 4; i++) th.emplace_back([&] { while (!stop) { if (tr("Cancel").empty() || trText("Needs 1 MB, but the SD Card has only 2 MB free").empty() || trn("{} file|{} files", 3).empty()) odd++; } });

      for (int i = 0; i < 300; i++) setLanguage(languages()[size_t(i) % languages().size()].code);
      stop = true; for (auto& t : th) t.join(); SAME(odd.load(), 0u); }
    setLanguage("en");
    // the setting is kept, nonsense in the file is not
    { Settings a; HostFs f("/tmp/nxd-lang"); fs::remove_all("/tmp/nxd-lang"); fs::create_directories("/tmp/nxd-lang"); a.language = "zh-Hant"; CHECK(a.save(f) == Err::Ok); Settings b; b.load(f); SAME(b.language, "zh-Hant");
      for (const char* bad : {"xx", "../de", "", "de ", "DE", "deutsch"}) { const std::string t = std::string("theme=1\nlanguage=") + bad + "\n"; spill("/tmp/nxd-lang/switch/NXDrop/settings.ini", {t.begin(), t.end()}); Settings c; c.load(f); SAME(c.language, ""); SAME(int(c.theme), 1); }
      const std::string t = "language=ja\r\ntheme=2\r\n"; spill("/tmp/nxd-lang/switch/NXDrop/settings.ini", {t.begin(), t.end()}); Settings c; c.load(f); SAME(c.language, "ja"); }
    (void)file; (void)broken;
}

static void consoleSlept() {                       // the loop from main.cpp, with a restart in the middle
    g_real = true;
    HostFs hfs("/tmp");
    Hub hub;
    FakeNx nx(512);
    SwitchUsb usb(hub);
    int starts = 0;
    nx.plug();
    std::thread th([&] { while (!usb.stopping()) { if (usb.init("X")) break; starts++; SdStore sd(hfs, nullptr); Responder r(usb, {&sd}, hub, {"a", "b", "c", "d"}); r.run(); usb.exit(); } });
    auto linked = [&](Link l) { for (int i = 0; i < 100; i++) { if (hub.view().link == l) return true; std::this_thread::sleep_for(std::chrono::milliseconds(20)); } return false; };
    CHECK(linked(Link::Connected));
    for (int i = 0; i < 5; i++) { usb.restart(); std::this_thread::sleep_for(std::chrono::milliseconds(400)); CHECK(linked(Link::Connected)); }
    SAME(starts, 6);
    usb.stop();
    th.join();
}

// A newer NXDrop from the internet. Whatever goes wrong: the one that is there stays there, and nothing is left lying around.
static void updates() {
    using U = Updater;
    for (const char* x : {"0.3.7", "10.0.0", "0.0.1", "1.22.333"}) { int n[3]; CHECK(U::parse(x, n)); }
    for (const char* x : {"", "0.3", "0.3.7.1", "0.3.7 ", "v0.3.7", "0..7", "0.3.", "a.b.c", "-1.0.0", "0.3.999999", "0.3.7-beta", "0,3,7"}) { int n[3]; CHECK(!U::parse(x, n)); }
    CHECK(U::newer("0.3.8", "0.3.7") && U::newer("0.3.10", "0.3.9") && U::newer("0.4.0", "0.3.99") && U::newer("1.0.0", "0.9.9"));
    CHECK(!U::newer("0.3.7", "0.3.7") && !U::newer("0.3.6", "0.3.7") && !U::newer("0.2.9", "0.3.0") && !U::newer("x", "0.3.7") && !U::newer("9.9.9", "x"));
    const std::string page = U::kPage;
    SAME(U::versionIn({page + "download/v0.3.8/SHA256SUMS.txt", "https://release-assets.githubusercontent.com/x"}), std::string("0.3.8"));
    for (const char* x : {"http://github.com/Loismustdie555/NXDrop/releases/download/v9.9.9/a", "https://github.com.evil.example/x/releases/download/v9.9.9/a", "https://github.com/x/releases/tag/v9.9.9", "https://github.com/x/releases/download/v9.9.9-rc/a", "https://github.com/x/releases/download/v", ""}) SAME(U::versionIn({x}), std::string());
    const std::string good(64, 'a');
    SAME(U::sumFor("zz\r\n" + good + "  NXDrop.nro\r\n", "NXDrop.nro"), good);
    SAME(U::sumFor(std::string(64, 'A') + " *NXDrop.nro", "NXDrop.nro"), good);
    for (const std::string& x : {good + "  other.nro\n", good + "  NXDrop.nro.txt\n", good + " NXDrop.nro\n", good.substr(1) + "g  NXDrop.nro\n", good.substr(1) + "  NXDrop.nro\n", std::string(), std::string("\n\n\n")}) SAME(U::sumFor(x, "NXDrop.nro"), std::string());

    const std::string d = "/tmp/nxd-update", own = "/switch/NXDrop.nro";
    auto sumOf = [](const std::string& s) { Sha256 h; h.update(s.data(), s.size()); u8 o[32]; h.finish(o); std::string r; char b[3]; for (u8 x : o) { snprintf(b, 3, "%02x", x); r += b; } return r; };
    auto make = [](size_t n, char c) { std::string s(n, c); s.replace(16, 4, "NRO0"); const u32 k = u32(n - 100); s.replace(24, 4, reinterpret_cast<const char*>(&k), 4); return s; };
    const std::string fresh = make(5'300'000, 'n');
    auto text = [](const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); };
    struct World { HostFs fs; HostWeb web; std::unique_ptr<Updater> u; };
    auto world = [&](const std::string& mine) {
        fs::remove_all(d); fs::create_directories(d + "/switch/NXDrop");
        std::ofstream(d + own) << "the old one";
        auto w = std::unique_ptr<World>(new World{HostFs(d), {}, {}});
        w->web.internet[page + "latest/download/SHA256SUMS.txt"] = {page + "download/v0.3.8/SHA256SUMS.txt", ""};
        w->web.internet[page + "download/v0.3.8/SHA256SUMS.txt"] = {"https://cdn.example/sums", ""};
        w->web.internet["https://cdn.example/sums"] = {"", sumOf(fresh) + "  NXDrop.nro\n" + good + "  Other.zip\n"};
        w->web.internet[page + "download/v0.3.8/NXDrop.nro"] = {"https://cdn.example/nro", ""};
        w->web.internet["https://cdn.example/nro"] = {"", fresh};
        w->u = std::make_unique<Updater>(w->fs, w->web, mine);
        w->u->file = own;
        return w;
    };
    auto till = [](Updater& u) { for (int i = 0; i < 1000; i++) { const auto s = u.view().state; if (s != U::Looking && s != U::Loading) return s; std::this_thread::sleep_for(std::chrono::milliseconds(5)); } return u.view().state; };
    auto clean = [&] { int n = 0; for (auto& e : fs::recursive_directory_iterator(d)) if (e.is_regular_file() && e.path().filename() != "versions.txt" && e.path().extension() != ".copy" && e.path().parent_path().filename() != "NXDrop Versions") n++; return n == 1; };
    auto kept = [&] { return text(d + own) == "the old one" && clean(); };
    auto dayOf = [&] { const std::string t = text(d + U::kNotes); const size_t a = t.find("day=") + 4; return t.substr(a, t.find('\n', a) - a); };
    U::View v;

    {   // as it should be
        auto w = world("0.3.7");
        CHECK(!w->u->load());                                                // nothing was found yet
        CHECK(w->u->look()); CHECK(till(*w->u) == U::Found); SAME(w->u->view().version, std::string("0.3.8"));
        CHECK(w->u->takeNews(&v) && v.state == U::Found && !w->u->takeNews(&v));
        CHECK(kept());
        CHECK(w->u->load()); CHECK(till(*w->u) == U::Ready);
        CHECK(text(d + own) == fresh && clean());
        CHECK(w->u->takeNews(&v) && v.state == U::Ready && v.done == fresh.size() && v.total == fresh.size());
    }
    for (const char* mine : {"0.3.8", "0.3.9", "1.0.0"}) { auto w = world(mine); w->u->look(); CHECK(till(*w->u) == U::Newest); CHECK(!w->u->load()); CHECK(kept()); }
    {   // the file was not there before: in another folder
        auto w = world("0.3.7"); w->u->file = "/switch/NXDrop/NXDrop.nro"; w->u->look(); till(*w->u); CHECK(w->u->load()); CHECK(till(*w->u) == U::Ready); CHECK(text(d + "/switch/NXDrop/NXDrop.nro") == fresh && text(d + own) == "the old one");
    }
    // nothing to be found out
    auto lost = [&](const char* what, auto change) { auto w = world("0.3.7"); change(*w); w->u->look(); if (till(*w->u) != U::Failed) { g_bad++; std::cout << "  WRONG: " << what << "\n"; } g_checks++; CHECK(w->u->takeNews(&v) && !v.why.empty() && !v.loading); CHECK(!w->u->load()); CHECK(kept() && !fs::exists(d + U::kNotes)); };
    lost("no internet", [](World& w) { w.web.internet.clear(); });
    lost("no Wi-Fi", [](World& w) { w.web.ip = 0; });
    lost("no release", [&](World& w) { w.web.internet["https://cdn.example/sums"].status = 404; });
    lost("no such file in the list", [&](World& w) { w.web.internet["https://cdn.example/sums"].data = good + "  Other.zip\n"; });
    lost("a page instead of the list", [&](World& w) { w.web.internet["https://cdn.example/sums"].data = "<html>Log in to the hotel's Wi-Fi</html>"; });
    lost("an endless list", [&](World& w) { w.web.internet["https://cdn.example/sums"].data = std::string(3'000'000, '\n'); });
    lost("led somewhere else", [&](World& w) { w.web.internet[page + "latest/download/SHA256SUMS.txt"].leads = "https://cdn.example/sums"; });
    lost("a circle", [&](World& w) { w.web.internet["https://cdn.example/sums"] = {"https://cdn.example/sums", ""}; });
    // found, but the file is not what it should be
    auto spoiled = [&](const char* what, auto change) { auto w = world("0.3.7"); w->u->look(); CHECK(till(*w->u) == U::Found); w->u->takeNews(&v); change(*w); CHECK(w->u->load()); if (till(*w->u) != U::Failed) { g_bad++; std::cout << "  WRONG: " << what << "\n"; } g_checks++; CHECK(w->u->takeNews(&v) && v.loading && !v.why.empty()); std::cout << "    " << what << ": " << v.why << "\n"; if (!kept()) { g_bad++; std::cout << "  WRONG, the old one: " << what << "\n"; } g_checks++; };
    auto& nro = *new std::string("https://cdn.example/nro");
    spoiled("one bit different", [&](World& w) { w.web.internet[nro].data[4'000'000] ^= 1; });
    spoiled("too short", [&](World& w) { w.web.internet[nro].data.resize(5'000'000); });
    spoiled("cut off", [&](World& w) { w.web.internet[nro].breaks = 3'000'000; });
    spoiled("nothing", [&](World& w) { w.web.internet[nro].data.clear(); });
    spoiled("gone", [&](World& w) { w.web.internet[nro].status = 404; });
    spoiled("size not known", [&](World& w) { w.web.internet[nro].noSize = true; });
    spoiled("card full", [&](World& w) { w.fs.freeSpace = 1 << 20; });
    spoiled("card with a fault", [&](World& w) { w.fs.failAfter = 2'000'000; });
    spoiled("no address any more", [&](World& w) { w.web.internet.clear(); });
    {   // right check sum, but no program
        auto w = world("0.3.7"); const std::string junk(100'000, 'x');
        w->web.internet["https://cdn.example/sums"].data = sumOf(junk) + "  NXDrop.nro\n"; w->web.internet[nro].data = junk;
        w->u->look(); CHECK(till(*w->u) == U::Found); w->u->load(); CHECK(till(*w->u) == U::Failed); CHECK(kept());
    }
    {   // the exchange itself fails: its folder is gone
        auto w = world("0.3.7"); w->u->file = "/switch/Nowhere/NXDrop.nro"; w->u->look(); till(*w->u); CHECK(w->u->load()); CHECK(till(*w->u) == U::Failed); CHECK(text(d + own) == "the old one" && !fs::exists(d + U::kPart));
    }
    {   // called off in the middle, then again
        auto w = world("0.3.7"); w->u->look(); till(*w->u); w->u->takeNews(&v);
        w->web.slow = 4; CHECK(w->u->load()); CHECK(!w->u->load() && !w->u->look());                // one at a time
        while (w->u->view().done < 500'000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        w->u->cancel(); CHECK(till(*w->u) == U::Found); CHECK(!w->u->takeNews(&v)); CHECK(kept());
        w->web.slow = 0; CHECK(w->u->load()); CHECK(till(*w->u) == U::Ready); CHECK(text(d + own) == fresh);
    }
    {   // closed in the middle
        auto w = world("0.3.7"); w->u->look(); till(*w->u); w->web.slow = 4; w->u->load(); std::this_thread::sleep_for(std::chrono::milliseconds(60)); w->u.reset(); CHECK(kept());
    }
    {   // by itself: once a day, quiet when there is nothing new, and it clears away what was left over
        auto w = world("0.3.7"); s64 day = 20819; w->u->today = [&] { return day; };
        std::ofstream(d + "/switch/NXDrop/update.part") << "half"; std::ofstream(d + "/switch/NXDrop/update.old") << "old";
        auto quiet = [&] { w->u->byItself(true); for (int i = 0; i < 400 && !w->u->takeNews(&v); i++) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); if (i == 399) return false; } return true; };
        CHECK(quiet() && v.state == U::Found); CHECK(kept()); SAME(dayOf(), std::string("20819"));
        const int asked = w->web.asked; CHECK(!quiet()); SAME(int(w->web.asked), asked);           // the same day
        day++; CHECK(quiet()); CHECK(w->web.asked == asked + 1);
        day = 3; CHECK(quiet());                                                                    // a clock that was set back
        w->u = std::make_unique<Updater>(w->fs, w->web, "0.3.8"); w->u->file = own; w->u->today = [] { return s64(9); }; CHECK(!quiet()); SAME(dayOf(), std::string("9"));
        w->u->today = [] { return s64(10); }; w->web.internet.clear(); CHECK(!quiet()); SAME(dayOf(), std::string("9"));      // no answer: the next start asks again
    }
    {   // Wi-Fi comes later, or not at all
        auto w = world("0.3.7"); w->web.ip = 0; w->u->byItself(true); std::this_thread::sleep_for(std::chrono::milliseconds(100)); CHECK(!w->web.asked); w->web.ip = 1;
        bool came = false; for (int i = 0; i < 300 && !came; i++) { came = w->u->takeNews(&v); std::this_thread::sleep_for(std::chrono::milliseconds(10)); } CHECK(came && v.state == U::Found);
        auto n = world("0.3.7"); n->web.ip = 0; n->u->patience = 0.1; n->u->byItself(true); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); CHECK(!n->web.asked && !n->u->takeNews(&v) && n->u->look());
        auto c = world("0.3.7"); c->web.ip = 0; c->u->byItself(true); const double t = nowSeconds(); c->u.reset(); CHECK(nowSeconds() - t < 1.2);
    }
    // ---- the version before ----
    const std::string dir = d + U::kVersions;
    auto names = [&] { std::string r; std::vector<std::string> l; if (fs::exists(dir)) for (auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".nro") l.push_back(e.path().stem()); for (auto& e : fs::directory_iterator(d + "/switch/NXDrop")) if (e.path().extension() == ".copy") l.push_back("(" + e.path().stem().string() + ")"); std::sort(l.begin(), l.end()); for (auto& x : l) r += x + ";"; return r; };
    // A version is put there by hand or by an update, and opened.
    auto open = [&](const std::string& version, const std::string& at, bool look = false) {
        auto w = std::unique_ptr<World>(new World{HostFs(d), {}, {}});
        w->web.internet[page + "latest/download/SHA256SUMS.txt"] = {page + "download/v0.3.8/SHA256SUMS.txt", ""};
        w->web.internet[page + "download/v0.3.8/SHA256SUMS.txt"] = {"", sumOf(fresh) + "  NXDrop.nro\n"};
        w->web.internet[page + "download/v0.3.8/NXDrop.nro"] = {"", fresh};
        w->u = std::make_unique<Updater>(w->fs, w->web, version); w->u->file = at; w->u->byItself(look);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        return w;
    };
    auto lay = [&](const std::string& p, const std::string& s) { fs::remove(d + p); std::ofstream(d + p, std::ios::binary) << s; };
    auto backTo = [&](Updater& u) { CHECK(u.back()); return till(u); };
    const std::string v1 = make(3'000'000, 'a'), v2 = make(3'100'000, 'b'), v3 = make(3'100'000, 'c');
    fs::remove_all(d); fs::create_directories(d + "/switch/NXDrop");
    {
        lay(own, v1);
        { auto w = open("0.3.5", own); SAME(names(), std::string("(NXDrop 0.3.5);")); CHECK(!fs::exists(dir)); SAME(w->u->view().older, std::string()); CHECK(!w->u->back()); }
        { auto w = open("0.3.5", own); SAME(names(), std::string("(NXDrop 0.3.5);")); }
        lay(own, v2);                                                            // copied over by hand
        { auto w = open("0.3.6", own); SAME(names(), std::string("NXDrop 0.3.5;NXDrop 0.3.6;")); SAME(w->u->view().older, std::string("0.3.5")); CHECK(text(dir + "/NXDrop 0.3.6.nro") == v2 && text(dir + "/NXDrop 0.3.5.nro") == v1); }
        { auto w = open("0.3.6", own, true); CHECK(w->u->takeNews(&v) && v.state == U::Found && v.older == "0.3.5"); CHECK(w->u->load()); CHECK(till(*w->u) == U::Ready && text(d + own) == fresh); SAME(names(), std::string("NXDrop 0.3.5;NXDrop 0.3.6;")); }
        { auto w = open("0.3.8", own); SAME(names(), std::string("NXDrop 0.3.6;NXDrop 0.3.8;")); SAME(w->u->view().older, std::string("0.3.6"));       // the one before the one before is gone
          CHECK(backTo(*w->u) == U::Ready); CHECK(w->u->takeNews(&v) && v.back && v.older == "0.3.6"); CHECK(text(d + own) == v2); SAME(names(), std::string("NXDrop 0.3.6;NXDrop 0.3.8;")); CHECK(!fs::exists(d + U::kPart) && !fs::exists(d + U::kOld)); }
        // back on the older one: it doesn't ask every day about the one that was left, but shows it if asked
        fs::remove(d + U::kNotes); std::ofstream(d + U::kNotes) << "day=1\nskip=\ncurrent=0.3.8\nfile=" << own << "\n";
        { auto w = open("0.3.6", own, true); CHECK(w->web.asked == 1 && !w->u->takeNews(&v)); SAME(w->u->view().older, std::string("0.3.8")); CHECK(w->u->look()); CHECK(till(*w->u) == U::Found); }
        { auto w = open("0.3.6", own); CHECK(text(d + U::kNotes).find("skip=0.3.8\n") != std::string::npos); CHECK(backTo(*w->u) == U::Ready); CHECK(text(d + own) == fresh); }       // and forward again
        { auto w = open("0.3.8", own); CHECK(text(d + U::kNotes).find("skip=\n") != std::string::npos); SAME(w->u->view().older, std::string("0.3.6")); }
        // the new one doesn't open: the kept copy is opened from the Homebrew Menu
        const std::string copy = std::string(U::kVersions) + "/NXDrop 0.3.6.nro";
        { auto w = open("0.3.6", copy, true); CHECK(w->u->takeNews(&v) && v.state == U::Kept && v.older == "0.3.6"); SAME(w->u->home(), own); CHECK(!w->web.asked); CHECK(text(d + own) == fresh);
          CHECK(backTo(*w->u) == U::Ready); CHECK(text(d + own) == v2 && text(d + copy) == v2); SAME(names(), std::string("NXDrop 0.3.6;NXDrop 0.3.8;")); }
        { auto w = open("0.3.6", own); CHECK(!w->u->takeNews(&v)); }
        { auto w = open("0.3.6", copy); CHECK(!w->u->takeNews(&v)); }            // the same one is in place: nothing to ask
        fs::remove(d + own);                                                     // the power went in the worst moment
        { auto w = open("0.3.6", copy); CHECK(w->u->takeNews(&v) && v.state == U::Kept); CHECK(backTo(*w->u) == U::Ready); CHECK(text(d + own) == v2); }
        lay(own, v3);                                                            // another build with the same number and size
        { auto w = open("0.3.6", own); CHECK(text(dir + "/NXDrop 0.3.6.nro") == v3); }
    }
    {   // faults: nothing may be lost
        auto w = open("0.3.6", own); SAME(w->u->view().older, std::string("0.3.8"));
        w->fs.failAfter = 1'000'000; CHECK(backTo(*w->u) == U::Failed); CHECK(text(d + own) == v3); w->fs.failAfter = ~0ull;
        w->fs.freeSpace = 1 << 20; CHECK(backTo(*w->u) == U::Failed); CHECK(text(d + own) == v3); w->fs.freeSpace = 1ull << 40;
        lay(std::string(U::kVersions) + "/NXDrop 0.3.8.nro", "no program"); CHECK(backTo(*w->u) == U::Failed); CHECK(text(d + own) == v3);
        fs::remove(dir + "/NXDrop 0.3.8.nro"); CHECK(backTo(*w->u) == U::Failed); CHECK(text(d + own) == v3);
        CHECK(!fs::exists(d + U::kPart) && !fs::exists(d + U::kOld));
    }
    {   // no room for a copy at the start: the update keeps the old file itself
        fs::remove_all(d); fs::create_directories(d + "/switch/NXDrop"); lay(own, v1);
        auto w = open("0.3.5", own); fs::remove(d + "/switch/NXDrop/NXDrop 0.3.5.copy"); w->u->look(); till(*w->u); CHECK(w->u->load()); CHECK(till(*w->u) == U::Ready); CHECK(text(d + own) == fresh && text(dir + "/NXDrop 0.3.5.nro") == v1);
    }
    {   // one of the two was deleted by hand: the other one doesn't stay alone in the folder, where it would look like a second NXDrop
        fs::remove_all(d); fs::create_directories(d + "/switch/NXDrop"); lay(own, v1); open("0.3.5", own); lay(own, v2); open("0.3.6", own); SAME(names(), std::string("NXDrop 0.3.5;NXDrop 0.3.6;"));
        fs::remove(dir + "/NXDrop 0.3.5.nro"); auto w = open("0.3.6", own); SAME(names(), std::string("(NXDrop 0.3.6);")); SAME(w->u->view().older, std::string());
    }
    for (const char* junk : {"", "current=9.9.9", "current=../../x\nfile=relative\nskip=zz\nday", "=\n=\n\n===", "file=/switch/other.txt\n"}) {      // notes that somebody has changed
        fs::remove_all(d); fs::create_directories(dir); fs::create_directories(d + "/switch/NXDrop"); lay(own, v1); std::ofstream(d + U::kNotes) << junk; std::ofstream(dir + "/NXDrop x.nro") << "strange"; std::ofstream(dir + "/mine.txt") << "strange";
        auto w = open("0.3.5", own); SAME(w->u->view().older, std::string()); CHECK(fs::exists(d + "/switch/NXDrop/NXDrop 0.3.5.copy") && fs::exists(dir + "/NXDrop x.nro") && fs::exists(dir + "/mine.txt"));
    }
    { fs::remove_all(d); fs::create_directories(d + "/switch/NXDrop"); auto w = open("0.3.5", "", true); CHECK(names().empty() && w->u->takeNews(&v) && v.state == U::Found && !w->u->load() && !w->u->back()); }       // not opened from the card
    { Settings a; HostFs f(d); a.updates = false; CHECK(a.save(f) == Err::Ok); Settings b; b.load(f); CHECK(!b.updates); CHECK(Settings().updates); }
}

int main(int argc, char** argv) {
    struct T { const char* name; std::function<void()> f; };
    const T all[] = {{"texts and check sums", texts}, {"languages", tongues}, {"basics", basics}, {"sizes, USB 2", [] { sizes(512, false); }}, {"sizes, USB 3, header apart", [] { sizes(1024, true); }},
                     {"names, rename, move, delete", names}, {"protected folders", protection}, {"full card, faults, cancel, cable out", trouble}, {"nonsense from the PC", nonsense},
                     {"changes on the console", events}, {"checking copied files", checking}, {"copying on the card", copying}, {"FAT32 and large files", fat32},
                     {"installing", installing}, {"NSP, NSZ, XCI, XCZ", kinds}, {"game cards with several titles, little room", cards}, {"bad title files", badNsp}, {"NSP on the card", onCard}, {"a file over 4 GB", hugeFile},
                     {"only the SD card is deleted from", onlyTheCard}, {"saves over the cable", savesOverUsb}, {"made files", madeFiles}, {"bad surroundings", badSurroundings}, {"chaos", chaos}, {"updates", updates},
                     {"through the console's own USB code: port, sleep, cable in and out", [] { g_real = true; portItself(); }}, {"  the console slept", consoleSlept}, {"  basics", basics}, {"  sizes, USB 2", [] { sizes(512, false); }}, {"  sizes, USB 3, header apart", [] { sizes(1024, true); }},
                     {"  names", names}, {"  faults, cancel, cable out", trouble}, {"  nonsense", nonsense}, {"  changes on the console", events}, {"  installing", installing}, {"  bad title files", badNsp}, {"  a file over 4 GB", hugeFile}};
    for (const T& t : all) {
        if (argc > 1 && !strstr(t.name, argv[1])) continue;
        const int before = g_bad, n = g_checks;
        const double t0 = nowSeconds();
        std::cout << t.name << "\n" << std::flush;
        t.f();
        printf("  %s, %d checks, %.1f s\n", g_bad == before ? "good" : "FAULTS", g_checks - n, nowSeconds() - t0);
        fflush(stdout);
        if (g_bad != before && argc > 2) for (auto& l : takeLog()) std::cout << "    " << l << "\n"; else takeLog();
    }
    printf("%d checks, %d wrong\n", g_checks, g_bad);
    return g_bad || !g_checks;
}
