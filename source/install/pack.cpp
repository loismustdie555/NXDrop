// NXDrop. The formats are documented on switchbrew.org: NSP is a "PFS0", XCI a card's head with lists of the kind "HFS0".
// SPDX-License-Identifier: GPL-2.0-only
#include "install/pack.hpp"
#include "core/volumes.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
#include <algorithm>
#include <cstring>

namespace nxd {

namespace {
template <class T> void put(std::vector<u8>& b, size_t at, T v) { memcpy(b.data() + at, &v, sizeof v); }
template <class T> T big(const std::vector<u8>& b, size_t at) { T v = 0; if (at + sizeof v <= b.size()) for (size_t i = 0; i < sizeof v; i++) v = T(v << 8 | b[at + i]); return v; }
template <class T> T small(const std::vector<u8>& b, size_t at) { T v = 0; if (at + sizeof v <= b.size()) memcpy(&v, b.data() + at, sizeof v); return v; }
u64 up(u64 n, u64 to) { return (n + to - 1) / to * to; }
std::string hex(const u8* p, size_t n) { std::string s; char b[3]; for (size_t i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", p[i]); s += b; } return s; }
std::string idText(u64 id) { char b[17]; snprintf(b, sizeof b, "%016llX", (unsigned long long)id); return b; }
std::array<u8, 32> sumOf(const void* d, size_t n) { Sha256 s; s.update(d, n); std::array<u8, 32> r; s.finish(r.data()); return r; }
bool fits(const std::array<u8, 32>& sum, const ContentId& id) { return !memcmp(sum.data(), id.data(), 16); }     // a part's name is the start of its check sum

// The signature in front of tickets and certificates, with its padding.
size_t signatureSize(u32 kind) {
    switch (kind) {
        case 0x10000: case 0x10003: return 4 + 0x200 + 0x3C;
        case 0x10001: case 0x10004: return 4 + 0x100 + 0x3C;
        case 0x10002: case 0x10005: return 4 + 0x3C + 0x40;
        case 0x10006:               return 4 + 0x14 + 0x28;
        default: return 0;
    }
}
constexpr size_t kSector = 0x200, kCardStart = 0xF000;
constexpr const char* kBound = "Bought for this console only";
constexpr const char* kChanged = "Was changed on this console";
constexpr const char* kMissing = "Can't be read on this console";
constexpr const char* kNoCard = "The game card can't be read. Take it out and put it in again";

// A list of files as it is on a game card. The sums are those of each file's start.
struct CardFile { std::string name; u64 off, size; u32 summed; std::array<u8, 32> sum; };
std::vector<u8> cardList(const std::vector<CardFile>& f) {
    size_t names = 0;
    for (const CardFile& x : f) names += x.name.size() + 1;
    const size_t text = 16 + f.size() * 0x40;
    std::vector<u8> h(up(text + names, kSector));
    memcpy(h.data(), "HFS0", 4);
    put(h, 4, u32(f.size()));
    put(h, 8, u32(h.size() - text));
    size_t at = 0;
    for (size_t i = 0; i < f.size(); i++) {
        const size_t e = 16 + i * 0x40;
        put(h, e, f[i].off);
        put(h, e + 8, f[i].size);
        put(h, e + 16, u32(at));
        put(h, e + 20, f[i].summed);
        memcpy(h.data() + e + 32, f[i].sum.data(), 32);
        memcpy(h.data() + text + at, f[i].name.data(), f[i].name.size());
        at += f[i].name.size() + 1;
    }
    return h;
}

// The card's head. Nintendo signs it on real cards; here the place of the signature is empty.
std::vector<u8> cardHead(u64 id, const std::vector<u8>& root, u64 secure, u64 end) {
    std::vector<u8> h(kCardStart);
    memcpy(h.data() + 0x100, "HEAD", 4);
    put(h, 0x104, u32(secure / kSector));
    put(h, 0x108, u32(0xFFFFFFFF));
    const u64 gb = up(end, 1ull << 30) >> 30;
    h[0x10D] = gb <= 1 ? 0xFA : gb <= 2 ? 0xF8 : gb <= 4 ? 0xF0 : gb <= 8 ? 0xE0 : gb <= 16 ? 0xE1 : 0xE2;
    put(h, 0x110, id);
    put(h, 0x118, u32(end / kSector - 1));
    put(h, 0x130, u64(kCardStart));
    put(h, 0x138, u64(root.size()));
    const auto sum = sumOf(root.data(), root.size()), rest = sumOf(h.data() + 0x200, 0x200);
    memcpy(h.data() + 0x140, sum.data(), 32);
    memcpy(h.data() + 0x160, rest.data(), 32);
    put(h, 0x180, u32(1));
    put(h, 0x184, u32(2));
    put(h, 0x18C, u32(secure / kSector));
    return h;
}
}

size_t ticketSize(const std::vector<u8>& d) {
    const size_t s = signatureSize(small<u32>(d, 0));
    if (!s || d.size() < s + 0x180) return 0;
    const u32 more = small<u32>(d, s + 0x174);                              // the extra part that only some have
    const size_t n = s + 0x180 + (more < 0x10000 ? more : 0);
    return n <= d.size() ? n : 0;
}

bool commonTicket(const std::vector<u8>& d, const LicenceId& id) {
    const size_t s = signatureSize(small<u32>(d, 0));
    return ticketSize(d) && d[s + 0x141] == 0 && !memcmp(d.data() + s + 0x160, id.data(), id.size());
}

size_t certSize(const std::vector<u8>& d) {
    size_t at = 0;
    for (;;) {
        const size_t s = signatureSize(big<u32>(d, at));
        if (!s || at + s + 0x88 > d.size()) return at;
        const u32 kind = big<u32>(d, at + s + 0x40);                        // of the key inside
        const size_t key = kind == 0 ? 0x238 : kind == 1 ? 0x138 : kind == 2 ? 0x78 : 0;
        if (!key || at + s + 0x88 + key > d.size()) return at;
        at += s + 0x88 + key;
    }
}

Packer::Packer(Maker m, SdStore& card) : make_(std::move(m)), card_(card), th_([this] { threadSetup("pack"); run(); }) {}

void Packer::stop() {
    { std::lock_guard g(m_); stop_ = true; cancel_ = true; }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void Packer::run() {
    std::unique_lock g(m_);
    while (!stop_) {
        if (jobs_.empty()) { cv_.wait(g); continue; }
        const auto f = std::move(jobs_.front());
        jobs_.pop_front();
        g.unlock();
        f();
        g.lock();
    }
}

std::vector<Game> Packer::games() { std::lock_guard g(m_); return games_; }
std::vector<u8> Packer::icon(u64 id) { std::lock_guard g(m_); const auto i = icons_.find(id); return i == icons_.end() ? std::vector<u8>{} : i->second; }
std::string Packer::listError() { std::lock_guard g(m_); return listError_; }
Packer::View Packer::view() { std::lock_guard g(m_); return v_; }

void Packer::reload() {
    if (loading_.exchange(true)) return;
    { std::lock_guard g(m_); jobs_.push_back([this] { load(); loading_ = false; generation_++; }); }
    cv_.notify_all();
}

void Packer::load() {
    std::unique_ptr<Shelf> s;
    std::string why;
    std::vector<Owned> all;
    Err e = make_(s, &why);
    if (e == Err::Ok && (e = s->titles(all)) != Err::Ok) why = "The console's list of titles can't be read (" + s->lastError() + ")";
    std::map<u64, Game> by;
    for (Owned& t : all) {
        std::erase_if(t.parts, [](const ContentInfo& p) { return p.type == kDeltaFragment; });
        if (!t.application || t.parts.empty()) continue;
        Game& g = by[t.application];
        g.id = t.application;
        auto& to = t.key.type == kApplication ? g.game : t.key.type == kPatch ? g.update : g.addons;
        if (&to != &g.addons && !to.empty()) {                              // an older one that was left behind
            // The newest counts. If the same one is installed and on the card, the card's: it is the original.
            if (to[0].key.version < t.key.version || (to[0].key.version == t.key.version && t.onCard)) to[0] = std::move(t);
            continue;
        }
        to.push_back(std::move(t));
    }
    std::vector<Game> list;
    for (auto& [id, g] : by) {
        if (stop_) return;
        std::vector<u8> pic;
        u64 version = 1;
        for (const auto* v : {&g.game, &g.update}) for (const Owned& t : *v) version += t.key.version + 1;
        Known& k = known_[id];
        if (k.version != version) { k = {version, {}, {}}; if (!s->describe(id, &k.name, &k.shown, &pic)) k.version = 0; }
        g.name = k.name.empty() ? idText(id) : k.name;
        g.version = k.shown;
        std::sort(g.addons.begin(), g.addons.end(), [](const Owned& a, const Owned& b) { return a.key.id != b.key.id ? a.key.id < b.key.id : a.key.version > b.key.version; });
        g.addons.erase(std::unique(g.addons.begin(), g.addons.end(), [](const Owned& a, const Owned& b) { return a.key.id == b.key.id; }), g.addons.end());
        if (!pic.empty()) { std::lock_guard k(m_); icons_[id] = std::move(pic); }
        list.push_back(std::move(g));
    }
    std::sort(list.begin(), list.end(), [](const Game& a, const Game& b) { const bool c = !a.game.empty() && a.game[0].onCard, d = !b.game.empty() && b.game[0].onCard; if (c != d) return c; const std::string x = lower(a.name), y = lower(b.name); return x != y ? x < y : a.id < b.id; });
    logLine("pack: %d titles of %d games%s%s", int(all.size()), int(list.size()), why.empty() ? "" : ", ", why.c_str());
    std::lock_guard g(m_);
    games_ = std::move(list);
    listError_ = e == Err::Ok ? "" : why.empty() ? errText(e) : why;
    textSeen(listError_);
}

// ---- what can go into the file? ----

void Packer::look(u64 id) {
    {
        std::lock_guard g(m_);
        if (v_.step != Off && v_.step != Done && v_.step != Failed) return;
        const auto it = std::find_if(games_.begin(), games_.end(), [&](const Game& x) { return x.id == id; });
        if (it == games_.end()) return;
        v_ = {};
        v_.game = *it;
        v_.step = Looking;
        v_.started = nowSeconds();
        titles_.clear();
        int group = 0;
        for (const auto* list : {&it->game, &it->update, &it->addons}) { for (const Owned& t : *list) { titles_.push_back({}); titles_.back().t = t; titles_.back().group = group; } group++; }
        cancel_ = false;
        jobs_.push_back([this, id] { lookAt(id); });
    }
    cv_.notify_all();
}

void Packer::lookAt(Shelf& s, Title& t) {
    auto lock = [&](const char* why) { t.locked = why; textSeen(why); logLine("pack: %016llx stays: %s (%s)", (unsigned long long)t.t.key.id, why, s.lastError().c_str()); };
    const char* unread = t.t.onCard ? kNoCard : kMissing;
    std::vector<LicenceId> ids;
    bool described = false, changed = false;            // changed: the marks were taken away when a card file was installed
    for (const ContentInfo& p : t.t.parts) {
        if (cancel_) return;
        std::vector<u8> head(size_t(std::min<u64>(p.size(), Target::kPartHead)));
        if (head.empty() || s.read(t.t, p.id, 0, head.data(), head.size()) != Err::Ok) return lock(unread);
        if (head.size() == Target::kPartHead) {
            LicenceId id{};
            bool mark = false;
            if (s.headOf(head.data(), id, mark) != Err::Ok) return lock(kChanged);
            t.fromCard |= mark;
            if (id != LicenceId{} && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
        if (p.type == kMeta) {
            // The description is small: its check sum tells whether the title is as it was made, and if it came from a card.
            if (p.size() > 64 * 1024 * 1024) return lock(kChanged);
            std::vector<u8> all(size_t(p.size()));
            if (s.read(t.t, p.id, 0, all.data(), all.size()) != Err::Ok) return lock(unread);
            described = true;
            if (!fits(sumOf(all.data(), all.size()), p.id)) {
                if (all.size() < Target::kPartHead || s.markCard(all.data()) != Err::Ok || !fits(sumOf(all.data(), all.size()), p.id)) return lock(kChanged);
                t.fromCard = changed = true;
            }
        }
        t.heads[p.id] = std::move(head);
    }
    if (!described) return lock(kMissing);
    if (changed) for (auto& [id, h] : t.heads) if (h.size() == Target::kPartHead && s.markCard(h.data()) != Err::Ok) return lock(kChanged);
    for (const LicenceId& id : ids) {
        Licence l{id, {}, {}};
        if (const Err e = s.licence(id, l.ticket, l.cert); e != Err::Ok) return lock(e == Err::NotFound ? kBound : kMissing);
        t.licences.push_back(std::move(l));
    }
}

void Packer::groups() {
    Group g[3];
    for (const Title& t : titles_) {
        Group& x = g[t.group];
        x.count++;
        x.onCard |= t.t.onCard;
        if (!t.locked.empty()) { x.locked++; x.why = t.locked; continue; }
        x.fromCard |= t.fromCard;
        x.size += t.t.size();
    }
    v_.parts = g[0];
    v_.update = g[1];
    v_.addons = g[2];
}

void Packer::lookAt(u64) {
    std::unique_ptr<Shelf> s;
    std::string why;
    std::vector<Title> now;
    { std::lock_guard g(m_); now = titles_; }
    if (const Err e = make_(s, &why); e != Err::Ok) return fail(e, why);
    for (Title& t : now) if (!cancel_) lookAt(*s, t);
    std::lock_guard g(m_);
    if (cancel_) { v_ = {}; titles_.clear(); return; }
    titles_ = std::move(now);
    groups();
    if (v_.parts.open() || v_.update.open() || v_.addons.open()) { v_.step = Choose; return; }
    v_.step = Failed;
    for (const Group* x : {&v_.addons, &v_.update, &v_.parts}) if (!x->why.empty()) v_.note = x->why;
    v_.bound = v_.note == kBound;
}

void Packer::close() {
    std::lock_guard g(m_);
    if (v_.step == Looking) { cancel_ = true; return; }
    if (v_.step == Writing || v_.step == Checking) return;
    v_ = {};
    titles_.clear();
}

void Packer::fail(Err e, const std::string& why) {
    std::lock_guard g(m_);
    if (cancel_ || e == Err::Cancelled) { v_ = {}; titles_.clear(); return; }
    v_.step = Failed;
    v_.note = why.empty() ? errText(e) : why;
    textSeen(v_.note);
    logLine("pack: FAILED: %s", v_.note.c_str());
}

// ---- the file ----

// Under m_. Small parts come first: an installer that reads from the front then knows early what it is about, and a
// title that was changed on this console is found out early.
Packer::Plan Packer::arrange(const Wanted& w, bool sizeOnly) {
    Plan p;
    std::vector<LicenceId> seen;
    std::vector<ContentId> have;
    std::vector<File> tickets;
    for (size_t i = 0; i < titles_.size(); i++) {
        const Title& t = titles_[i];
        if (!t.locked.empty() || !(t.group == 0 ? w.game : t.group == 1 ? w.update : w.addons)) continue;
        for (const Licence& l : t.licences) {
            if (std::find(seen.begin(), seen.end(), l.id) != seen.end()) continue;
            seen.push_back(l.id);
            const std::string n = hex(l.id.data(), 16);
            tickets.push_back({n + ".tik", 0, l.ticket.size(), l.ticket, i, {}});
            tickets.push_back({n + ".cert", 0, l.cert.size(), l.cert, i, {}});
        }
        std::vector<ContentInfo> parts = t.t.parts;
        std::stable_sort(parts.begin(), parts.end(), [](const ContentInfo& a, const ContentInfo& b) { return (a.type == kMeta) != (b.type == kMeta) ? a.type == kMeta : a.size() < b.size(); });
        for (const ContentInfo& c : parts) {
            if (std::find(have.begin(), have.end(), c.id) != have.end()) continue;
            have.push_back(c.id);
            p.files.push_back({hex(c.id.data(), 16) + (c.type == kMeta ? ".cnmt.nca" : ".nca"), 0, c.size(), {}, i, c.id});
        }
    }
    p.files.insert(p.files.begin(), tickets.begin(), tickets.end());

    u64 at = 0;
    for (File& f : p.files) { f.off = at; at += f.size; if (w.card) at = up(at, kSector); }
    if (!w.card) {
        size_t names = 0;
        for (const File& f : p.files) names += f.name.size() + 1;
        const size_t text = 16 + p.files.size() * 24;
        std::vector<u8>& h = p.start;
        h.resize(up(text + names, 32));
        memcpy(h.data(), "PFS0", 4);
        put(h, 4, u32(p.files.size()));
        put(h, 8, u32(h.size() - text));
        size_t n = 0;
        for (size_t i = 0; i < p.files.size(); i++) {
            const File& f = p.files[i];
            put(h, 16 + i * 24, f.off);
            put(h, 24 + i * 24, f.size);
            put(h, 32 + i * 24, u32(n));
            memcpy(h.data() + text + n, f.name.data(), f.name.size());
            n += f.name.size() + 1;
        }
    } else {
        std::vector<CardFile> list;
        for (const File& f : p.files) {
            CardFile c{f.name, f.off, f.size, u32(std::min<u64>(f.size, kSector)), {}};
            const auto& t = titles_[f.title];
            const std::vector<u8>& from = f.data.empty() ? t.heads.at(f.id) : f.data;
            if (!sizeOnly) c.sum = sumOf(from.data(), c.summed);
            list.push_back(std::move(c));
        }
        const std::vector<u8> nothing = cardList({}), secure = cardList(list);
        const u64 empty = nothing.size();
        const auto none = sumOf(nothing.data(), nothing.size()), sum = sizeOnly ? none : sumOf(secure.data(), secure.size());
        const std::vector<u8> root = cardList({{"update", 0, empty, u32(empty), none}, {"normal", empty, empty, u32(empty), none}, {"secure", 2 * empty, secure.size() + at, u32(secure.size()), sum}});
        const u64 begin = kCardStart + root.size() + 2 * empty;
        p.start = cardHead(titles_.empty() ? 0 : titles_[0].t.application, root, begin, begin + secure.size() + at);
        for (const auto* x : {&root, &nothing, &nothing, &secure}) p.start.insert(p.start.end(), x->begin(), x->end());
    }
    for (File& f : p.files) f.off += p.start.size();
    p.size = p.start.size() + at;
    return p;
}

u64 Packer::fileSize(const Wanted& w) { std::lock_guard g(m_); return v_.step == Choose ? arrange(w, true).size : 0; }

bool Packer::start(const Wanted& want) {
    {
        std::lock_guard g(m_);
        if (v_.step != Choose) return false;
        Wanted w = want;
        w.card |= onlyCard(v_, w);
        const Plan p = arrange(w, true);
        if (p.files.empty()) return false;
        cancel_ = false;
        v_.step = Writing;
        v_.total = p.size;
        v_.done = 0;
        v_.started = nowSeconds();
        jobs_.push_back([this, w] { write(w); });
    }
    cv_.notify_all();
    return true;
}

namespace { std::string writing(Err e, const std::string& path) { return !Volumes::slotOf(path) ? "Writing to the SD Card failed" : e == Err::Gone || e == Err::Full ? errText(e) : "Writing to the USB drive failed"; } }

void Packer::write(Wanted w) {
    std::unique_ptr<Shelf> s;
    std::string why, path;
    if (const Err e = make_(s, &why); e != Err::Ok) return fail(e, why);
    const std::string dir = dirOn(w.place);
    for (const std::string& d : w.place.empty() ? std::vector<std::string>{"/switch", "/switch/NXDrop", dir} : std::vector<std::string>{w.place + "/NXDrop", dir}) card_.mkdir(d);
    u32 crc = 0;
    u64 size = 0;
    Err e = Err::Ok;
    for (bool again = true; again;) {
        again = false;
        Plan p;
        {
            std::lock_guard g(m_);
            p = arrange(w, false);
            size = v_.total = p.size;
            v_.done = 0;
            // "Hazelfield 1.2.0 [0100500000000000].nsp". The version is the one of the newest part, so it only fits if that is in.
            const bool newest = (w.update && v_.update.open()) || (w.game && v_.parts.open() && !v_.update.count);
            std::string stem = plainName(v_.game.name, 120);
            if (newest && !v_.game.version.empty()) stem += " " + plainName(v_.game.version, 20);
            for (size_t k; (k = stem.find("  ")) != std::string::npos;) stem.erase(k, 1);
            if (stem.starts_with(" ")) stem.erase(0, 1);
            const std::string id = (stem.empty() ? "[" : " [") + idText(v_.game.id) + "]";
            Entry there;
            for (int i = 1; i < 1000; i++) {
                path = dir + "/" + stem + id +(i == 1 ? "" : " (" + std::to_string(i) + ")") + (w.card ? ".xci" : ".nsp");
                if (card_.stat(path, there) != Err::Ok) break;
            }
        }
        e = copy(*s, p, path, &crc, why, again);
        if (again) {                                                        // it came from a card after all
            std::lock_guard g(m_);
            groups();
            w.card |= onlyCard(v_, w);
        }
    }
    if (e != Err::Ok) return fail(e, why);
    if (onCardChanged) onCardChanged(dir);
    logLine("pack: %s, %llu bytes", path.c_str(), (unsigned long long)size);
    {
        std::lock_guard g(m_);
        v_.path = path;
        v_.step = check ? Checking : Done;
        v_.done = 0;
        v_.started = nowSeconds();
    }
    if (!check) return;
    e = compare(path, size, crc);
    if (e != Err::Ok && e != Err::Cancelled) {
        card_.remove(path);
        if (onCardChanged) onCardChanged(dir);
        if (e == Err::Gone) return fail(e, errText(e));
        return fail(Err::Damaged, w.place.empty() ? "The SD card didn't keep the file as it was written. It was deleted again" : "The USB drive didn't keep the file as it was written. It was deleted again");
    }
    logLine("pack: %s", e == Err::Ok ? "checked" : "not checked");
    std::lock_guard g(m_);
    v_.step = Done;
}

Err Packer::copy(Shelf& s, const Plan& p, const std::string& path, u32* crc, std::string& why, bool& again) {
    std::unique_ptr<Sink> sink;
    if (const Err e = card_.create(path, p.size, true, sink); e != Err::Ok) {
        u64 total = 0, free = 0;
        if (e == Err::Full && card_.spaceAt(path, &total, &free) == Err::Ok) why = "Needs " + sizeText(p.size) + (path.starts_with(kDir) ? ", but the SD Card has only " : ", but the USB drive has only ") + sizeText(free) + " free";
        return e;
    }
    WriteBehind out(*sink);
    AlignedBuffer buf(2 * kBlock);
    u64 at = 0;
    *crc = 0;
    auto push = [&](const u8* d, size_t n) -> Err {
        *crc = crc32(*crc, d, n);
        at += n;
        if (const Err e = out.push(d, n); e != Err::Ok) { why = writing(e, path); return e; }
        std::lock_guard g(m_);
        v_.done = at;
        return Err::Ok;
    };
    auto fill = [&](u64 to) -> Err { const std::vector<u8> zero(size_t(to - at)); return zero.empty() ? Err::Ok : push(zero.data(), zero.size()); };
    if (const Err e = push(p.start.data(), p.start.size()); e != Err::Ok) return e;
    for (const File& f : p.files) {
        if (const Err e = fill(f.off); e != Err::Ok) return e;
        if (!f.data.empty()) { if (const Err e = push(f.data.data(), f.data.size()); e != Err::Ok) return e; continue; }
        Title& t = titles_[f.title];                                        // nobody else changes it in this step
        const std::vector<u8>& head = t.heads.at(f.id);
        Sha256 sum, other;                                                  // other: as if it came from a card
        std::vector<u8> marked;
        if (!t.fromCard && head.size() == Target::kPartHead) { marked = head; if (s.markCard(marked.data()) != Err::Ok) marked.clear(); }
        for (u64 n = 0; n < f.size;) {
            if (cancel_) return Err::Cancelled;
            const size_t k = size_t(std::min<u64>(buf.size(), f.size - n));
            if (const Err e = s.read(t.t, f.id, n, buf.data(), k); e != Err::Ok) { why = (t.t.onCard ? "The game card can't be read any more (" : "A part of this title can't be read (") + s.lastError() + ")"; return e; }
            size_t from = 0;
            if (!n) {
                memcpy(buf.data(), head.data(), head.size());
                if (!marked.empty()) { other.update(marked.data(), marked.size()); from = marked.size(); }
            }
            sum.update(buf.data(), k);
            if (!marked.empty()) other.update(buf.data() + from, k - from);
            if (const Err e = push(buf.data(), k); e != Err::Ok) return e;
            n += k;
        }
        std::array<u8, 32> a, b;
        sum.finish(a.data());
        other.finish(b.data());
        if (fits(a, f.id)) continue;
        if (!marked.empty() && fits(b, f.id)) {                             // the description had no mark, this part had one: begin again with it
            logLine("pack: %s came from a card", f.name.c_str());
            std::lock_guard g(m_);
            t.fromCard = true;
            for (auto& [id, h] : t.heads) {
                const bool meta = std::any_of(t.t.parts.begin(), t.t.parts.end(), [&](const ContentInfo& c) { return c.id == id && c.type == kMeta; });
                if (!meta && h.size() == Target::kPartHead) s.markCard(h.data());
            }
            again = true;
            return Err::Ok;
        }
        why = "A part of this title is damaged, or was changed on this console";
        logLine("pack: %s has another check sum: %s", f.name.c_str(), hex(a.data(), 16).c_str());
        return Err::Damaged;
    }
    if (const Err e = fill(p.size); e != Err::Ok) return e;
    Err e = out.drain();
    if (e == Err::Ok) e = sink->finish();
    if (e != Err::Ok) why = writing(e, path);
    return e;
}

Err Packer::compare(const std::string& path, u64 size, u32 crc) {
    std::unique_ptr<RawFile> f;
    if (const Err e = card_.open(path, f); e != Err::Ok) return e;
    if (f->size() != size) return Err::Damaged;
    AlignedBuffer buf(2 * kBlock);
    u32 now = 0;
    for (u64 at = 0; at < size;) {
        if (cancel_) return Err::Cancelled;
        size_t got = 0;
        const Err e = f->read(at, buf.data(), size_t(std::min<u64>(buf.size(), size - at)), &got);
        if (e != Err::Ok || !got) return Err::Damaged;
        now = crc32(now, buf.data(), got);
        at += got;
        std::lock_guard g(m_);
        v_.done = at;
    }
    return now == crc ? Err::Ok : Err::Damaged;
}

}  // namespace nxd
