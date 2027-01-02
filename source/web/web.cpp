// SPDX-License-Identifier: GPL-2.0-only
#include "web/web.hpp"
#include "core/hash.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "core/worker.hpp"
extern "C" {
#include "qr/qrcodegen.h"
}
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef NXDROP_VERSION
#define NXDROP_VERSION "0.0.0"
#endif

namespace nxd {

namespace {

constexpr size_t kMostHeader = 16 * 1024, kMostBody = 64 * 1024, kMostConns = 24;
#ifdef NXD_EMULATOR
constexpr size_t kAtOnce = 16 * 1024;           // the emulator for the tests breaks from 32 KB on
#else
constexpr size_t kAtOnce = 64 * 1024;
#endif
constexpr const char* kDevices = "/switch/NXDrop/devices.txt";
constexpr double kIdle = 20;                    // seconds without a request until a connection is closed

bool nonBlocking(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) == 0; }
std::string hex(const u8* d, size_t n) { std::string s; char b[3]; for (size_t i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", d[i]); s += b; } return s; }
std::string sha(const std::string& s) { Sha256 h; h.update(s.data(), s.size()); u8 o[32]; h.finish(o); return hex(o, 32); }
std::string ipText(u32 a) { char b[20]; const u8* p = reinterpret_cast<const u8*>(&a); snprintf(b, sizeof b, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]); return b; }
bool same(const std::string& a, const std::string& b) { if (a.size() != b.size()) return false; u8 x = 0; for (size_t i = 0; i < a.size(); i++) x |= u8(a[i] ^ b[i]); return !x; }

std::string json(const std::string& s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (u8(c) < 32 || c == '<') { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o + "\"";
}

// %41 and so on. Not UTF-8 or with a zero in it: not ok.
bool unescape(const std::string& s, std::string& out) {
    out.clear();
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '%') { out += s[i]; continue; }
        if (i + 2 >= s.size() || !isxdigit(u8(s[i + 1])) || !isxdigit(u8(s[i + 2]))) return false;
        out += char(strtoul(s.substr(i + 1, 2).c_str(), nullptr, 16));
        i += 2;
    }
    return out.find('\0') == std::string::npos;
}

// A path from outside: absolute, no "..", nothing empty.
bool goodPath(const std::string& p) {
    if (p == "/") return true;
    if (p.empty() || p[0] != '/' || p.back() == '/' || p.size() > 700) return false;
    for (size_t at = 1; at <= p.size();) {
        const size_t end = std::min(p.find('/', at), p.size());
        const std::string part = p.substr(at, end - at);
        if (part.empty() || part == "." || part == ".." || part.find('\\') != std::string::npos || part.find(':') != std::string::npos) return false;
        for (const char c : part) if (u8(c) < 32) return false;
        at = end + 1;
    }
    return true;
}

// The kind of device, as it says itself.
std::string deviceName(const std::string& agent) {
    auto has = [&](const char* s) { return agent.find(s) != std::string::npos; };
    if (has("iPhone")) return "iPhone";
    if (has("iPad")) return "iPad";
    if (has("Android")) return has("Mobile") ? "Android phone" : "Android tablet";
    if (has("Windows")) return "Windows PC";
    if (has("Macintosh")) return "Mac";
    if (has("CrOS")) return "Chromebook";
    if (has("Linux")) return "Linux PC";
    return "Device";
}

const char* kindOf(const std::string& name) {       // only what a browser may show by itself
    const std::string n = lower(name);
    if (n.ends_with(".jpg") || n.ends_with(".jpeg")) return "image/jpeg";
    if (n.ends_with(".png")) return "image/png";
    if (n.ends_with(".gif")) return "image/gif";
    if (n.ends_with(".bmp")) return "image/bmp";
    if (n.ends_with(".webp")) return "image/webp";
    if (n.ends_with(".mp4")) return "video/mp4";
    return nullptr;
}

// A file's name in a header: plain letters, and the real name beside it.
std::string fileHeader(const std::string& name) {
    std::string plain, coded;
    char b[4];
    for (const char c : name) {
        plain += u8(c) < 32 || u8(c) > 126 || c == '"' || c == '\\' ? '_' : c;
        if (isalnum(u8(c)) || strchr("-_.~", c)) coded += c; else { snprintf(b, sizeof b, "%%%02X", u8(c)); coded += b; }
    }
    return "attachment; filename=\"" + plain + "\"; filename*=UTF-8''" + coded;
}

int codeOf(Err e) { switch (e) { case Err::NotFound: case Err::Gone: return 404; case Err::Exists: case Err::Busy: return 409; case Err::Full: return 507; case Err::Protected: return 403; case Err::Ok: return 200; default: return 400; } }
const char* statusText(int c) { switch (c) { case 200: return "OK"; case 206: return "Partial Content"; case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found"; case 405: return "Method Not Allowed"; case 409: return "Conflict"; case 411: return "Length Required"; case 413: return "Content Too Large"; case 416: return "Range Not Satisfiable"; case 431: return "Request Header Fields Too Large"; case 507: return "Insufficient Storage"; default: return "Error"; } }

}  // namespace

struct WebServer::Request {
    std::string method, path, agent, host, cookie, origin, range, id;
    std::map<std::string, std::string> q;
    u64 length = 0;
    bool hasLength = false, ours = false, keep = true, expect = false;
};

struct WebServer::Conn {
    int fd;
    u32 from;                                       // address of the other side
    const std::atomic<bool>& stop;
    std::string in;                                 // read but not used yet
    double used = nowSeconds();
    Conn(int f, u32 a, const std::atomic<bool>& s) : fd(f), from(a), stop(s) {}
    ~Conn() { close(fd); }
    bool wait(short what, double seconds) {
        for (const double end = nowSeconds() + seconds; nowSeconds() < end && !stop;) {
            pollfd p{fd, what, 0};
            const int k = poll(&p, 1, 200);
            if (k > 0) return true;
            if (k < 0 && errno != EINTR) return false;
        }
        return false;
    }
    // Some bytes; 0: the other side has gone, or nothing came for too long.
    size_t read(void* d, size_t n, double seconds = 30) {
        if (!in.empty()) { const size_t k = std::min(n, in.size()); memcpy(d, in.data(), k); in.erase(0, k); return k; }
        for (;;) {
            const ssize_t k = recv(fd, d, std::min(n, kAtOnce), 0);
            if (k > 0) return size_t(k);
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) return 0;
            if (!wait(POLLIN, seconds)) return 0;
        }
    }
    bool write(const void* d, size_t n) {
        const char* p = static_cast<const char*>(d);
        while (n) {
            const ssize_t k = ::send(fd, p, std::min(n, kAtOnce), MSG_NOSIGNAL);
            if (k > 0) { p += k; n -= size_t(k); continue; }
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) return false;
            if (!wait(POLLOUT, 30)) return false;
        }
        return true;
    }
    bool head(int code, const std::string& type, u64 length, const std::string& more, bool keep) {
        std::string h = "HTTP/1.1 " + std::to_string(code) + " " + statusText(code) + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(length) +
            "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\nConnection: " + (keep ? "keep-alive" : "close") + "\r\n" + more + "\r\n";
        return write(h.data(), h.size());
    }
    bool reply(int code, const std::string& body, const std::string& more = {}, bool keep = true) { return head(code, "application/json", body.size(), more, keep) && write(body.data(), body.size()) && keep; }
    bool fail(int code, const std::string& why, bool keep = true) { textSeen(why); return reply(code, "{\"error\":" + json(trText(why)) + "}", {}, keep); }
    // Takes in what is still coming, so that the other side gets to read the answer.
    void swallow(u64 n) { std::vector<u8> b(kAtOnce); for (const double end = nowSeconds() + 4; n && nowSeconds() < end && !stop;) { const size_t k = read(b.data(), size_t(std::min<u64>(n, b.size())), 1); if (!k) break; n -= k; } }
};

