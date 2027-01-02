// NXDrop: installing a title while it arrives, piece by piece, without a copy on the SD card.
// NSP and XCI (game card image), and the same with compressed parts: NSZ and XCZ.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/hash.hpp"
#include "core/store.hpp"
#include "install/ncz.hpp"
#include <array>
#include <list>
#include <map>

namespace nxd {

using ContentId = std::array<u8, 16>;

struct ContentInfo {                    // same bytes as the system's own structure
    ContentId id{};
    u32 sizeLow = 0;
    u8 sizeHigh = 0, attr = 0, type = 0, idOffset = 0;
    u64 size() const { return u64(sizeHigh) << 32 | sizeLow; }
};
static_assert(sizeof(ContentInfo) == 0x18);

struct MetaKey {
    u64 id = 0;
    u32 version = 0;
    u8 type = 0, installType = 0, pad[2] = {};
};
static_assert(sizeof(MetaKey) == 0x10);

enum MetaType : u8 { kApplication = 0x80, kPatch = 0x81, kAddOn = 0x82, kDelta = 0x83, kDataPatch = 0x84 };
enum ContentType : u8 { kMeta = 0, kProgram = 1, kControl = 3, kDeltaFragment = 6 };

// What the parts of a title are, from the .cnmt file inside the NSP.
struct Meta {
    MetaKey key;
    u64 application = 0;                // the game it belongs to
    u32 needsSystem = 0;                // smallest system version, 0 = any
    struct Part { ContentInfo info; std::array<u8, 32> hash; };
    std::vector<Part> parts;            // without delta fragments
    // The record for the system's list of installed titles.
    std::vector<u8> record(const ContentInfo& self) const;
    std::vector<u8> header, extended, infos;
};
Err parseMeta(const std::vector<u8>& file, Meta& out);

// What the question on the screen shows.
struct TitleInfo {
    std::string name, publisher, version;   // may be empty
    std::string kind;                       // "Game or program", "Update", "Add-on"
    std::string installed;                  // what is there already, empty if nothing
    u64 id = 0, size = 0;
    std::vector<u8> icon;                   // JPEG
    int titles = 1;                         // some files hold a game together with its update
};
bool parseControl(const std::vector<u8>& nacp, TitleInfo& out);   // name, publisher, version

// Does the file's name say that it can be installed?
bool isTitleFile(const std::string& name);

// The system's side of installing. The tests use a stand-in.
struct Target {
    virtual ~Target() = default;
    virtual std::string storageName() = 0;                                       // "SD Card" or "System Memory"
    virtual Err space(u64* total, u64* free) = 0;
    virtual u32 systemVersion() = 0;                                             // 22.1.0 = 0x160100
    virtual Err createPart(const ContentId& id, u64 size) = 0;                   // an unfinished part
    virtual Err writePart(const ContentId& id, u64 off, const void* d, size_t n) = 0;
    virtual void dropPart(const ContentId& id) = 0;
    // The parts on a game card are marked "game card" at their start; the system starts them only from there.
    // Changes the mark in the first kPartHead bytes to "download".
    static constexpr size_t kPartHead = 0x400;
    virtual Err unmarkCard(u8* head) = 0;
    virtual bool refusedChanged() { return false; }                              // was the last fault "this title was changed"?
    virtual Err readMeta(const ContentId& id, std::vector<u8>& cnmt) = 0;        // from the unfinished part
    // Name and icon, also from an unfinished part. May fail: some titles are locked until their ticket is there.
    virtual Err readControl(const ContentId& id, u64 program, std::vector<u8>& nacp, std::vector<u8>& icon) = 0;
    virtual Err installedVersion(const MetaKey& key, bool* there, u32* version) = 0;
    virtual Err importTicket(const std::vector<u8>& ticket, const std::vector<u8>& cert) = 0;
    virtual Err commitPart(const ContentId& id) = 0;                             // unfinished -> finished
    virtual Err putRecord(const MetaKey& key, const std::vector<u8>& record) = 0;
    virtual Err showOnHome(u64 application, const MetaKey& key) = 0;
    virtual void removeOlder(const MetaKey& key, const std::vector<ContentId>& keep) = 0;
    virtual std::string nameOf(u64 application) = 0;
    virtual std::string lastError() = 0;                                         // the system's error number
};

// Two steps, because the user decides in between: finish() checks everything and changes nothing.
// install() puts the title in place. Without install() all traces disappear with the object.
class NspSink : public Sink {
public:
    NspSink(std::unique_ptr<Target> t, u64 size);
    ~NspSink() override;
    Err write(const void* d, size_t n) override;
    Err finish() override;
    std::string note() override { return note_; }
    std::string title() override { return title_; }

