// A console of make-believe with the real web server: web_server FOLDER PORT. Commands come on the standard input.
#include "app/core.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "fake_saves.hpp"
#include "fake_target.hpp"
#include "platform/host/host.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace nxd;
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string dir = argv[1];
    HostFs fs(dir);
    languageFiles([](const std::string& n) { std::ifstream f("../romfs/" + n, std::ios::binary); return std::vector<u8>{std::istreambuf_iterator<char>(f), {}}; });
    FakeConsole home;
    FakeSaves sys;
    HostWeb host;
    sys.people = {{{1, 2}, "Jonas"}};
    sys.make(0x0100500000000000, "Hazelfield", {1, 2}, 1, 12, 90000);
    sys.make(0x0100500000010000, "Island Days", {}, 2, 5, 400000);
    const auto was = sys.all;
    NspMaker n;
    n.programSize = 700000;
    const auto nsp = n.make();
    std::ofstream(dir + "/game.nsp", std::ios::binary).write(reinterpret_cast<const char*>(nsp.data()), long(nsp.size()));
    {
        Core core(fs, [&](bool, std::unique_ptr<Target>& t, std::string*) { t = std::make_unique<FakeTarget>(home); return Err::Ok; }, sys, [](bool, std::string*) { return std::unique_ptr<Nearby>(); }, host, [&](std::unique_ptr<Shelf>& s, std::string*) { s = std::make_unique<FakeShelf>(home); return Err::Ok; });
        core.web.consoleName = "Jonas's Switch";
        core.web.ports = {u16(atoi(argv[2]))};
        core.web.findable = argc > 3;
        core.checker.wait = 0.05;
        core.web.start();
        for (std::string c; std::getline(std::cin, c);) {
            const auto v = core.web.view();
            Question q; size_t k; Saves::Arrived a;
            if (c == "view") std::cout << int(v.state) << " " << v.address << " " << v.code << " " << v.ask.id << " " << v.ask.number << " " << v.devices.size() << " " << core.web.remembered() << " " << v.name << "-" << std::endl;
            else if (c == "no" || c == "once" || c == "always") { core.web.answer(v.ask.id, c == "no" ? WebServer::No : c == "once" ? WebServer::Once : WebServer::Always); std::cout << v.ask.id << std::endl; }
            else if (c == "forget") { core.web.forgetDevices(); std::cout << "ok" << std::endl; }
            else if (c == "stop") { core.web.stop(); std::cout << "ok" << std::endl; }
            else if (c == "start") { core.web.start(); std::cout << "ok" << std::endl; }
            else if (c == "gone") { host.ip = 0; std::cout << "ok" << std::endl; }
            else if (c == "back") { host.ip = 0x0100007F; std::cout << "ok" << std::endl; }
            else if (c == "asks") std::cout << (core.installer.question(&q, &k) ? q.file : "-") << "|" << (core.saves.nextArrived(&a) ? a.note.game : "-") << std::endl;
            else if (c == "install") { if (core.installer.question(&q, &k)) core.installer.answer(q.id, Answer::Install, false); for (int i = 0; i < 500 && (core.installer.working() || core.installer.open()); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10)); std::cout << home.records.size() << " " << home.open << std::endl; }
            else if (c == "nosave") { core.saves.arrivedDone(false); std::cout << "ok" << std::endl; }
            else if (c == "saves") std::cout << (sys.all == was && sys.misuse == 0 ? "same" : "CHANGED") << std::endl;
            else if (c == "log") { for (auto& l : takeLog()) std::cerr << l << "\n"; std::cout << "ok" << std::endl; }
            else if (c.starts_with("lang ")) { core.settings.language = c.substr(5); core.apply(); std::cout << language() << std::endl; }
            else if (c.starts_with("plug ")) { Volume v; v.key = v.disk = "usb"; v.name = "SanDisk Ultra"; v.format = "exFAT"; v.fs = std::make_shared<PosixFs>(c.substr(5)); core.volumes.plug(std::move(v)); std::cout << "ok" << std::endl; }
            else if (c == "unplug") { core.volumes.unplug("usb"); std::cout << "ok" << std::endl; }
            else if (c == "quit") break;
        }
    }
    std::cout << "bye " << home.open << std::endl;
}