WebServer::WebServer(std::vector<Store*> drives, Hub& hub, RawFs& fs, WebHost& host) : drives_(std::move(drives)), hub_(hub), fs_(fs), host_(host) { loadDevices(); }
WebServer::~WebServer() { stop(); }

// ---- devices ----

void WebServer::loadDevices() {
    std::unique_ptr<RawFile> f;
    if (fs_.open(kDevices, false, f) != Err::Ok) return;
    std::string s(size_t(std::min<u64>(f->size(), 64 * 1024)), '\0');
    size_t got = 0;
    if (s.empty() || f->read(0, s.data(), s.size(), &got) != Err::Ok) return;
    s.resize(got);
    for (size_t at = 0; at < s.size() && known_.size() < 50;) {
        const size_t end = std::min(s.find('\n', at), s.size());
        const std::string l = s.substr(at, end - at);
        at = end + 1;
        if (l.size() < 66 || l[64] != ' ' || l.find_first_not_of("0123456789abcdef") != 64) continue;
        std::string name = l.substr(65, 60);
        for (char& c : name) if (u8(c) < 32) c = ' ';
        known_.push_back({nextId_++, l.substr(0, 64), name, "", true, false, true, 0, 0});
    }
}

void WebServer::saveDevices() {                     // m_ is held
    std::string s;
    for (const Known& k : known_) if (k.always) s += k.key + " " + k.name + "\n";
    fs_.mkdir("/switch");
    fs_.mkdir("/switch/NXDrop");
    fs_.removeFile(kDevices);
    if (s.empty()) return;
    std::unique_ptr<RawFile> f;
    Err e = fs_.create(kDevices, s.size(), false);
    if (e == Err::Ok) e = fs_.open(kDevices, true, f);
    if (e == Err::Ok) e = f->write(0, s.data(), s.size());
    if (e == Err::Ok) e = f->flush();
    if (e != Err::Ok) logLine("web: devices not saved, %s", errText(e));
}

WebServer::Known* WebServer::device(const std::string& key) {
    if (key.size() != 32) return nullptr;
    const std::string k = sha(key);
    for (Known& x : known_) if (same(x.key, k)) return &x;
    return nullptr;
}

size_t WebServer::remembered() { std::lock_guard g(m_); return size_t(std::count_if(known_.begin(), known_.end(), [](const Known& k) { return k.always; })); }

void WebServer::forgetDevices() {
    std::lock_guard g(m_);
    known_.clear();
    saveDevices();
}

void WebServer::answer(u32 id, Answer a) {
    std::lock_guard g(m_);
    if (v_.ask.id != id) return;
    v_.ask = {};
    for (Known& k : known_) if (k.id == id) {
        k.in = a != No;
        k.no = a == No;
        k.always = a == Always;
        k.seen = nowSeconds();
        logLine("web: %s (%s): %s", k.name.c_str(), k.from.c_str(), a == No ? "no" : a == Once ? "yes" : "always");
        if (a == No) for (Known& o : known_) if (o.from == k.from) o.refused++;
        if (a == Always) saveDevices();
    }
}

WebServer::View WebServer::view() {
    std::lock_guard g(m_);
    View v = v_;
    const double now = nowSeconds();
    if (v.ask.id && now - askSeen_ > 6) { v_.ask = v.ask = {}; }         // the page was closed
    for (const Known& k : known_) if (k.in && k.seen && now - k.seen < 60) v.devices.push_back({k.id, k.name, k.always, k.seen});
    v.active = !v.devices.empty();
    return v;
}

// ---- running ----

void WebServer::start() {
    if (want_) return;
    if (th_.joinable()) th_.join();
    want_ = true;
    stop_ = false;
    { std::lock_guard g(m_); v_.state = Starting; v_.why.clear(); }
    th_ = std::thread([this] { threadSetup("web"); run(); });
}

void WebServer::stop() {
    want_ = false;
    stop_ = true;
    cv_.notify_all();
    if (th_.joinable()) th_.join();
    std::lock_guard g(m_);
    v_ = {};
    for (Known& k : known_) { k.seen = 0; if (!k.always) k.in = k.no = false; k.refused = 0; }
}

void WebServer::closeAll() {
    if (door_ >= 0) close(door_);
    if (names_ >= 0) close(names_);
    door_ = names_ = -1;
}

