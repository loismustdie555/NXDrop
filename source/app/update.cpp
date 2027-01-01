// SPDX-License-Identifier: GPL-2.0-only
#include "app/update.hpp"
#include "core/hash.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <tuple>

namespace nxd {

namespace {
std::string hex(const u8 h[32]) { std::string s; char b[3]; for (int i = 0; i < 32; i++) { snprintf(b, sizeof b, "%02x", h[i]); s += b; } return s; }
constexpr const char* kUnreachable = "GitHub can't be reached right now. Try again later";
}

bool Updater::parse(const std::string& s, int out[3]) {
    size_t at = 0;
    for (int i = 0; i < 3; i++) {
        const size_t from = at;
        int n = 0;
        while (at < s.size() && s[at] >= '0' && s[at] <= '9' && at - from < 5) n = n * 10 + (s[at++] - '0');
        if (at == from || (i < 2 && (at >= s.size() || s[at++] != '.'))) return false;
        out[i] = n;
    }
    return at == s.size();
}
bool Updater::newer(const std::string& a, const std::string& b) {
    int x[3], y[3];
    return parse(a, x) && parse(b, y) && std::tie(x[0], x[1], x[2]) > std::tie(y[0], y[1], y[2]);
}
std::string Updater::versionIn(const std::vector<std::string>& hops) {
    static const std::string mark = "/releases/download/v";
    for (const std::string& h : hops) {
        const size_t at = h.find(mark);
        if (at == h.npos || !h.starts_with("https://github.com/")) continue;
        const std::string v = h.substr(at + mark.size(), h.find('/', at + mark.size()) - at - mark.size());
        if (int n[3]; parse(v, n)) return v;
    }
    return {};
}
// "64 signs, two spaces, name" in each line, as sha256sum writes it
std::string Updater::sumFor(const std::string& list, const std::string& file) {
    for (size_t at = 0; at < list.size();) {
        const size_t end = std::min(list.find('\n', at), list.size());
        std::string l = list.substr(at, end - at);
        at = end + 1;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.size() != 66 + file.size() || l.compare(66, l.npos, file) != 0 || l[64] != ' ' || (l[65] != ' ' && l[65] != '*')) continue;
        const std::string sum = lower(l.substr(0, 64));
        if (sum.find_first_not_of("0123456789abcdef") == sum.npos) return sum;
    }
    return {};
}

s64 Updater::day() const { return today ? today() : s64(time(nullptr)) / 86400; }

bool Updater::begin(State s, std::function<void()> job) {
    std::lock_guard one(start_);
    {
        std::lock_guard g(m_);
        if (running_) return false;
        running_ = true;
        news_ = false;
        v_.state = s;
        v_.why.clear();
        v_.loading = s == Loading;
        v_.back = false;
        v_.done = v_.total = 0;
    }
    if (th_.joinable()) th_.join();
    stop_ = false;
    th_ = std::thread([job = std::move(job)] { threadSetup("update"); job(); });
    return true;
}
void Updater::end(State s, const std::string& why) {
    std::lock_guard g(m_);
    v_.state = s;
    v_.why = why;
    running_ = false;
    news_ = s != Idle;
}
bool Updater::takeNews(View* v) {
    std::lock_guard g(m_);
    if (!news_) return false;
    news_ = false;
    *v = v_;
    return true;
}

// ---- the version before, to go back to ----

