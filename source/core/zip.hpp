// NXDrop: ZIP files, for saves. Plain ZIP without encryption, up to 4 GB: every PC can open them.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include <functional>

namespace nxd {

struct ZipItem {
    std::string name;                   // "folder/file"; folders end with a slash
    u64 size = 0, packed = 0, at = 0;   // at: of the item's own header
    u32 crc = 0;
    u16 method = 0;                     // 0: as it is, 8: deflate
    bool dir() const { return !name.empty() && name.back() == '/'; }
};

class ZipWriter {
public:
    // pack: compress. stamp: "20261230T024500", written as the time of every file.
    ZipWriter(RawFile& out, bool pack, const std::string& stamp);
    ~ZipWriter();
    Err folder(const std::string& name);                 // without a slash at the end
    Err begin(const std::string& name);
    Err write(const void* d, size_t n);
    Err end();
    Err finish(const std::string& comment);              // up to 65535 bytes
    u64 size() const { return at_ + fill_; }
    size_t count() const { return items_.size(); }
    // How large a file without compression will be: for telling the size before it is made.
    static u64 plainSize(const std::vector<std::pair<std::string, u64>>& files, size_t comment);
private:
    Err put(const void* d, size_t n);
    Err flush();
    void header(std::vector<u8>& o, const ZipItem& i, bool central) const;
    RawFile& out_;
    bool pack_;
    u16 time_ = 0, date_ = 0;
    std::vector<ZipItem> items_;
    std::vector<u8> buf_;
    size_t fill_ = 0;
    u64 at_ = 0;
    struct Packer;
    std::unique_ptr<Packer> z_;
};

class ZipReader {
public:
    // Reads the list. Names that would lead out of a folder make the whole file unusable.
    Err open(RawFile& f);
    const std::vector<ZipItem>& items() const { return items_; }
    const std::string& comment() const { return comment_; }
    // Hands the contents on in pieces and compares the check sum at the end.
    Err read(const ZipItem& i, const std::function<Err(const u8*, size_t)>& out);
private:
    RawFile* f_ = nullptr;
    std::vector<ZipItem> items_;
    std::string comment_;
};

}  // namespace nxd