void WebServer::run() {
    std::string why;
    auto set = [&](State s, const std::string& w = {}) { std::lock_guard g(m_); v_.state = s; v_.why = w; v_.address.clear(); v_.name.clear(); v_.code.clear(); };
    auto nap = [&](double s) { std::unique_lock g(queueMutex_); cv_.wait_for(g, std::chrono::duration<double>(s), [&] { return stop_.load(); }); };
    if (!host_.network(&why)) { set(Failed, why); return; }
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; i++) workers.emplace_back([this] { threadSetup("web"); work(); });
    std::vector<std::unique_ptr<Conn>> idle;
    while (!stop_) {
        // Wi-Fi may come, go, or change its address while NXDrop is open.
        const u32 ip = host_.address();
        if (!ip) { closeAll(); idle.clear(); set(NoNetwork); nap(1); continue; }
        if (door_ < 0 || ip != ip_) {
            closeAll();
            ip_ = ip;
            for (const u16 p : ports) {
                const int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
                if (fd < 0) break;
                setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
                sockaddr_in s{};
                s.sin_family = AF_INET;
                s.sin_addr.s_addr = htonl(INADDR_ANY);
                s.sin_port = htons(p);
                if (bind(fd, reinterpret_cast<sockaddr*>(&s), sizeof s) == 0 && listen(fd, 8) == 0 && nonBlocking(fd)) { door_ = fd; port_ = p; break; }
                close(fd);
            }
            if (door_ < 0) { set(Failed, "The network can't be used (" + std::to_string(errno) + ")"); nap(3); continue; }
            u8 r[10];
            randomBytes(r, sizeof r);
            const std::string tail = port_ == 80 ? "" : ":" + std::to_string(port_);
            {
                std::lock_guard g(m_);
                v_.state = On;
                v_.why.clear();
                v_.code = hex(r, sizeof r);
                v_.address = "http://" + ipText(ip) + tail;
                v_.name.clear();
            }
            logLine("web: %s%s", ipText(ip).c_str(), tail.c_str());
            if (findable) nameService(true);
        }
        std::vector<pollfd> p{{door_, POLLIN, 0}};
        if (names_ >= 0) p.push_back({names_, POLLIN, 0});
        const size_t first = p.size();
        {
            std::lock_guard g(queueMutex_);
            for (auto& c : back_) idle.push_back(std::move(c));
            back_.clear();
        }
        for (auto& c : idle) p.push_back({c->fd, POLLIN, 0});
        const int k = poll(p.data(), nfds_t(p.size()), idle.empty() ? 250 : 60);
        if (stop_) break;
        if (k < 0) { nap(0.1); continue; }
        if (names_ >= 0) nameService(false);
        const double now = nowSeconds();
        for (size_t i = idle.size(); i-- > 0;) {
            if (p[first + i].revents || !idle[i]->in.empty()) {
                std::lock_guard g(queueMutex_);
                ready_.push_back(std::move(idle[i]));
                cv_.notify_one();
            } else if (now - idle[i]->used < kIdle) continue;
            idle.erase(idle.begin() + long(i));
        }
        if (p[0].revents) {
            sockaddr_in s{};
            socklen_t n = sizeof s;
            const int fd = accept(door_, reinterpret_cast<sockaddr*>(&s), &n);
            if (fd >= 0) {
                const int on = 1;
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
                if (idle.size() >= kMostConns) idle.erase(idle.begin());                // the one that has waited longest
                if (nonBlocking(fd)) idle.push_back(std::make_unique<Conn>(fd, s.sin_addr.s_addr, stop_)); else close(fd);
            }
        }
    }
    cv_.notify_all();
    for (auto& t : workers) t.join();
    closeAll();
    std::lock_guard g(queueMutex_);
    ready_.clear();
    back_.clear();
}

void WebServer::work() {
    for (;;) {
        std::unique_ptr<Conn> c;
        {
            std::unique_lock g(queueMutex_);
            cv_.wait(g, [&] { return stop_ || !ready_.empty(); });
            if (stop_) return;
            c = std::move(ready_.front());
            ready_.pop_front();
        }
        if (!serve(*c)) continue;
        c->used = nowSeconds();
        std::lock_guard g(queueMutex_);
        back_.push_back(std::move(c));
    }
}

bool WebServer::serve(Conn& c) {
    size_t end;
    while ((end = c.in.find("\r\n\r\n")) == std::string::npos) {
        if (c.in.size() > kMostHeader) return c.fail(431, "Too much", false);
        char b[2048];
        std::string have;
        have.swap(c.in);                            // read() would hand out what is there already
        const size_t k = c.read(b, sizeof b, 5);
        c.in.swap(have);
        if (!k) return false;
        c.in.append(b, k);
    }
    const std::string h = c.in.substr(0, end + 2);
    c.in.erase(0, end + 4);
    Request r;
    const size_t line = h.find("\r\n"), a = h.find(' '), b = h.find(' ', a + 1);
    if (a == std::string::npos || b == std::string::npos || b > line || h.compare(b + 1, 5, "HTTP/") != 0) return c.fail(400, "Not understood", false);
    r.method = h.substr(0, a);
    std::string target = h.substr(a + 1, b - a - 1);
    r.keep = h.compare(b + 1, 8, "HTTP/1.0") != 0;
    for (size_t at = line + 2; at < h.size();) {
        const size_t e = h.find("\r\n", at), colon = h.find(':', at);
        if (e == std::string::npos) break;
        if (colon != std::string::npos && colon < e) {
            const std::string name = lower(h.substr(at, colon - at));
            size_t v0 = colon + 1;
            while (v0 < e && h[v0] == ' ') v0++;
            const std::string v = h.substr(v0, e - v0);
            if (name == "content-length") {
                if (v.empty() || v.size() > 15 || v.find_first_not_of("0123456789") != std::string::npos || (r.hasLength && r.length != strtoull(v.c_str(), nullptr, 10))) return c.fail(400, "Not understood", false);
                r.length = strtoull(v.c_str(), nullptr, 10);
                r.hasLength = true;
            } else if (name == "transfer-encoding") return c.fail(411, "The size must be known", false);
            else if (name == "user-agent") r.agent = v;
            else if (name == "host") r.host = lower(v);
            else if (name == "cookie") r.cookie = v;
            else if (name == "origin") r.origin = lower(v);
            else if (name == "range") r.range = v;
            else if (name == "x-nxdrop") r.ours = true;
            else if (name == "x-upload") r.id = v.substr(0, 40);
            else if (name == "expect") r.expect = lower(v) == "100-continue";
            else if (name == "connection" && lower(v) == "close") r.keep = false;
        }
        at = e + 2;
    }
    const size_t mark = target.find('?');
    std::string query = mark == std::string::npos ? "" : target.substr(mark + 1);
    if (!unescape(target.substr(0, mark), r.path)) return c.fail(400, "Not understood", false);
    for (size_t at = 0; at < query.size();) {
        const size_t e = std::min(query.find('&', at), query.size()), eq = query.find('=', at);
        std::string v;
        if (eq != std::string::npos && eq < e) { if (!unescape(query.substr(eq + 1, e - eq - 1), v)) return c.fail(400, "Not understood", false); r.q[query.substr(at, eq - at)] = v; }
        at = e + 1;
    }
    return route(c, r) && r.keep;
}

