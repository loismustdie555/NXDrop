#include <unistd.h>
#include <sys/socket.h>
// Draws NXDrop's screens on this PC and saves them as pictures: shots OUTPUT_FOLDER [height]
#include "app/screens.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "fake_saves.hpp"
#include "fake_target.hpp"
#include "platform/host/host.hpp"
#include <SDL2/SDL_image.h>
#include <arpa/inet.h>
#include <random>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace nxd;
namespace fs = std::filesystem;

static bool g_dark = false;
static std::string g_typed = "My New Folder";
namespace nxd::plat {
Status status() { return {76, false, "9:45 PM"}; }
bool darkTheme() { return g_dark; }
static std::atomic<u32> g_gameCard{0};
u32 gameCard() { return g_gameCard; }
bool docked() { return false; }
std::string systemVersion() { return "22.1.0"; }
bool keyboard(const std::string&, const std::string&, std::string* o) { *o = g_typed; return true; }
static std::string g_own = "/switch/NXDrop.nro";
std::string ownFile() { return g_own; }
bool startProgram(const std::string&) { return true; }
void stayAwake(bool) {}
static std::vector<u8> file(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
// In the order of the console: the normal one, simplified Chinese twice, traditional, Korean.
std::vector<std::vector<u8>> systemFonts() {
    std::vector<std::vector<u8>> r{file("../romfs/font.ttf")};
    const bool ja = language() == "ja";
    for (const char* n : {ja ? "jp" : "sc", ja ? "jp" : "sc", "tc", "kr", ja ? "sc" : "jp"}) { auto d = file(std::string("build/fonts/") + n + ".otf"); if (d.empty()) return {}; r.push_back(std::move(d)); }
    return r;
}
std::string systemLanguage() { return "en-US"; }
std::vector<u8> asset(const std::string& n) { return file("../romfs/" + n); }
Input input() { return {}; }
}
using namespace nxd::plat;

static bool g_otherGame = false;
// A console that was opened with another game, where that matters.
struct Stranger : Nearby {
    Err host(const Beacon&, std::string*) override { return Err::Ok; }
    Err look(std::vector<Peer>& f, std::string*) override { f = {{"x", {"Anna's Switch", "Kart Racer 9", 1, 4, 9}, false}}; std::this_thread::sleep_for(std::chrono::milliseconds(50)); return Err::Ok; }
    Err join(const Peer&, u32*, std::string* why) override { *why = "no"; return Err::Io; }
    bool anyGame() override { return false; }
    bool otherGame() override { return true; }
};
// One request, as a browser sends it.
static std::string ask(u16 port, const std::string& agent, std::string more = {}, const std::string& what = "POST /api/enter") {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(0x7F000001); a.sin_port = htons(port);
    std::string r;
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        const std::string q = what + " HTTP/1.1\r\nHost: 127.0.0.1\r\nX-NXDrop: 1\r\nConnection: close\r\nUser-Agent: " + agent + "\r\n" + more + "\r\n";
        if (write(fd, q.data(), q.size()) > 0) { char b[2000]; for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;) r.append(b, size_t(n)); }
    }
    close(fd);
    return r;
}
struct Stage {
    std::string dir, out;
    HostFs hfs;
    FakeConsole home;
    std::vector<u8> icon;
    struct IconTarget : FakeTarget { std::vector<u8> pic; using FakeTarget::FakeTarget; Err readControl(const ContentId& a, u64 b, std::vector<u8>& n, std::vector<u8>& i) override { const Err e = FakeTarget::readControl(a, b, n, i); i = pic; return e; } };
    FakeSaves sys;
    HostWeb web;
    Core core;
    Gfx gfx;
    Screens scr;
    int n = 0, faults = 0;
    std::vector<Gfx::Drawn> drawn;
    Stage(const std::string& d, const std::string& o, int h) : dir(d), out(o), hfs(d), icon(file("../assets/icon.jpg")),
        core(hfs, [this](bool, std::unique_ptr<Target>& t, std::string*) { auto x = std::make_unique<IconTarget>(home); x->pic = icon; t = std::move(x); return Err::Ok; }, seed(sys, icon), [](bool, std::string*) { if (g_otherGame) return std::unique_ptr<Nearby>(new Stranger); return std::unique_ptr<Nearby>(new WifiNearby(std::vector<u32>{htonl(0x7F000001)})); }, web, [this](std::unique_ptr<Shelf>& x, std::string*) { auto f = std::make_unique<FakeShelf>(home); f->picture = icon; x = std::move(f); return Err::Ok; }), scr(core, gfx) {
        core.me = {"Jonas's Switch", "Hazelfield", 0, 0};
        core.checker.wait = 0.05;
        core.web.ports = {u16(21000 + getpid() % 20000)};
        if (getenv("NXD_PICTURES")) core.web.ports = {80};              // for the front page: an address as at home
        core.web.findable = false;
        if (!gfx.init(h, "NXDrop")) { std::cout << "no picture: " << SDL_GetError() << "\n"; exit(1); }
        gfx.widen = 1.05f;
        gfx.record = &drawn;
    }
    // Nothing of ours may be cut, leave its place or lie on something else, in no language.
    void look(const std::string& name) {
        auto say = [&](const char* what, const Gfx::Drawn& d, const std::string& more = {}) { faults++; std::cout << "  " << language() << " " << name << ": " << what << ": \"" << d.whole << "\" " << more << "\n"; };
        int top = 0;
        for (const auto& d : drawn) top = std::max(top, d.layer);
        // Names of games and files may be longer than their place.
        auto given = [](const std::string& s) { for (const char* x : {"Long Subtitle", "very long", "nobody would", "2026, the", "a name that goes", "/", ">", ".nsp", ".xci", ".zip", "SDL2"}) if (s.find(x) != std::string::npos) return true; return false; };
        auto seen = [](const Gfx::Drawn& d) { Rect r = d.box; const float y0 = std::max(r.y, d.clip.y), y1 = std::min(r.y + r.h, d.clip.y + d.clip.h); return Rect{r.x, y0, r.w, y1 - y0}; };
        for (size_t i = 0; i < drawn.size(); i++) {
            const auto& d = drawn[i];
            if (d.layer != top) continue;
            const Rect r = seen(d);
            if (r.h <= 2) continue;
            if (d.cut && !given(d.whole)) say("cut off", d);
            if (r.x < 8 || r.x + r.w > 1272) say("outside", d);
            if (!top && r.x < 400 && r.y > 90 && r.y < 640 && r.x + r.w > 406) say("leaves the side", d);
            if (!top && r.x > 410 && r.y > 90 && r.y < 640 && r.x + r.w > 1224) say("leaves the page", d);
            if (top && gfx.panel.w && gfx.panel.has(r.x + r.w / 2, r.y + 3) && (r.x < gfx.panel.x + 8 || r.x + r.w > gfx.panel.x + gfx.panel.w - 8 || r.y + r.h > gfx.panel.y + gfx.panel.h)) say("leaves the box", d);
            if (d.text.find('{') != std::string::npos || d.text.find('|') != std::string::npos) say("a sign of the pattern", d);
            for (size_t k = i + 1; k < drawn.size(); k++) {
                const auto& e = drawn[k];
                if (e.layer != top) continue;
                const Rect q = seen(e);
                if (q.h <= 2) continue;
                const float w = std::min(r.x + r.w, q.x + q.w) - std::max(r.x, q.x), h = std::min(r.y + r.h, q.y + q.h) - std::max(r.y, q.y);
                if (w > 0.5f && h > 1) say("lies on another", d, "| \"" + e.whole + "\"");
            }
        }
    }
    static SaveSystem& seed(FakeSaves& f, const std::vector<u8>& icon) {
        const Uid u{1, 2}, a{3, 4};
        f.people = {{u, "Jonas"}, {a, "Anna"}};
        const char* names[] = {"Hazelfield", "Super Game Adventure: The Very Long Subtitle of the Second Part", "Patinée Café ガラス", "Kart Racer 9", "Island Days", "Puzzle"};
        for (int i = 0; i < 6; i++) {
            const u64 app = 0x0100500000000000 + u64(i) * 0x10000;
            f.make(app, names[i], i == 4 ? Uid{} : u, u32(i + 1), 4 + i * 3, 90000u << i);
            if (i % 2 == 0) { f.make(app, names[i], i == 4 ? Uid{} : a, u32(i + 40), 5, 300000); f.icons[app] = icon; }
        }
        return f;
    }
    void side(int n) { tap(200, 88 + 14 + 76 * float(n) + 36); }                 // the list on the left
    // Games for the page "Back Up Games", one of each kind.
    void shelf() {
        auto put = [&](NspMaker m, bool card = false) {
            m.real = true;
            const auto f = card ? NspMaker::cardImage(m.files(), false, 0) : m.make();
            NspSink n(std::make_unique<FakeTarget>(home), f.size());
            if (n.write(f.data(), f.size()) != Err::Ok || n.finish() != Err::Ok || n.install() != Err::Ok) { std::cout << "  no game: " << n.note() << "\n"; faults++; }
        };
        int seed = 50;
        auto game = [&](int i, const char* name, int licence, int addons, bool update, bool card = false, bool base = true) {
            NspMaker m;
            m.id = 0x0100500000000000 + u64(i) * 0x10000; m.name = name; m.licence = licence; m.card = card; m.programSize = 400000 * size_t(i + 2); m.seed = seed++;
            if (base) put(m, card);
            m.card = false; m.seed = seed++;
            if (update) { m.type = kPatch; m.version = 2 << 16; m.licence = 1; m.shown = "1.2.0"; m.programSize = 300000; put(m); }
            for (int k = 1; k <= addons; k++) { m.type = kAddOn; m.addon = k; m.licence = k == 3 ? 2 : 0; m.programSize = 90000 * size_t(k); m.seed = seed++; put(m); }
        };
        game(0, "Hazelfield", 1, 2, true);
        game(1, "Super Game Adventure: The Very Long Subtitle of the Second Part", 0, 4, true, true);
        game(2, "Patinée Café ガラス", 2, 0, false);
        { NspMaker m; m.real = m.card = true; m.id = 0x0100500000030000; m.name = "Kart Racer 9"; m.programSize = 900000; m.seed = seed++; putCard(home, {m}); }
        game(4, "Island Days", 0, 1, true, false, false);
        home.inflate = 9000;
    }
    void press(u32 b) { Input i; i.pressed = i.held = b; scr.frame(i); scr.frame({}); }
    void tap(float x, float y) { Input i; i.touching = i.touchStart = true; i.x = x; i.y = y; scr.frame(i); Input e; e.touchEnd = true; e.x = x; e.y = y; scr.frame(e); scr.frame({}); }
    void drag(float x, float y0, float y1) { Input i; i.touching = i.touchStart = true; i.x = x; i.y = y0; scr.frame(i); i.touchStart = false; for (int k = 1; k <= 10; k++) { i.y = y0 + (y1 - y0) * float(k) / 10; scr.frame(i); } Input e; e.touchEnd = true; scr.frame(e); }
    void wait(double s) { const double t = nowSeconds() + s; while (nowSeconds() < t) { scr.frame({}); SDL_Delay(10); } }
    void shot(const std::string& name) {
        for (int i = 0; i < 2; i++) scr.frame({});
        look(name);
        int w, h;
        SDL_GetRendererOutputSize(gfx.renderer(), &w, &h);
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_RenderReadPixels(gfx.renderer(), nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
        char b[16];
        snprintf(b, sizeof b, "%02d-", n++);
        IMG_SavePNG(s, (out + "/" + b + name + ".png").c_str());
        SDL_FreeSurface(s);
    }
};
static void spill(const std::string& p, size_t n) { std::vector<char> v(n, 'x'); std::ofstream(p, std::ios::binary).write(v.data(), long(n)); }

// Presses everything in any order, as somebody would who wants to see it break.
static int monkey(int seconds) {
    const std::string d = "/tmp/nxd-monkey";
    fs::remove_all(d);
    for (const char* x : {"/Nintendo", "/atmosphere", "/switch/NXDrop/Saves", "/Games/Sub", "/config"}) fs::create_directories(d + x);
    spill(d + "/Games/readme.txt", 900); spill(d + "/Games/a.nro", 5000); spill(d + "/Games/broken.xci", 300000); spill(d + "/Games/broken.nsz", 10); spill(d + "/Games/empty.nsp", 0); spill(d + "/switch/NXDrop/Saves/rubbish.zip", 77);
    fs::create_directories(d + "/switch/NXDrop/Saves/Odd [0100500000000000]/folder.zip"); spill(d + "/switch/NXDrop/Saves/Odd [0100500000000000]/bad.zip", 5000); spill(d + "/switch/NXDrop/Saves/.replacing", 40); spill(d + "/switch/NXDrop/settings.ini", 3000);
    { NspMaker m; m.name = "Hazelfield"; const auto v = m.make(); std::ofstream(d + "/Games/good.nsp", std::ios::binary).write(reinterpret_cast<const char*>(v.data()), long(v.size())); }
    Stage s(d, "/tmp", 720);
    std::mt19937 r(unsigned(seconds) * 7u + 1);
    s.shelf(); s.home.inflate = 1; s.core.settings.ownBackups = true;
    s.core.hub.setLink(Link::Connected, 2);
    s.core.volumes.eject = [&](const Volume& v) { s.core.volumes.unplug(v.key); return r() % 4 != 0; };
    long frames = 0;
    const char* names[] = {"", ".", "..", "a/b", "CON", "x", "y", "\xFF\xFE", "A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name A very long name"};
    HostFs card2("/tmp/nxd-monkey2"); fs::remove_all("/tmp/nxd-monkey2"); fs::create_directories("/tmp/nxd-monkey2");
    FakeSaves sys2; Stage::seed(sys2, s.icon);
    Saves saves2(card2, sys2); saves2.reload();
    SaveLink other(saves2, [](bool, std::string*) { return std::make_unique<WifiNearby>(std::vector<u32>{htonl(0x7F000001)}); });
    int closes = 0;
    for (const double end = nowSeconds() + seconds; nowSeconds() < end; frames++) {
        Input i;
        const u32 pick = r() % 100;
        if (pick < 55) { const u32 b[] = {A, A, A, B, X, Y, L, R, Up, Down, Down, Left, Right, Right, Plus}; i.pressed = i.held = b[r() % 15]; if (r() % 6 == 0) i.held |= b[r() % 15]; }
        else if (pick < 80) { i.touching = i.touchStart = true; i.x = float(r() % 1400) - 60; i.y = float(r() % 800) - 40; s.scr.frame(i); Input e; e.x = i.x; e.y = i.y; if (r() % 3 == 0) { e.touching = true; e.y += float(r() % 300) - 150; s.scr.frame(e); } e.touching = false; e.touchEnd = true; i = e; }
        g_typed = names[r() % 9];
        s.scr.frame(i);
        if (s.scr.closing()) { closes++; s.scr.reopen(); }
        if (r() % 60 == 0) s.core.hub.setLink(Link(r() % 5), 2, "x");
        if (r() % 90 == 0) s.core.installer.askAboutFile(r() % 2 ? "/Games/good.nsp" : "/Games/broken.xci");
        if (r() % 200 == 0) { s.web.ip = r() % 3 ? 0x0100007F : 0; s.web.state = int(r() % 4); s.web.flight = r() % 2; s.web.error = r() % 2 ? "x" : ""; }
        if (r() % 120 == 0 && s.core.web.view().state == WebServer::On) ask(s.core.web.ports[0], r() % 2 ? "iPhone" : "Windows");
        if (r() % 150 == 0) s.core.saves.arrived({"/switch/NXDrop/Saves/none.zip", "x.zip", {}});
        if (r() % 300 == 0) { if (r() % 2) other.receive({"Other", "x", 0, 0}, true); else { std::vector<SaveKey> all; for (auto& q : saves2.rows()) all.push_back(q.key); other.send(all, {"Other", "x", 0, 0}, true); } }
        if (r() % 250 == 0) { const std::string k = std::to_string(r() % 3), root = "/tmp/nxd-monkey-usb" + k; if (r() % 2) s.core.volumes.unplug(k); else { bool there = false; for (const Volume& v : s.core.volumes.all()) there |= v.key == k; if (!there) { fs::create_directories(root + "/Sub"); spill(root + "/Sub/x.txt", 900); Volume v; v.key = v.disk = k; v.name = k == "1" ? "" : "Stick"; v.format = "FAT32"; v.readOnly = k == "2"; v.fs = std::make_shared<PosixFs>(root, true, v.readOnly); s.core.volumes.plug(std::move(v)); } } }
        const auto v = other.view();
        if (v.step == SaveLink::AskSend) other.answer(r() % 4 != 0);
        if (v.step == SaveLink::Looking && !v.peers.empty()) other.pick(v.peers[0].key);
        if (v.step == SaveLink::Choosing) other.choose(std::vector<bool>(v.offers.size(), true), std::vector<Uid>(v.offers.size(), Uid{1, 2}));
        if (r() % 700 == 0) other.stop();
        if (r() % 300 == 0) { std::lock_guard g(s.home.m); s.home.failAt = std::array{"", "", "", "list", "read", "read later", "mark"}[r() % 7]; s.home.slow = int(r() % 3); plat::g_gameCard = r() % 3; }
        if (r() % 400 == 0) { std::lock_guard g(s.sys.m); s.sys.failAt = std::array{"", "", "commit", "read", "extend"}[r() % 5]; s.sys.running.clear(); if (r() % 3 == 0) s.sys.running = {0x0100500000010000}; }
    }
    other.stop();
    s.core.link.stop();
    { std::lock_guard g(s.sys.m); s.sys.failAt.clear(); s.sys.running.clear(); }
    std::cout << "monkey: " << frames << " steps, " << closes << " times closed, " << s.sys.misuse << " wrong uses of saves\n";
    // Whatever was pressed: protected things are still there, and no save is half of anything.
    const bool ok = fs::exists(d + "/Nintendo") && fs::exists(d + "/atmosphere") && fs::exists(d + "/switch") && fs::exists(d + "/config") && !s.sys.misuse && frames > 100;
    if (!ok) std::cout << "WRONG\n";
    s.gfx.exit();
    return ok ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "monkey") return monkey(atoi(argv[2]));
    const std::string out = argc > 1 ? argv[1] : "build/shots";
    const int h = argc > 2 ? atoi(argv[2]) : 720;
    const std::string code = argc > 4 ? argv[4] : "en";
    g_dark = argc > 3 && std::string(argv[3]) == "dark";
    languageFiles(plat::asset);
    consoleLanguage(code);
    setLanguage(code);
    fs::remove_all(out); fs::create_directories(out);
    const std::string d = "/tmp/nxd-shots-" + code;
    fs::remove_all(d);
    for (const char* x : {"/Nintendo/Album", "/atmosphere/contents", "/bootloader", "/switch/NXDrop", "/switch/My Homebrew", "/config", "/Games/Saves"}) fs::create_directories(d + x);
    spill(d + "/hbmenu.nro", 700000); spill(d + "/payload.bin", 130000); spill(d + "/Games/A very long file name that nobody would ever type by hand but that some download pages give (USA) (v1.0.2).zip", 1234567);
    spill(d + "/Games/readme.txt", 900); spill(d + "/Games/Hazelfield.nro", 5000000); spill(d + "/Games/picture.jpg", 300000);
    for (int i = 0; i < 14; i++) spill(d + "/switch/tool" + std::to_string(i) + ".nro", 10000u * unsigned(i + 1));
    std::ofstream(d + "/Games/Hazelfield.nsp", std::ios::binary).write(reinterpret_cast<const char*>([] { static NspMaker m; m.name = "Hazelfield"; m.publisher = "Loismustdie555"; m.shown = "0.4.2"; static auto v = m.make(); return v.data(); }()), long([] { NspMaker m; m.name = "Hazelfield"; m.publisher = "Loismustdie555"; m.shown = "0.4.2"; return m.make().size(); }()));
    Stage s(d, out, h);
    s.wait(0.3);
    s.core.hub.setLink(Link::NoCable);
    s.shot("no-cable");
    s.core.hub.setLink(Link::Waiting);
    s.wait(0.4);
    s.shot("waiting");
    s.core.hub.setLink(Link::Failed, 0, "Another program is using the USB port. NXDrop tries again by itself.\n(2140-0010)");
    s.shot("usb-failed");
    s.core.hub.setLink(Link::Connected, 2);
    s.shot("connected-empty");
    Hub& hub = s.core.hub;
    auto done = [&](JobKind k, const char* n, const char* w, u64 size, JobState st, const char* note = "") { const u32 j = hub.begin(k, n, w, size); hub.progress(j, size); hub.state(j, st, note); return j; };
    hub.amend(done(JobKind::ToConsole, "Hazelfield.nro", "/switch", 5200000, JobState::Done), JobState::Checked);
    done(JobKind::ToPC, "2026122921450000.jpg", "/Nintendo/Album", 240000, JobState::Done);
    done(JobKind::ToConsole, "Patinée Café ガラス.zip", "/Games", 88000000, JobState::Done);
    { const u32 j = hub.begin(JobKind::ToConsole, "huge backup.bin", "/", 1); hub.state(j, JobState::Failed, "Not enough free space"); }
    done(JobKind::Install, "Hazelfield", "/", 3000000, JobState::Done, "Installed on the SD card. You find it on the HOME Menu");
    const u32 j = hub.begin(JobKind::ToConsole, "My Homebrew.nro", "/switch/My Homebrew", 3650000000ull);
    for (int i = 0; i < 260; i++) { hub.progress(j, 12000000ull * unsigned(i)); if (i % 10 == 0) s.scr.frame({}); SDL_Delay(10); }
    s.shot("copying");
    hub.state(j, JobState::Finishing);
    s.wait(0.3);
    s.shot("copying-end");
    hub.state(j, JobState::Done);
    s.press(A); s.press(Down); s.press(Down);
    s.shot("history");
    s.side(4); s.press(A);
    s.shot("files-root");
    for (int i = 0; i < 3; i++) s.press(Down);
    s.press(A);
    s.shot("files-folder");
    s.press(Down); s.press(X);
    s.shot("files-menu");
    s.press(B);
    s.press(A); s.press(A);
    s.shot("files-start-or-details");
    s.press(B);
    s.tap(700, 300);
    s.wait(0.2);
    s.shot("files-after-tap");
    s.press(B); s.press(B);
    // the question
    s.core.installer.askAboutFile("/Games/Hazelfield.nsp");
    s.wait(1.2);
    s.shot("question-card");
    s.press(B);
    s.wait(0.2);
    { NspMaker m; m.name = "Hazelfield"; m.publisher = "Loismustdie555"; m.shown = "0.4.2"; const auto v = m.make();
      for (int i = 0; i < 3; i++) { auto k = std::make_unique<Stage::IconTarget>(s.home); k->pic = s.icon; auto n = std::make_unique<NspSink>(std::move(k), v.size()); n->write(v.data(), v.size()); n->finish(); const u32 q = hub.begin(JobKind::Install, "Hazelfield.nsp", "/", v.size()); hub.state(q, JobState::Asking); s.core.installer.askAboutArrived(q, std::move(n), "Hazelfield [0500123400000000][v0].nsp"); } }
    s.wait(0.9);
    s.press(Y);
    s.shot("question-dropped");
    s.press(A);
    s.wait(0.5);
    s.shot("after-install");
    // settings, about
    s.side(5); s.press(A); s.press(Down);
    s.shot("settings");
    s.side(6);
    s.shot("about");
    s.press(A);
    s.shot("about-updates");
    {
        auto till = [&](Updater::State x) { for (int i = 0; i < 500 && s.core.update.view().state != x; i++) s.wait(0.01); if (s.core.update.view().state != x) { std::cout << "  update: waited for " << int(x) << "\n"; s.faults++; } };
        const std::string page = Updater::kPage;
        s.core.update.file = g_own;
        fs::create_directories(s.dir + "/switch/NXDrop"); std::ofstream(s.dir + "/switch/NXDrop.nro") << "old";
        s.press(A); till(Updater::Failed); s.wait(0.1);
        s.shot("update-no-github");
        s.press(A);
        std::string nro(3000000, 'n'); nro.replace(16, 4, "NRO0"); nro.replace(24, 4, std::string("\0\1\0\0", 4));
        Sha256 h; h.update(nro.data(), nro.size()); u8 sum[32]; h.finish(sum); std::string list; char two[3]; for (u8 x : sum) { snprintf(two, 3, "%02x", x); list += two; }
        auto online = [&](const std::string& v) {
            std::lock_guard g(s.web.internetMutex);
            s.web.internet[page + "latest/download/SHA256SUMS.txt"] = {page + "download/v" + v + "/SHA256SUMS.txt", ""};
            s.web.internet[page + "download/v" + v + "/SHA256SUMS.txt"] = {"", list + "  NXDrop.nro\n"};
            s.web.internet[page + "download/v" + v + "/NXDrop.nro"] = {"", nro};
        };
        online(NXDROP_VERSION);
        s.press(A); till(Updater::Newest); s.wait(0.1);
        s.shot("update-newest");
        s.press(A);
        online("9.0.1");
        s.press(A); till(Updater::Found); s.wait(0.7);
        s.shot("update-here");
        s.press(B);
        s.shot("about-update-here");
        s.press(A); s.wait(0.7);
        s.web.slow = 15;
        s.press(A); s.wait(0.8);
        s.shot("updating");
        s.press(B); till(Updater::Found);
        if (fs::file_size(s.dir + "/switch/NXDrop.nro") != 3) { std::cout << "  called off, but the old NXDrop is gone\n"; s.faults++; }
        s.web.slow = 0;
        s.press(A); s.wait(0.7); s.press(A); till(Updater::Ready); s.wait(0.7);
        s.shot("update-ready");
        if (fs::file_size(s.dir + "/switch/NXDrop.nro") != nro.size()) { std::cout << "  the new NXDrop isn't there\n"; s.faults++; }
        s.press(A);
        if (!s.scr.closing() || s.scr.startAfter != "/switch/NXDrop.nro") { std::cout << "  no restart\n"; s.faults++; }
        s.scr.reopen(); s.scr.startAfter.clear();
    }
    s.press(Down); s.press(A);
    s.shot("no-older-version");
    s.press(A);
    {
        const std::string d = s.dir + Updater::kVersions;
        auto idle = [&] { for (int i = 0; i < 300; i++) { s.wait(0.01); const auto x = s.core.update.view().state; if (x != Updater::Loading && x != Updater::Looking) break; } s.wait(0.7); };
        fs::create_directories(d); fs::copy_file(s.dir + "/switch/NXDrop.nro", d + "/NXDrop 0.0.9.nro");
        s.core.update.byItself(false); s.wait(0.5);
        if (!fs::exists(d + "/NXDrop " NXDROP_VERSION ".nro") || s.core.update.view().older != "0.0.9") { std::cout << "  no copy was kept\n"; s.faults++; }
        s.shot("about-older");
        s.press(A);
        s.shot("go-back");
        s.press(Right); s.press(A); idle();
        s.shot("go-back-ready");
        s.press(B);
        g_own = "/switch/NXDrop Versions/NXDrop 0.0.9.nro"; s.core.update.file = g_own;
        std::ofstream(s.dir + Updater::kNotes) << "current=9.0.1\nfile=/switch/NXDrop.nro\n";
        s.core.update.byItself(false); idle();
        s.shot("kept-copy-opened");
        s.press(B); g_own = "/switch/NXDrop.nro"; s.core.update.file = g_own;
    }
    s.press(Down);
    s.press(A); s.wait(0.2);
    s.shot("something-went-wrong");
    s.press(A); s.press(B);
    s.side(4);
    s.press(A);
    s.drag(800, 560, 300);
    s.shot("files-dragged");
    const u32 z = hub.begin(JobKind::ToConsole, "x", "/", 100);
    s.press(Plus);
    s.shot("close-question");
    s.press(B);
    hub.state(z, JobState::Done);