Updater::Notes Updater::notes() {
    Notes n;
    std::unique_ptr<RawFile> f;
    if (fs_.open(kNotes, false, f) != Err::Ok) return n;
    std::string s(size_t(std::min<u64>(f->size(), 2000)), '\0');
    size_t got = 0;
    if (s.empty() || f->read(0, s.data(), s.size(), &got) != Err::Ok) return n;
    s.resize(got);
    for (size_t at = 0; at < s.size();) {
        const size_t end = std::min(s.find('\n', at), s.size()), eq = s.find('=', at);
        if (eq < end) {
            const std::string k = s.substr(at, eq - at), v = s.substr(eq + 1, end - eq - 1);
            int x[3];
            if (k == "day") n.day = v;
            else if (k == "skip" && parse(v, x)) n.skip = v;
            else if (k == "current" && parse(v, x)) n.current = v;
            else if (k == "file" && v.starts_with("/") && lower(v).ends_with(".nro")) n.file = v;
        }
        at = end + 1;
    }
    return n;
}
void Updater::note(const Notes& n) {
    const std::string s = "day=" + n.day + "\nskip=" + n.skip + "\ncurrent=" + n.current + "\nfile=" + n.file + "\n";
    fs_.mkdir("/switch");
    fs_.mkdir("/switch/NXDrop");
    fs_.removeFile(kNotes);
    std::unique_ptr<RawFile> f;
    if (fs_.create(kNotes, s.size(), false) == Err::Ok && fs_.open(kNotes, true, f) == Err::Ok) { f->write(0, s.data(), s.size()); f->flush(); }
}
std::string Updater::home() {
    if (!isCopy()) return file;
    const std::string f = notes().file;
    return f.empty() ? "/switch/NXDrop.nro" : f;
}
std::vector<std::string> Updater::kept() {
    std::vector<std::string> r;
    for (const auto& [dir, end] : {std::pair<std::string, std::string>{kVersions, ".nro"}, {"/switch/NXDrop", ".copy"}}) {
        std::vector<Entry> all;
        fs_.list(dir, all);
        for (const Entry& e : all) {
            if (e.dir || !e.name.starts_with("NXDrop ") || !e.name.ends_with(end) || e.name.size() <= 7 + end.size()) continue;
            const std::string v = e.name.substr(7, e.name.size() - 7 - end.size());
            if (int x[3]; parse(v, x) && std::find(r.begin(), r.end(), v) == r.end()) r.push_back(v);
        }
    }
    std::sort(r.begin(), r.end(), newer);
    return r;
}
std::string Updater::copyOf(const std::string& v) {
    Entry e;
    for (const std::string& p : {shown(v), aside(v)}) if (fs_.stat(p, e) == Err::Ok && !e.dir) return p;
    return {};
}

// Copies, and reads the copy again. Empty: all is well. Only a complete copy gets the name.
std::string Updater::copy(const std::string& from, const std::string& to) {
    std::unique_ptr<RawFile> in, out;
    Err e = fs_.open(from, false, in);
    if (e != Err::Ok) return errText(e);
    const u64 size = in->size();
    u64 all = 0, free = 0;
    if (size < 32 || size > kMost) return errText(Err::Damaged);
    if (fs_.space(&all, &free) == Err::Ok && size + (4 << 20) > free) return errText(Err::Full);
    fs_.removeFile(to);
    if ((e = fs_.create(to, size, false)) != Err::Ok || (e = fs_.open(to, true, out)) != Err::Ok) return errText(e);
    std::vector<u8> b(1 << 20);
    Sha256 one, two;
    u8 h1[32], h2[32];
    for (u64 at = 0; at < size && e == Err::Ok;) {
        size_t got = 0;
        if (stop_) return "Cancelled";
        if ((e = in->read(at, b.data(), b.size(), &got)) != Err::Ok) break;
        if (!got) { e = Err::Io; break; }
        if (!at && (got < 32 || memcmp(b.data() + 0x10, "NRO0", 4) != 0)) { e = Err::Damaged; break; }
        one.update(b.data(), got);
        if ((e = out->write(at, b.data(), got)) != Err::Ok) break;
        at += got;
        std::lock_guard g(m_);
        v_.done = at;
        v_.total = size;
    }
    if (e == Err::Ok) e = out->flush();
    out.reset();
    if (e == Err::Ok) e = fs_.open(to, false, out);
    for (u64 at = 0; at < size && e == Err::Ok;) {
        size_t got = 0;
        if (stop_) return "Cancelled";
        if ((e = out->read(at, b.data(), b.size(), &got)) == Err::Ok && !got) e = Err::Io;
        two.update(b.data(), got);
        at += got;
    }
    one.finish(h1);
    two.finish(h2);
    return e != Err::Ok ? errText(e) : memcmp(h1, h2, 32) ? errText(Err::Io) : "";
}

