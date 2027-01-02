// USB drives: folders on this PC stand in for them. Copying in both directions, pulling a drive out in the middle, full drives,
// FAT32, drives that can only be read, installing from a drive, backups onto one, the page in the browser.
// SPDX-License-Identifier: GPL-2.0-only
#include "app/core.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "fake_saves.hpp"
#include "fake_target.hpp"
#include "platform/host/host.hpp"
#include <arpa/inet.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/mount.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace nxd;
namespace fs = std::filesystem;
static int g_checks = 0, g_bad = 0;
#define CHECK(x) do { g_checks++; if (!(x)) { g_bad++; std::cout << "  WRONG, line " << __LINE__ << ": " #x "\n"; } } while (0)
#define SAME(a, b) do { g_checks++; if (!((a) == (b))) { g_bad++; std::cout << "  WRONG, line " << __LINE__ << ": " #a " is " << (a) << ", not " << (b) << "\n"; } } while (0)
static std::string name(Err e) { return errText(e); }

static std::string noise(size_t n, u32 seed) { std::string s(n, 0); u32 x = seed * 2654435761u + 1; for (char& c : s) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; c = char(x); } return s; }
static void put(const std::string& p, const std::string& s) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p, std::ios::binary) << s; }
static std::string get(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static size_t files(const std::string& d) { size_t n = 0; if (fs::exists(d)) for (auto& x : fs::recursive_directory_iterator(d)) n += x.is_regular_file(); return n; }

struct World {
    std::string dir = "/tmp/nxd-drives", sd = dir + "/sd", a = dir + "/a", b = dir + "/b";
    HostFs hfs{sd};
    FakeConsole home;
    FakeSaves sys;
    HostWeb web;
    std::unique_ptr<Core> c;
    World() {
        fs::remove_all(dir);
        for (auto& d : {sd, a, b}) fs::create_directories(d);
        c = std::make_unique<Core>(hfs, [this](bool, std::unique_ptr<Target>& t, std::string*) { t = std::make_unique<FakeTarget>(home); return Err::Ok; }, sys, [](bool, std::string* why) { *why = "no network"; return std::unique_ptr<Nearby>(); }, web, [this](std::unique_ptr<Shelf>& x, std::string*) { x = std::make_unique<FakeShelf>(home); return Err::Ok; });
        c->web.ports = {u16(20000 + getpid() % 20000)};
        c->web.findable = false;
        c->checker.wait = 0.01;
    }
    ~World() { c.reset(); fs::remove_all(dir); }
    void plug(const std::string& key, const std::string& root, const std::string& label = "SanDisk Ultra", bool fat = false, bool ro = false) {
        Volume v;
        v.key = key; v.disk = key; v.name = label; v.format = fat ? "FAT32" : "exFAT"; v.readOnly = ro;
        v.fs = std::make_shared<PosixFs>(root, fat, ro);
        c->volumes.plug(std::move(v));
    }
    std::string job(FileJobs::Kind k, std::vector<std::string> from, const std::string& to, std::function<void()> meanwhile = {}) {
        CHECK(c->jobs->start(k, std::move(from), to));
        if (meanwhile) meanwhile();
        while (c->jobs->view().running) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return c->jobs->takeError();
    }
    template <class F> bool till(F f, int ms = 8000) { for (int i = 0; i < ms; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return false; }
};

static void paths() {
    World w;
    auto& v = w.c->volumes;
    SAME(Volumes::slotOf("/usb1:"), 1); SAME(Volumes::slotOf("/usb4:/x/y"), 4);
    for (const char* p : {"/", "", "/usb1", "/usb0:/x", "/usb5:/x", "/usb1:x", "/USB1:/x", "/a/usb1:/x", "usb1:/"}) SAME(Volumes::slotOf(p), 0);
    SAME(parentPath("/usb1:/x"), std::string("/usb1:")); SAME(parentPath("/usb1:"), std::string("/"));
    std::vector<Entry> l;
    CHECK(v.list("/usb1:", l) == Err::Gone && !v.find("/usb1:", nullptr));
    w.plug("k1", w.a);
    w.plug("k2", w.b);
    put(w.a + "/one.txt", "1");
    CHECK(v.all().size() == 2 && v.all()[1].slot == 2);
    SAME(v.all()[1].name, std::string("SanDisk Ultra 2"));                  // two alike can be told apart
    CHECK(v.list("/usb1:", l) == Err::Ok && l.size() == 1);
    CHECK(v.list("/usb2:", l) == Err::Ok && l.empty());
    Entry e;
    CHECK(v.stat("/usb1:", e) == Err::Ok && e.dir);
    CHECK(v.stat("/usb1:/one.txt", e) == Err::Ok && !e.dir && e.size == 1);
    CHECK(v.date("/usb1:/one.txt").size() == 15);
    // the drive itself stays, whatever is asked for
    CHECK(v.removeTree("/usb1:") == Err::Protected && v.rename("/usb1:", "/usb1:/x", true) == Err::Protected && v.mkdir("/usb1:") == Err::Exists);
    CHECK(w.c->sd.remove("/usb1:") != Err::Ok && w.c->sd.rename("/usb1:", "/x") != Err::Ok && fs::exists(w.a + "/one.txt"));
    CHECK(v.rename("/usb1:/one.txt", "/one.txt", false) == Err::Unsupported && v.rename("/usb1:/one.txt", "/usb2:/one.txt", false) == Err::Unsupported);
    // nobody can make one up on the SD card
    CHECK(w.c->sd.mkdir("/usb3:") == Err::BadName && w.c->sd.mkdir("/usb1:/a:b") == Err::BadName);
    // no folder is protected on a drive
    put(w.a + "/switch/x", "1"); put(w.a + "/Nintendo/y", "1");
    CHECK(w.c->sd.remove("/usb1:/switch") == Err::Ok && w.c->sd.remove("/usb1:/Nintendo") == Err::Ok && !fs::exists(w.a + "/Nintendo"));
    CHECK(w.c->sd.mkdir("/usb1:/New") == Err::Ok && w.c->sd.rename("/usb1:/New", "/usb1:/new") == Err::Ok && fs::exists(w.a + "/new"));
    CHECK(w.c->sd.rename("/usb1:/one.txt", "/usb1:/new/two.txt") == Err::Ok && get(w.a + "/new/two.txt") == "1");
    put(w.a + "/one.txt", "x");
    CHECK(v.rename("/usb1:/one.txt", "/usb1:/new/two.txt", false) == Err::Exists && get(w.a + "/new/two.txt") == "1");    // never replaced in silence
    // the first place is free again, and the other drive keeps its own
    v.unplug("k1");
    CHECK(v.all().size() == 1 && v.all()[0].slot == 2 && v.list("/usb1:", l) == Err::Gone);
    w.plug("k3", w.a, "");
    SAME(v.all()[0].name, std::string("USB Drive")); SAME(v.all()[0].slot, 1);
    for (int i = 0; i < 6; i++) w.plug("many" + std::to_string(i), w.b, "Part");
    SAME(v.all().size(), size_t(Volumes::kMost));
    Volumes::News n;
    int came = 0, went = 0;
    while (v.takeNews(&n)) n.came ? came++ : went++;
    CHECK(came == 5 && went == 1);
    v.unplug("nobody");
}

static void copying() {
    for (const bool check : {true, false}) {
        World w;
        w.plug("k1", w.a); w.plug("k2", w.b, "Other", true);
        w.c->jobs->check = check;
        const std::string big = noise(23'456'789, 1), jp = "ガラスの城とながいなまえのファイル";
        std::string longName;
        for (int i = 0; i < 4; i++) longName += jp;                          // over 200 bytes in few letters
        put(w.sd + "/Stuff/big.bin", big); put(w.sd + "/Stuff/deep/er/empty", ""); put(w.sd + "/Stuff/" + longName + ".txt", "hello");
        auto good = [&](const std::string& d) { return get(d + "/big.bin") == big && get(d + "/" + longName + ".txt") == "hello" && fs::exists(d + "/deep/er/empty") && files(d) == 3; };
        SAME(w.job(FileJobs::Copy, {"/Stuff"}, "/usb1:"), std::string()); CHECK(good(w.a + "/Stuff") && good(w.sd + "/Stuff"));
        CHECK(w.c->sd.mkdir("/usb2:/In") == Err::Ok);
        SAME(w.job(FileJobs::Move, {"/usb1:/Stuff"}, "/usb2:/In"), std::string()); CHECK(good(w.b + "/In/Stuff") && !fs::exists(w.a + "/Stuff"));
        SAME(w.job(FileJobs::Copy, {"/usb2:/In/Stuff"}, "/usb2:/In"), std::string()); CHECK(good(w.b + "/In/Stuff - Copy"));
        SAME(w.job(FileJobs::Move, {"/usb2:/In/Stuff"}, "/usb2:"), std::string()); CHECK(good(w.b + "/Stuff"));
        CHECK(!w.job(FileJobs::Move, {"/usb2:/Stuff"}, "/").empty()); CHECK(good(w.b + "/Stuff") && good(w.sd + "/Stuff"));      // is there already: nothing is lost
        fs::remove_all(w.sd + "/Stuff");
        SAME(w.job(FileJobs::Move, {"/usb2:/Stuff"}, "/"), std::string()); CHECK(good(w.sd + "/Stuff") && !fs::exists(w.b + "/Stuff"));
        SAME(w.job(FileJobs::Delete, {"/usb2:/In"}, ""), std::string()); SAME(files(w.b), size_t(0));
        // stopped halfway: what was there is there, and nothing half
        w.hfs.slowMs = 5;
        CHECK(w.job(FileJobs::Move, {"/Stuff"}, "/usb1:", [&] { w.till([&] { return w.c->jobs->view().done > 4'000'000; }); w.c->jobs->cancel(); }).empty());
        CHECK(good(w.sd + "/Stuff")); SAME(files(w.a), size_t(0));
    }
}

static void pulled() {
    const std::string big = noise(40'000'000, 2);
    // onto the drive, from the drive, moving in both directions: the drive goes in the middle
    for (const int kind : {0, 1, 2, 3}) {
        World w;
        w.plug("k1", w.a);
        const bool from = kind & 1, move = kind & 2;
        put((from ? w.a : w.sd) + "/big.bin", big); put((from ? w.a : w.sd) + "/small.txt", "hello");
        w.hfs.slowMs = 4;
        const std::string why = w.job(move ? FileJobs::Move : FileJobs::Copy, from ? std::vector<std::string>{"/usb1:/big.bin", "/usb1:/small.txt"} : std::vector<std::string>{"/big.bin", "/small.txt"}, from ? "/" : "/usb1:", [&] { CHECK(w.till([&] { return w.c->jobs->view().done > 8'000'000; })); w.c->volumes.unplug("k1"); });
        CHECK(why.find("isn't connected any more") != std::string::npos);
        CHECK(get((from ? w.a : w.sd) + "/big.bin") == big && get((from ? w.a : w.sd) + "/small.txt") == "hello");
        if (from) SAME(files(w.sd), size_t(0));
        else CHECK(!fs::exists(w.a + "/big.bin"));                           // only a file with another name can be left over
        // it comes back: what was left over doesn't show, and goes with the next copy
        w.hfs.slowMs = 0;
        w.plug("k1", w.a);
        std::vector<Entry> l;
        CHECK(w.c->sd.list("/usb1:", l) == Err::Ok && l.size() == (from ? 2u : 0u));
        if (!from) { SAME(w.job(FileJobs::Copy, {"/big.bin"}, "/usb1:"), std::string()); SAME(files(w.a), size_t(1)); CHECK(get(w.a + "/big.bin") == big); }
        SAME(int(w.c->volumes.all()[0].fs->life->open), 0);
    }
    // a file that is still open when the drive goes: every call says so, and nothing else happens
    World w;
    w.plug("k1", w.a);
    put(w.a + "/x", "hello");
    std::unique_ptr<RawFile> f;
    CHECK(w.c->volumes.open("/usb1:/x", true, f) == Err::Ok);
    const auto life = w.c->volumes.all()[0].fs->life;
    SAME(int(life->open), 1);
    w.c->volumes.unplug("k1");
    char b[8];
    size_t got = 5;
    SAME(name(f->read(0, b, 5, &got)), name(Err::Gone)); SAME(got, size_t(0));
    CHECK(f->write(0, "abc", 3) == Err::Gone && f->flush() == Err::Gone && f->size() == 5);
    f.reset();
    SAME(int(life->open), 0); SAME(get(w.a + "/x"), std::string("hello"));
}

static void limits() {
    World w;
    w.plug("fat", w.a, "Old", true);
    w.plug("ro", w.b, "Locked", false, true);
    put(w.b + "/x.txt", "hello");
    // FAT32: said at once, not after 4 GB
    { std::ofstream f(w.sd + "/huge.nsp"); f.seekp(0xFFFFFFFFll); f << 'x'; }
    { std::ofstream f(w.sd + "/just.bin"); }
    SAME(fs::file_size(w.sd + "/huge.nsp"), size_t(0x100000000ull));
    CHECK(w.job(FileJobs::Copy, {"/huge.nsp"}, "/usb1:").find("FAT32") != std::string::npos); SAME(files(w.a), size_t(0));
    CHECK(w.c->volumes.largest("/usb1:/x") == 0xFFFFFFFFull && w.c->volumes.largest("/x") == ~0ull && w.c->volumes.largest("/usb2:/x") == ~0ull);
    fs::remove(w.sd + "/huge.nsp");
    // only for reading
    const std::string ro = errText(Err::ReadOnly);
    CHECK(w.job(FileJobs::Copy, {"/just.bin"}, "/usb2:").find(ro) != std::string::npos);
    CHECK(w.job(FileJobs::Delete, {"/usb2:/x.txt"}, "").find(ro) != std::string::npos);
    CHECK(w.job(FileJobs::Move, {"/usb2:/x.txt"}, "/").find(ro) != std::string::npos);
    CHECK(w.c->sd.mkdir("/usb2:/n") == Err::ReadOnly && w.c->sd.rename("/usb2:/x.txt", "/usb2:/y.txt") == Err::ReadOnly && get(w.b + "/x.txt") == "hello");
    // full: known before, and found out on the way
    if (!geteuid() && !mount("tmpfs", w.a.c_str(), "tmpfs", 0, "size=6m")) {
        put(w.sd + "/big.bin", noise(20'000'000, 3)); put(w.sd + "/fits.bin", noise(3'000'000, 4));
        const std::string why = w.job(FileJobs::Copy, {"/fits.bin", "/big.bin"}, "/usb1:");
        CHECK(why.starts_with("Needs ") && why.find(" free") != std::string::npos); SAME(files(w.a), size_t(0));
        std::unique_ptr<Sink> s;
        CHECK(w.c->sd.create("/usb1:/stream", 0, false, s) == Err::Ok);      // size not known: nothing can be said before
        const std::string piece = noise(1'000'000, 5);
        Err e = Err::Ok;
        int n = 0;
        for (; e == Err::Ok && n < 30; n++) e = s->write(piece.data(), piece.size());
        SAME(name(e), name(Err::Full)); CHECK(n < 8);
        s.reset();
        SAME(files(w.a), size_t(0));
        umount(w.a.c_str());
    } else std::cout << "  (no full drive: needs root)\n";
}

static void installing() {
    World w;
    w.plug("k1", w.a);
    NspMaker m;
    const auto d = m.make();
    put(w.a + "/Games/Test.nsp", std::string(d.begin(), d.end()));
    Question q;
    size_t n = 0;
    auto ask = [&] { q = {}; w.c->installer.askAboutFile("/usb1:/Games/Test.nsp"); return w.till([&] { return w.c->installer.question(&q, &n); }, 3000); };
    auto wait = [&] { return w.till([&] { return !w.c->installer.working(); }); };
    CHECK(ask() && q.onDrive && !q.onCard && q.info.name == "Test Title");
    w.c->installer.answer(q.id, Answer::No, false);
    CHECK(wait() && w.home.installed.empty());
    CHECK(ask());
    w.c->installer.answer(q.id, Answer::InstallAndDelete, false);            // can't be chosen there. And if: the file stays
    CHECK(wait() && w.till([&] { return !w.home.installed.empty(); })); CHECK(wait());
    CHECK(get(w.a + "/Games/Test.nsp").size() == d.size()); SAME(files(w.sd), size_t(0));       // nothing in between on the SD card
    // what arrives on a drive raises no question: it is being put away there
    std::unique_ptr<Sink> s;
    CHECK(w.c->sd.create("/usb1:/Other.nsp", d.size(), true, s) == Err::Ok && s->write(d.data(), d.size()) == Err::Ok && s->finish() == Err::Ok);
    s->ended(0); s.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!w.c->installer.open());
    // pulled out while the question is there
    CHECK(ask());
    w.c->volumes.unplug("k1");
    w.c->installer.answer(q.id, Answer::Install, false);
    CHECK(w.till([&] { const auto v = w.c->hub.view(5); return !v.recent.empty() && v.recent[0].state == JobState::Failed; }));
    SAME(w.c->hub.view(5).recent[0].note, std::string(errText(Err::Gone)));
}

static void backups() {
    World w;
    w.plug("k1", w.a); w.plug("k2", w.b, "Old", true);
    // games
    { NspMaker m; m.real = true; const auto f = m.make(); NspSink s(std::make_unique<FakeTarget>(w.home), f.size()); CHECK(s.write(f.data(), f.size()) == Err::Ok && s.finish() == Err::Ok && s.install() == Err::Ok); }
    auto till = [&] { Packer::View v; w.till([&] { v = w.c->packer.view(); return v.step == Packer::Done || v.step == Packer::Failed; }); return v; };
    auto pack = [&](const std::string& place) { w.c->packer.reload(); w.till([&] { return !w.c->packer.loading(); }); w.c->packer.look(w.c->packer.games().at(0).id); w.till([&] { return w.c->packer.view().step == Packer::Choose; }); Wanted x; x.place = place; CHECK(w.c->packer.start(x)); };
    for (const std::string place : {"", "/usb1:", "/usb2:"}) {
        pack(place);
        const auto v = till();
        SAME(int(v.step), int(Packer::Done)); CHECK(v.path.starts_with(place + (place.empty() ? "/switch/NXDrop/Games/" : "/NXDrop/Games/")));
        w.c->packer.close();
    }
    CHECK(files(w.a) == 1 && files(w.b) == 1 && files(w.sd) == 1);
    CHECK(w.c->packer.largest("/usb2:") == 0xFFFFFFFFull && w.c->packer.largest("") == ~0ull && w.c->packer.largest("/usb1:") == ~0ull);
    w.c->volumes.unplug("k2");
    pack("/usb2:");
    { const auto v = till(); SAME(int(v.step), int(Packer::Failed)); SAME(v.note, std::string(errText(Err::Gone))); w.c->packer.close(); }

    // saves
    const SaveKey k{0x0100500000000000, {1, 2}}, z{0x0100500000010000, {1, 2}};
    w.sys.make(k.app, "Hazelfield", k.user, 1, 5, 200000);
    w.sys.make(z.app, "Island Days", z.user, 2, 3, 100000);
    const FakeSave first = w.sys.all[k];
    auto& s = w.c->saves;
    auto ended = [&] { CHECK(w.till([&] { return s.view().ended; })); const auto v = s.view(); s.forget(); return v; };
    CHECK(s.startBackup({k, z}, "/usb1:")); { const auto v = ended(); CHECK(v.results.size() == 2 && v.results[0].ok && v.results[1].ok); }
    CHECK(s.startBackup({k})); ended();
    SAME(s.backups(k).size(), size_t(2)); SAME(s.backups().size(), size_t(3));
    size_t there = 0;
    for (const Backup& b : s.backups()) there += b.path.starts_with("/usb1:/NXDrop/Saves/");
    SAME(there, size_t(2));
    // put back from the drive; the copy from before goes to the SD card
    CHECK(w.till([&] { return !s.loading(); }));
    w.sys.all[k].files.begin()->second.assign(77, 9);
    Backup from;
    for (const Backup& b : s.backups(k)) if (Volumes::slotOf(b.path)) from = b;
    const size_t before = files(w.a);
    CHECK(s.startRestore({{from.path, k, false}})); { const auto v = ended(); CHECK(v.results.size() == 1 && v.results[0].ok); }
    CHECK(w.sys.all[k] == first && files(w.a) == before);
    // pulled out: its backups are gone from the list, those on the card stay. It comes back: they are there again
    w.c->volumes.unplug("k1");
    s.reload(); CHECK(w.till([&] { return !s.loading(); }));
    for (const Backup& b : s.backups()) CHECK(!Volumes::slotOf(b.path));
    CHECK(s.startBackup({k, z}, "/usb1:")); { const auto v = ended(); CHECK(v.results.size() == 1 && !v.results[0].ok); }          // one message, not one per game
    CHECK(s.startRestore({{from.path, k, false}})); { const auto v = ended(); CHECK(v.results.size() == 1 && !v.results[0].ok); }
    CHECK(w.sys.all[k] == first);
    w.plug("k1", w.a);
    s.reload(); CHECK(w.till([&] { return !s.loading(); }));
    there = 0;
    for (const Backup& b : s.backups()) there += Volumes::slotOf(b.path) == 1;
    SAME(there, size_t(2));
    CHECK(s.removeBackup(from.path) == Err::Ok && files(w.a) == before - 1);
    SAME(w.sys.misuse, 0);
}

static std::string http(u16 port, const std::string& what, const std::string& head = {}, const std::string& body = {}) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(0x7F000001); a.sin_port = htons(port);
    std::string r;
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        const std::string q = what + " HTTP/1.1\r\nHost: 127.0.0.1\r\nX-NXDrop: 1\r\nConnection: close\r\nUser-Agent: Test\r\n" + head + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        for (size_t at = 0; at < q.size();) { const ssize_t n = send(fd, q.data() + at, q.size() - at, MSG_NOSIGNAL); if (n <= 0) break; at += size_t(n); }
        char b[4096];
        for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0;) r.append(b, size_t(n));
    }
    close(fd);
    return r;
}
static void browser() {
    World w;
    w.c->web.start();
    CHECK(w.till([&] { return w.c->web.view().state == WebServer::On; }));
    const u16 port = w.c->web.ports[0];
    const std::string code = w.c->web.view().code, key = code.find("k=") == std::string::npos ? code : code.substr(code.find("k=") + 2);
    const std::string in = http(port, "POST /api/enter?k=" + key);
    const size_t at = in.find("Set-Cookie: ");
    CHECK(at != std::string::npos);
    if (in.find("\"in\":true") == std::string::npos) std::cout << code << "\n" << in << "\n";
    const std::string me = "Cookie: " + in.substr(at + 12, in.find(';', at) - at - 12) + "\r\n";
    auto ok = [](const std::string& r) { return r.starts_with("HTTP/1.1 200"); };
    CHECK(http(port, "GET /api/state", me).find("\"drives\":\"1110000\"") != std::string::npos);
    CHECK(http(port, "GET /api/list?d=3&p=/", me).starts_with("HTTP/1.1 404"));
    w.plug("k1", w.a);
    CHECK(http(port, "GET /api/state", me).find("\"drives\":\"1111000\"") != std::string::npos);
    CHECK(http(port, "GET /api/drives", me).find("SanDisk Ultra") != std::string::npos);
    const std::string data = noise(6'000'000, 7);
    CHECK(ok(http(port, "POST /api/folder?d=3&p=/Music", me)));
    CHECK(ok(http(port, "PUT /api/file?d=3&p=/Music/a.bin", me, data))); CHECK(get(w.a + "/Music/a.bin") == data);
    const std::string back = http(port, "GET /api/file?d=3&p=/Music/a.bin", me);
    CHECK(ok(back) && back.ends_with(data));
    CHECK(http(port, "GET /api/list?d=3&p=/Music", me).find("a.bin") != std::string::npos);
    CHECK(ok(http(port, "POST /api/rename?d=3&p=/Music/a.bin&to=/Music/b.bin", me)) && fs::exists(w.a + "/Music/b.bin"));
    CHECK(ok(http(port, "POST /api/zip?d=3&p=/", me, "Music")));
    CHECK(!ok(http(port, "POST /api/delete?d=3&p=/Music", me)) && ok(http(port, "POST /api/delete?d=3&p=/Music&holds=1", me))); SAME(files(w.a), size_t(0));
    for (const char* bad : {"/api/list?d=0&p=/usb1:", "/api/list?d=0&p=/usb1:/Music", "/api/list?d=3&p=/../sd", "/api/list?d=7&p=/", "/api/list?d=3&p=/usb1:"}) CHECK(http(port, std::string("GET ") + bad, me).starts_with("HTTP/1.1 400"));
    w.c->volumes.unplug("k1");
    CHECK(http(port, "PUT /api/file?d=3&p=/late.bin", me, "x").starts_with("HTTP/1.1 404")); SAME(files(w.a), size_t(0));
}