    // a file from an installed game
    {
        auto till = [&](auto f) { for (int i = 0; i < 800 && !f(); i++) s.wait(0.01); s.wait(0.05); };
        auto step = [&] { return s.core.packer.view().step; };
        auto ready = [&] { till([&] { return s.core.packer.generation() && !s.core.packer.loading(); }); };
        { std::lock_guard g(s.home.m); s.home.records.clear(); s.home.installed.clear(); }
        s.side(3); ready(); s.shot("games-none");
        s.shelf();
        s.side(0); s.side(3); s.wait(0.1); ready(); s.wait(0.2);
        s.press(A);
        s.shot("games");
        s.press(A);
        s.shot("games-agree");
        s.press(A);                                                                             // the first button: no
        if (step() != Packer::Off || s.core.settings.ownBackups) { std::cout << "  goes on without a yes\n"; s.faults++; }
        s.press(A); s.press(Right); s.press(A); till([&] { return step() == Packer::Choose; });
        s.shot("games-choose-game-card");
        s.press(B); s.press(Down);
        s.press(A); till([&] { return step() == Packer::Choose; });
        s.shot("games-choose");
        s.press(Up); s.press(A); s.press(Up); s.press(A);
        s.shot("games-choose-xci-without-addons");
        s.press(B);
        s.press(Down); s.press(A); till([&] { return step() == Packer::Choose; });              // the game itself isn't there
        s.shot("games-choose-addons-only");
        s.press(B);
        s.press(Down); s.press(A); till([&] { return !s.core.packer.working(); });
        s.shot("games-bound");
        s.press(A);
        s.press(Down); s.press(A); till([&] { return step() == Packer::Choose; });              // from a card, one add-on stays
        s.shot("games-choose-card");
        s.hfs.freeSpace = 3000000; s.wait(5.3);
        s.shot("games-no-room");
        s.press(A); s.shot("games-no-room-answer"); s.press(A);
        for (int i = 0; i < 4; i++) s.press(Up);
        for (int i = 0; i < 4; i++) { s.press(A); s.press(Down); }
        s.shot("games-nothing-ticked");
        s.press(B);
        s.hfs.freeSpace = 64ull << 30; s.wait(5.3);
        for (int i = 0; i < 9; i++) s.press(Up);
        s.press(Down);
        s.home.slow = 1;
        s.press(A); till([&] { return step() == Packer::Choose; });
        s.press(A); s.wait(3.5);
        s.shot("games-making");
        s.press(Plus);
        s.press(A); till([&] { return step() == Packer::Off; });
        s.home.slow = 0; s.home.inflate = 1;
        {   // the card is taken out: it leaves the list by itself
            putCard(s.home, {});
            plat::g_gameCard = 7;
            s.wait(3);
            ready();
            if (s.core.packer.games().size() != 4) { std::cout << "  the card stays in the list\n"; s.faults++; }
        }
        s.press(X); s.wait(0.1); ready(); s.wait(0.1);
        s.press(A); till([&] { return step() == Packer::Choose; });
        s.press(A); till([&] { return !s.core.packer.working(); });
        s.shot("games-made");
        s.press(Right); s.press(A); s.wait(0.2);
        s.shot("games-in-files");
        s.press(B); s.press(B); s.press(B); s.press(B); s.press(B);
    }