    // Looks into a file that lies on the card, for the question. Leaves nothing behind.
    Err peek(RawFile& f);
    Err install();
    const TitleInfo& info() const { return info_; }

private:
    struct Todo { Meta meta; ContentInfo self; };
    Err check(bool everything);
    void describe();
    struct Part {
        std::string name;
        u64 off = 0, size = 0;                  // in the file
        u64 full = 0;                           // unpacked; the same as size if it isn't compressed
        enum Kind { Skip, Content, Small } kind = Skip;
        bool isMeta = false, packed = false, created = false, whole = false;
        ContentId id{};
        std::array<u8, 32> hash{};
        std::vector<u8> data;                   // Small: ticket or certificate
    };
    Err fail(Err e, std::string why);
    Err damaged() { return fail(Err::Damaged, "The file is damaged or not complete"); }
    void want(u64 at, size_t n);                // the next piece of the file's list
    Err readList();                             // that piece is there
    Err readFiles(size_t entry);                // the list of parts is there
    Err room(u64 need);                         // is that much free?
    Err startPart(Part& p);
    Err take(Part& p, const u8* d, size_t n);   // bytes of the part as they are in the file
    Err put(Part& p, const u8* d, size_t n);    // bytes of the finished part
    Err endPart(Part& p);

    std::unique_ptr<Target> t_;
    u64 size_, at_ = 0;
    enum { Start, NspList, CardHead, CardHeadLate, RootStart, RootList, SecureStart, SecureList, Ready } step_ = Start;
    std::vector<u8> head_;
    u64 headAt_ = 0;
    size_t headNeed_ = 0;
    bool card_ = false;                         // XCI or XCZ
    std::vector<Part> parts_;
    size_t cur_ = 0;
    std::unique_ptr<Sha256> sha_;
    std::unique_ptr<NczReader> ncz_;
    std::vector<u8> start_;                     // of the part that is being written, while its mark isn't changed yet
    u64 partAt_ = 0;
    Err failed_ = Err::Ok;
    std::string note_, title_;
    std::vector<Todo> todo_;
    TitleInfo info_;
};

// A question for the user: may this be installed?
struct Question {
    u32 id = 0;
    bool onCard = false;                        // the file lies on the SD card (then it can also be kept)
    std::string file;                           // its name
    TitleInfo info;
    bool onDrive = false;                       // it lies on a USB drive: NXDrop never deletes it there by itself
};
enum class Answer { Install, InstallAndDelete, No };

// Everything about installing: asks first, then does it, one title after the other, on its own thread.
class Installer {
public:
    using Maker = std::function<Err(std::unique_ptr<Target>&, std::string* why)>;
    Installer(Maker m, SdStore& card, Hub& hub);
    ~Installer();

    void askAboutFile(const std::string& path);                          // a title file on the SD card
    void askAboutArrived(u32 job, std::unique_ptr<NspSink> s, std::string file);
    // The question to show now, if there is one. waiting: how many come after it.
    bool question(Question* q, size_t* waiting);
    void answer(u32 id, Answer a, bool forAll);
    bool working();                                                       // is something being installed right now?
    size_t open();                                                        // questions, also those still being prepared

    std::function<void(const std::string& dir)> onCardChanged;           // a file was deleted after installing
    Err make(std::unique_ptr<Target>& t, std::string* why) { return make_(t, why); }
private:
    struct Item {
        u32 id = 0, job = 0;
        std::string path, file;                 // path: only if on the card
        std::unique_ptr<NspSink> arrived;
        TitleInfo info;
        enum { Look, Ask, Go, Gone } step = Look;
        bool deleteAfter = false;
        bool decided = false;                   // "the same for all" was chosen before this one was ready
        Answer decision = Answer::No;
    };
    void run();
    void start(Item& i, Answer a);
    void look(Item& it, std::unique_lock<std::mutex>& g);
    void go(Item& it, std::unique_lock<std::mutex>& g);
    Maker make_;
    SdStore& card_;
    Hub& hub_;
    std::mutex m_;
    std::condition_variable cv_;
    std::list<Item> items_;
    u32 nextId_ = 1;
    bool stop_ = false, busy_ = false;
    std::atomic<bool> quit_{false};
    std::thread th_;
};

// The drive "Install Games": what is dropped there is checked while it arrives. Then the console asks.
class InstallStore : public Store {
public:
    explicit InstallStore(Installer& i) : installer_(i) {}
    std::string label() override { return "Install Games"; }
    JobKind kind() override { return JobKind::Install; }
    Err space(u64* total, u64* free) override;
    Err list(const std::string& dir, std::vector<Entry>& out) override;
    Err stat(const std::string& path, Entry& out) override;
    Err mkdir(const std::string& path) override;
    Err remove(const std::string& path) override;
    Err rename(const std::string&, const std::string&) override { return Err::Unsupported; }
    Err open(const std::string&, std::unique_ptr<RawFile>&) override { return Err::Unsupported; }
    Err create(const std::string& path, u64 size, bool sizeKnown, std::unique_ptr<Sink>& out) override;
private:
    friend class DropSink;
    Installer& installer_;
    std::mutex m_;
    std::map<std::string, Entry> shown_;        // what was dropped, so that File Explorer finds it again
};

}  // namespace nxd
