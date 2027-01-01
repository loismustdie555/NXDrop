// SPDX-License-Identifier: GPL-2.0-only
#include "saves/drive.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>

namespace nxd {

// A ZIP file made for the PC. It goes away when nobody needs it any more.
struct SaveStore::Made {
    Made(RawFs& c, std::string p) : card(c), path(std::move(p)) {}
    ~Made() { f.reset(); card.removeFile(path); }
    RawFs& card;
    std::string path, name;
    std::unique_ptr<RawFile> f;
    double at = 0;
};
template <class M> struct MadeFile : RawFile {
    explicit MadeFile(std::shared_ptr<M> x) : m(std::move(x)) {}
    std::shared_ptr<M> m;
    u64 size() override { return m->f->size(); }
    Err read(u64 off, void* b, size_t n, size_t* got) override { return m->f->read(off, b, n, got); }
    Err write(u64, const void*, size_t) override { return Err::Protected; }
    Err flush() override { return Err::Ok; }
};

class SaveDropSink : public Sink {
public:
    SaveDropSink(SaveStore& s, std::unique_ptr<Sink> inner, std::string temp, std::string file, u64 size) : s_(s), inner_(std::move(inner)), temp_(std::move(temp)), file_(std::move(file)), size_(size) {}
    ~SaveDropSink() override { if (inner_) { inner_.reset(); } if (!handed_) s_.saves_.card().removeFile(temp_); }
    Err write(const void* d, size_t n) override { return inner_->write(d, n); }
    Err finish() override {
        Err e = inner_->finish();
        if (e != Err::Ok) return e;
        inner_.reset();
        SaveWork w{s_.saves_.card(), s_.saves_.system(), {}};
        e = w.check(temp_, &save_, file_);
        if (e == Err::Ok && !save_.key.app) { e = Err::Unsupported; w.why = "Which game is it? Put its number into the file's name, like 01007EF00011E000.zip"; }
        note_ = e == Err::Ok ? "Checked. The console asks where to put it" : w.why;
        return e;
    }
    std::string note() override { return note_; }
    void ended(u32) override {
        handed_ = true;
        { std::lock_guard g(s_.m_); s_.dropped_["/" + file_] = {file_, false, size_}; }
        s_.saves_.arrived({temp_, file_, save_});
    }
private:
    SaveStore& s_;
    std::unique_ptr<Sink> inner_;
    std::string temp_, file_, note_;
    u64 size_;
    SaveNote save_;
    bool handed_ = false;
};

std::vector<SaveStore::Item> SaveStore::items() {
    std::vector<Item> r;
    for (const Saves::Row& x : saves_.rows()) {
        if (!x.ready || !x.files) continue;
        Item i;
        i.row = x;
        i.note.key = x.key;
        i.note.game = x.game;
        i.note.user = x.user;
        i.note.stamp = x.stamp.empty() ? "20260101T000000" : x.stamp;
        std::string n;
        for (size_t at = 0; at < x.game.size();) {
            const size_t from = at;
            const u32 c = nextChar(x.game, at);
            if (c < 32 || c == 0xFFFD || c == 0x2122 || c == 0xAE || c == 0xA9 || n.size() > 90) continue;
            if (c < 128 && std::string_view("\\/:*?\"<>|").find(char(c)) != std::string_view::npos) n += ' ';
            else n.append(x.game, from, at - from);
        }
        std::string u = x.user;
        for (char& c : u) if (std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos) c = ' ';
        i.name = n + ", " + u + " [" + hex16(x.key.app) + "]" + (x.key.index ? " " + std::to_string(x.key.index) : "") + ".zip";
        r.push_back(std::move(i));
    }
    return r;
}

// The size has to be known before the file is made: without compression it can be calculated.
Err SaveStore::measure(Item& i) {
    const SaveKey& k = i.row.key;
    {
        std::lock_guard g(m_);
        const auto it = known_.find(k);
        if (it != known_.end() && it->second.stamp == i.row.stamp && it->second.bytes == i.row.bytes && it->second.files == i.row.files) { i.size = it->second.zip; i.note.size = it->second.size; return Err::Ok; }
    }
    Tree t;
    {
        std::lock_guard u(saves_.using_());
        std::unique_ptr<SaveFs> fs;
        if (const Err e = saves_.system().sizes(k, &i.note.size); e != Err::Ok) return e;
        if (const Err e = saves_.system().open(k, false, fs); e != Err::Ok) return e;
        if (const Err e = readTree(*fs, t); e != Err::Ok) return e;
    }
    std::vector<std::pair<std::string, u64>> f;
    for (const auto& d : t.folders) f.push_back({d.substr(1) + "/", 0});
    for (const auto& [p, z] : t.files) f.push_back({p.substr(1), z});
    i.size = ZipWriter::plainSize(f, i.note.text().size());
    std::lock_guard g(m_);
    known_[k] = {i.row.stamp, i.row.bytes, i.row.files, i.size, i.note.size};
    return Err::Ok;
}

bool SaveStore::hidden(const std::string& path) {
    std::lock_guard g(m_);
    std::erase_if(hidden_, [](const auto& x) { return nowSeconds() - x.second > 60; });
    return hidden_.count(path) != 0;
}

Err SaveStore::list(const std::string& dir, std::vector<Entry>& out) {
    if (dir != "/") return Err::NotFound;
    for (Item& i : items()) if (!hidden("/" + i.name) && measure(i) == Err::Ok) out.push_back({i.name, false, i.size});
    std::lock_guard g(m_);
    for (const auto& [p, e] : dropped_) if (std::none_of(out.begin(), out.end(), [&](const Entry& x) { return x.name == e.name; })) out.push_back(e);
    return Err::Ok;
}

Err SaveStore::stat(const std::string& path, Entry& out) {
    if (!hidden(path)) for (Item& i : items()) if ("/" + i.name == path) {
        const Err e = measure(i);
        if (e == Err::Ok) out = {i.name, false, i.size};
        return e;
    }
    std::lock_guard g(m_);
    const auto it = dropped_.find(path);
    if (it == dropped_.end()) return Err::NotFound;
    out = it->second;
    return Err::Ok;
}

std::string SaveStore::date(const std::string& path) { for (const Item& i : items()) if ("/" + i.name == path) return i.row.stamp; return ""; }

Err SaveStore::remove(const std::string& path) {
    // A save is never deleted from the PC. But File Explorer deletes before it replaces a file: let it think so.
    std::lock_guard g(m_);
    if (dropped_.erase(path)) return Err::Ok;
    hidden_[path] = nowSeconds();
    return Err::Ok;
}

Err SaveStore::open(const std::string& path, std::unique_ptr<RawFile>& out) {
    for (Item& i : items()) {
        if ("/" + i.name != path || hidden(path)) continue;
        {
            std::lock_guard g(m_);
            if (last_ && last_->name == i.name && nowSeconds() - last_->at < 30) { last_->at = nowSeconds(); out = std::make_unique<MadeFile<Made>>(last_); return Err::Ok; }
            last_.reset();
        }
        if (const Err e = measure(i); e != Err::Ok) return e;
        saves_.makeFolders();
        auto f = std::make_shared<Made>(saves_.card(), std::string(Saves::kDir) + "/.pc" + std::to_string(number_++) + ".zip");
        std::lock_guard u(saves_.using_());
        SaveWork w{saves_.card(), saves_.system(), {}};
        if (const Err e = w.pack(i.row.key, i.note, f->path, false, nullptr); e != Err::Ok) { logLine("saves: for the PC: %s", w.why.c_str()); return e; }
        if (const Err e = saves_.card().open(f->path, false, f->f); e != Err::Ok) return e;
        if (f->f->size() != i.size) {
            logLine("saves: %s: %llu bytes instead of %llu", i.name.c_str(), (unsigned long long)f->f->size(), (unsigned long long)i.size);
            std::lock_guard g(m_);
            known_.erase(i.row.key);
            return Err::Io;
        }
        f->name = i.name;
        f->at = nowSeconds();
        std::lock_guard g(m_);
        last_ = f;
        out = std::make_unique<MadeFile<Made>>(f);
        return Err::Ok;
    }
    return Err::NotFound;
}

Err SaveStore::create(const std::string& path, u64 size, bool known, std::unique_ptr<Sink>& out) {
    if (parentPath(path) != "/" || !endsWith(path, ".zip")) return Err::Unsupported;
    saves_.makeFolders();
    const std::string temp = std::string(Saves::kDir) + "/.dropped" + std::to_string(number_++) + ".zip";
    saves_.card().removeFile(temp);
    std::unique_ptr<Sink> inner;
    if (const Err e = card_.create(temp, size, known, inner); e != Err::Ok) return e;
    out = std::make_unique<SaveDropSink>(*this, std::move(inner), temp, baseName(path), size);
    return Err::Ok;
}

}  // namespace nxd
