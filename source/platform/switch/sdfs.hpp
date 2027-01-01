// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/rawfs.hpp"
#include <switch.h>

namespace nxd {

class SdFs : public RawFs {
public:
    SdFs();
    explicit SdFs(FsFileSystem* fs) : fs_(fs) {}          // any other one, for example a save
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override;
    std::string date(const std::string& path) override;
    Err mkdir(const std::string& path) override;
    Err removeFile(const std::string& path) override;
    Err removeTree(const std::string& path) override;
    Err rename(const std::string& from, const std::string& to, bool dir) override;
    Err space(u64* total, u64* free) override;
    Err create(const std::string& path, u64 size, bool big) override;
    Err open(const std::string& path, bool write, std::unique_ptr<RawFile>& out) override;
private:
    FsFileSystem* fs_;
};

}  // namespace nxd
