// SPDX-License-Identifier: GPL-2.0-only
#include "web/bundle.hpp"
#include "core/hash.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>

namespace nxd {

namespace {
constexpr u64 k32 = 0xFFFFFFFF;
void put16(std::vector<u8>& o, u64 v) { o.push_back(u8(v)); o.push_back(u8(v >> 8)); }
void put32(std::vector<u8>& o, u64 v) { put16(o, v); put16(o, v >> 16); }
void put64(std::vector<u8>& o, u64 v) { put32(o, v); put32(o, v >> 32); }
size_t centralExtra(u64 size, u64 at) { const size_t n = (size >= k32 ? 16 : 0) + (at >= k32 ? 8 : 0); return n ? n + 4 : 0; }
size_t localSize(size_t name, u64 size) { return 30 + name + (size >= k32 ? 20 : 0); }
size_t tailSize(bool dir, u64 size) { return dir ? 0 : size >= k32 ? 24 : 16; }
// "20261231T180900" as ZIP writes it
void stamp(const std::string& t, u16* time, u16* date) {
    *time = 0;
    *date = 1 << 5 | 1;
    if (t.size() < 15) return;
    auto n = [&](size_t at, size_t k) { return atoi(t.substr(at, k).c_str()); };
    const int y = n(0, 4);
    if (y < 1980 || y > 2107) return;
    *date = u16((y - 1980) << 9 | n(4, 2) << 5 | n(6, 2));
    *time = u16(n(9, 2) << 11 | n(11, 2) << 5 | n(13, 2) / 2);
}
}

Err lookInside(Store& s, const std::string& dir, const std::atomic<bool>& stop, Inside& out) {
    std::vector<std::string> todo{dir};
    while (!todo.empty()) {
        const std::string at = std::move(todo.back());
        todo.pop_back();
        std::vector<Entry> all;
        if (stop) return Err::Cancelled;
        if (const Err e = s.list(at, all); e != Err::Ok) return e;
        for (const Entry& e : all) {
            if (e.dir) { out.folders++; todo.push_back(joinPath(at, e.name)); }
            else { out.files++; out.bytes += e.size; }
        }
    }
    return Err::Ok;
}

Err Bundle::gather(Store& s, const std::string& dir, const std::vector<std::string>& names, const std::atomic<bool>& stop) {
    s_ = &s;
    dir_ = dir;
    items_.clear();
    in_ = {};
    auto add = [&](const std::string& n, u64 size, bool folder) {
        if (items_.size() >= kMost || n.size() > 60000) return false;
        items_.push_back({folder ? n + "/" : n, folder ? 0 : size, folder});
        if (folder) in_.folders++; else { in_.files++; in_.bytes += size; }
        return true;
    };
    for (const std::string& n : names) {
        Entry e;
        if (const Err x = s.stat(joinPath(dir, n), e); x != Err::Ok) return x;
        if (!add(n, e.size, e.dir)) return Err::Unsupported;
        if (!e.dir) continue;
        std::vector<std::string> todo{n};
        while (!todo.empty()) {
            const std::string at = std::move(todo.back());
            todo.pop_back();
            std::vector<Entry> all;
            if (stop) return Err::Cancelled;
            if (const Err x = s.list(joinPath(dir, at), all); x != Err::Ok) return x;
            for (const Entry& i : all) {
                if (!add(at + "/" + i.name, i.size, i.dir)) return Err::Unsupported;
                if (i.dir) todo.push_back(at + "/" + i.name);
            }
        }
    }
    return Err::Ok;
}

u64 Bundle::size() const {
    u64 at = 0, list = 0;
    for (const Item& i : items_) {
        list += 46 + i.name.size() + centralExtra(i.size, at);
        at += localSize(i.name.size(), i.size) + i.size + tailSize(i.dir, i.size);
    }
    return at + list + (items_.size() >= 0xFFFF || at >= k32 || list >= k32 ? 76 : 0) + 22;
}

bool Bundle::send(const std::function<bool(const void*, size_t)>& out, const std::function<void(u64)>& progress, std::string* bad) const {
    constexpr size_t kPiece = 64 * 1024, kSmall = 256 * 1024;
    struct Done { u64 at; u32 crc; u16 time, date; };
    std::vector<Done> done;
    done.reserve(items_.size());
    std::vector<u8> buf;                                // many small files go out together
    buf.reserve(kPiece + kSmall + 70000);
    u64 at = 0;
    auto flush = [&](bool all) {
        if (!all && buf.size() < kPiece) return true;
        const bool ok = buf.empty() || out(buf.data(), buf.size());
        buf.clear();
        progress(at);
        return ok;
    };
    for (const Item& i : items_) {
        const std::string path = joinPath(dir_, i.dir ? i.name.substr(0, i.name.size() - 1) : i.name);
        Done d{at, 0, 0, 0};
        stamp(s_->date(path), &d.time, &d.date);
        const bool big = i.size >= k32;
        put32(buf, 0x04034B50); put16(buf, big ? 45 : 20); put16(buf, i.dir ? 0x800 : 0x808); put16(buf, 0);
        put16(buf, d.time); put16(buf, d.date); put32(buf, 0); put32(buf, big ? k32 : 0); put32(buf, big ? k32 : 0);
        put16(buf, i.name.size()); put16(buf, big ? 20 : 0);
        buf.insert(buf.end(), i.name.begin(), i.name.end());
        if (big) { put16(buf, 1); put16(buf, 16); put64(buf, 0); put64(buf, 0); }
        at += localSize(i.name.size(), i.size);
        if (!i.dir) {
            std::unique_ptr<RawFile> f;
            // A file that has grown meanwhile (a log) is sent as long as it was. One that is shorter can't be sent honestly.
            if (s_->open(path, f) != Err::Ok || f->size() < i.size) { *bad = i.name; return false; }
            u64 sent = 0;
            if (i.size <= kSmall) {
                const size_t from = buf.size();
                buf.resize(from + size_t(i.size));
                while (sent < i.size) { size_t got = 0; if (f->read(sent, buf.data() + from + sent, size_t(i.size - sent), &got) != Err::Ok || !got) { *bad = i.name; return false; } sent += got; }
                d.crc = crc32(0, buf.data() + from, size_t(i.size));
                at += i.size;
            } else {
                if (!flush(true)) return false;
                ReadAhead ahead(*f, i.size, 0);
                size_t n = 0;
                while (const u8* p = ahead.next(&n)) {
                    d.crc = crc32(d.crc, p, n);
                    for (size_t k = 0; k < n; k += kPiece) { const size_t m = std::min(kPiece, n - k); if (!out(p + k, m)) return false; at += m; progress(at); }
                    sent += n;
                }
                if (sent != i.size) { *bad = i.name; return false; }
            }
            put32(buf, 0x08074B50); put32(buf, d.crc);
            if (big) { put64(buf, i.size); put64(buf, i.size); } else { put32(buf, i.size); put32(buf, i.size); }
            at += tailSize(false, i.size);
        }
        done.push_back(d);
        if (!flush(false)) return false;
    }
    const u64 listAt = at;
    for (size_t k = 0; k < items_.size(); k++) {
        const Item& i = items_[k];
        const Done& d = done[k];
        const size_t from = buf.size(), extra = centralExtra(i.size, d.at);
        const bool big = i.size >= k32, far = d.at >= k32;
        put32(buf, 0x02014B50); put16(buf, extra ? 45 : 20); put16(buf, extra ? 45 : 20); put16(buf, i.dir ? 0x800 : 0x808); put16(buf, 0);
        put16(buf, d.time); put16(buf, d.date); put32(buf, d.crc); put32(buf, big ? k32 : i.size); put32(buf, big ? k32 : i.size);
        put16(buf, i.name.size()); put16(buf, extra); put16(buf, 0); put16(buf, 0); put16(buf, 0); put32(buf, i.dir ? 0x10 : 0); put32(buf, far ? k32 : d.at);
        buf.insert(buf.end(), i.name.begin(), i.name.end());
        if (extra) { put16(buf, 1); put16(buf, extra - 4); if (big) { put64(buf, i.size); put64(buf, i.size); } if (far) put64(buf, d.at); }
        at += buf.size() - from;
        if (!flush(false)) return false;
    }
    const u64 list = at - listAt, n = items_.size();
    if (n >= 0xFFFF || listAt >= k32 || list >= k32) {
        put32(buf, 0x06064B50); put64(buf, 44); put16(buf, 45); put16(buf, 45); put32(buf, 0); put32(buf, 0); put64(buf, n); put64(buf, n); put64(buf, list); put64(buf, listAt);
        put32(buf, 0x07064B50); put32(buf, 0); put64(buf, at); put32(buf, 1);
        at += 76;
    }
    put32(buf, 0x06054B50); put16(buf, 0); put16(buf, 0); put16(buf, std::min<u64>(n, 0xFFFF)); put16(buf, std::min<u64>(n, 0xFFFF)); put32(buf, std::min(list, k32)); put32(buf, std::min(listAt, k32)); put16(buf, 0);
    at += 22;
    return flush(true);
}

}  // namespace nxd
