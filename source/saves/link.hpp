// NXDrop: saves from one console to another. Both run NXDrop, one sends and one receives; both people say yes.
// The conversation is the same whether the consoles talk directly (local wireless) or over the same Wi-Fi.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "saves/saves.hpp"

namespace nxd {

// What a sending console tells everybody nearby.
struct Beacon {
    std::string name;                       // of the console or its user
    std::string opened;                     // with which game NXDrop was opened there; matters for local wireless
    u16 port = 0;
    u16 saves = 0;
    u32 id = 0;                             // by chance: the same console seen in two ways is still one
    std::vector<u8> pack() const;
    bool parse(const u8* d, size_t n);
};
struct Peer { std::string key; Beacon beacon; bool anyGame = true; };   // anyGame: it doesn't matter which game NXDrop was opened with

// The way consoles find each other.
struct Nearby {
    virtual ~Nearby() = default;            // leaves the network again
    virtual Err host(const Beacon& b, std::string* why) = 0;            // be found
    virtual Err look(std::vector<Peer>& found, std::string* why) = 0;   // takes a second or so
    virtual Err join(const Peer& p, u32* address, std::string* why) = 0;  // address: network byte order
    virtual void tick() {}                  // now and then while hosting
    virtual bool anyGame() { return true; } // after host(): can consoles join that have opened NXDrop with another game?
    virtual bool otherGame() { return false; }      // after a failed join(): that was the reason
};

// Over the router: a short message to everybody, once a second.
class WifiNearby : public Nearby {
public:
    explicit WifiNearby(std::vector<u32> alsoTo = {}) : also_(std::move(alsoTo)) {}     // further addresses, for the tests
    ~WifiNearby() override;
    Err host(const Beacon& b, std::string* why) override;
    Err look(std::vector<Peer>& found, std::string* why) override;
    Err join(const Peer& p, u32* address, std::string* why) override;
    void tick() override;
private:
    struct Seen { Peer peer; u32 address; double at; };
    std::vector<u32> also_;
    std::vector<u8> message_;
    std::vector<Seen> seen_;
    int fd_ = -1;
    double told_ = -10;
};

class SaveLink {
public:
    static constexpr u16 kPort = 28820;     // 28830 to 28839 for the saves, 28821 for finding each other
    using Maker = std::function<std::unique_ptr<Nearby>(bool direct, std::string* why)>;
    SaveLink(Saves& s, Maker m) : saves_(s), make_(std::move(m)) {}
    ~SaveLink() { stop(); }

    enum Step {
        Off,
        Waiting,        // sender: until another console comes
        AskSend,        // sender: "Send to ...?"
        Looking,        // receiver: list of consoles
        Joining,        // receiver: connecting, then until the other side has said yes
        Choosing,       // receiver: which saves, for which user
        Moving,         // both
        Ended,          // both: result
    };
    struct Offer { SaveKey key; std::string game, user; u64 bytes = 0; bool replaces = false; };
    struct View {
        Step step = Off;
        bool sending = false, direct = true;
        std::string other, why, current;    // the other console; the reason for a failure; the save on its way
        int code = 0;                       // the same number on both screens
        bool anyGame = true;                // sender, waiting: see Nearby
        bool otherGame = false;             // Ended: the consoles opened NXDrop with different games, and here that matters
        std::string otherOpened;            // with what the other one did
        std::vector<Peer> peers;
        std::vector<Offer> offers;
        size_t at = 0, of = 0;
        u64 done = 0, all = 0;
        std::vector<Saves::Result> results;
        bool failed = false;
    };
    View view();
    void send(std::vector<SaveKey> what, Beacon me, bool direct);
    void receive(Beacon me, bool direct);
    void answer(bool yes);                              // AskSend
    void pick(const std::string& peerKey);              // Looking
    void choose(std::vector<bool> which, std::vector<Uid> users);   // Choosing. users: who gets each of them
    void stop();
    u16 port = kPort;                       // the tests use others
private:
    class Wire;
    void start(std::function<void()> f);
    void set(const std::function<void(View&)>& f) { std::lock_guard g(m_); f(v_); }
    void end(bool failed, std::string why);
    void runSend(std::vector<SaveKey> what, Beacon me, bool direct);
    void runReceive(Beacon me, bool direct);
    Saves& saves_;
    Maker make_;
    std::mutex m_;
    std::condition_variable cv_;
    View v_;
    int answer_ = -1;
    std::string picked_;
    bool chosen_ = false;
    std::vector<bool> which_;
    std::vector<Uid> users_;
    std::atomic<bool> stop_{false};
    std::thread th_;
};

}  // namespace nxd