    // saves
    auto calm = [&] { for (int i = 0; i < 400 && (s.core.saves.loading() || s.core.saves.view().running); i++) s.wait(0.02); s.wait(0.1); };
    s.side(2);
    calm();
    s.press(A);
    s.shot("saves");
    s.press(A);
    s.wait(0.02);
    s.shot("saves-backing-up");
    calm();
    s.shot("saves-backed-up");
    s.press(A);
    s.press(Down); s.press(Down); s.press(Y); s.press(Y);
    calm();
    s.shot("saves-selected");
    s.press(A);
    s.shot("saves-menu-many");
    s.press(B); s.press(B); s.press(A);
    s.shot("saves-menu");
    s.press(Down); s.press(A);
    s.shot("saves-which-backup");
    s.press(A);
    s.shot("saves-restore-question");
    s.press(A); calm();
    s.shot("saves-restored");
    s.press(A);
    s.press(X); s.press(A);
    s.shot("saves-all-backups");
    s.press(A); s.press(A);
    s.shot("saves-which-user");
    s.press(B); s.press(B);
    s.press(X); s.press(Down); s.press(A);
    s.shot("saves-transfer-menu");
    // two consoles: this one receives, then sends
    {
        const std::string two = "/tmp/nxd-shots2-" + code;
        HostFs card2(two); fs::remove_all(two); fs::create_directories(two);
        FakeSaves sys2; Stage::seed(sys2, s.icon);
        Saves saves2(card2, sys2); saves2.reload();
        SaveLink other(saves2, [](bool, std::string*) { return std::make_unique<WifiNearby>(std::vector<u32>{htonl(0x7F000001)}); });
        while (saves2.loading()) SDL_Delay(5);
        auto till = [&](auto f) { for (int i = 0; i < 500 && !f(); i++) s.wait(0.02); s.wait(0.7); };
        s.press(Down); s.press(Down); s.press(A);
        s.wait(0.3);
        s.shot("link-looking");
        std::vector<SaveKey> all; for (auto& r : saves2.rows()) all.push_back(r.key);
        other.send(all, {"Anna's Switch", "Hazelfield", 0, 0}, true);
        till([&] { return !s.core.link.view().peers.empty(); });
        s.shot("link-found");
        s.press(A);
        till([&] { return other.view().step == SaveLink::AskSend; });
        s.shot("link-code");
        other.answer(true);
        till([&] { return s.core.link.view().step == SaveLink::Choosing; });
        s.shot("link-choose");
        s.press(Up); s.press(A); s.press(Down); s.press(A);
        till([&] { return s.core.link.view().step == SaveLink::Off; });
        s.shot("link-received");
        s.press(A); other.stop();
        calm();
        s.press(X); s.press(Down); s.press(A); s.press(A);
        s.wait(0.5);
        s.shot("link-waiting");
        other.receive({"Anna's Switch", "Hazelfield", 0, 0}, true);
        till([&] { return !other.view().peers.empty(); });
        other.pick(other.view().peers.at(0).key);
        till([&] { return s.core.link.view().step == SaveLink::AskSend; });
        s.shot("link-ask");
        s.press(A);
        till([&] { return other.view().step == SaveLink::Choosing; });
        s.shot("link-moving");
        other.choose(std::vector<bool>(other.view().offers.size(), true), std::vector<Uid>(other.view().offers.size(), Uid{1, 2}));
        till([&] { return s.core.link.view().step == SaveLink::Off; });
        s.shot("link-sent");
        s.press(A); other.stop();
        // the same game is needed after all
        g_otherGame = true;
        s.tap(1017, 154); s.press(Down); s.press(Down); s.press(A);
        s.wait(0.3);
        s.press(A);
        s.wait(0.4);
        s.shot("link-other-game");
        s.press(A);
        s.tap(1017, 154); s.press(A);
        s.wait(0.3);
        s.shot("link-waiting-same-game");
        s.press(B);
        g_otherGame = false;
    }

