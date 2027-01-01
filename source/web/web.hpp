// NXDrop: files over Wi-Fi. A small web server on the console; a phone or a computer opens its page in any browser.
// It shows the same three drives as File Explorer does over the cable. Nobody gets in without the code on the
// console's screen or a yes there.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/store.hpp"
#include "web/bundle.hpp"
#include <map>
#include <set>

namespace nxd {

void randomBytes(void* d, size_t n);        // platform

// What the server needs from the console.
struct WebHost {
    virtual ~WebHost() = default;
    virtual bool network(std::string* why) = 0;                     // sockets can be used from now on
    virtual u32 address() = 0;                                      // network byte order; 0: not connected
    virtual std::vector<u8> page(const std::string& name) = 0;
    virtual bool flightMode() { return false; }
    // One file from the internet, encrypted and with the other side's papers checked. take() gets it piece by piece (total: 0 if
    // it isn't known) and returns false to stop. hops: the addresses it was sent on to.
    struct Fetched { int status = 0; std::vector<std::string> hops; };
    virtual bool fetch(const std::string& url, const std::function<bool(const u8* d, size_t n, u64 total)>& take, const std::atomic<bool>& stop, Fetched* out, std::string* why) { (void)url; (void)take; (void)stop; (void)out; (void)why; return false; }
    // Do Nintendo's servers answer this console? Asked through the console's own name service, where Atmosphere redirects
    // names. That works without Wi-Fi, too: a blocked name never leaves the console.
    enum Nintendo { Checking, Blocked, Open, Outdated };            // Outdated: blocked only for old programs, Atmosphere is too old for this firmware
    virtual Nintendo nintendo() { return Open; }
    virtual bool block(std::string* why) { *why = "Not possible here"; return false; }     // writes Atmosphere's list and has it read
};

class WebServer {
public:
    enum State { Off, Starting, On, NoNetwork, Failed };
    enum Answer { No, Once, Always };
    struct Device { u32 id = 0; std::string name; bool always = false; double seen = 0; };
    struct Ask { u32 id = 0; std::string name; int number = 0; };   // the browser shows the same number
    struct View {
        State state = Off;
        std::string address, name, why;     // "http://192.168.1.23", "nxdrop.local"
        std::string code;                   // what the picture on the screen leads to: lets in whoever scans it
        std::vector<Device> devices;
        Ask ask;                            // id 0: nobody is asking
        bool active = false;                // somebody did something within the last minute
    };

    WebServer(std::vector<Store*> drives, Hub& hub, RawFs& fs, WebHost& host);
    ~WebServer();
    void start();                           // comes back at once
    void stop();                            // waits; a running transfer ends
    bool running() { return want_; }
    View view();
    void answer(u32 askId, Answer a);
    size_t remembered();                    // devices with "Always Allow"
    void forgetDevices();

    std::function<void(Store*, const std::string& dir)> changed;    // for File Explorer
    std::function<std::string()> waits;     // what the console is waiting for, a sentence for the page
    std::string consoleName = "Nintendo Switch";
    std::vector<u16> ports = {80, 8080, 8081, 8082, 8083};
    bool findable = true;                   // answer to the name "nxdrop.local"

private:
    struct Conn;
    struct Request;
    struct Known { u32 id; std::string key, name, from; bool in = false, no = false, always = false; double seen = 0; int refused = 0; };
    void run();
    void work();
    void closeAll();
    bool serve(Conn& c);                    // false: close the connection
    bool route(Conn& c, Request& r);
    bool api(Conn& c, Request& r, Known& who);
    bool sendFile(Conn& c, Request& r, Store& s, const std::string& path);
    bool takeFile(Conn& c, Request& r, Store& s, const std::string& path);
    bool makeZip(Conn& c, Request& r, Store& s, const std::string& dir);
    bool sendZip(Conn& c, Request& r);
    bool enter(Conn& c, Request& r);
    Known* device(const std::string& key);  // m_ is held
    std::string state();
    void loadDevices();
    void saveDevices();
    void nameService(bool first);
    std::vector<Store*> drives_;
    Hub& hub_;
    RawFs& fs_;
    WebHost& host_;
    std::mutex m_, queueMutex_;
    std::condition_variable cv_;
    View v_;
    std::vector<Known> known_;
    std::map<std::string, std::string> results_;    // why an upload failed, for the page to ask afterwards
    struct Ready { std::string id; std::shared_ptr<const Bundle> what; double at; };
    std::deque<Ready> zips_;                // asked for, and now the browser comes to get them
    double asked_ = -100, askSeen_ = 0;
    u32 nextId_ = 1;
    u32 ip_ = 0;
    u16 port_ = 0;
    int door_ = -1, names_ = -1;
    std::string label_ = "nxdrop";
    double told_ = 0;
    std::deque<std::unique_ptr<Conn>> ready_, back_;
    std::atomic<bool> want_{false}, stop_{false};
    std::thread th_;
};

// The picture with the code, as rows of true (dark) and false.
std::vector<std::vector<bool>> qrCode(const std::string& text);

}  // namespace nxd