// Every version that is opened leaves a copy, however it came onto the card. The one before it stays, too, older ones go.
void Updater::keep() {
    Notes n = notes();
    std::vector<std::string> all = kept();
    Entry e;
    if (isCopy()) {
        if (n.current == own_ && fs_.stat(home(), e) == Err::Ok) return;
        { std::lock_guard g(m_); v_.older = own_; }
        logLine("versions: this is the kept copy of %s", own_.c_str());
        end(Kept);
        return;
    }
    if (file.empty()) return;
    auto has = [&](const std::string& v) { return std::find(all.begin(), all.end(), v) != all.end(); };
    std::string before = n.current != own_ && has(n.current) ? n.current : "";
    if (before.empty()) for (const std::string& v : all) if (v != own_) { before = v; break; }
    // The same build already? The first 128 bytes hold its size and a number that no other build has.
    auto head = [&](const std::string& p) { std::unique_ptr<RawFile> f; std::string s(128, '\0'); size_t got = 0; if (fs_.open(p, false, f) != Err::Ok || f->read(0, s.data(), s.size(), &got) != Err::Ok) return std::string(); s.resize(got); return s + std::to_string(f->size()); };
    std::string why;
    auto place = [&](const std::string& v) { return before.empty() ? aside(v) : shown(v); };
    fs_.mkdir("/switch/NXDrop");
    if (!before.empty()) fs_.mkdir(kVersions);
    if (const std::string now = head(file), then = head(copyOf(own_)); now.empty() || now != then) {
        why = copy(file, kPart);
        if (why.empty()) {
            fs_.removeFile(shown(own_));
            fs_.removeFile(aside(own_));
            if (const Err x = fs_.rename(kPart, place(own_), false); x != Err::Ok) why = errText(x);
        }
        fs_.removeFile(kPart);
        logLine("versions: copy of %s: %s", own_.c_str(), why.empty() ? "made" : why.c_str());
    }
    for (const std::string& v : {own_, before}) if (const std::string p = v.empty() ? "" : copyOf(v); !p.empty() && p != place(v)) fs_.rename(p, place(v), false);
    if (why.empty()) for (const std::string& v : all) if (v != own_ && v != before) { fs_.removeFile(shown(v)); fs_.removeFile(aside(v)); }
    if (newer(n.current, own_)) n.skip = n.current;                 // somebody went back on purpose: don't ask about that one every day
    else if (!newer(n.skip, own_)) n.skip.clear();
    if (n.current != own_ || n.file != file || n.skip != notes().skip) { n.current = own_; n.file = file; note(n); }
    std::lock_guard g(m_);
    v_.older = before;
}

void Updater::byItself(bool lookToo) {
    begin(Idle, [this, lookToo] {
        // NXDrop is running, so an exchange was finished or never begun: what is left of one can go.
        fs_.removeFile(kPart);
        fs_.removeFile(kOld);
        keep();
        { std::lock_guard g(m_); if (!running_) return; }            // the kept copy was opened: that comes first
        if (!lookToo || stop_ || notes().day == std::to_string(day())) return end(Idle);
        waiting_ = true;
        const double till = nowSeconds() + patience;
        while (!host_.address()) {
            std::unique_lock g(m_);
            cv_.wait_for(g, std::chrono::seconds(1), [&] { return stop_.load(); });
            g.unlock();
            if (stop_ || nowSeconds() > till) { waiting_ = false; return end(Idle); }
        }
        find(true);
        waiting_ = false;
    });
}
bool Updater::look() {
    if (waiting_) stop();                                           // whoever asks doesn't have to wait for the one that looks by itself
    return begin(Looking, [this] { find(false); });
}

bool Updater::find(bool quiet) {
    auto no = [&](const std::string& why) { logLine("update: %s", why.c_str()); end(quiet || stop_ ? Idle : Failed, why); return false; };
    std::string why, list;
    if (!host_.address()) return no("This console is not connected to the internet");
    if (!host_.network(&why)) return no(why);
    WebHost::Fetched f;
    const bool ok = host_.fetch(std::string(kPage) + "latest/download/SHA256SUMS.txt", [&](const u8* d, size_t n, u64) { list.append(reinterpret_cast<const char*>(d), n); return list.size() <= 64 * 1024; }, stop_, &f, &why);
    if (!ok) return no(why.empty() ? kUnreachable : why);
    const std::string version = versionIn(f.hops), sum = sumFor(list, kFile);
    if (f.status != 200 || version.empty() || sum.empty()) { logLine("update: answer %d, version \"%s\", %zu bytes", f.status, version.c_str(), list.size()); return no(kUnreachable); }
    Notes n = notes();
    n.day = std::to_string(day());
    note(n);
    const bool more = newer(version, own_), left = quiet && !n.skip.empty() && !newer(version, n.skip);
    logLine("update: %s is online, this is %s", version.c_str(), own_.c_str());
    sum_ = sum;
    { std::lock_guard g(m_); v_.version = version; }
    end(more && !left ? Found : quiet ? Idle : Newest);
    return more;
}

bool Updater::load() {
    if (file.empty()) return false;
    if (waiting_) stop();
    { std::lock_guard g(m_); if (v_.version.empty() || !newer(v_.version, own_)) return false; }
    return begin(Loading, [this] {
        std::string why = fetch();
        if (why.empty()) why = swap(home());
        fs_.removeFile(kPart);
        if (!why.empty()) logLine("update: %s", why.c_str());
        else logLine("update: %s is in place", view().version.c_str());
        end(why.empty() ? Ready : stop_ ? Found : Failed, why);
        if (!why.empty() && stop_) { std::lock_guard g(m_); news_ = false; }          // it was called off: no need to say so
    });
}

