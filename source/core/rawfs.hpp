// NXDrop: the plain file system below everything (libnx on the console, POSIX in the tests).
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"

namespace nxd {

struct Entry {
    std::string name;
    bool dir = false;
    u64 size = 0;
};

struct RawFile {
    virtual ~RawFile() = default;
    virtual u64 size() = 0;
    virtual Err read(u64 off, void* buf, size_t n, size_t* got) = 0;
    virtual Err write(u64 off, const void* buf, size_t n) = 0;
    virtual Err flush() = 0;
};

struct RawFs {
    virtual ~RawFs() = default;
    virtual Err list(const std::string& dir, std::vector<Entry>& out) = 0;
    virtual Err stat(const std::string& path, Entry& out) = 0;
    virtual std::string date(const std::string& path) = 0;    // "20261229T224700", empty if not known
    virtual Err mkdir(const std::string& path) = 0;
    virtual Err removeFile(const std::string& path) = 0;
    virtual Err removeTree(const std::string& path) = 0;
    virtual Err rename(const std::string& from, const std::string& to, bool dir) = 0;
    virtual Err space(u64* total, u64* free) = 0;
    virtual Err spaceAt(const std::string& path, u64* total, u64* free) { (void)path; return space(total, free); }
    virtual bool reserves(const std::string& path) { (void)path; return true; }       // does create() set the size at once?
    virtual u64 largest(const std::string& path) { (void)path; return ~0ull; }        // no file there can be larger
    // big: allow more than 4 GB on a FAT32 card (the console then splits the file by itself)
    virtual Err create(const std::string& path, u64 size, bool big) = 0;
    virtual Err open(const std::string& path, bool write, std::unique_ptr<RawFile>& out) = 0;
};

}  // namespace nxd
