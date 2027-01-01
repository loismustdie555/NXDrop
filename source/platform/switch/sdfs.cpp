// NXDrop: the SD card, straight through the console's file system service.
// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/sdfs.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <cstring>
#include <ctime>

namespace nxd {

namespace {
struct Path {                                       // the service always wants a buffer of the full size
    char s[FS_MAX_PATH] = {};
    explicit Path(const std::string& p) { strncpy(s, p.empty() ? "/" : p.c_str(), sizeof s - 1); }
    operator const char*() const { return s; }
};
Err err(Result rc, const char* what, const std::string& path) {
    if (R_SUCCEEDED(rc)) return Err::Ok;
    const u32 d = R_DESCRIPTION(rc);
    if (R_MODULE(rc) == 2) {
        if (d == 1) return Err::NotFound;
        if (d == 2) return Err::Exists;
        if (d == 7) return Err::Busy;
        if (d >= 30 && d <= 45) return Err::Full;
    }
    logLine("sd: %s %s: 2%03u-%04u", what, path.c_str(), unsigned(R_MODULE(rc)), unsigned(d));
    return Err::Io;
}
struct SdFile : RawFile {
    FsFile f;
    std::string path;
    ~SdFile() override { fsFileClose(&f); }
    u64 size() override { s64 n = 0; return R_SUCCEEDED(fsFileGetSize(&f, &n)) ? u64(n) : 0; }
    Err read(u64 off, void* b, size_t n, size_t* got) override {
        u64 r = 0;
        const Result rc = fsFileRead(&f, s64(off), b, n, FsReadOption_None, &r);
        *got = R_SUCCEEDED(rc) ? size_t(r) : 0;
        return err(rc, "read", path);
    }
    Err write(u64 off, const void* b, size_t n) override { return err(fsFileWrite(&f, s64(off), b, n, FsWriteOption_None), "write", path); }
    Err flush() override { return err(fsFileFlush(&f), "flush", path); }
};
}

SdFs::SdFs() : fs_(fsdevGetDeviceFileSystem("sdmc")) {}

Err SdFs::list(const std::string& dir, std::vector<Entry>& out) {
    FsDir d;
    if (const Err e = err(fsFsOpenDirectory(fs_, Path(dir), FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &d), "open folder", dir); e != Err::Ok) return e;
    constexpr s64 kMany = 64;
    std::vector<FsDirectoryEntry> b(kMany);
    Err e = Err::Ok;
    for (s64 n = kMany; e == Err::Ok && n == kMany;) {
        n = 0;
        e = err(fsDirRead(&d, &n, kMany, b.data()), "list", dir);
        for (s64 i = 0; e == Err::Ok && i < n; i++) out.push_back({b[i].name, b[i].type == FsDirEntryType_Dir, b[i].type == FsDirEntryType_Dir ? 0 : u64(b[i].file_size)});
    }
    fsDirClose(&d);
    return e;
}

Err SdFs::stat(const std::string& p, Entry& o) {
    FsDirEntryType t;
    if (const Err e = err(fsFsGetEntryType(fs_, Path(p), &t), "look at", p); e != Err::Ok) return e;
    o = {baseName(p), t == FsDirEntryType_Dir, 0};
    if (o.dir) return Err::Ok;
    std::unique_ptr<RawFile> f;
    const Err e = open(p, false, f);
    if (e == Err::Ok) o.size = f->size();
    return e == Err::Busy ? Err::Ok : e;             // in use by something else: it is there all the same
}

std::string SdFs::date(const std::string& p) {
    FsTimeStampRaw t = {};
    if (R_FAILED(fsFsGetFileTimeStampRaw(fs_, Path(p), &t)) || !t.is_valid || !t.modified) return {};
    // The card keeps the time on the clock; the service hands it out as if it were UTC.
    const time_t s = time_t(t.modified);
    tm x;
    char b[32];
    return gmtime_r(&s, &x) && strftime(b, sizeof b, "%Y%m%dT%H%M%S", &x) == 15 ? b : "";
}

Err SdFs::mkdir(const std::string& p) { return err(fsFsCreateDirectory(fs_, Path(p)), "new folder", p); }
Err SdFs::removeFile(const std::string& p) { return err(fsFsDeleteFile(fs_, Path(p)), "delete", p); }
Err SdFs::removeTree(const std::string& p) { return err(fsFsDeleteDirectoryRecursively(fs_, Path(p)), "delete folder", p); }
Err SdFs::rename(const std::string& a, const std::string& b, bool dir) {
    return err(dir ? fsFsRenameDirectory(fs_, Path(a), Path(b)) : fsFsRenameFile(fs_, Path(a), Path(b)), "rename", a);
}
Err SdFs::space(u64* total, u64* free) {
    s64 t = 0, f = 0;
    Err e = err(fsFsGetTotalSpace(fs_, Path("/"), &t), "size", "/");
    if (e == Err::Ok) e = err(fsFsGetFreeSpace(fs_, Path("/"), &f), "free space", "/");
    *total = u64(t);
    *free = u64(f);
    return e;
}
Err SdFs::create(const std::string& p, u64 n, bool big) { return err(fsFsCreateFile(fs_, Path(p), s64(n), big ? FsCreateOption_BigFile : 0), "create", p); }
Err SdFs::open(const std::string& p, bool w, std::unique_ptr<RawFile>& o) {
    auto f = std::make_unique<SdFile>();
    f->path = p;
    const Err e = err(fsFsOpenFile(fs_, Path(p), w ? FsOpenMode_Write | FsOpenMode_Append : FsOpenMode_Read, &f->f), "open", p);
    if (e != Err::Ok) { f->f = {}; return e; }
    o = std::move(f);
    return Err::Ok;
}

}  // namespace nxd
