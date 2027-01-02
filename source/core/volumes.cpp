// SPDX-License-Identifier: GPL-2.0-only
#include "core/volumes.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <sys/iosupport.h>
#endif

namespace nxd {

// ---- one drive ----

Err PosixFs::error() const {
    if (life->gone) return Err::Gone;
    switch (errno) {
        case ENOENT: case ENOTDIR: return Err::NotFound;
        case EEXIST: case ENOTEMPTY: return Err::Exists;
        case ENOSPC: case EDQUOT: return Err::Full;
        case EROFS: return Err::ReadOnly;
        case EINVAL: case ENAMETOOLONG: case EILSEQ: return Err::BadName;
        case EFBIG: return Err::Fat32;
        case EBUSY: case EMFILE: case ENFILE: return Err::Busy;
        case ENODEV: case ENXIO: case ENOSYS: return Err::Gone;           // ENOSYS: the system has already forgotten the drive
        default: return Err::DriveIo;
    }
}

namespace {
class PosixFile : public RawFile {
public:
    PosixFile(int fd, u64 size, std::shared_ptr<PosixFs::Life> l) : fd_(fd), size_(size), life_(std::move(l)) { life_->open++; }
    ~PosixFile() override { if (!life_->gone) ::close(fd_); life_->open--; }
    u64 size() override { return size_; }
    Err read(u64 off, void* buf, size_t n, size_t* got) override {
        *got = 0;
        if (life_->gone) return Err::Gone;
        if (off >= size_) return Err::Ok;
        n = size_t(std::min<u64>(n, size_ - off));
        std::lock_guard g(m_);
        if (at_ != off && ::lseek(fd_, off_t(off), SEEK_SET) != off_t(off)) { at_ = ~0ull; return fault(); }
        at_ = off;
        while (*got < n) {
            const ssize_t r = ::read(fd_, static_cast<char*>(buf) + *got, n - *got);
            if (r < 0) { at_ = ~0ull; return fault(); }
            if (!r) break;
            *got += size_t(r);
            at_ += u64(r);
        }
        return *got ? Err::Ok : fault();                                    // inside the file there is always something to read
    }
    Err write(u64 off, const void* buf, size_t n) override {
        if (life_->gone) return Err::Gone;
        std::lock_guard g(m_);
        if (at_ != off && ::lseek(fd_, off_t(off), SEEK_SET) != off_t(off)) { at_ = ~0ull; return fault(); }
        at_ = off;
        for (size_t done = 0; done < n;) {
            errno = 0;
            const ssize_t r = ::write(fd_, static_cast<const char*>(buf) + done, n - done);
            if (r <= 0) { const bool full = errno == ENOSPC || (!r && !errno); at_ = ~0ull; return life_->gone ? Err::Gone : full ? Err::Full : fault(); }
            done += size_t(r);
            at_ += u64(r);
        }
        size_ = std::max(size_, off + n);
        return Err::Ok;
    }
    Err flush() override { return life_->gone ? Err::Gone : ::fsync(fd_) ? fault() : Err::Ok; }
private:
    Err fault() const { return life_->gone || errno == ENODEV || errno == ENXIO || errno == ENOSYS || errno == EBADF ? Err::Gone : errno == ENOSPC ? Err::Full : errno == EROFS ? Err::ReadOnly : Err::DriveIo; }
    int fd_;
    u64 size_, at_ = ~0ull;
    std::mutex m_;
    std::shared_ptr<PosixFs::Life> life_;
};
// A file that Windows has marked "read-only" can't be deleted before the mark is off. Whoever gets here has said yes to deleting.
bool unmark(const std::string& p) {
#ifdef __SWITCH__
    return errno == EACCES && !::chmod(p.c_str(), 0);                       // for these drives the number means the marks of DOS
#else
    (void)p;
    return false;
#endif
}
bool own(const char* n) { return !strcmp(n, ".") || !strcmp(n, ".."); }
}

Err PosixFs::list(const std::string& dir, std::vector<Entry>& out) {
    out.clear();
    if (life->gone) return Err::Gone;
    DIR* d = opendir(at(dir).c_str());
    if (!d) return error();
#ifdef __SWITCH__
    // Asked directly: the C function cuts names after 255 bytes (85 Japanese letters), and doesn't tell the size.
    DIR_ITER* it = d->dirData;
    const devoptab_t* dev = devoptab_list[it->device];
    std::vector<char> name(4096);
    struct stat st{};
    while (dev->dirnext_r) {
        _reent* r = _REENT;
        r->deviceData = dev->deviceData;
        memset(&st, 0, sizeof st);
        if (dev->dirnext_r(r, it, name.data(), &st)) break;
        if (!own(name.data())) out.push_back({name.data(), S_ISDIR(st.st_mode), S_ISDIR(st.st_mode) ? 0 : u64(st.st_size)});
        if (life->gone) break;
    }
#else
    while (const dirent* e = readdir(d)) {
        struct stat st;
        if (!own(e->d_name) && !::stat((at(dir) + "/" + e->d_name).c_str(), &st)) out.push_back({e->d_name, S_ISDIR(st.st_mode), S_ISDIR(st.st_mode) ? 0 : u64(st.st_size)});
    }
#endif
#ifdef __SWITCH__
    if (life->gone) { out.clear(); return Err::Gone; }                      // nothing may touch it any more, not even to close it
#endif
    closedir(d);
    if (life->gone) { out.clear(); return Err::Gone; }
    return Err::Ok;
}

Err PosixFs::stat(const std::string& path, Entry& o) {
    if (life->gone) return Err::Gone;
    if (path.empty() || path == "/") { o = {"", true, 0}; return Err::Ok; }
    struct stat st;
    if (::stat(at(path).c_str(), &st)) return error();
    o = {baseName(path), S_ISDIR(st.st_mode), S_ISDIR(st.st_mode) ? 0 : u64(st.st_size)};
    return Err::Ok;
}

std::string PosixFs::date(const std::string& path) {
    struct stat st;
    tm d;
    char b[24];
    if (life->gone || path.empty() || path == "/" || ::stat(at(path).c_str(), &st) || st.st_mtime <= 0) return {};
    const time_t t = st.st_mtime;
    return localtime_r(&t, &d) && strftime(b, sizeof b, "%Y%m%dT%H%M%S", &d) == 15 ? b : "";
}

Err PosixFs::mkdir(const std::string& p) { return life->gone ? Err::Gone : readOnly_ ? Err::ReadOnly : ::mkdir(at(p).c_str(), 0777) ? error() : Err::Ok; }
Err PosixFs::removeFile(const std::string& p) {
    if (life->gone) return Err::Gone;
    if (readOnly_) return Err::ReadOnly;
    return ::unlink(at(p).c_str()) && !(unmark(at(p)) && !::unlink(at(p).c_str())) ? error() : Err::Ok;
}
Err PosixFs::removeTree(const std::string& p) {
    if (p.empty() || p == "/") return Err::Protected;
    std::vector<Entry> kids;
    if (const Err e = list(p, kids); e != Err::Ok) return e;
    for (const Entry& k : kids) if (const Err e = k.dir ? removeTree(p + "/" + k.name) : removeFile(p + "/" + k.name); e != Err::Ok) return e;
    return readOnly_ ? Err::ReadOnly : ::rmdir(at(p).c_str()) && !(unmark(at(p)) && !::rmdir(at(p).c_str())) ? error() : Err::Ok;
}
Err PosixFs::rename(const std::string& a, const std::string& b, bool) {
    if (life->gone) return Err::Gone;
    if (readOnly_) return Err::ReadOnly;
    struct stat there;
    if (lower(a) != lower(b) && !::stat(at(b).c_str(), &there)) return Err::Exists;        // some systems would just replace it
    return ::rename(at(a).c_str(), at(b).c_str()) ? error() : Err::Ok;
}
Err PosixFs::space(u64* total, u64* free) {
    if (life->gone) return Err::Gone;
    struct statvfs v;
    if (::statvfs(at("/").c_str(), &v)) return error();
    *total = u64(v.f_blocks) * v.f_frsize;
    *free = u64(v.f_bavail) * v.f_frsize;
    return capacity_ > (1ull << 41) ? Err::Unsupported : Err::Ok;          // over 2 TB the library below counts wrong: better no number
}
Err PosixFs::create(const std::string& path, u64 size, bool) {
    if (life->gone) return Err::Gone;
    if (readOnly_) return Err::ReadOnly;
    if (size > largest(path)) return Err::Fat32;
    const int fd = ::open(at(path).c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return error();
    ::close(fd);
    return Err::Ok;
}
Err PosixFs::open(const std::string& path, bool write, std::unique_ptr<RawFile>& out) {
    if (life->gone) return Err::Gone;
    if (write && readOnly_) return Err::ReadOnly;
    struct stat st;
    if (::stat(at(path).c_str(), &st)) return error();
    if (S_ISDIR(st.st_mode)) return Err::NotFound;
    const int fd = ::open(at(path).c_str(), write ? O_RDWR : O_RDONLY);
    if (fd < 0) return error();
    out = std::make_unique<PosixFile>(fd, u64(st.st_size), life);
    return Err::Ok;
}

// ---- the card and the drives ----

int Volumes::slotOf(const std::string& p) {
    return p.size() >= 6 && p.starts_with("/usb") && p[4] >= '1' && p[4] < '1' + kMost && p[5] == ':' && (p.size() == 6 || p[6] == '/') ? p[4] - '0' : 0;
}
std::vector<Volume> Volumes::all() { std::lock_guard g(m_); return volumes_; }
bool Volumes::find(const std::string& path, Volume* out) {
    const int s = slotOf(path);
    if (!s) return false;
    std::lock_guard g(m_);
    for (const Volume& v : volumes_) if (v.slot == s) { if (out) *out = v; return true; }
    return false;
}
void Volumes::plug(Volume v) {
    std::lock_guard g(m_);
    for (v.slot = 1; v.slot <= kMost; v.slot++) if (std::none_of(volumes_.begin(), volumes_.end(), [&](const Volume& x) { return x.slot == v.slot; })) break;
    if (v.slot > kMost) { logLine("drive: no room for another one"); return; }
    if (v.name.empty()) v.name = "USB Drive";
    const std::string plain = v.name;
    for (int i = 2; std::any_of(volumes_.begin(), volumes_.end(), [&](const Volume& x) { return x.name == v.name; }); i++) v.name = plain + " " + std::to_string(i);
    logLine("drive: %s is there, %s%s", v.path().c_str(), v.format.c_str(), v.readOnly ? ", read only" : "");
    volumes_.push_back(v);
    std::sort(volumes_.begin(), volumes_.end(), [](const Volume& a, const Volume& b) { return a.slot < b.slot; });
    news_.push_back({true, v});
    generation_++;
}
void Volumes::unplug(const std::string& key) {
    std::lock_guard g(m_);
    for (auto it = volumes_.begin(); it != volumes_.end(); ++it) {
        if (it->key != key) continue;
        it->fs->life->gone = true;
        logLine("drive: %s is gone, %d files were open", it->path().c_str(), int(it->fs->life->open));
        news_.push_back({false, *it});
        volumes_.erase(it);
        generation_++;
        return;
    }
}
bool Volumes::takeNews(News* n) {
    std::lock_guard g(m_);
    if (news_.empty()) return false;
    *n = news_.front();
    news_.erase(news_.begin());
    return true;
}
void Volumes::measure() {
    for (const Volume& v : all()) {
        u64 total = 0, free = 0;
        const Err e = v.fs->space(&total, &free);
        if (e != Err::Ok) total = free = 0;
        std::lock_guard g(m_);
        for (Volume& x : volumes_) if (x.fs == v.fs) { x.total = total; x.free = free; }
    }
}

Err Volumes::way(const std::string& path, Way* w) {
    const int s = slotOf(path);
    if (!s) { w->fs = &card_; w->path = path; return Err::Ok; }
    std::lock_guard g(m_);
    for (const Volume& v : volumes_) if (v.slot == s) { w->hold = v.fs; w->fs = v.fs.get(); w->path = path.size() == 6 ? "/" : path.substr(6); return Err::Ok; }
    return Err::Gone;
}
Err Volumes::list(const std::string& d, std::vector<Entry>& out) { Way w; const Err e = way(d, &w); return e != Err::Ok ? e : w.fs->list(w.path, out); }
Err Volumes::stat(const std::string& p, Entry& out) {
    Way w;
    if (const Err e = way(p, &w); e != Err::Ok) return e;
    const Err e = w.fs->stat(w.path, out);
    if (isDrive(p)) out.name = baseName(p);
    return e;
}
std::string Volumes::date(const std::string& p) { Way w; return way(p, &w) != Err::Ok ? "" : w.fs->date(w.path); }
Err Volumes::mkdir(const std::string& p) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : isDrive(p) ? Err::Exists : w.fs->mkdir(w.path); }
Err Volumes::removeFile(const std::string& p) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : w.fs->removeFile(w.path); }
Err Volumes::removeTree(const std::string& p) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : isDrive(p) ? Err::Protected : w.fs->removeTree(w.path); }
Err Volumes::rename(const std::string& a, const std::string& b, bool dir) {
    Way x, y;
    if (isDrive(a) || isDrive(b)) return Err::Protected;
    if (const Err e = way(a, &x); e != Err::Ok) return e;
    if (const Err e = way(b, &y); e != Err::Ok) return e;
    return x.fs != y.fs ? Err::Unsupported : x.fs->rename(x.path, y.path, dir);
}
Err Volumes::spaceAt(const std::string& p, u64* t, u64* f) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : w.fs->space(t, f); }
Err Volumes::create(const std::string& p, u64 n, bool big) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : w.fs->create(w.path, n, big); }
Err Volumes::open(const std::string& p, bool wr, std::unique_ptr<RawFile>& out) { Way w; const Err e = way(p, &w); return e != Err::Ok ? e : w.fs->open(w.path, wr, out); }
bool Volumes::reserves(const std::string& p) { Way w; return way(p, &w) != Err::Ok || w.fs->reserves(w.path); }
u64 Volumes::largest(const std::string& p) { Way w; return way(p, &w) != Err::Ok ? ~0ull : w.fs->largest(w.path); }

}  // namespace nxd
