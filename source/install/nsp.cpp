// NXDrop. The formats are documented on switchbrew.org (NSP = "PFS0", XCI and its lists = "HFS0", NCA, CNMT). The order of the steps follows
// what the system's own installer does, as rebuilt in Atmosphere's ncm.
// SPDX-License-Identifier: GPL-2.0-only
#include "install/nsp.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/volumes.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>
#include <zlib.h>

namespace nxd {

namespace {
template <class T> T at(const std::vector<u8>& b, size_t off) { T v{}; if (off + sizeof v <= b.size()) memcpy(&v, b.data() + off, sizeof v); return v; }

bool parseId(const std::string& name, ContentId& id) {
    if (name.size() < 32) return false;
    for (int i = 0; i < 16; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = name[size_t(i) * 2 + k];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        id[i] = u8(v);
    }
    return true;
}

std::string versionText(u32 v) {     // as written in titles: 6 bits, 6 bits, 4 bits, rest
    char b[32];
    snprintf(b, sizeof b, "%u.%u.%u", v >> 26, v >> 20 & 63, v >> 16 & 15);
    return b;
}
bool complete(u64 off, u64 n, u64 size) { return off <= size && n <= size - off; }
u32 comparable(u32 v) { return (v >> 26) << 16 | (v >> 20 & 63) << 8 | (v >> 16 & 15); }
}

bool isTitleFile(const std::string& name) {
    const std::string l = lower(name);
    return endsWith(l, ".nsp") || endsWith(l, ".nsz") || endsWith(l, ".xci") || endsWith(l, ".xcz");
}

// ---- the title's description ----

Err parseMeta(const std::vector<u8>& f, Meta& m) {
    // 0x00 id, 0x08 version, 0x0C type, 0x0E size of the extra part, 0x10 parts, 0x12 metas, 0x14 attributes, 0x20 extra part
    if (f.size() < 0x20) return Err::Damaged;
    m.key.id = at<u64>(f, 0);
    m.key.version = at<u32>(f, 8);
    m.key.type = f[0xC];
    m.key.installType = 0;
    const u16 ext = at<u16>(f, 0xE), parts = at<u16>(f, 0x10), metas = at<u16>(f, 0x12);
    const size_t first = 0x20 + size_t(ext), after = first + size_t(parts) * 0x38, end = after + size_t(metas) * 0x10;
    if (f.size() < end) return Err::Damaged;
    m.extended.assign(f.begin() + 0x20, f.begin() + long(first));
    m.infos.assign(f.begin() + long(after), f.begin() + long(end));
    switch (m.key.type) {
        case kApplication: m.application = m.key.id; m.needsSystem = ext >= 12 ? at<u32>(f, 0x28) : 0; break;
        case kPatch:       m.application = ext >= 8 ? at<u64>(f, 0x20) : m.key.id & ~u64(0xFFF); m.needsSystem = ext >= 12 ? at<u32>(f, 0x28) : 0; break;
        case kAddOn:       m.application = ext >= 8 ? at<u64>(f, 0x20) : 0; break;
        case kDataPatch:   m.application = ext >= 16 ? at<u64>(f, 0x28) : 0; break;
        case kDelta:       return Err::Unsupported;
        default:           return Err::SystemTitle;
    }
    if (!m.application) return Err::Damaged;
    m.parts.clear();
    for (size_t i = 0; i < parts; i++) {
        Meta::Part p;
        memcpy(p.hash.data(), f.data() + first + i * 0x38, 0x20);
        memcpy(&p.info, f.data() + first + i * 0x38 + 0x20, 0x18);
        if (p.info.type != kDeltaFragment) m.parts.push_back(p);
    }
    m.header.assign(8, 0);
    memcpy(m.header.data(), f.data() + 0xE, 7);      // the last byte says where it is stored: 0
    return Err::Ok;
}

std::vector<u8> Meta::record(const ContentInfo& self) const {
    std::vector<u8> r = header;
    const u16 count = u16(parts.size() + 1);
    memcpy(r.data() + 2, &count, 2);
    r.insert(r.end(), extended.begin(), extended.end());
    auto put = [&](const ContentInfo& i) { const u8* p = reinterpret_cast<const u8*>(&i); r.insert(r.end(), p, p + sizeof i); };
    put(self);
    for (const Part& p : parts) put(p.info);
    r.insert(r.end(), infos.begin(), infos.end());
    return r;
}

// ---- the stream ----

NspSink::NspSink(std::unique_ptr<Target> t, u64 size) : t_(std::move(t)), size_(size) { want(0, 16); }

NspSink::~NspSink() {
    for (Part& p : parts_) if (p.created) t_->dropPart(p.id);
}

Err NspSink::fail(Err e, std::string why) {
    failed_ = e;
    if (note_.empty()) note_ = why.empty() ? errText(e) : std::move(why);
    logLine("install: %s (%s)", note_.c_str(), t_->lastError().c_str());
    return e;
}

// The start of the file says which parts it holds and where. An NSP has one list. A game card has a head, a list of
// its areas and in the area "secure" the list of the title's parts; "update", "normal" and "logo" are not needed.
void NspSink::want(u64 at, size_t n) { headAt_ = at; headNeed_ = n; head_.clear(); }

Err NspSink::readList() {
    constexpr const char* kNot = "This is not an NSP, NSZ, XCI or XCZ file, only its name says so";
    constexpr size_t kPfs = 24, kHfs = 0x40;
    auto more = [&](size_t n) -> Err {                                  // keep what is there and read on
        if (!complete(headAt_, n, size_)) return damaged();
        headNeed_ = n;
        return Err::Ok;
    };
    auto listSize = [&](size_t entry) -> size_t {                        // 0: nonsense
        const u32 files = at<u32>(head_, 4), names = at<u32>(head_, 8);
        return !files || files > 8192 || names > 4 * 1024 * 1024 ? 0 : 16 + size_t(files) * entry + names;
    };
    auto isHfs = [&] { return memcmp(head_.data(), "HFS0", 4) == 0; };
    switch (step_) {
        case Start:
            if (memcmp(head_.data(), "PFS0", 4) == 0) { step_ = NspList; const size_t n = listSize(kPfs); return n ? more(n) : damaged(); }
            if (size_ < 0x200) return fail(Err::Damaged, kNot);
            step_ = CardHead;
            return more(0x200);
        case CardHead:
        case CardHeadLate: {                                             // some files have the card's keys in front: 0x1000 bytes
            const size_t base = step_ == CardHead ? 0 : 0x1000;
            if (memcmp(head_.data() + base + 0x100, "HEAD", 4) != 0) {
                if (base || size_ < 0x1200) return fail(Err::Damaged, kNot);
                step_ = CardHeadLate;
                return more(0x1200);
            }
            card_ = true;
            const u64 root = at<u64>(head_, base + 0x130);
            if (root > size_ || base + root < head_.size() || !complete(base + root, 16, size_)) return damaged();
            step_ = RootStart;
            want(base + root, 16);
            return Err::Ok;
        }
        case RootStart:
        case SecureStart: {
            const size_t n = isHfs() ? listSize(kHfs) : 0;
            step_ = step_ == RootStart ? RootList : SecureList;
            return n ? more(n) : damaged();
        }
        case RootList: {
            const u32 files = at<u32>(head_, 4), names = at<u32>(head_, 8);
            const char* text = reinterpret_cast<const char*>(head_.data()) + 16 + files * kHfs;
            for (u32 i = 0; i < files; i++) {
                const size_t e = 16 + i * kHfs;
                const u32 n = at<u32>(head_, e + 16);
                if (n >= names || std::string(text + n, strnlen(text + n, names - n)) != "secure") continue;
                const u64 off = at<u64>(head_, e), begin = headAt_ + headNeed_;
                if (!complete(begin, off, size_) || !complete(begin + off, 16, size_)) return damaged();
                step_ = SecureStart;
                want(begin + off, 16);
                return Err::Ok;
            }
            return fail(Err::Unsupported, "This game card file holds no title that can be installed");
        }
        case NspList: return readFiles(kPfs);
        case SecureList: return readFiles(kHfs);
        case Ready: break;
    }
    return Err::Ok;
}

Err NspSink::readFiles(size_t entry) {
    const u32 files = at<u32>(head_, 4), names = at<u32>(head_, 8);
    const u64 begin = headAt_ + headNeed_;
    const char* text = reinterpret_cast<const char*>(head_.data()) + 16 + size_t(files) * entry;
    u64 need = 0;
    for (u32 i = 0; i < files; i++) {
        const size_t e = 16 + size_t(i) * entry;
        Part p;
        const u64 off = at<u64>(head_, e);
        const u32 n = at<u32>(head_, e + 16);
        p.full = p.size = at<u64>(head_, e + 8);
        if (n >= names || !complete(begin, off, size_) || !complete(begin + off, p.size, size_)) return damaged();
        p.name.assign(text + n, strnlen(text + n, names - n));
        p.off = begin + off;
        const std::string l = lower(p.name);
        p.packed = endsWith(l, ".ncz");
        if (p.packed || endsWith(l, ".nca")) {
            if (!parseId(l, p.id)) return fail(Err::Damaged, "The file contains a part with a wrong name");
            p.kind = Part::Content;
            p.isMeta = endsWith(l, p.packed ? ".cnmt.ncz" : ".cnmt.nca");
            need += p.size;
        } else if ((endsWith(l, ".tik") || endsWith(l, ".cert")) && p.size <= 64 * 1024) {
            p.kind = Part::Small;
        }
        parts_.push_back(std::move(p));
    }
    std::sort(parts_.begin(), parts_.end(), [](const Part& a, const Part& b) { return a.off != b.off ? a.off < b.off : a.size < b.size; });
    for (size_t i = 1; i < parts_.size(); i++)
        if (parts_[i].off < parts_[i - 1].off + parts_[i - 1].size) return damaged();
    if (std::none_of(parts_.begin(), parts_.end(), [](const Part& p) { return p.isMeta; })) return fail(Err::Unsupported, "This file holds no title that can be installed");
    if (const Err e = room(need); e != Err::Ok) return e;
    while (cur_ < parts_.size() && parts_[cur_].size == 0) parts_[cur_++].whole = true;
    step_ = Ready;
    return Err::Ok;
}

Err NspSink::room(u64 need) {
    u64 total = 0, free = 0;
    if (t_->space(&total, &free) == Err::Ok && need > free)
        return fail(Err::Full, "Needs " + sizeText(need) + ", but the " + t_->storageName() + " has only " + sizeText(free) + " free");
    return Err::Ok;
}

Err NspSink::startPart(Part& p) {
    if (p.kind != Part::Content) return Err::Ok;
    sha_ = std::make_unique<Sha256>();
    start_.clear();
    partAt_ = 0;
    auto create = [this, &p](u64 size) -> Err {
        p.full = size;
        if (p.packed) if (const Err e = room(size); e != Err::Ok) return e;
        const Err e = t_->createPart(p.id, size);
        if (e != Err::Ok) return fail(e, e == Err::Full ? "" : "The " + t_->storageName() + " refused the new title (" + t_->lastError() + ")");
        p.created = true;
        return Err::Ok;
    };
    if (!p.packed) return create(p.size);
    ncz_ = std::make_unique<NczReader>(create, [this, &p](const u8* d, size_t n) { return put(p, d, n); });
    return Err::Ok;
}

Err NspSink::take(Part& p, const u8* d, size_t n) {
    if (p.kind == Part::Small) p.data.insert(p.data.end(), d, d + n);
    if (p.kind != Part::Content) return Err::Ok;
    if (!p.packed) return put(p, d, n);
    const Err e = ncz_->feed(d, n);
    return e == Err::Ok || failed_ != Err::Ok ? e : fail(e, ncz_->why());
}

Err NspSink::put(Part& p, const u8* d, size_t n) {
    auto write = [&](const u8* b, size_t k) -> Err {
        if (const Err e = t_->writePart(p.id, partAt_, b, k); e != Err::Ok) return fail(e, "Writing to the " + t_->storageName() + " failed (" + t_->lastError() + ")");
        partAt_ += k;
        return Err::Ok;
    };
    if (partAt_ + start_.size() + n > p.full) return damaged();
    sha_->update(d, n);                                                  // the check sum is that of the unchanged part
    if (card_ && partAt_ == 0 && p.full >= Target::kPartHead) {
        const size_t k = std::min(n, Target::kPartHead - start_.size());
        start_.insert(start_.end(), d, d + k);
        d += k; n -= k;
        if (start_.size() < Target::kPartHead) return Err::Ok;
        if (const Err e = t_->unmarkCard(start_.data()); e != Err::Ok)
            return fail(e, e == Err::Damaged ? "The file is damaged (a part has no proper start)" : "The console can't read game card files right now (" + t_->lastError() + ")");
        if (const Err e = write(start_.data(), start_.size()); e != Err::Ok) return e;
        start_.clear();
    }
    return n ? write(d, n) : Err::Ok;
}

Err NspSink::endPart(Part& p) {
    p.whole = true;
    if (p.kind != Part::Content) return Err::Ok;
    if (p.packed) {
        const Err e = ncz_->finish();
        if (e != Err::Ok && failed_ == Err::Ok) fail(e, ncz_->why());
        ncz_.reset();
        if (e != Err::Ok) return e;
    }
    if (partAt_ != p.full) return damaged();
    sha_->finish(p.hash.data());
    // A description has the start of its check sum as its name. The others are compared with the description later.
    if (p.isMeta && memcmp(p.hash.data(), p.id.data(), 16) != 0) return fail(Err::Damaged, "The file is damaged (the title's description doesn't match its check sum)");
    return Err::Ok;
}

Err NspSink::write(const void* data, size_t n) {
    if (failed_ != Err::Ok) return failed_;
    const u8* d = static_cast<const u8*>(data);
    if (n > size_ - at_) return fail(Err::Damaged, "");
    while (n && step_ != Ready) {
        size_t k;
        if (at_ < headAt_) {                                         // areas of the card that aren't needed
            k = size_t(std::min<u64>(n, headAt_ - at_));
        } else {
            k = std::min(n, headNeed_ - head_.size());
            head_.insert(head_.end(), d, d + k);
        }
        d += k; n -= k; at_ += k;
        while (step_ != Ready && head_.size() == headNeed_) if (const Err e = readList(); e != Err::Ok) return e;
    }
    while (n && cur_ < parts_.size()) {
        Part& p = parts_[cur_];
        if (at_ < p.off) {                                           // empty space between two parts
            const size_t k = size_t(std::min<u64>(n, p.off - at_));
            d += k; n -= k; at_ += k;
            continue;
        }
        if (at_ == p.off) if (const Err e = startPart(p); e != Err::Ok) return e;
        const size_t k = size_t(std::min<u64>(n, p.off + p.size - at_));
        if (const Err e = take(p, d, k); e != Err::Ok) return e;
        d += k; n -= k; at_ += k;
        if (at_ == p.off + p.size) {
            if (const Err e = endPart(p); e != Err::Ok) return e;
            do cur_++; while (cur_ < parts_.size() && parts_[cur_].size == 0 && (parts_[cur_].whole = true));
        }
    }
    at_ += n;
    return Err::Ok;
}

Err NspSink::check(bool everything) {
    todo_.clear();
    bool older = false;
    for (Part& p : parts_) {
        if (!p.isMeta) continue;
        std::vector<u8> raw;
        if (const Err e = t_->readMeta(p.id, raw); e != Err::Ok)
            return fail(e, card_ && t_->refusedChanged() ? "This console only accepts unchanged titles. A game card file can't be installed on it (" + t_->lastError() + ")"
                                                         : "The console can't read this title. It may be made for a newer system (" + t_->lastError() + ")");
        Todo x;
        if (const Err e = parseMeta(raw, x.meta); e != Err::Ok) return fail(e, e == Err::Damaged ? "The title's description is damaged" : "");
        x.self.id = p.id;
        x.self.sizeLow = u32(p.full);
        x.self.sizeHigh = u8(p.full >> 32);
        x.self.type = kMeta;
        if (const u32 have = t_->systemVersion(); comparable(x.meta.needsSystem) > have) {
            char b[96];
            snprintf(b, sizeof b, "Needs system version %s. This console has %u.%u.%u", versionText(x.meta.needsSystem).c_str(), have >> 16, have >> 8 & 255, have & 255);
            return fail(Err::TooNew, b);
        }
        bool there = false;
        u32 version = 0;
        if (t_->installedVersion(x.meta.key, &there, &version) == Err::Ok && there) {
            if (version > x.meta.key.version) { older = true; continue; }      // the newer one stays
            if (x.meta.key.type != kPatch || version == x.meta.key.version) info_.installed = "Already installed. Installing again replaces it";
        }
        for (const Meta::Part& want : x.meta.parts) {
            const auto it = std::find_if(parts_.begin(), parts_.end(), [&](const Part& q) { return q.kind == Part::Content && q.id == want.info.id; });
            if (it == parts_.end()) return fail(Err::Damaged, "A part of the title is missing in this file");
            if (((everything || !it->packed) && it->full != want.info.size()) || (everything && it->hash != want.hash)) return fail(Err::Damaged, "The file is damaged (a check sum is wrong). Get it again");
        }
        todo_.push_back(std::move(x));
    }
    if (todo_.empty()) return fail(Err::OlderVersion, "");
    if (older) info_.installed = "A newer update is already installed. It stays";
    // The game itself first, then updates and add-ons.
    std::stable_sort(todo_.begin(), todo_.end(), [](const Todo& a, const Todo& b) { return a.meta.key.type < b.meta.key.type; });
    return Err::Ok;
}

void NspSink::describe() {
    const Meta& m = todo_.front().meta;
    info_.id = m.key.id;
    info_.titles = int(todo_.size());
    info_.kind = m.key.type == kPatch ? "Update" : m.key.type == kApplication ? "Game or program" : "Add-on";
    info_.size = 0;
    for (const Todo& x : todo_) for (const Meta::Part& p : x.meta.parts) info_.size += p.info.size();
    for (const Meta::Part& p : m.parts) {
        if (p.info.type != kControl) continue;
        const auto it = std::find_if(parts_.begin(), parts_.end(), [&](const Part& q) { return q.kind == Part::Content && q.id == p.info.id && q.created; });
        std::vector<u8> nacp;
        if (it != parts_.end() && t_->readControl(p.info.id, m.key.id, nacp, info_.icon) == Err::Ok) parseControl(nacp, info_);
        break;
    }
    if (info_.name.empty()) info_.name = t_->nameOf(m.application);      // an update for a game that is there
    if (info_.version.empty() && m.key.version) info_.version = "v" + std::to_string(m.key.version >> 16);
    title_ = info_.name;
    if (!title_.empty() && m.key.type != kApplication) title_ += " (" + tr(info_.kind.c_str()) + ")";
}

Err NspSink::finish() {
    if (failed_ != Err::Ok) return failed_;
    if (at_ != size_ || step_ != Ready || cur_ < parts_.size()) return fail(Err::CutOff, "The file didn't arrive completely");
    if (const Err e = check(true); e != Err::Ok) return e;
    describe();
    return Err::Ok;
}

Err NspSink::peek(RawFile& f) {
    auto load = [&](u64 off, size_t n, std::vector<u8>& to) -> Err {
        const size_t old = to.size();
        to.resize(old + n);
        for (size_t at = 0; at < n;) {
            size_t got = 0;
            if (const Err e = f.read(off + at, to.data() + old + at, n - at, &got); e != Err::Ok) return fail(e, "");
            if (!got) return damaged();
            at += got;
        }
        return Err::Ok;
    };
    if (size_ < 16) return fail(Err::Damaged, "This is not an NSP, NSZ, XCI or XCZ file, only its name says so");
    while (step_ != Ready) {
        if (const Err e = load(headAt_ + head_.size(), headNeed_ - head_.size(), head_); e != Err::Ok) return e;
        if (const Err e = readList(); e != Err::Ok) return e;
    }
    auto fetch = [&](Part& p) -> Err {
        if (p.size > 64 * 1024 * 1024) return damaged();
        std::vector<u8> all;
        if (const Err e = load(p.off, size_t(p.size), all); e != Err::Ok) return e;
        if (const Err e = startPart(p); e != Err::Ok) return e;
        if (const Err e = take(p, all.data(), all.size()); e != Err::Ok) return e;
        return endPart(p);
    };
    for (Part& p : parts_) if (p.isMeta) if (const Err e = fetch(p); e != Err::Ok) return e;
    if (const Err e = check(false); e != Err::Ok) return e;
    for (const Meta::Part& c : todo_.front().meta.parts)
        if (c.info.type == kControl)
            for (Part& p : parts_) if (p.kind == Part::Content && p.id == c.info.id && !p.created) if (const Err e = fetch(p); e != Err::Ok) return e;
    describe();
    return room(info_.size);                    // now the real size is known, also of compressed files
}

Err NspSink::install() {
    if (failed_ != Err::Ok) return failed_;
    if (todo_.empty() || cur_ < parts_.size()) return fail(Err::CutOff, "");

    // 1. Tickets: titles bought from the shop need theirs.
    for (Part& p : parts_) {
        if (p.kind != Part::Small || !endsWith(p.name, ".tik")) continue;
        const std::string stem = lower(p.name.substr(0, p.name.size() - 4));
        const auto cert = std::find_if(parts_.begin(), parts_.end(), [&](const Part& q) { return q.kind == Part::Small && lower(q.name) == stem + ".cert"; });
        if (cert == parts_.end()) return fail(Err::Damaged, "The file has a ticket without its certificate");
        if (const Err e = t_->importTicket(p.data, cert->data); e != Err::Ok) return fail(e, "The console refused the title's ticket (" + t_->lastError() + ")");
    }

    // 2. Put everything in place.
    std::vector<ContentId> done;
    auto commit = [&](const ContentId& id) -> Err {
        if (std::find(done.begin(), done.end(), id) != done.end()) return Err::Ok;
        const Err e = t_->commitPart(id);
        if (e != Err::Ok) return fail(e, "The " + t_->storageName() + " could not take the title (" + t_->lastError() + ")");
        done.push_back(id);
        for (Part& p : parts_) if (p.kind == Part::Content && p.id == id) p.created = false;
        return Err::Ok;
    };
    for (Todo& x : todo_) {
        for (const Meta::Part& p : x.meta.parts) if (const Err e = commit(p.info.id); e != Err::Ok) return e;
        if (const Err e = commit(x.self.id); e != Err::Ok) return e;
        if (const Err e = t_->putRecord(x.meta.key, x.meta.record(x.self)); e != Err::Ok) return fail(e, "The console's list of titles could not be changed (" + t_->lastError() + ")");
        if (const Err e = t_->showOnHome(x.meta.application, x.meta.key); e != Err::Ok) return fail(e, "Installed, but the HOME Menu could not be told (" + t_->lastError() + ")");
        std::vector<ContentId> keep{x.self.id};
        for (const Meta::Part& p : x.meta.parts) keep.push_back(p.info.id);
        t_->removeOlder(x.meta.key, keep);
        logLine("install: %016llx version %u installed", (unsigned long long)x.meta.key.id, unsigned(x.meta.key.version));
    }
    note_ = "Installed on the " + t_->storageName();
    if (todo_.front().meta.key.type == kApplication) note_ += ". You find it on the HOME Menu";
    return Err::Ok;
}

bool parseControl(const std::vector<u8>& f, TitleInfo& out) {
    constexpr size_t kEntry = 0x300, kTexts = 0x3000;
    if (f.size() < 0x4000) return false;
    std::vector<u8> texts(f.begin(), f.begin() + kTexts);
    if (f[0x3215] == 1) {                                   // since 21.0.0 the texts may be packed
        const u16 n = at<u16>(f, 0);
        if (!n || n > kTexts - 2) return false;
        texts.assign(kEntry * 32, 0);
        z_stream z{};
        z.next_in = const_cast<Bytef*>(f.data() + 2);
        z.avail_in = n;
        z.next_out = texts.data();
        z.avail_out = uInt(texts.size());
        if (inflateInit2(&z, -15) != Z_OK) return false;
        const int rc = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        if (rc != Z_STREAM_END) return false;
    }
    // English first (0 American, 1 British), then whatever is there.
    for (size_t i = 0; i * kEntry < texts.size(); i++) {
        const char* p = reinterpret_cast<const char*>(texts.data() + i * kEntry);
        if (!*p) continue;
        out.name.assign(p, strnlen(p, 0x200));
        out.publisher.assign(p + 0x200, strnlen(p + 0x200, 0x100));
        break;
    }
    const char* v = reinterpret_cast<const char*>(f.data() + 0x3060);
    out.version.assign(v, strnlen(v, 0x10));
    for (std::string* s : {&out.name, &out.publisher, &out.version}) for (char& c : *s) if (u8(c) < 32) c = ' ';
    return !out.name.empty();
}

// ---- asking first ----

Installer::Installer(Maker m, SdStore& card, Hub& hub) : make_(std::move(m)), card_(card), hub_(hub), th_([this] { threadSetup("install"); run(); }) {}

Installer::~Installer() {
    { std::lock_guard g(m_); stop_ = true; quit_ = true; }
    cv_.notify_all();
    th_.join();
}

void Installer::askAboutFile(const std::string& path) {
    std::lock_guard g(m_);
    for (const Item& i : items_) if (i.path == path && i.step != Item::Gone) return;     // is waiting already
    Item& i = items_.emplace_back();
    i.id = nextId_++;
    i.path = path;
    i.file = baseName(path);
    cv_.notify_all();
}

void Installer::askAboutArrived(u32 job, std::unique_ptr<NspSink> s, std::string file) {
    std::lock_guard g(m_);
    Item& i = items_.emplace_back();
    i.id = nextId_++;
    i.job = job;
    i.file = std::move(file);
    i.info = s->info();
    i.arrived = std::move(s);
    i.step = Item::Ask;
}

bool Installer::question(Question* q, size_t* waiting) {
    std::lock_guard g(m_);
    const Item* first = nullptr;
    size_t n = 0;
    for (const Item& i : items_) {
        if (i.step == Item::Ask && !first) first = &i;
        else if (first && (i.step == Item::Ask || i.step == Item::Look)) n++;
        else if (!first && i.step == Item::Look) return false;                            // keep the order
    }
    if (!first) return false;
    if (q->id != first->id) { const bool drive = Volumes::slotOf(first->path) != 0; *q = {first->id, !first->path.empty() && !drive, first->file, first->info, drive}; }
    *waiting = n;
    return true;
}

void Installer::answer(u32 id, Answer a, bool forAll) {
    std::list<Item> drop;                                                                 // destroyed after unlocking
    {
        std::lock_guard g(m_);
        bool reached = false;
        for (auto it = items_.begin(); it != items_.end();) {
            Item& i = *it;
            reached |= i.id == id;
            const auto here = it++;
            if (reached && forAll && i.step == Item::Look) { i.decided = true; i.decision = a; continue; }
            if (!reached || i.step != Item::Ask || (i.id != id && !forAll)) continue;
            if (a == Answer::No) {
                if (i.job) hub_.amend(i.job, JobState::Cancelled, "Not installed");
                drop.splice(drop.end(), items_, here);
            } else {
                start(i, a);
            }
        }
    }
    cv_.notify_all();
}

void Installer::start(Item& i, Answer a) {
    i.step = Item::Go;
    i.deleteAfter = a == Answer::InstallAndDelete && !i.path.empty() && !Volumes::slotOf(i.path);
    if (!i.job) i.job = hub_.begin(JobKind::Install, i.info.name.empty() ? i.file : i.info.name, parentPath(i.path), i.info.size);
    else hub_.amend(i.job, JobState::Finishing, "Installing");
}

bool Installer::working() {
    std::lock_guard g(m_);
    return busy_ || std::any_of(items_.begin(), items_.end(), [](const Item& i) { return i.step == Item::Go; });
}

size_t Installer::open() {
    std::lock_guard g(m_);
    return size_t(std::count_if(items_.begin(), items_.end(), [](const Item& i) { return i.step == Item::Ask || i.step == Item::Look; }));
}

void Installer::look(Item& it, std::unique_lock<std::mutex>& g) {
    const std::string path = it.path;
    g.unlock();
    TitleInfo info;
    std::string why;
    std::unique_ptr<RawFile> f;
    std::unique_ptr<Target> t;
    Err e = card_.open(path, f);
    if (e == Err::Ok) e = make_(t, &why);
    if (e == Err::Ok) {
        NspSink s(std::move(t), f->size());
        e = s.peek(*f);
        info = s.info();
        why = s.note();
    }
    f.reset();
    if (e != Err::Ok) {
        const u32 job = hub_.begin(JobKind::Install, baseName(path), parentPath(path), 0);
        hub_.state(job, JobState::Failed, why.empty() ? errText(e) : why);
    }
    g.lock();
    it.info = std::move(info);
    it.step = e == Err::Ok ? Item::Ask : Item::Gone;
    if (it.step == Item::Ask && it.decided) {
        if (it.decision == Answer::No) it.step = Item::Gone;
        else start(it, it.decision);
    }
}

void Installer::go(Item& it, std::unique_lock<std::mutex>& g) {
    busy_ = true;
    g.unlock();
    std::string why;
    Err e = Err::Ok;
    if (it.arrived) {
        e = it.arrived->install();
        why = it.arrived->note();
        it.arrived.reset();
    } else {
        std::unique_ptr<RawFile> f;
        std::unique_ptr<Target> t;
        e = card_.open(it.path, f);
        if (e == Err::Ok) e = make_(t, &why);
        if (e == Err::Ok) {
            const u64 size = f->size();
            NspSink s(std::move(t), size);
            {
                WriteBehind w(s);
                AlignedBuffer buf(2 * kBlock);
                for (u64 at = 0; at < size && e == Err::Ok;) {
                    size_t got = 0;
                    if (quit_) e = Err::Cancelled;
                    else e = f->read(at, buf.data(), size_t(std::min<u64>(buf.size(), size - at)), &got);
                    if (e == Err::Ok && !got) e = Err::CutOff;
                    if (e == Err::Ok) e = w.push(buf.data(), got);
                    at += got;
                    hub_.progress(it.job, std::min(at, size));
                }
                if (e == Err::Ok) e = w.drain();
            }
            if (e == Err::Ok) { hub_.state(it.job, JobState::Finishing); e = s.finish(); }
            if (e == Err::Ok) e = s.install();
            why = s.note();
        }
        f.reset();
        if (e == Err::Ok && it.deleteAfter) {
            const Err d = card_.remove(it.path);
            why += d == Err::Ok ? ". File deleted" : ". The file could not be deleted";
            if (d == Err::Ok && onCardChanged) onCardChanged(parentPath(it.path));
        }
    }
    if (e == Err::Ok) hub_.amend(it.job, JobState::Done, why);
    else hub_.amend(it.job, e == Err::Cancelled ? JobState::Cancelled : JobState::Failed, why.empty() ? errText(e) : why);
    g.lock();
    busy_ = false;
    it.step = Item::Gone;
}

void Installer::run() {
    std::unique_lock g(m_);
    while (!stop_) {
        const auto next = std::find_if(items_.begin(), items_.end(), [](const Item& i) { return i.step == Item::Look || i.step == Item::Go; });
        if (next == items_.end()) { cv_.wait(g); continue; }
        // List elements stay where they are, and only this thread removes one in these two steps.
        if (next->step == Item::Look) look(*next, g);
        else go(*next, g);
        std::erase_if(items_, [](const Item& i) { return i.step == Item::Gone; });
    }
}

// ---- the drive ----

class DropSink : public Sink {
public:
    DropSink(InstallStore& s, std::unique_ptr<NspSink> n, std::string file) : s_(s), n_(std::move(n)), file_(std::move(file)) {}
    Err write(const void* d, size_t n) override { return n_->write(d, n); }
    Err finish() override { return n_->finish(); }
    std::string note() override { return n_ ? n_->note() : ""; }
    std::string title() override { return n_ ? n_->title() : ""; }
    JobState after() override { return JobState::Asking; }
    void ended(u32 job) override { s_.installer_.askAboutArrived(job, std::move(n_), file_); }
private:
    InstallStore& s_;
    std::unique_ptr<NspSink> n_;
    std::string file_;
};

Err InstallStore::create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) {
    if (!isTitleFile(path)) return Err::Unsupported;
    if (!sizeKnown) return Err::TooLarge;
    std::unique_ptr<Target> t;
    if (const Err e = installer_.make(t, nullptr); e != Err::Ok) return e;
    u64 total = 0, free = 0;
    if (t->space(&total, &free) == Err::Ok && size > free && endsWith(lower(path), ".nsp")) return Err::Full;     // the others hold more or less than they need
    out = std::make_unique<DropSink>(*this, std::make_unique<NspSink>(std::move(t), size), baseName(path));
    std::lock_guard g(m_);
    shown_[path] = {baseName(path), false, size};
    return Err::Ok;
}

Err InstallStore::space(u64* total, u64* free) {
    std::unique_ptr<Target> t;
    const Err e = installer_.make(t, nullptr);
    return e != Err::Ok ? e : t->space(total, free);
}

Err InstallStore::list(const std::string& dir, std::vector<Entry>& out) {
    std::lock_guard g(m_);
    for (const auto& [p, e] : shown_) if (parentPath(p) == dir) out.push_back(e);
    return Err::Ok;
}

Err InstallStore::stat(const std::string& path, Entry& out) {
    std::lock_guard g(m_);
    const auto it = shown_.find(path);
    if (it == shown_.end()) return Err::NotFound;
    out = it->second;
    return Err::Ok;
}

Err InstallStore::mkdir(const std::string& path) {
    std::lock_guard g(m_);
    shown_[path] = {baseName(path), true, 0};
    return Err::Ok;
}

Err InstallStore::remove(const std::string& path) {     // only from the list on the PC; the title stays installed
    std::lock_guard g(m_);
    std::erase_if(shown_, [&](const auto& x) { return x.first == path || x.first.starts_with(path + "/"); });
    return Err::Ok;
}

}  // namespace nxd