bool WebServer::route(Conn& c, Request& r) {
    // A page from somewhere else must not get in by way of this device's browser: the name has to be ours (a foreign
    // name can be made to lead here), and everything that changes something carries a header that only our page can add.
    std::string host = r.host;
    if (const size_t p = host.rfind(':'); p != std::string::npos && host.find(']') == std::string::npos) host.resize(p);
    std::string mine;
    { std::lock_guard g(m_); mine = label_ + ".local"; }
    if (host != ipText(ip_) && host != mine && host != "127.0.0.1" && host != "localhost") return c.fail(403, "Open the address that the console shows", false);
    if (!r.origin.empty() && r.origin != "http://" + r.host) return c.fail(403, "Open the address that the console shows", false);

    if (r.method == "GET" && !r.path.starts_with("/api/")) {
        const bool page = r.path == "/" || r.path == "/index.html", icon = r.path == "/icon.png" || r.path == "/favicon.ico" || r.path == "/apple-touch-icon.png";
        if (!page && !icon) return c.fail(404, "Not found");
        auto d = host_.page(page ? "index.html" : "icon.png");
        if (page) {                                 // the words go into the page itself: it needs them before it is let in
            std::string t(d.begin(), d.end()), words = languageTable();
            const std::string lang = "lang=\"en\"", place = "/*WORDS*/{}";
            for (size_t i = 0; (i = words.find('<', i)) != std::string::npos; i += 6) words.replace(i, 1, "\\u003c");
            if (const size_t at = t.find(place); at != std::string::npos) t.replace(at, place.size(), words);
            if (const size_t at = t.find(lang); at != std::string::npos) t.replace(at, lang.size(), "lang=\"" + language() + "\"");
            d.assign(t.begin(), t.end());
        }
        return c.head(200, page ? "text/html; charset=utf-8" : "image/png", d.size(), page ? "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n" : "", r.keep) && c.write(d.data(), d.size());
    }
    if (r.method != "GET" && !r.ours) { c.fail(403, "Open the address that the console shows", false); return false; }
    if (r.path == "/api/enter" && r.method == "POST") return enter(c, r);

    std::string key;
    if (const size_t at = (";" + r.cookie).find("nxdrop="); at != std::string::npos) key = r.cookie.substr(at - 1 + 7, 32);
    Known who{};
    {
        std::lock_guard g(m_);
        Known* k = device(key);
        if (k && k->in) { k->seen = nowSeconds(); k->from = ipText(c.from); who = *k; }
    }
    if (!who.in) { c.fail(401, "The console hasn't let this device in", false); c.swallow(std::min<u64>(r.length, 4 << 20)); return false; }
    return api(c, r, who);
}

// Lets a device in: with the code from the picture, or after a yes on the console.
bool WebServer::enter(Conn& c, Request& r) {
    if (r.length) { c.swallow(std::min(r.length, u64(kMostBody))); if (r.length > kMostBody) return false; }
    std::string key;
    if (const size_t at = (";" + r.cookie).find("nxdrop="); at != std::string::npos) key = r.cookie.substr(at - 1 + 7, 32);
    std::string more, body;
    int code = 200;
    {
        std::lock_guard g(m_);
        const double now = nowSeconds();
        const std::string from = ipText(c.from);
        Known* k = device(key);
        if (!k) {
            // Not more than 50 that are only asking; the oldest go.
            std::erase_if(known_, [&](const Known& x) { return !x.always && !x.in && x.id != v_.ask.id && known_.size() >= 50; });
            u8 b[16];
            randomBytes(b, sizeof b);
            key = hex(b, sizeof b);
            int refused = 0;
            for (const Known& x : known_) if (x.from == from) refused = std::max(refused, x.refused);
            known_.push_back({nextId_++, sha(key), deviceName(r.agent), from, false, false, false, now, refused});
            k = &known_.back();
            more = "Set-Cookie: nxdrop=" + key + "; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict\r\n";
        }
        k->from = from;
        if (!k->in && !v_.code.empty() && r.q.count("k") && same(r.q["k"], v_.code)) {
            k->in = true;
            k->no = false;
            if (v_.ask.id == k->id) v_.ask = {};
            logLine("web: %s (%s) has the code", k->name.c_str(), from.c_str());
        }
        if (k->in) { k->seen = now; body = "{\"in\":true}"; }
        else if (k->refused >= 3) { code = 403; body = "{\"no\":true}"; }               // said no three times: leave the console in peace
        else {
            if (k->no && r.q.count("again")) k->no = false;
            if (k->no) body = "{\"no\":true}";
            else {
                if (!v_.ask.id && now - asked_ > 1) {
                    u8 b[2];
                    randomBytes(b, sizeof b);
                    v_.ask = {k->id, k->name, 1000 + (b[0] << 8 | b[1]) % 9000};
                    asked_ = now;
                    logLine("web: %s (%s) asks", k->name.c_str(), from.c_str());
                }
                if (v_.ask.id == k->id) { askSeen_ = now; body = "{\"ask\":" + std::to_string(v_.ask.number) + "}"; }
                else body = "{\"wait\":true}";
            }
        }
    }
    return c.reply(code, body, more, r.keep);
}

