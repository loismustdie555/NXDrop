// NXDrop on a PC: only for tests and pictures of the screens. The console uses platform/switch.
// SPDX-License-Identifier: GPL-2.0-only
#include "platform/host/host.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "saves/saves.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <iterator>
#include <sys/random.h>

namespace nxd {

double nowSeconds() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
void threadSetup(const char*) {}
std::string clockStamp() { const time_t t = time(nullptr); tm d; char b[32]; localtime_r(&t, &d); strftime(b, sizeof b, "%Y%m%dT%H%M%S", &d); return b; }

// ---- a plain SHA-256 ----
struct Sha256::Impl {
    u32 h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    u8 b[64];
    size_t n = 0;
    u64 all = 0;
    void block(const u8* p) {
        static const u32 k[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        auto r = [](u32 x, int c) { return x >> c | x << (32 - c); };
        u32 w[64];
        for (int i = 0; i < 16; i++) w[i] = u32(p[i * 4]) << 24 | u32(p[i * 4 + 1]) << 16 | u32(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ w[i - 2] >> 10);
        u32 a = h[0], c1 = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], x = h[7];
        for (int i = 0; i < 64; i++) {
            const u32 t1 = x + (r(e, 6) ^ r(e, 11) ^ r(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const u32 t2 = (r(a, 2) ^ r(a, 13) ^ r(a, 22)) + ((a & c1) ^ (a & c) ^ (c1 & c));
            x = g; g = f; f = e; e = d + t1; d = c; c = c1; c1 = a; a = t1 + t2;
        }
        h[0] += a; h[1] += c1; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += x;
    }
};
Sha256::Sha256() : p(std::make_unique<Impl>()) {}
Sha256::~Sha256() = default;
void Sha256::update(const void* d, size_t n) {
    const u8* q = static_cast<const u8*>(d);
    p->all += n;
    while (n) {
        const size_t k = std::min(n, 64 - p->n);
        memcpy(p->b + p->n, q, k);
        p->n += k; q += k; n -= k;
        if (p->n == 64) { p->block(p->b); p->n = 0; }
    }
}
void Sha256::finish(u8 out[32]) {
    const u64 bits = p->all * 8;
    const u8 one = 0x80, zero = 0;
    update(&one, 1);
    while (p->n != 56) update(&zero, 1);
    u8 l[8];
    for (int i = 0; i < 8; i++) l[i] = u8(bits >> (56 - 8 * i));
    update(l, 8);
    for (int i = 0; i < 32; i++) out[i] = u8(p->h[i / 4] >> (24 - 8 * (i % 4)));
}

// ---- a plain AES-128, counter mode ----
struct AesCtr::Impl {
    u8 k[176], counter[16], pad[16], box[256];
    size_t used = 16;
    static u8 x2(u8 a) { return u8(a << 1 ^ (a & 0x80 ? 0x1B : 0)); }
    void setup(const u8* key) {
        u8 a = 1, b = 1;                                 // the table, from its definition
        do {
            a = u8(a ^ x2(a));
            b ^= u8(b << 1); b ^= u8(b << 2); b ^= u8(b << 4); if (b & 0x80) b ^= 9;
            auto r = [&](int c) { return u8(b << c | b >> (8 - c)); };
            box[a] = u8(b ^ r(1) ^ r(2) ^ r(3) ^ r(4) ^ 0x63);
        } while (a != 1);
        box[0] = 0x63;
        memcpy(k, key, 16);
        u8 rc = 1;
        for (int i = 16; i < 176; i += 4) {
            u8 t[4] = {k[i - 4], k[i - 3], k[i - 2], k[i - 1]};
            if (i % 16 == 0) { const u8 f = t[0]; t[0] = u8(box[t[1]] ^ rc); t[1] = box[t[2]]; t[2] = box[t[3]]; t[3] = box[f]; rc = x2(rc); }
            for (int j = 0; j < 4; j++) k[i + j] = k[i - 16 + j] ^ t[j];
        }
    }
    void next() {
        u8 s[16], t[16];
        for (int i = 0; i < 16; i++) s[i] = counter[i] ^ k[i];
        for (int r = 1; r <= 10; r++) {
            for (int i = 0; i < 16; i++) t[i] = box[s[(i + 4 * (i % 4)) % 16]];
            for (int c = 0; c < 16; c += 4) {
                const u8 a = t[c], b = t[c + 1], d = t[c + 2], e = t[c + 3], all = u8(a ^ b ^ d ^ e);
                if (r < 10) { t[c] ^= all ^ x2(a ^ b); t[c + 1] ^= all ^ x2(b ^ d); t[c + 2] ^= all ^ x2(d ^ e); t[c + 3] ^= all ^ x2(e ^ a); }
            }
            for (int i = 0; i < 16; i++) s[i] = t[i] ^ k[r * 16 + i];
        }
        memcpy(pad, s, 16);
        used = 0;
        for (int i = 15; i >= 8 && !++counter[i]; i--) {}
    }
};
AesCtr::AesCtr(const u8 key[16], const u8 counter[16]) : p(std::make_unique<Impl>()) { p->setup(key); memcpy(p->counter, counter, 16); seek(0); }
AesCtr::~AesCtr() = default;
void AesCtr::seek(u64 off) {
    for (int i = 0; i < 8; i++) p->counter[8 + i] = u8(off >> 4 >> (56 - 8 * i));
    p->next();
    p->used = off & 15;
}
void AesCtr::run(void* d, size_t n) { for (u8* q = static_cast<u8*>(d); n--; q++) { if (p->used == 16) p->next(); *q ^= p->pad[p->used++]; } }

// ---- files ----
namespace {
Err fromErrno() {
    switch (errno) {
        case ENOENT: case ENOTDIR: return Err::NotFound;
        case EEXIST: case ENOTEMPTY: return Err::Exists;
        case ENOSPC: return Err::Full;
        case EFBIG: return Err::TooLarge;
        default: return Err::Io;
    }
}
struct HostFile : RawFile {
    HostFile(int f, HostFs& h) : fd(f), fs(h) {}
    ~HostFile() override { close(fd); }
    int fd;
    HostFs& fs;
    u64 size() override { struct stat s; return fstat(fd, &s) ? 0 : u64(s.st_size); }
    Err read(u64 off, void* b, size_t n, size_t* got) override { const ssize_t r = pread(fd, b, n, off_t(off)); *got = r < 0 ? 0 : size_t(r); return r < 0 ? fromErrno() : Err::Ok; }
    Err write(u64 off, const void* b, size_t n) override {
        if (off + n > fs.failAfter) return Err::Io;
        if (fs.slowMs) usleep(useconds_t(fs.slowMs) * 1000);
        return pwrite(fd, b, n, off_t(off)) == ssize_t(n) ? Err::Ok : fromErrno();
    }
    Err flush() override { return Err::Ok; }
};
}

Err HostFs::list(const std::string& dir, std::vector<Entry>& out) {
    DIR* d = opendir((root + dir).c_str());
    if (!d) return fromErrno();
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        struct stat s;
        if (!::stat(joinPath(root + dir, n).c_str(), &s)) out.push_back({n, S_ISDIR(s.st_mode), S_ISDIR(s.st_mode) ? 0 : u64(s.st_size)});
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    return Err::Ok;
}
Err HostFs::stat(const std::string& p, Entry& o) {
    struct stat s;
    if (::stat((root + p).c_str(), &s)) return fromErrno();
    o = {baseName(p), S_ISDIR(s.st_mode), S_ISDIR(s.st_mode) ? 0 : u64(s.st_size)};
    return Err::Ok;
}
std::string HostFs::date(const std::string& p) {
    struct stat s;
    if (::stat((root + p).c_str(), &s)) return {};
    char b[32];
    tm t;
    gmtime_r(&s.st_mtime, &t);
    strftime(b, sizeof b, "%Y%m%dT%H%M%S", &t);
    return b;
}
Err HostFs::mkdir(const std::string& p) { return ::mkdir((root + p).c_str(), 0755) ? fromErrno() : Err::Ok; }
Err HostFs::removeFile(const std::string& p) { return unlink((root + p).c_str()) ? fromErrno() : Err::Ok; }
Err HostFs::removeTree(const std::string& p) { std::error_code e; std::filesystem::remove_all(root + p, e); return e ? Err::Io : Err::Ok; }
Err HostFs::rename(const std::string& a, const std::string& b, bool) {
    struct stat s;
    if (!::stat((root + b).c_str(), &s)) return Err::Exists;            // the console refuses too
    return ::rename((root + a).c_str(), (root + b).c_str()) ? fromErrno() : Err::Ok;
}
Err HostFs::space(u64* t, u64* f) { *t = 256ull << 30; *f = freeSpace; return Err::Ok; }
Err HostFs::create(const std::string& p, u64 n, bool big) {
    if (n > maxPlain && !big) return Err::TooLarge;
    const int fd = ::open((root + p).c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) return fromErrno();
    const int r = ftruncate(fd, off_t(n));
    close(fd);
    if (big) bigFiles++;
    return r ? fromErrno() : Err::Ok;
}
Err HostFs::open(const std::string& p, bool w, std::unique_ptr<RawFile>& o) {
    struct stat s;
    if (!::stat((root + p).c_str(), &s) && S_ISDIR(s.st_mode)) return Err::NotFound;
    const int fd = ::open((root + p).c_str(), w ? O_RDWR : O_RDONLY);
    if (fd < 0) return fromErrno();
    o = std::make_unique<HostFile>(fd, *this);
    return Err::Ok;
}

void randomBytes(void* d, size_t n) { if (getrandom(d, n, 0) != ssize_t(n)) abort(); }
bool HostWeb::fetch(const std::string& url, const std::function<bool(const u8*, size_t, u64)>& take, const std::atomic<bool>& stop, Fetched* out, std::string*) {
    asked++;
    std::string at = url;
    for (int i = 0; i < 6; i++) {
        Answer a;
        { std::lock_guard g(internetMutex); const auto it = internet.find(at); if (it == internet.end()) return false; a = it->second; }
        if (!a.leads.empty()) { out->hops.push_back(at = a.leads); continue; }
        out->status = a.status;
        if (a.status != 200) return true;
        for (size_t p = 0; p < a.data.size();) {
            if (stop || p >= a.breaks) return false;
            if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(slow));
            const size_t n = std::min<size_t>(16384, a.data.size() - p);
            if (!take(reinterpret_cast<const u8*>(a.data.data()) + p, n, a.noSize ? 0 : a.data.size())) return false;
            p += n;
        }
        return true;
    }
    return false;
}

std::vector<u8> HostWeb::page(const std::string& n) {
    std::ifstream f(pages + (n == "index.html" ? "/web/index.html" : "/appicon.png"), std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

}  // namespace nxd
