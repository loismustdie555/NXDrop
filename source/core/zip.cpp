// SPDX-License-Identifier: GPL-2.0-only
#include "core/zip.hpp"
#include "core/hash.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

namespace nxd {

namespace {
constexpr u32 kLocal = 0x04034b50, kCentral = 0x02014b50, kEnd = 0x06054b50;
constexpr size_t kLocalSize = 30, kCentralSize = 46, kEndSize = 22, kPiece = 1024 * 1024;
constexpr u64 kMost = 0xFFFFFFF0ull;
u16 u16At(const u8* p) { return u16(p[0] | p[1] << 8); }
u32 u32At(const u8* p) { return u32(u16At(p)) | u32(u16At(p + 2)) << 16; }
void add16(std::vector<u8>& o, u32 v) { o.push_back(u8(v)); o.push_back(u8(v >> 8)); }
void add32(std::vector<u8>& o, u32 v) { add16(o, v); add16(o, v >> 16); }

Err readAll(RawFile& f, u64 at, void* to, size_t n) {
    u8* p = static_cast<u8*>(to);
    while (n) {
        size_t got = 0;
        if (const Err e = f.read(at, p, n, &got); e != Err::Ok) return e;
        if (!got) return Err::Damaged;
        p += got; at += got; n -= got;
    }
    return Err::Ok;
}
bool safeName(const std::string& n) {
    if (n.empty() || n[0] == '/' || n.find(':') != std::string::npos || n.size() > 700) return false;
    for (size_t i = 0; i < n.size();) {
        const size_t end = std::min(n.find('/', i), n.size());
        const std::string part = n.substr(i, end - i);
        if (part.empty() || part == "." || part == "..") return false;
        i = end + 1;
    }
    return std::none_of(n.begin(), n.end(), [](char c) { return u8(c) < 32; });
}
}

struct ZipWriter::Packer { z_stream z{}; std::vector<u8> out = std::vector<u8>(256 * 1024); };

ZipWriter::ZipWriter(RawFile& out, bool pack, const std::string& s) : out_(out), pack_(pack), buf_(kPiece) {
    if (s.size() == 15) {
        auto n = [&](size_t at, size_t k) { return atoi(s.substr(at, k).c_str()); };
        if (n(0, 4) >= 1980) date_ = u16((n(0, 4) - 1980) << 9 | n(4, 2) << 5 | n(6, 2));
        time_ = u16(n(9, 2) << 11 | n(11, 2) << 5 | n(13, 2) / 2);
    }
    if (!date_) date_ = 1 << 5 | 1;
}
ZipWriter::~ZipWriter() { if (z_) deflateEnd(&z_->z); }

Err ZipWriter::flush() {
    if (!fill_) return Err::Ok;
    const Err e = out_.write(at_, buf_.data(), fill_);
    at_ += fill_;
    fill_ = 0;
    return e;
}

Err ZipWriter::put(const void* d, size_t n) {
    if (size() + n > kMost) return Err::TooLarge;
    const u8* p = static_cast<const u8*>(d);
    while (n) {
        const size_t k = std::min(n, buf_.size() - fill_);
        memcpy(buf_.data() + fill_, p, k);
        fill_ += k; p += k; n -= k;
        if (fill_ == buf_.size()) if (const Err e = flush(); e != Err::Ok) return e;
    }
    return Err::Ok;
}

void ZipWriter::header(std::vector<u8>& o, const ZipItem& i, bool central) const {
    add32(o, central ? kCentral : kLocal);
    if (central) add16(o, 20);
    add16(o, 20);
    add16(o, 0x800);                                     // the name is UTF-8
    add16(o, i.method);
    add16(o, time_); add16(o, date_);
    add32(o, i.crc); add32(o, u32(i.packed)); add32(o, u32(i.size));
    add16(o, u32(i.name.size())); add16(o, 0);
    if (central) { add16(o, 0); add16(o, 0); add16(o, 0); add32(o, i.dir() ? 0x10 : 0x20); add32(o, u32(i.at)); }
    o.insert(o.end(), i.name.begin(), i.name.end());
}

Err ZipWriter::folder(const std::string& name) {
    ZipItem i;
    i.name = name + "/";
    i.at = size();
    std::vector<u8> h;
    header(h, i, false);
    items_.push_back(i);
    return put(h.data(), h.size());
}

Err ZipWriter::begin(const std::string& name) {
    if (items_.size() >= 65000) return Err::TooLarge;
    ZipItem i;
    i.name = name;
    i.at = size();
    i.method = pack_ ? 8 : 0;
    std::vector<u8> h;
    header(h, i, false);
    items_.push_back(i);
    if (pack_) {
        z_ = std::make_unique<Packer>();
        if (deflateInit2(&z_->z, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) { z_.reset(); return Err::Io; }
    }
    return put(h.data(), h.size());
}

Err ZipWriter::write(const void* d, size_t n) {
    ZipItem& i = items_.back();
    i.crc = nxd::crc32(i.crc, d, n);
    i.size += n;
    if (!z_) return put(d, n);
    z_->z.next_in = static_cast<Bytef*>(const_cast<void*>(d));
    z_->z.avail_in = uInt(n);
    while (z_->z.avail_in) {
        z_->z.next_out = z_->out.data();
        z_->z.avail_out = uInt(z_->out.size());
        deflate(&z_->z, Z_NO_FLUSH);
        if (const Err e = put(z_->out.data(), z_->out.size() - z_->z.avail_out); e != Err::Ok) return e;
    }
    return Err::Ok;
}

Err ZipWriter::end() {
    ZipItem& i = items_.back();
    if (z_) {
        for (int rc = Z_OK; rc != Z_STREAM_END;) {
            z_->z.next_out = z_->out.data();
            z_->z.avail_out = uInt(z_->out.size());
            rc = deflate(&z_->z, Z_FINISH);
            if (const Err e = put(z_->out.data(), z_->out.size() - z_->z.avail_out); e != Err::Ok) return e;
        }
        deflateEnd(&z_->z);
        z_.reset();
    }
    i.packed = size() - i.at - kLocalSize - i.name.size();
    // The numbers were not known when the header was written.
    std::vector<u8> h;
    header(h, i, false);
    if (i.at >= at_) { memcpy(buf_.data() + (i.at - at_), h.data(), h.size()); return Err::Ok; }
    if (const Err e = flush(); e != Err::Ok) return e;
    return out_.write(i.at, h.data(), h.size());
}

Err ZipWriter::finish(const std::string& comment) {
    const u64 start = size();
    std::vector<u8> o;
    for (const ZipItem& i : items_) header(o, i, true);
    const u32 n = u32(items_.size()), central = u32(o.size());
    add32(o, kEnd); add16(o, 0); add16(o, 0); add16(o, n); add16(o, n); add32(o, central); add32(o, u32(start));
    const size_t c = std::min<size_t>(comment.size(), 65535);
    add16(o, u32(c));
    o.insert(o.end(), comment.begin(), comment.begin() + long(c));
    if (const Err e = put(o.data(), o.size()); e != Err::Ok) return e;
    if (const Err e = flush(); e != Err::Ok) return e;
    return out_.flush();
}

u64 ZipWriter::plainSize(const std::vector<std::pair<std::string, u64>>& files, size_t comment) {
    u64 n = kEndSize + comment;
    for (const auto& [name, size] : files) n += kLocalSize + kCentralSize + 2 * name.size() + size;
    return n;
}

Err ZipReader::open(RawFile& f) {
    f_ = &f;
    items_.clear();
    const u64 size = f.size();
    if (size < kEndSize) return Err::Damaged;
    std::vector<u8> tail(size_t(std::min<u64>(size, kEndSize + 65535)));
    const u64 base = size - tail.size();
    if (const Err e = readAll(f, base, tail.data(), tail.size()); e != Err::Ok) return e;
    size_t end = tail.size() - kEndSize + 1;
    while (end-- > 0) if (u32At(&tail[end]) == kEnd && end + kEndSize + u16At(&tail[end + 20]) <= tail.size()) break;
    if (end == size_t(-1)) return Err::Damaged;
    const u8* e0 = &tail[end];
    const u32 n = u16At(e0 + 10), listSize = u32At(e0 + 12);
    const u64 list = u32At(e0 + 16);
    comment_.assign(reinterpret_cast<const char*>(e0 + kEndSize), u16At(e0 + 20));
    if (n == 0xFFFF || list == 0xFFFFFFFF) return Err::TooLarge;                   // ZIP64: no save is that large
    if (list + listSize > base + end) return Err::Damaged;
    std::vector<u8> c(listSize);
    if (const Err e = readAll(f, list, c.data(), c.size()); e != Err::Ok) return e;
    size_t at = 0;
    for (u32 k = 0; k < n; k++) {
        if (at + kCentralSize > c.size() || u32At(&c[at]) != kCentral) return Err::Damaged;
        const u8* p = &c[at];
        const size_t name = u16At(p + 28), more = size_t(u16At(p + 30)) + u16At(p + 32);
        if (at + kCentralSize + name + more > c.size()) return Err::Damaged;
        ZipItem i;
        i.method = u16At(p + 10);
        i.crc = u32At(p + 16); i.packed = u32At(p + 20); i.size = u32At(p + 24); i.at = u32At(p + 42);
        i.name.assign(reinterpret_cast<const char*>(p + kCentralSize), name);
        std::replace(i.name.begin(), i.name.end(), '\\', '/');
        if (u16At(p + 8) & 1) return Err::Unsupported;                              // with a password
        if (i.method != 0 && i.method != 8) return Err::Unsupported;
        if (!safeName(i.name)) return Err::BadName;
        if (i.at + kLocalSize > list || i.packed > list) return Err::Damaged;
        items_.push_back(std::move(i));
        at += kCentralSize + name + more;
    }
    // Two files with the same name: nobody could say which one counts.
    std::vector<std::string> names;
    for (const ZipItem& i : items_) names.push_back(i.name);
    std::sort(names.begin(), names.end());
    return std::adjacent_find(names.begin(), names.end()) == names.end() ? Err::Ok : Err::Damaged;
}

Err ZipReader::read(const ZipItem& i, const std::function<Err(const u8*, size_t)>& out) {
    if (i.dir()) return Err::Ok;
    u8 h[kLocalSize];
    if (const Err e = readAll(*f_, i.at, h, sizeof h); e != Err::Ok) return e;
    if (u32At(h) != kLocal) return Err::Damaged;
    u64 at = i.at + kLocalSize + u16At(h + 26) + u16At(h + 28);
    if (at + i.packed > f_->size()) return Err::Damaged;
    std::vector<u8> in(size_t(std::min<u64>(i.packed, kPiece)));
    u32 crc = 0;
    u64 size = 0;
    auto give = [&](const u8* d, size_t n) -> Err {
        size += n;
        if (size > i.size) return Err::Damaged;
        crc = nxd::crc32(crc, d, n);
        return n ? out(d, n) : Err::Ok;
    };
    if (i.method == 0) {
        for (u64 left = i.packed; left;) {
            const size_t k = size_t(std::min<u64>(left, in.size()));
            if (const Err e = readAll(*f_, at, in.data(), k); e != Err::Ok) return e;
            if (const Err e = give(in.data(), k); e != Err::Ok) return e;
            at += k; left -= k;
        }
    } else {
        std::vector<u8> o(kPiece);
        z_stream z{};
        if (inflateInit2(&z, -15) != Z_OK) return Err::Io;
        Err e = Err::Ok;
        int rc = Z_OK;
        bool more = false;                                   // is there still something inside that found no room?
        for (u64 left = i.packed; e == Err::Ok && rc != Z_STREAM_END;) {
            if (!z.avail_in && !more) {
                const size_t k = size_t(std::min<u64>(left, in.size()));
                if (!k) { e = Err::Damaged; break; }
                if ((e = readAll(*f_, at, in.data(), k)) != Err::Ok) break;
                at += k; left -= k;
                z.next_in = in.data();
                z.avail_in = uInt(k);
            }
            z.next_out = o.data();
            z.avail_out = uInt(o.size());
            rc = inflate(&z, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_STREAM_END && !(rc == Z_BUF_ERROR && more)) { e = Err::Damaged; break; }
            more = !z.avail_out;
            e = give(o.data(), o.size() - z.avail_out);
        }
        inflateEnd(&z);
        if (e != Err::Ok) return e;
    }
    return size == i.size && crc == i.crc ? Err::Ok : Err::Damaged;
}

}  // namespace nxd