// Plugged in and out all the time while everything works with it.
static void restless() {
    World w;
    const std::string big = noise(3'000'000, 9);
    put(w.sd + "/big.bin", big); put(w.a + "/theirs.bin", big);
    std::atomic<bool> stop{false};
    std::thread hand([&] { for (int i = 0; !stop; i++) { w.plug("k" + std::to_string(i), w.a); std::this_thread::sleep_for(std::chrono::milliseconds(3 + i * 7 % 23)); w.c->volumes.unplug("k" + std::to_string(i)); if (i % 3) std::this_thread::sleep_for(std::chrono::milliseconds(2)); } });
    std::thread other([&] { while (!stop) { w.c->saves.reload(); w.c->volumes.measure(); w.c->measureNow(); std::vector<Entry> l; w.c->sd.list("/usb1:", l); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
    for (int i = 0; i < 120; i++) {
        w.job(i % 2 ? FileJobs::Copy : FileJobs::Move, {i % 2 ? "/usb1:/theirs.bin" : "/big.bin"}, i % 2 ? "/" : "/usb1:");
        const bool here = fs::exists(w.sd + "/big.bin"), there = fs::exists(w.a + "/big.bin");
        CHECK(here || there);                                                // wherever it is: it is whole
        CHECK(get((here ? w.sd : w.a) + "/big.bin") == big && get(w.a + "/theirs.bin") == big);
        if (fs::exists(w.sd + "/theirs.bin")) { CHECK(get(w.sd + "/theirs.bin") == big); fs::remove(w.sd + "/theirs.bin"); }
        if (!here) put(w.sd + "/big.bin", big);
        fs::remove(w.a + "/big.bin");
    }
    stop = true;
    hand.join();
    other.join();
}

int main(int argc, char** argv) {
    struct T { const char* name; void (*f)(); };
    for (const T& t : {T{"paths and places", paths}, {"copying and moving between drives", copying}, {"pulled out in the middle", pulled}, {"FAT32, full, only for reading", limits}, {"installing from a drive", installing}, {"backups on a drive", backups}, {"the page in the browser", browser}, {"plugged in and out all the time", restless}}) {
        if (argc > 1 && !strstr(t.name, argv[1])) continue;
        const int n = g_checks, b = g_bad;
        std::cout << t.name << "\n" << std::flush;
        t.f();
        printf("  %s, %d checks\n", g_bad == b ? "good" : "FAULTS", g_checks - n);
        fflush(stdout);
        if (g_bad != b && argc > 2) for (auto& l : takeLog()) std::cout << "    " << l << "\n"; else takeLog();
    }
    printf("USB drives: %d checks, %d wrong\n", g_checks, g_bad);
    return g_bad != 0;
}