std::string WebServer::state() {
    const Hub::View v = hub_.view(12);
    std::string there;
    for (Store* s : drives_) there += s->present() ? '1' : '0';
    std::string o = "{\"name\":" + json(consoleName) + ",\"version\":" + json(NXDROP_VERSION) + ",\"waits\":" + json(waits ? waits() : "") + ",\"lang\":" + json(language()) + ",\"drives\":\"" + there + "\",\"jobs\":[";
    bool first = true;
    auto add = [&](const Job& j) {
        static const char* const states[] = {"running", "finishing", "asking", "done", "checked", "failed", "cancelled", "damaged"};
        o += std::string(first ? "" : ",") + "{\"id\":" + std::to_string(j.id) + ",\"kind\":" + std::to_string(int(j.kind)) + ",\"state\":\"" + states[int(j.state)] + "\",\"name\":" + json(j.name) + ",\"note\":" + json(trText(j.note)) +
            ",\"done\":" + std::to_string(j.done) + ",\"total\":" + std::to_string(j.total) + "}";
        first = false;
    };
    for (const Job& j : v.running) add(j);
    for (const Job& j : v.recent) add(j);
    return o + "]}";
}

bool WebServer::api(Conn& c, Request& r, Known&) {
    const bool get = r.method == "GET", post = r.method == "POST", put = r.method == "PUT";
    if (!get && !post && !put) return c.fail(405, "Not understood", false);
    if (!put && r.length && r.path != "/api/zip") { if (r.length > kMostBody) return c.fail(413, "Too much", false); c.swallow(r.length); }
    if (get && r.path == "/api/state") return c.reply(200, state(), {}, r.keep);
    if (get && r.path == "/api/drives") {
        std::string o = "[";
        for (Store* s : drives_) {
            u64 total = 0, free = 0;
            const bool on = s->present();
            if (on) s->space(&total, &free);
            o += std::string(o.size() > 1 ? "," : "") + "{" + (on ? "\"on\":1," : "") + "\"label\":" + json(tr(s->label().c_str())) + ",\"total\":" + std::to_string(total) + ",\"free\":" + std::to_string(free) + "}";
        }
        return c.reply(200, o + "]", {}, r.keep);
    }
    if (get && r.path == "/api/result") {
        std::string why;
        { std::lock_guard g(m_); if (const auto it = results_.find(r.q["id"]); it != results_.end()) { why = it->second; results_.erase(it); } }
        return c.reply(200, "{\"error\":" + json(trText(why)) + "}", {}, r.keep);
    }
    if (get && r.path == "/api/zip") return sendZip(c, r);
    const size_t d = r.q.count("d") && r.q["d"].size() == 1 ? size_t(r.q["d"][0] - '0') : 99;
    const std::string path = r.q["p"];
    if (d >= drives_.size() || !goodPath(path)) { c.fail(400, "This name can't be used", false); c.swallow(std::min<u64>(r.length, 4 << 20)); return false; }
    Store& s = *drives_[d];
    if (!s.present()) { c.fail(codeOf(Err::Gone), errText(Err::Gone), false); c.swallow(std::min<u64>(r.length, 4 << 20)); return false; }
    auto done = [&](Err e, const std::string& where) {
        if (e != Err::Ok) return c.fail(codeOf(e), errText(e), r.keep);
        if (changed) changed(&s, where);
        return c.reply(200, "{}", {}, r.keep);
    };
    if (get && r.path == "/api/list") {
        std::vector<Entry> all;
        if (const Err e = s.list(path, all); e != Err::Ok) return c.fail(codeOf(e), errText(e), r.keep);
        std::string o = "[";
        for (const Entry& e : all) {
            if (o.size() > 1) o += ",";
            o += "{\"n\":" + json(e.name) + (e.dir ? ",\"d\":1" : ",\"s\":" + std::to_string(e.size));
            if (all.size() <= 400) if (const std::string t = s.date(joinPath(path, e.name)); !t.empty()) o += ",\"t\":" + json(t);      // asking for each date takes time
            o += "}";
        }
        return c.reply(200, o + "]", {}, r.keep);
    }
    if (get && r.path == "/api/file") return sendFile(c, r, s, path);
    if (put && r.path == "/api/file") return takeFile(c, r, s, path);
    if (post && r.path == "/api/folder") {
        Entry e;
        if (r.q.count("there") && s.stat(path, e) == Err::Ok && e.dir) return c.reply(200, "{}", {}, r.keep);      // a folder that is dropped may be there already
        return done(s.mkdir(path), parentPath(path));
    }
    if (post && r.path == "/api/zip") return makeZip(c, r, s, path);
    if (get && r.path == "/api/inside") {
        Inside in;
        if (const Err e = s.mayRemove(path); e != Err::Ok) return c.fail(codeOf(e), errText(e), r.keep);
        if (const Err e = lookInside(s, path, stop_, in); e != Err::Ok) return c.fail(codeOf(e), errText(e), r.keep);
        return c.reply(200, "{\"files\":" + std::to_string(in.files) + ",\"folders\":" + std::to_string(in.folders) + ",\"bytes\":" + std::to_string(in.bytes) + "}", {}, r.keep);
    }
    if (post && r.path == "/api/delete") {
        if (path == "/") return c.fail(403, errText(Err::Protected), r.keep);
        // A folder with something in it goes only if whoever asks knows how much that is, now and not a while ago.
        if (const Err x = s.mayRemove(path); x != Err::Ok) return c.fail(codeOf(x), errText(x), r.keep);
        Entry e;
        if (s.stat(path, e) == Err::Ok && e.dir) {
            Inside in;
            if (const Err x = lookInside(s, path, stop_, in); x != Err::Ok) return c.fail(codeOf(x), errText(x), r.keep);
            const bool told = r.q.count("holds");
            if (in.files + in.folders && r.q["holds"] != std::to_string(in.files + in.folders)) return c.fail(409, told ? "Something in this folder has changed. Look at it again first." : "This folder isn't empty.", r.keep);
            logLine("web: deletes %s with %llu files", path.c_str(), (unsigned long long)in.files);
        }
        return done(s.remove(path), parentPath(path));
    }
    if (post && r.path == "/api/rename") {
        const std::string to = r.q["to"];
        if (!goodPath(to) || to == "/" || path == "/" || !nameAllowed(baseName(to))) return c.fail(400, "This name can't be used", r.keep);
        if (parentPath(to) != parentPath(path) && changed) changed(&s, parentPath(to));
        return done(s.rename(path, to), parentPath(path));
    }
    return c.fail(404, "Not found", r.keep);
}

