// NXDrop: a private backup, as an NSP or XCI file, of a game that is installed on this console or on the game card in it.
// The parts are copied as they are, still encrypted. A licence that was made for this console only stays on it: the system
// doesn't hand it out, and NXDrop doesn't go around that.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "install/nsp.hpp"

namespace nxd {

// One installed title: a game, an update or an add-on.
struct Owned {
    MetaKey key;
    u64 application = 0;
    u8 storage = 0;                             // where it lies; only the console's side knows what the number means
    bool onCard = false;                        // on the game card in the slot
    std::vector<ContentInfo> parts;             // with the description (kMeta), without delta fragments
    u64 size() const { u64 n = 0; for (const ContentInfo& p : parts) n += p.size(); return n; }
};

using LicenceId = std::array<u8, 16>;           // all zero: needs none

// The console's list of titles, installed and on the game card, only for reading. The tests use a stand-in.
struct Shelf {
    virtual ~Shelf() = default;
    virtual Err titles(std::vector<Owned>& out) = 0;
    virtual bool describe(u64 application, std::string* name, std::string* version, std::vector<u8>* icon) = 0;
    virtual Err read(const Owned& t, const ContentId& id, u64 off, void* d, size_t n) = 0;
    // Both take the first Target::kPartHead bytes of a part.
    virtual Err headOf(const u8* head, LicenceId& id, bool& cardMark) = 0;
    virtual Err markCard(u8* head) = 0;                                     // the opposite of Target::unmarkCard
    virtual Err licence(const LicenceId& id, std::vector<u8>& ticket, std::vector<u8>& cert) = 0;   // NotFound: it belongs to this console only
    virtual std::string lastError() = 0;
};

// How long are the ticket and the chain of certificates at the start of this memory? 0: that is none.
size_t ticketSize(const std::vector<u8>& d);
size_t certSize(const std::vector<u8>& d);
// Is the ticket one for everybody and for this licence? Tickets for one console name that console and its owner's account.
bool commonTicket(const std::vector<u8>& d, const LicenceId& id);

// A game with everything that belongs to it.
struct Game {
    u64 id = 0;
    std::string name, version;                  // version: as the newest part shows it, "1.2.0"; may be empty
    std::vector<Owned> game, update, addons;    // at most one each of the first two
    u64 size() const { u64 n = 0; for (const auto* v : {&game, &update, &addons}) for (const Owned& t : *v) n += t.size(); return n; }
};

struct Wanted { bool game = true, update = true, addons = true, card = false; std::string place = {}; };      // card: XCI instead of NSP; place: "/usb1:", empty: the SD card

// Lists the games, looks into one, and writes the file, in the background.
class Packer {
public:
    static constexpr const char* kDir = "/switch/NXDrop/Games";
    static std::string dirOn(const std::string& place) { return place.empty() ? kDir : place + "/NXDrop/Games"; }
    u64 largest(const std::string& place) { return card_.largest(dirOn(place)); }
    using Maker = std::function<Err(std::unique_ptr<Shelf>&, std::string* why)>;
    Packer(Maker m, SdStore& card);
    ~Packer() { stop(); }
    void stop();                                // ends whatever runs; an unfinished file disappears

    void reload();
    std::vector<Game> games();
    std::vector<u8> icon(u64 id);
    bool loading() { return loading_; }
    std::string listError();
    u32 generation() { return generation_; }

    enum Step { Off, Looking, Choose, Writing, Checking, Done, Failed };
    struct Group {
        int count = 0, locked = 0;              // locked: can't leave this console
        u64 size = 0;                           // without the locked ones
        bool fromCard = false;                  // made for a card: only an XCI holds the original, byte for byte
        bool onCard = false;                    // lies on the game card in the slot
        std::string why;                        // why something is locked
        bool open() const { return count > locked; }
    };
    struct View {
        Step step = Off;
        Game game;
        Group parts, update, addons;            // parts: the game itself
        u64 done = 0, total = 0;
        double started = 0;
        std::string path, note;                 // note: a sentence after a fault
        bool bound = false;                     // the fault is only that the licence belongs to this console
    };
    View view();
    void look(u64 id);                          // first step: what can go into the file?
    u64 fileSize(const Wanted& w);              // in the step Choose
    static bool onlyCard(const View& v, const Wanted& w) { return (w.game && v.parts.fromCard) || (w.update && v.update.fromCard) || (w.addons && v.addons.fromCard); }
    bool start(const Wanted& w);
    void cancel() { cancel_ = true; }           // while checking: the file stays
    void close();                               // the result has been seen; also stops the first two steps
    bool working() { const Step s = view().step; return s == Looking || s == Writing || s == Checking; }

    std::function<void(const std::string& dir)> onCardChanged;
    std::atomic<bool> check{true};              // read the finished file again and compare

private:
    struct Licence { LicenceId id; std::vector<u8> ticket, cert; };
    struct Title {
        Owned t;
        int group = 0;                          // 0 game, 1 update, 2 add-on
        bool fromCard = false;
        std::string locked;                     // why it can't leave this console; empty: it can
        std::vector<Licence> licences;
        std::map<ContentId, std::vector<u8>> heads;     // the start of each part, as it was in the original
    };
    struct File { std::string name; u64 off = 0, size = 0; std::vector<u8> data; size_t title = 0; ContentId id{}; };
    struct Plan { std::vector<u8> start; std::vector<File> files; u64 size = 0; };

    void run();
    void load();
    void lookAt(u64 id);
    void lookAt(Shelf& s, Title& t);
    void groups();                              // View from titles_; under m_
    Plan arrange(const Wanted& w, bool sizeOnly);
    void write(Wanted w);
    Err copy(Shelf& s, const Plan& p, const std::string& path, u32* crc, std::string& why, bool& again);
    Err compare(const std::string& path, u64 size, u32 crc);
    void fail(Err e, const std::string& why);

    Maker make_;
    SdStore& card_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Game> games_;
    std::map<u64, std::vector<u8>> icons_;
    std::string listError_;
    struct Known { u64 version = 0; std::string name, shown; };
    std::map<u64, Known> known_;                // names take time to read; only the background thread uses this
    View v_;
    std::vector<Title> titles_;                 // of v_.game
    std::deque<std::function<void()>> jobs_;
    std::atomic<bool> loading_{false}, cancel_{false}, stop_{false};
    std::atomic<u32> generation_{0};
    std::thread th_;
};

}  // namespace nxd
