// SPDX-License-Identifier: GPL-2.0-only
#include "core/store.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>

namespace nxd {

// ---- files that arrive ----

class FileSink : public Sink {
public:
    // Up to this size a file is collected in memory and written in one go: quicker, and never half there.
    static constexpr u64 kSmall = 4 * 1024 * 1024;

    FileSink(SdStore& s, std::string path, u64 size, bool known, bool over = false) : s_(s), path_(std::move(path)), size_(size), known_(known), over_(over) {
        small_ = known && !over && size <= kSmall;
        if (small_) mem_.reserve(size);
    }
    ~FileSink() override {
        file_.reset();
        if (part_.empty()) return;
        if (!finished_) s_.fs_.removeFile(part_);
        std::lock_guard g(s_.partsMutex_);
        s_.parts_.erase(part_);
    }
    Err begin() {
        if (small_) return Err::Ok;
        part_ = s_.takePart(parentPath(path_));
        s_.fs_.removeFile(part_);   // left over from a run that was cut off
        // One whole file wherever the card allows it; split only if it has to be.
        constexpr u64 kFatLimit = 0xFFFFFFFFull;
        Err e = Err::TooLarge;
        if (known_ || !s_.fs_.reserves(part_)) {
            e = s_.fs_.create(part_, known_ ? size_ : 0, false);
            Entry in;
            if (e == Err::Ok && s_.fs_.reserves(part_) && (s_.fs_.stat(part_, in) != Err::Ok || in.size != size_)) {
                s_.fs_.removeFile(part_);
                e = Err::TooLarge;
            }
        }
        if (e != Err::Ok && s_.fs_.reserves(part_) && (!known_ || size_ >= kFatLimit)) {
            s_.fs_.removeFile(part_);
            e = s_.fs_.create(part_, known_ ? size_ : 0, true);
        }
        if (e == Err::Ok) e = s_.fs_.open(part_, true, file_);
        return e;
    }
    Err write(const void* d, size_t n) override {
        if (known_ && at_ + n > size_) n = size_t(size_ - at_);
        if (!n) return Err::Ok;
        crc_ = crc32(crc_, d, n);
        if (small_) {
            const u8* p = static_cast<const u8*>(d);
            mem_.insert(mem_.end(), p, p + n);
            at_ += n;
            return Err::Ok;
        }
        const Err e = file_->write(at_, d, n);
        if (e == Err::Ok) at_ += n;
        return e;
    }
    Err finish() override {
        if (known_ && at_ != size_) return Err::CutOff;
        Err e = Err::Ok;
        if (small_) {
            e = s_.fs_.create(path_, size_, false);
            if (e != Err::Ok) return e;
            if (size_) {
                std::unique_ptr<RawFile> f;
                e = s_.fs_.open(path_, true, f);
                if (e == Err::Ok) e = f->write(0, mem_.data(), mem_.size());
                if (e == Err::Ok) e = f->flush();
            }
            if (e != Err::Ok) s_.fs_.removeFile(path_);
        } else {
            e = file_->flush();
            file_.reset();
            if (over_ && e == Err::Ok) {                     // the old file goes at the last moment
                Entry old;
                if (s_.fs_.stat(path_, old) == Err::Ok) { if (s_.checker_) s_.checker_->forget(path_); e = old.dir ? Err::Exists : s_.fs_.removeFile(path_); }
            }
            if (e == Err::Ok) e = s_.fs_.rename(part_, path_, false);
        }
        finished_ = e == Err::Ok;
        return e;
    }
    void ended(u32 job) override {
        if (s_.checker_ && at_) s_.checker_->add(path_, at_, crc_, job);
        if (s_.onArrived) s_.onArrived(path_);
    }
private:
    SdStore& s_;
    std::string path_, part_;
    u64 size_, at_ = 0;
    bool known_, over_, small_ = false, finished_ = false;
    u32 crc_ = 0;
    std::vector<u8> mem_;
    std::unique_ptr<RawFile> file_;
};

bool SdStore::isProtected(const std::string& path) const {
    if (!protect) return false;
    const std::string p = lower(path);
    auto within = [&](std::string_view dir) { return p == dir || (p.size() > dir.size() && p.compare(0, dir.size(), dir) == 0 && p[dir.size()] == '/'); };
    if (within("/nintendo/album") && p != "/nintendo/album") return false;   // screenshots are the user's own
    if (within("/nintendo") || within("/emummc")) return true;               // installed games, a copy of the system
    for (const char* top : {"/atmosphere", "/bootloader", "/switch", "/config", "/hbmenu.nro", "/payload.bin", "/boot.dat", "/boot.ini"})
        if (p == top) return true;                                           // the thing itself; what is inside may be changed
    return false;
}

Err SdStore::list(const std::string& dir, std::vector<Entry>& out) {
    const Err e = fs_.list(dir, out);
    std::erase_if(out, [](const Entry& x) { return x.name.starts_with(".nxdrop") && x.name.ends_with(".part"); });
    return e;
}

Err SdStore::checkNew(const std::string& path) {
    if (!nameAllowed(baseName(path)) || path.size() > 700) return Err::BadName;
    const std::string p = lower(path);
    if (protect && (p.starts_with("/nintendo/") || p.starts_with("/emummc/")) && isProtected(path)) return Err::Protected;
    Entry e;
    return fs_.stat(path, e) == Err::Ok ? Err::Exists : Err::Ok;
}

Err SdStore::mkdir(const std::string& path) {
    const Err e = checkNew(path);
    return e != Err::Ok ? e : fs_.mkdir(path);
}

Err SdStore::remove(const std::string& path) {
    if (path.empty() || path == "/" || isProtected(path)) return Err::Protected;
    Entry e;
    if (const Err r = fs_.stat(path, e); r != Err::Ok) return r;
    if (checker_) checker_->forget(path);
    return e.dir ? fs_.removeTree(path) : fs_.removeFile(path);
}

Err SdStore::rename(const std::string& from, const std::string& to) {
    if (from == to) return Err::Ok;
    if (from.empty() || from == "/" || isProtected(from)) return Err::Protected;
    Entry e;
    if (const Err r = fs_.stat(from, e); r != Err::Ok) return r;
    if (checker_) checker_->forget(from);
    if (lower(from) == lower(to)) {
        // Only big and small letters change. The card can't tell the two names apart, so go through a third one.
        if (!nameAllowed(baseName(to))) return Err::BadName;
        const std::string mid = joinPath(parentPath(to), ".nxdrop.rename");
        if (const Err r = fs_.rename(from, mid, e.dir); r != Err::Ok) return r;
        const Err r = fs_.rename(mid, to, e.dir);
        if (r != Err::Ok) fs_.rename(mid, from, e.dir);
        return r;
    }
    if (e.dir && lower(to).starts_with(lower(from) + "/")) return Err::BadName;   // a folder into itself
    if (const Err r = checkNew(to); r != Err::Ok) return r;
    return fs_.rename(from, to, e.dir);
}

Err SdStore::create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) {
    if (const Err e = checkNew(path); e != Err::Ok) return e;
    u64 total = 0, free = 0;
    if (sizeKnown && size > fs_.largest(path)) return Err::Fat32;
    if (sizeKnown && fs_.spaceAt(path, &total, &free) == Err::Ok && size > free) return Err::Full;
    auto s = std::make_unique<FileSink>(*this, path, size, sizeKnown);
    if (const Err e = s->begin(); e != Err::Ok) return e;
    out = std::move(s);
    return Err::Ok;
}