// Folders and many files as one ZIP, in two steps: the page says what it wants, then the browser fetches it like any file.
bool WebServer::makeZip(Conn& c, Request& r, Store& s, const std::string& dir) {
    if (!r.length || r.length > 2 << 20) return c.fail(413, "Too much at once", false);
    std::string body(size_t(r.length), '\0');
    for (size_t got = 0; got < body.size();) { const size_t k = c.read(body.data() + got, body.size() - got); if (!k) return false; got += k; }
    std::vector<std::string> names;
    std::set<std::string> seen;
    for (size_t at = 0; at < body.size();) {
        const size_t end = std::min(body.find('\n', at), body.size());
        const std::string n = body.substr(at, end - at);
        at = end + 1;
        if (n.find('/') != std::string::npos || !goodPath("/" + n) || n.empty()) return c.fail(400, "This name can't be used", r.keep);
        if (seen.insert(n).second) names.push_back(n);
    }
    auto b = std::make_shared<Bundle>();
    if (const Err e = b->gather(s, dir, names, stop_); e != Err::Ok) return c.fail(codeOf(e), e == Err::Unsupported ? "That is more than 200,000 files. Take fewer folders at once." : errText(e), r.keep);
    b->name = (names.size() == 1 ? names[0] : (dir == "/" ? tr(s.label().c_str()) : baseName(dir)) + ", " + trn("{} item|{} items", names.size())) + ".zip";
    u8 x[16];
    randomBytes(x, sizeof x);
    const std::string id = hex(x, sizeof x);
    {
        std::lock_guard g(m_);
        const double now = nowSeconds();
        std::erase_if(zips_, [&](const Ready& z) { return now - z.at > 600; });
        if (zips_.size() >= 4) zips_.pop_front();
        zips_.push_back({id, b, now});
    }
    return c.reply(200, "{\"id\":\"" + id + "\",\"name\":" + json(b->name) + ",\"files\":" + std::to_string(b->files()) + ",\"size\":" + std::to_string(b->size()) + "}", {}, r.keep);
}

bool WebServer::sendZip(Conn& c, Request& r) {
    std::shared_ptr<const Bundle> b;
    { std::lock_guard g(m_); for (const Ready& z : zips_) if (same(z.id, r.q["id"])) b = z.what; }
    if (!b) return c.fail(404, "Please choose the files again", r.keep);
    const u64 size = b->size();
    if (!c.head(200, "application/zip", size, "Accept-Ranges: none\r\nContent-Disposition: " + fileHeader(b->name) + "\r\n", r.keep)) return false;
    const u32 job = hub_.begin(JobKind::ToPC, b->name, "", size);
    u64 sent = 0;
    std::string bad;
    const bool ok = b->send([&](const void* d, size_t n) { sent += n; return c.write(d, n); }, [&](u64 at) { hub_.progress(job, at); }, &bad) && sent == size;
    logLine("web: %s, %llu files, %llu of %llu bytes %s", b->name.c_str(), (unsigned long long)b->files(), (unsigned long long)sent, (unsigned long long)size, ok ? "sent" : bad.empty() ? "cut off" : bad.c_str());
    hub_.state(job, ok ? JobState::Done : bad.empty() ? JobState::Cancelled : JobState::Failed, ok ? "Copied over Wi-Fi" : bad.empty() ? errText(Err::Cancelled) : "Can't be read: " + bad);
    return ok && r.keep;                            // cut short on purpose if something is wrong: then the browser calls it failed
}

bool WebServer::sendFile(Conn& c, Request& r, Store& s, const std::string& path) {
    Entry e;
    if (const Err x = s.stat(path, e); x != Err::Ok || e.dir) return c.fail(codeOf(x == Err::Ok ? Err::NotFound : x), errText(x == Err::Ok ? Err::NotFound : x), r.keep);
    std::unique_ptr<RawFile> f;
    if (const Err x = s.open(path, f); x != Err::Ok) return c.fail(codeOf(x), errText(x), r.keep);
    const u64 size = f->size();
    u64 from = 0, to = size ? size - 1 : 0;
    bool part = false;
    if (r.range.starts_with("bytes=") && r.range.find(',') == std::string::npos && size) {
        const std::string x = r.range.substr(6);
        const size_t dash = x.find('-');
        if (dash != std::string::npos && x.find_first_not_of("0123456789-") == std::string::npos) {
            if (dash == 0) { const u64 last = strtoull(x.c_str() + 1, nullptr, 10); from = last >= size ? 0 : size - last; }
            else { from = strtoull(x.c_str(), nullptr, 10); if (dash + 1 < x.size()) to = std::min<u64>(to, strtoull(x.c_str() + dash + 1, nullptr, 10)); }
            if (from >= size || from > to) return c.head(416, "application/json", 0, "Content-Range: bytes */" + std::to_string(size) + "\r\n", r.keep) && r.keep;
            part = true;
        }
    }
    const u64 length = size ? to - from + 1 : 0;
    const char* kind = r.q.count("view") ? kindOf(path) : nullptr;
    std::string more = "Accept-Ranges: bytes\r\n" + (kind ? std::string("Content-Security-Policy: sandbox; default-src 'none'; img-src 'self'; media-src 'self'; style-src 'unsafe-inline'\r\n") : "Content-Disposition: " + fileHeader(baseName(path)) + "\r\n");
    if (part) more += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(size) + "\r\n";
    if (!c.head(part ? 206 : 200, kind ? kind : "application/octet-stream", length, more, r.keep)) return false;
    if (!length) return r.keep;
    // A window on the part that was asked for, so that reading ahead works for it, too.
    struct Window : RawFile {
        RawFile& f; u64 at, n;
        Window(RawFile& f, u64 a, u64 n) : f(f), at(a), n(n) {}
        u64 size() override { return n; }
        Err read(u64 off, void* b, size_t k, size_t* got) override { if (off >= n) { *got = 0; return Err::Ok; } return f.read(at + off, b, size_t(std::min<u64>(k, n - off)), got); }
        Err write(u64, const void*, size_t) override { return Err::Unsupported; }
        Err flush() override { return Err::Ok; }
    } w(*f, from, length);
    const bool show = !kind;                        // pictures that are only looked at are no copies
    const u32 job = show ? hub_.begin(JobKind::ToPC, baseName(path), parentPath(path), length) : 0;
    u64 sent = 0;
    Err bad = Err::Ok;
    bool ok = true;
    if (length <= 256 * 1024) {
        std::vector<u8> b(length);
        while (sent < length) { size_t got = 0; bad = w.read(sent, b.data() + sent, size_t(length - sent), &got); if (bad != Err::Ok || !got) break; sent += got; }
        ok = sent == length && c.write(b.data(), b.size());
    } else {
        ReadAhead ahead(w, length, 0);
        size_t n = 0;
        while (const u8* d = ahead.next(&n)) {
            for (size_t k = 0; k < n && ok; k += 64 * 1024) { ok = c.write(d + k, std::min<size_t>(64 * 1024, n - k)); if (ok && show) hub_.progress(job, sent + std::min(n, k + 64 * 1024)); }
            if (!ok) break;
            sent += n;
        }
        bad = ahead.error();
    }
    const bool good = ok && bad == Err::Ok && sent == length;
    if (show) hub_.state(job, good ? JobState::Done : bad != Err::Ok ? JobState::Failed : JobState::Cancelled, good ? "Copied over Wi-Fi" : errText(bad != Err::Ok ? bad : Err::Cancelled));
    return good && r.keep;
}

