// Takes an NSP, NSZ, XCI or XCZ apart with NXDrop's own reader and writes the finished parts into a folder.
// For comparing with the tool that invented NSZ (nsz_test.py).
#include "fake_target.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
using namespace nxd;
struct DumpTarget : FakeTarget {
    using FakeTarget::FakeTarget;
    std::string dir;
    Err unmarkCard(u8*) override { c.unmarked++; return Err::Ok; }
    Err readMeta(const ContentId&, std::vector<u8>&) override {
        for (auto& [id, d] : parts) std::ofstream(dir + "/" + NspMaker::hex(id.data(), 16) + ".nca", std::ios::binary).write(reinterpret_cast<const char*>(d.data()), long(d.size()));
        return Err::Io;                             // the parts are all that is wanted
    }
};
int main(int, char** a) {
    std::ifstream f(a[1], std::ios::binary | std::ios::ate);
    const u64 size = u64(f.tellg());
    f.seekg(0);
    FakeConsole c;
    auto t = std::make_unique<DumpTarget>(c);
    t->dir = a[2];
    NspSink s(std::move(t), size);
    std::vector<char> b(1234567);
    Err e = Err::Ok;
    while (e == Err::Ok && f.read(b.data(), long(b.size())).gcount()) e = s.write(b.data(), size_t(f.gcount()));
    if (e == Err::Ok) s.finish();
    std::cout << "marks " << c.unmarked << " " << s.note() << "\n";
    return e != Err::Ok;
}