Err SdStore::replace(const std::string& path, u64 size, std::unique_ptr<Sink>& out) {
    Entry old;
    if (fs_.stat(path, old) != Err::Ok) return create(path, size, true, out);
    if (old.dir) return Err::Exists;
    if (isProtected(path)) return Err::Protected;
    if (size > fs_.largest(path)) return Err::Fat32;
    u64 total = 0, free = 0;
    if (fs_.spaceAt(path, &total, &free) == Err::Ok && size > free) return Err::Full;
    auto s = std::make_unique<FileSink>(*this, path, size, true, true);
    if (const Err e = s->begin(); e != Err::Ok) return e;
    out = std::move(s);
    return Err::Ok;
}

std::string SdStore::takePart(const std::string& dir) {
    std::lock_guard g(partsMutex_);
    for (int i = 1;; i++) {
        const std::string p = joinPath(dir, i == 1 ? std::string(kPart) : ".nxdrop" + std::to_string(i) + ".part");
        if (parts_.insert(p).second) return p;
    }
}

Err SdStore::copy(const std::string& from, const std::string& to, const std::function<bool(u64)>& progress) {
    Entry in;
    if (const Err e = fs_.stat(from, in); e != Err::Ok) return e;
    if (in.dir) {
        if (lower(to) == lower(from) || lower(to).starts_with(lower(from) + "/")) return Err::BadName;
        if (const Err e = mkdir(to); e != Err::Ok) return e;
        std::vector<Entry> kids;
        if (const Err e = list(from, kids); e != Err::Ok) return e;
        for (const Entry& k : kids)
            if (const Err e = copy(joinPath(from, k.name), joinPath(to, k.name), progress); e != Err::Ok) return e;
        return Err::Ok;
    }
    std::unique_ptr<RawFile> f;
    if (const Err e = fs_.open(from, false, f); e != Err::Ok) return e;
    std::unique_ptr<Sink> s;
    if (const Err e = create(to, in.size, true, s); e != Err::Ok) return e;
    AlignedBuffer buf(4 * kBlock);
    for (u64 at = 0; at < in.size;) {
        size_t got = 0;
        if (const Err e = f->read(at, buf.data(), size_t(std::min<u64>(buf.size(), in.size - at)), &got); e != Err::Ok) return e;
        if (!got) return Err::CutOff;
        if (const Err e = s->write(buf.data(), got); e != Err::Ok) return e;
        at += got;
        if (!progress(got)) return Err::Cancelled;
    }
    return s->finish();
}