    // USB drives
    {
        s.press(B);
        s.side(4); s.press(A);
        s.press(Down); s.press(X);
        s.press(Up); s.press(Up); s.press(A);
        s.shot("drive-help");
        s.press(A); s.press(B);
        const std::string one = "/tmp/nxd-shots-usb-" + code, two = one + "b";
        for (auto& x : {one, two}) { fs::remove_all(x); fs::create_directories(x + "/Games"); }
        fs::create_directories(one + "/Pictures"); spill(one + "/holiday.mp4", 9000000); spill(one + "/tool.nro", 9000);
        fs::copy_file(s.dir + "/Games/Hazelfield.nsp", one + "/Games/Hazelfield.nsp");
        auto plug = [&](const std::string& key, const std::string& root, const char* name, const char* format, bool fat) {
            Volume v;
            v.key = v.disk = key; v.name = name; v.format = format;
            v.fs = std::make_shared<PosixFs>(root, fat);
            s.core.volumes.plug(std::move(v));
            s.core.measureNow();
            s.wait(0.9);
        };
        s.core.volumes.eject = [&](const Volume& v) { s.core.volumes.unplug(v.key); return true; };
        s.side(0); s.wait(4);
        plug("a", one, "Travel Stick", "exFAT", false);
        s.shot("drive-connected");
        s.press(A); s.wait(0.2);
        s.shot("drive-files");
        s.press(A); s.press(A); s.wait(0.9);
        s.shot("drive-install");
        s.press(B); s.wait(0.2);
        s.side(4); s.press(A); s.press(B); s.press(B); s.press(B);
        s.press(A); for (int i = 0; i < 3; i++) s.press(Up);
        plug("b", two, "", "FAT32", true);
        s.shot("drive-two-in-files");
        s.press(Down); s.press(X);
        s.shot("drive-menu");
        s.press(Up); s.press(A);
        s.shot("drive-details");
        s.press(A); s.press(B); s.press(B);
        // where to?
        calm(); s.side(2); s.tap(600, 154);
        s.shot("drive-saves-where");
        s.press(Down); s.press(A); calm(); s.wait(0.2);
        s.press(A); calm();
        s.shot("drive-saves");
        s.press(X); s.press(A);
        s.shot("drive-all-backups");
        s.press(B); s.press(B);
        s.side(3); s.press(A); for (int i = 0; i < 9; i++) s.press(Up);
        s.press(A); for (int i = 0; i < 300 && s.core.packer.view().step != Packer::Choose; i++) s.wait(0.01);
        s.press(Up);
        s.shot("drive-games-choose");
        s.press(A); s.wait(0.05);
        s.shot("drive-games-choose-drive");
        s.press(Down); s.press(A); for (int i = 0; i < 600 && s.core.packer.working(); i++) s.wait(0.01);
        s.wait(0.1);
        s.shot("drive-games-made");
        if (!fs::exists(one + "/NXDrop/Games") || !fs::exists(one + "/NXDrop/Saves")) { std::cout << "  nothing on the drive\n"; s.faults++; }
        s.press(Right); s.press(A); s.wait(0.2);
        s.shot("drive-games-in-files");
        s.press(X); s.press(Up); s.press(Up);
        s.shot("drive-folder-menu");
        s.press(A); s.wait(0.3);
        s.shot("drive-ejected");
        s.press(A);
        s.core.volumes.unplug("b"); s.wait(0.3);
        s.shot("drive-gone");
        s.press(B);
    }