bool WebServer::takeFile(Conn& c, Request& r, Store& s, const std::string& path) {
    auto refuse = [&](int code, const std::string& why) {
        if (!r.id.empty()) { std::lock_guard g(m_); if (results_.size() > 200) results_.clear(); results_[r.id] = why; }
        if (r.expect) return c.fail(code, why, false);
        // The browser reads the answer only after it has sent a good part of the file: take some of it, then close.
        c.fail(code, why, false);
        c.swallow(std::min<u64>(r.length, 8 << 20));
        return false;
    };
    if (!r.hasLength) return refuse(411, "The size must be known");
    if (path == "/" || !nameAllowed(baseName(path))) return refuse(400, errText(Err::BadName));
    std::unique_ptr<Sink> sink;
    const std::string dir = parentPath(path), name = baseName(path);
    Err e = r.q.count("over") ? s.replace(path, r.length, sink) : s.create(path, r.length, true, sink);
    if (e != Err::Ok) return refuse(codeOf(e), errText(e));
    if (r.expect) { static const char go[] = "HTTP/1.1 100 Continue\r\n\r\n"; if (!c.write(go, sizeof go - 1)) return false; }
    const u32 job = hub_.begin(s.kind(), name, dir, r.length);
    u64 got = 0;
    bool cut = false;
    if (r.length <= 1024 * 1024) {
        std::vector<u8> b(size_t(r.length));
        while (got < r.length) { const size_t k = c.read(b.data() + got, size_t(r.length - got)); if (!k) { cut = true; break; } got += k; }
        if (!cut && r.length) e = sink->write(b.data(), b.size());
        hub_.progress(job, got);
    } else {
        WriteBehind behind(*sink);
        std::vector<u8> b(64 * 1024);
        while (got < r.length && e == Err::Ok) {
            const size_t k = c.read(b.data(), size_t(std::min<u64>(b.size(), r.length - got)));
            if (!k) { cut = true; break; }
            e = behind.push(b.data(), k);
            got += k;
            hub_.progress(job, got);
        }
        if (e == Err::Ok && !cut) { hub_.state(job, JobState::Finishing); e = behind.drain(); }
    }
    if (cut) e = stop_ ? Err::Cancelled : Err::CutOff;
    if (e == Err::Ok) { hub_.state(job, JobState::Finishing); e = sink->finish(); }
    const std::string note = sink->note();
    if (const std::string t = sink->title(); !t.empty()) hub_.rename(job, t);
    logLine("web: received %s, %llu bytes: %s %s", path.c_str(), (unsigned long long)got, errText(e), note.c_str());
    if (e == Err::Ok) {
        hub_.state(job, sink->after(), note);
        sink->ended(job);
        sink.reset();
        if (changed) changed(&s, dir);
        return c.reply(200, "{\"note\":" + json(trText(note)) + "}", {}, r.keep);
    }
    hub_.state(job, cut ? JobState::Cancelled : JobState::Failed, note.empty() ? errText(e) : note);
    sink.reset();                                   // removes what is unfinished
    if (cut) return false;
    r.length -= got;
    return refuse(codeOf(e), note.empty() ? errText(e) : note);
}

// ---- the name nxdrop.local ----
// Multicast DNS, as printers use it: whoever wants to know asks everybody on the Wi-Fi, and the one with the name answers.

namespace {
constexpr u32 kGroup = 0xE00000FB;                  // 224.0.0.251
void addName(std::vector<u8>& o, const std::string& label) { o.push_back(u8(label.size())); o.insert(o.end(), label.begin(), label.end()); static const u8 end[] = {5, 'l', 'o', 'c', 'a', 'l', 0}; o.insert(o.end(), end, end + 7); }
// The name at this place, with the jumps that shorten repeated names.
std::string nameAt(const u8* d, size_t n, size_t& at) {
    std::string s;
    size_t p = at, hops = 0;
    bool jumped = false;
    while (p < n && d[p]) {
        if ((d[p] & 0xC0) == 0xC0) {
            if (p + 1 >= n || ++hops > 8) return at = n, "";
            if (!jumped) at = p + 2;
            jumped = true;
            p = size_t(d[p] & 0x3F) << 8 | d[p + 1];
            continue;
        }
        const size_t k = d[p];
        if (k > 63 || p + 1 + k > n || s.size() + k > 250) return at = n, "";
        if (!s.empty()) s += '.';
        s.append(reinterpret_cast<const char*>(d + p + 1), k);
        p += 1 + k;
    }
    if (!jumped) at = p + 1;
    return lower(s);
}
}

