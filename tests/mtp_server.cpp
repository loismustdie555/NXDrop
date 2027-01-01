// The console side as a separate program: real MTP software on this PC can be pointed at it (see libusb_shim.c).
// mtp_server FOLDER SOCKET
#include "core/log.hpp"
#include "fake_target.hpp"
#include "fake_usb.hpp"
#include "mtp/responder.hpp"
#include "platform/host/host.hpp"
#include <iostream>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
using namespace nxd;

static bool all(int fd, void* b, size_t n, bool w) { for (size_t k = 0; k < n;) { const ssize_t r = w ? write(fd, static_cast<char*>(b) + k, n - k) : read(fd, static_cast<char*>(b) + k, n - k); if (r <= 0) return false; k += size_t(r); } return true; }

int main(int, char** a) {
    HostFs hfs(a[1]);
    Hub hub;
    Checker checker(hfs, hub);
    SdStore sd(hfs, &checker);
    FakeConsole home;
    Installer inst([&](std::unique_ptr<Target>& t, std::string*) { t = std::make_unique<FakeTarget>(home); return Err::Ok; }, sd, hub);
    InstallStore drop(inst);
    FakeUsb usb;
    Responder mtp(usb, {&sd, &drop}, hub, {"Nintendo Switch", "Test Switch", "22.1.0", "XAJ1"});
    std::thread th([&] { mtp.run(); });
    unlink(a[2]);
    const int s = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un ad{};
    ad.sun_family = AF_UNIX;
    strncpy(ad.sun_path, a[2], sizeof ad.sun_path - 1);
    if (bind(s, reinterpret_cast<sockaddr*>(&ad), sizeof ad) || listen(s, 4)) return 1;
    for (;;) {
        const int c = accept(s, nullptr, nullptr);
        usb.plug();
        std::vector<u8> b;
        u32 h[2];
        while (all(c, h, 8, false)) {
            b.resize(h[1] + 1);
            s32 r = -1;
            if (h[0] == 1) { if (!all(c, b.data(), h[1], false)) break; r = usb.hostOut(b.data(), h[1]) ? s32(h[1]) : -1; all(c, &r, 4, true); }
            else { r = s32(usb.hostIn(b.data(), h[1])); all(c, &r, 4, true); if (r > 0) all(c, b.data(), size_t(r), true); }
        }
        close(c);
        usb.unplug();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        for (auto& l : takeLog()) std::cout << l << "\n";
        std::cout << "misuse " << usb.misuse << " hangs " << usb.hangs << std::endl;
    }
}