// An empty answer means: done, and the new file lies in kPart.
std::string Updater::fetch() {
    const std::string version = view().version;
    std::string why;
    if (!host_.network(&why)) return why;
    Err e = Err::Ok;
    std::unique_ptr<RawFile> out;
    Sha256 sha;
    u64 at = 0;
    std::vector<u8> head;
    std::vector<u8> piece;                                           // small writes are slow on a card
    piece.reserve(1 << 20);
    auto flush = [&] { if (e == Err::Ok && !piece.empty()) e = out->write(at, piece.data(), piece.size()); at += piece.size(); piece.clear(); return e == Err::Ok; };
    fs_.mkdir("/switch");
    fs_.mkdir("/switch/NXDrop");
    fs_.removeFile(kPart);
    WebHost::Fetched f;
    const bool ok = host_.fetch(std::string(kPage) + "download/v" + version + "/" + kFile, [&](const u8* d, size_t n, u64 total) {
        if (!out) {
            u64 all = 0, free = 0;
            if (!total) return false;                                // without a size nobody knows what belongs to it
            if (total > kMost) { e = Err::TooLarge; return false; }
            if (fs_.space(&all, &free) == Err::Ok && std::max<u64>(total, n) + (4 << 20) > free) { e = Err::Full; return false; }
            if ((e = fs_.create(kPart, total, false)) != Err::Ok || (e = fs_.open(kPart, true, out)) != Err::Ok) return false;
        }
        if (at + piece.size() + n > total) { e = Err::Damaged; return false; }
        sha.update(d, n);
        if (head.size() < 32) head.insert(head.end(), d, d + std::min<size_t>(n, 32 - head.size()));
        piece.insert(piece.end(), d, d + n);
        if (piece.size() >= (1 << 20) && !flush()) return false;
        std::lock_guard g(m_);
        v_.done = at + piece.size();
        v_.total = total;
        return true;
    }, stop_, &f, &why);
    if (stop_) return "Cancelled";
    if (e != Err::Ok) return errText(e);
    if (!ok) return why.empty() ? kUnreachable : why;
    if (f.status != 200 || !out) return kUnreachable;
    if (!flush() || (e = out->flush()) != Err::Ok) return errText(e);
    out.reset();
    u8 h[32];
    sha.finish(h);
    u32 size = 0;
    if (head.size() >= 32) memcpy(&size, head.data() + 0x18, 4);
    if (hex(h) != sum_ || head.size() < 32 || memcmp(head.data() + 0x10, "NRO0", 4) != 0 || size > at) return "The download is damaged. Try again";
    // Is it on the card as it came in?
    {
        std::unique_ptr<RawFile> in;
        Sha256 again;
        std::vector<u8> b(1 << 20);
        if ((e = fs_.open(kPart, false, in)) != Err::Ok) return errText(e);
        if (in->size() != at) return errText(Err::Io);
        for (u64 p = 0; p < at;) {
            size_t got = 0;
            if (stop_) return "Cancelled";
            if ((e = in->read(p, b.data(), b.size(), &got)) != Err::Ok) return errText(e);
            if (!got) return errText(Err::Io);
            again.update(b.data(), got);
            p += got;
        }
        again.finish(h);
        if (hex(h) != sum_) return "The SD card reported an error";
    }
    return {};
}

bool Updater::back() {
    const std::string to = view().older;
    if (to.empty() || file.empty()) return false;
    if (waiting_) stop();
    if (!begin(Loading, [this, to] {
        { std::lock_guard g(m_); v_.back = true; }
        fs_.removeFile(kPart);
        std::string why = copy(copyOf(to), kPart);
        if (why.empty()) why = swap(home());
        fs_.removeFile(kPart);
        logLine("versions: back to %s: %s", to.c_str(), why.empty() ? "done" : why.c_str());
        end(why.empty() ? Ready : stop_ ? Idle : Failed, why);
        if (!why.empty() && stop_) { std::lock_guard g(m_); news_ = false; }
    })) return false;
    return true;
}

// kPart takes the place of this file. That takes a moment only, and the old file goes when the new one stands. If it fails,
// the old NXDrop is still where it was.
std::string Updater::swap(const std::string& path) {
    Entry there;
    Err e;
    fs_.removeFile(kOld);
    const bool had = fs_.stat(path, there) == Err::Ok;
    if (had && (e = fs_.rename(path, kOld, false)) != Err::Ok) return errText(e);
    if ((e = fs_.rename(kPart, path, false)) != Err::Ok) {
        if (had) fs_.rename(kOld, path, false);
        return errText(e);
    }
    // Is there no copy of what was here (the card was full, for instance)? Then this is it.
    const std::string was = isCopy() ? notes().current : own_;
    if (had && !was.empty() && copyOf(was).empty()) { fs_.mkdir(kVersions); fs_.rename(kOld, shown(was), false); }
    fs_.removeFile(kOld);
    return {};
}

}  // namespace nxd