void WebServer::nameService(bool first) {
    sockaddr_in all{};
    all.sin_family = AF_INET;
    all.sin_addr.s_addr = htonl(kGroup);
    all.sin_port = htons(5353);
    // "plain": for programs that ask like ordinary DNS, with the question repeated. "six": asked for an IPv6 address, which
    // there isn't; saying so at once spares Windows and phones from waiting for it.
    auto answer = [&](const std::string& label, bool plain = false, bool six = false) {
        std::vector<u8> o{0, 0, 0x84, 0, 0, u8(plain), 0, 1, 0, 0, 0, 0};
        if (plain) { addName(o, label); for (const int b : {0, six ? 28 : 1, 0, 1}) o.push_back(u8(b)); }
        addName(o, label);
        const u8 own = plain ? 0 : 0x80;
        if (six) {
            std::vector<u8> next;
            addName(next, label);
            for (const u8 b : {u8(0), u8(47), own, u8(1), u8(0), u8(0), u8(0), u8(120), u8(0), u8(next.size() + 3)}) o.push_back(b);
            o.insert(o.end(), next.begin(), next.end());
            for (const u8 b : {0, 1, 0x40}) o.push_back(b);      // "only an A record here"
            return o;
        }
        const u8* a = reinterpret_cast<const u8*>(&ip_);
        for (const u8 b : {u8(0), u8(1), own, u8(1), u8(0), u8(0), u8(0), u8(120), u8(0), u8(4), a[0], a[1], a[2], a[3]}) o.push_back(b);
        return o;
    };
    if (first) {
        names_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (names_ < 0) return;
        const int on = 1;
        setsockopt(names_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
        setsockopt(names_, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif
        sockaddr_in s{};
        s.sin_family = AF_INET;
        s.sin_addr.s_addr = htonl(INADDR_ANY);
        s.sin_port = htons(5353);
        ip_mreq join{};
        join.imr_multiaddr.s_addr = htonl(kGroup);
        join.imr_interface.s_addr = ip_;
        in_addr via{};
        via.s_addr = ip_;
        if (bind(names_, reinterpret_cast<sockaddr*>(&s), sizeof s) != 0 || setsockopt(names_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &join, sizeof join) != 0 || !nonBlocking(names_)) {
            logLine("web: no name, %d", errno);
            close(names_);
            names_ = -1;
            return;
        }
        setsockopt(names_, IPPROTO_IP, IP_MULTICAST_IF, &via, sizeof via);
        const u8 far = 255;                        // RFC 6762, 11: some receivers ignore anything else
        setsockopt(names_, IPPROTO_IP, IP_MULTICAST_TTL, &far, sizeof far);
        // Does another console here have the name already?
        for (int i = 1; i < 10; i++) {
            label_ = i == 1 ? "nxdrop" : "nxdrop-" + std::to_string(i);
            std::vector<u8> q{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
            addName(q, label_);
            for (const u8 b : {0, 1, 0, 1}) q.push_back(b);
            bool taken = false;
            for (int k = 0; k < 2 && !taken; k++) {
                sendto(names_, q.data(), q.size(), 0, reinterpret_cast<sockaddr*>(&all), sizeof all);
                for (const double end = nowSeconds() + 0.3; nowSeconds() < end && !taken && !stop_;) {
                    pollfd p{names_, POLLIN, 0};
                    if (poll(&p, 1, 100) <= 0) continue;
                    u8 d[1500];
                    sockaddr_in from{};
                    socklen_t fl = sizeof from;
                    const ssize_t n = recvfrom(names_, d, sizeof d, 0, reinterpret_cast<sockaddr*>(&from), &fl);
                    if (n < 12 || !(d[2] & 0x80) || !(d[6] << 8 | d[7]) || from.sin_addr.s_addr == ip_) continue;
                    size_t at = 12;
                    for (int x = d[4] << 8 | d[5]; x > 0 && at < size_t(n); x--) { nameAt(d, size_t(n), at); at += 4; }
                    for (int x = d[6] << 8 | d[7]; x > 0 && at < size_t(n); x--) { taken |= nameAt(d, size_t(n), at) == label_ + ".local"; if (at + 10 > size_t(n)) break; at += 10 + size_t(d[at + 8] << 8 | d[at + 9]); }
                }
            }
            if (!taken) break;
        }
        const auto o = answer(label_);
        for (int i = 0; i < 2; i++) sendto(names_, o.data(), o.size(), 0, reinterpret_cast<sockaddr*>(&all), sizeof all);
        std::lock_guard g(m_);
        v_.name = label_ + ".local" + (port_ == 80 ? "" : ":" + std::to_string(port_));
        return;
    }
    for (int i = 0; i < 20; i++) {
        u8 d[1500];
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        const ssize_t n = recvfrom(names_, d, sizeof d, 0, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n <= 0) return;
        if (n < 12 || (d[2] & 0x80)) continue;
        size_t at = 12;
        bool four = false, six = false, direct = false;
        const bool plain = ntohs(from.sin_port) != 5353;
        for (int x = std::min(20, d[4] << 8 | d[5]); x > 0 && at < size_t(n); x--) {
            const std::string name = nameAt(d, size_t(n), at);
            if (at + 4 > size_t(n)) break;
            const int type = d[at] << 8 | d[at + 1];
            if (name == label_ + ".local" && (type == 1 || type == 28 || type == 255)) { (type == 28 ? six : four) = true; direct |= (d[at + 2] & 0x80) != 0; }
            at += 4;
        }
        if (!four && !six) continue;
        if (plain) {
            auto o = answer(label_, true, !four);
            o[0] = d[0]; o[1] = d[1];
            sendto(names_, o.data(), o.size(), 0, reinterpret_cast<sockaddr*>(&from), sizeof from);
        }
        const auto o = answer(label_, false, !four);
        if (direct && !plain) sendto(names_, o.data(), o.size(), 0, reinterpret_cast<sockaddr*>(&from), sizeof from);
        sendto(names_, o.data(), o.size(), 0, reinterpret_cast<sockaddr*>(&all), sizeof all);
    }
}

std::vector<std::vector<bool>> qrCode(const std::string& text) {
    std::vector<u8> temp(qrcodegen_BUFFER_LEN_MAX), code(qrcodegen_BUFFER_LEN_MAX);
    std::vector<std::vector<bool>> r;
    if (!qrcodegen_encodeText(text.c_str(), temp.data(), code.data(), qrcodegen_Ecc_MEDIUM, 1, 20, qrcodegen_Mask_AUTO, true)) return r;
    const int n = qrcodegen_getSize(code.data());
    r.assign(size_t(n), std::vector<bool>(size_t(n)));
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) r[size_t(y)][size_t(x)] = qrcodegen_getModule(code.data(), x, y);
    return r;
}

}  // namespace nxd