    // Wi-Fi
    s.press(B);
    s.web.ip = 0;
    s.side(1);
    s.wait(1.3);
    s.press(A);
    s.shot("wifi-none");
    s.web.ip = getenv("NXD_PICTURES") ? htonl(0xC0A80114) : 0x0100007F;
    for (int i = 0; i < 300 && s.core.web.view().state != WebServer::On; i++) s.wait(0.02);
    s.shot("wifi-on");
    const u16 port = s.core.web.ports[0];
    const std::string first = ask(port, "Windows NT");
    s.wait(0.8);
    s.shot("wifi-ask");
    s.press(A);
    const size_t at = first.find("nxdrop=");
    const std::string cookie = "Cookie: " + first.substr(at, 39) + "\r\n";
    ask(port, "Windows NT", cookie);
    { const u32 j = hub.begin(JobKind::ToConsole, "Summer holiday 2026, the long version.mp4", "/", 900000000); hub.progress(j, 300000000); SDL_Delay(300); hub.progress(j, 312000000); s.shot("wifi-copying"); hub.state(j, JobState::Done); }
    s.shot("wifi-device");
    s.press(Down); s.press(A);
    s.shot("nintendo-question");
    s.press(A);
    s.wait(0.3);
    s.shot("nintendo-blocked");
    s.press(A);
    s.shot("wifi-blocked");
    s.web.error = "The list is in place. Restart the console, then look here again"; s.web.state = WebHost::Open; s.wait(0.1);
    s.press(Up); s.press(A);
    s.wait(0.2);
    s.shot("wifi-off");
    s.press(A);
    // choosing a language: every name is there, and the choice counts at once
    s.side(5); s.tap(700, 130); s.wait(0.4);
    s.shot("language-menu");
    for (size_t i = 0; i < languages().size(); i++) s.press(Down);
    s.wait(0.4);
    s.shot("language-menu-end");
    s.press(A); s.wait(0.2);
    if (language() != "zh-Hant") { std::cout << "  the chosen language doesn't count: " << language() << "\n"; s.faults++; }
    s.shot("language-chosen");
    std::cout << s.n << " pictures\n";
    if (argc < 5) for (auto& l : takeLog()) std::cout << l << "\n";
    s.gfx.exit();
    if (s.faults) std::cout << code << ": " << s.faults << " faults\n";
    return s.faults ? 1 : 0;
}