Err SdStore::same(const std::string& a, const std::string& b, const std::function<bool(u64)>& progress) {
    Entry x, y;
    if (const Err e = fs_.stat(a, x); e != Err::Ok) return e;
    if (const Err e = fs_.stat(b, y); e != Err::Ok) return e;
    if (x.dir != y.dir || x.size != y.size) return Err::Damaged;
    if (x.dir) {
        std::vector<Entry> kids;
        if (const Err e = list(a, kids); e != Err::Ok) return e;
        for (const Entry& k : kids) if (const Err e = same(joinPath(a, k.name), joinPath(b, k.name), progress); e != Err::Ok) return e;
        return Err::Ok;
    }
    std::unique_ptr<RawFile> f, g;
    if (const Err e = fs_.open(a, false, f); e != Err::Ok) return e;
    if (const Err e = fs_.open(b, false, g); e != Err::Ok) return e;
    AlignedBuffer p(2 * kBlock), q(2 * kBlock);
    for (u64 at = 0; at < x.size;) {
        const size_t n = size_t(std::min<u64>(p.size(), x.size - at));
        size_t m = 0, k = 0;
        if (const Err e = f->read(at, p.data(), n, &m); e != Err::Ok) return e;
        if (const Err e = g->read(at, q.data(), n, &k); e != Err::Ok) return e;
        if (m != n || k != n || memcmp(p.data(), q.data(), n)) return Err::Damaged;
        at += n;
        if (!progress(n)) return Err::Cancelled;
    }
    return Err::Ok;
}

// ---- checking ----

Checker::Checker(RawFs& fs, Hub& hub) : fs_(fs), hub_(hub), th_([this] { threadSetup("check"); run(); }) {}

Checker::~Checker() {
    { std::lock_guard g(m_); stop_ = true; }
    cv_.notify_all();
    th_.join();
}

void Checker::add(std::string path, u64 size, u32 crc, u32 job) {
    if (!enabled) return;
    std::lock_guard g(m_);
    todo_.push_back({std::move(path), size, crc, job});
    cv_.notify_all();
}

void Checker::forget(const std::string& path) {
    const std::string p = lower(path);
    auto hit = [&](const std::string& x) { const std::string l = lower(x); return l == p || l.starts_with(p + "/"); };
    std::unique_lock g(m_);
    std::erase_if(todo_, [&](const Item& i) { return hit(i.path); });
    if (!current_.empty() && hit(current_)) {
        drop_ = true;
        cv_.wait(g, [&] { return current_.empty(); });
    }
}

void Checker::run() {
    AlignedBuffer buf(2 * kBlock);
    std::unique_lock g(m_);
    while (!stop_) {
        if (todo_.empty()) { cv_.wait(g); continue; }
        if (!enabled) { todo_.clear(); continue; }
        if (hub_.busy() || hub_.idleFor() < wait) { cv_.wait_for(g, std::chrono::milliseconds(200)); continue; }
        Item it = todo_.front();
        todo_.pop_front();
        current_ = it.path;
        drop_ = false;
        bool put_back = false, known = false;
        u32 crc = 0;
        g.unlock();
        {
            std::unique_ptr<RawFile> f;
            if (fs_.open(it.path, false, f) == Err::Ok && f->size() == it.size) {
                known = true;
                for (u64 at = 0; at < it.size;) {
                    size_t got = 0;
                    const Err e = f->read(at, buf.data(), size_t(std::min<u64>(buf.size(), it.size - at)), &got);
                    if (e != Err::Ok || !got) { crc = ~it.crc; break; }   // can't be read: just as bad
                    crc = crc32(crc, buf.data(), got);
                    at += got;
                    g.lock();
                    const bool leave = drop_ || stop_;
                    g.unlock();
                    if (leave) { known = false; break; }
                    if (hub_.busy()) { put_back = true; break; }          // the PC comes first; start over later
                }
            }
        }
        if (known && !put_back) {
            if (crc == it.crc) hub_.amend(it.job, JobState::Checked);
            else hub_.amend(it.job, JobState::Damaged, it.path.starts_with("/usb") && it.path.find(':') == 5 ? "Damaged on the USB drive. Copy it again." : "Damaged on the SD card. Copy it again.");
            if (crc != it.crc) logLine("check: %s differs (%08x, not %08x)", it.path.c_str(), crc, it.crc);
        }
        g.lock();
        if (put_back && !drop_) todo_.push_front(std::move(it));
        current_.clear();
        cv_.notify_all();
    }
}

}  // namespace nxd
