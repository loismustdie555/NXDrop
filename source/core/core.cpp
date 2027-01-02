// SPDX-License-Identifier: GPL-2.0-only
#include "core/types.hpp"
#include "core/text.hpp"
#include "core/hash.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace nxd {

const char* errText(Err e) {
    switch (e) {
        case Err::Ok:           return "Done";
        case Err::NotFound:     return "It isn't there any more";
        case Err::Exists:       return "Something with this name is already there";
        case Err::Full:         return "Not enough free space";
        case Err::Protected:    return "Protected system folder (see Settings)";
        case Err::Unsupported:  return "This kind of file can't be installed";
        case Err::BadName:      return "This name can't be used";
        case Err::TooLarge:     return "The file is too large";
        case Err::Busy:         return "In use by something else";
        case Err::Damaged:      return "The file is damaged";
        case Err::CutOff:       return "The connection was cut off";
        case Err::Cancelled:    return "Cancelled";
        case Err::TooNew:       return "Needs a newer system version";
        case Err::OlderVersion: return "A newer version is already installed";
        case Err::SystemTitle:  return "System software is never installed";
        case Err::Io:           return "The SD card reported an error";
        case Err::Gone:         return "The USB drive isn't connected any more";
        case Err::DriveIo:      return "The USB drive reported an error";
        case Err::Fat32:        return "This drive is FAT32 and can't hold files over 4 GB. Format it as exFAT on a PC";
        case Err::ReadOnly:     return "This USB drive can only be read";
    }
    return "Error";
}

// ---- text ----

std::string utf16to8(const u16* s, size_t n) {
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        u32 c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
        } else if (c >= 0xD800 && c < 0xE000) {
            c = 0xFFFD;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | c >> 6);
            out += char(0x80 | (c & 63));
        } else if (c < 0x10000) {
            out += char(0xE0 | c >> 12);
            out += char(0x80 | (c >> 6 & 63));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xF0 | c >> 18);
            out += char(0x80 | (c >> 12 & 63));
            out += char(0x80 | (c >> 6 & 63));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}

u32 nextChar(std::string_view s, size_t& i) {
    const u8 a = u8(s[i++]);
    int more = a < 0x80 ? 0 : a >= 0xF0 && a < 0xF5 ? 3 : a >= 0xE0 && a < 0xF0 ? 2 : a >= 0xC2 && a < 0xE0 ? 1 : -1;
    if (more == 0) return a;
    if (more < 0) return 0xFFFD;
    u32 c = a & (0x3F >> more);
    for (; more; more--) {
        if (i >= s.size() || (u8(s[i]) & 0xC0) != 0x80) return 0xFFFD;
        c = c << 6 | (u8(s[i++]) & 63);
    }
    return c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) ? 0xFFFD : c;
}

std::vector<u16> utf8to16(std::string_view s) {
    std::vector<u16> out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        u32 c = nextChar(s, i);
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(u16(0xD800 + (c >> 10)));
            out.push_back(u16(0xDC00 + (c & 0x3FF)));
        } else {
            out.push_back(u16(c));
        }
    }
    return out;
}

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return r;
}

bool endsWith(std::string_view s, std::string_view end) {
    return s.size() >= end.size() && lower(s.substr(s.size() - end.size())) == lower(end);
}

std::string joinPath(std::string_view dir, std::string_view name) {
    std::string r(dir);
    if (r.empty() || r.back() != '/') r += '/';
    return r.append(name);
}

std::string parentPath(std::string_view p) {
    const size_t at = p.rfind('/');
    return at == std::string_view::npos || at == 0 ? "/" : std::string(p.substr(0, at));
}

std::string baseName(std::string_view p) {
    const size_t at = p.rfind('/');
    return std::string(at == std::string_view::npos ? p : p.substr(at + 1));
}

std::string sizeText(u64 n) {
    char b[32];
    const char* of = "B";
    if (n < 1000) snprintf(b, sizeof b, "%u", unsigned(n));
    else {
        static const char* unit[] = {"KB", "MB", "GB", "TB"};
        double v = double(n) / 1024;
        int u = 0;
        while (v >= 999.5 && u < 3) { v /= 1024; u++; }
        snprintf(b, sizeof b, v < 9.995 && u > 0 ? "%.2f" : v < 99.95 && u > 0 ? "%.1f" : "%.0f", v < 1 && u == 0 ? 1.0 : v);
        of = unit[u];
    }
    std::string s = b;
    if (const size_t dot = s.find('.'); dot != std::string::npos) s.replace(dot, 1, tr("."));       // the sign before the fraction
    return s + " " + tr(of);
}

std::string timeText(double s) {
    if (s < 1) return tr("less than a second");
    const int t = int(s + 0.5);
    auto two = [](int n) { return (n < 10 ? "0" : "") + std::to_string(n); };
    if (t < 60) return trn("{} second|{} seconds", u64(t));
    return t < 3600 ? trf("{} min {} s", t / 60, two(t % 60)) : trf("{} h {} min", t / 3600, two(t / 60 % 60));
}

std::string plainName(const std::string& s, size_t most) {
    std::string r;
    for (size_t i = 0; i < s.size();) {
        const size_t from = i;
        const u32 c = nextChar(s, i);
        if (c < 32 || c == 0xFFFD || c == 0x2122 || c == 0xAE || c == 0xA9) continue;     // no (TM) signs
        if (c < 128 && std::string_view("\\/:*?\"<>|").find(char(c)) != std::string_view::npos) { if (!r.empty() && r.back() != ' ') r += ' '; continue; }
        if (r.size() + (i - from) > most) break;
        r.append(s, from, i - from);
    }
    while (!r.empty() && (r.back() == ' ' || r.back() == '.')) r.pop_back();
    while (!r.empty() && r.front() == ' ') r.erase(0, 1);
    return r;
}

bool nameAllowed(std::string_view n) {
    if (n.empty() || n == "." || n == ".." || n.size() > 255 * 3 || utf8to16(n).size() > 255) return false;
    if (n.back() == ' ' || n.back() == '.') return false;  // FAT drops these, so the file would not be found again
    for (char c : n) if (u8(c) < 32 || strchr("\\/:*?\"<>|", c)) return false;
    return true;
}

// ---- crc32 (the common one, as in ZIP files) ----

u32 crc32(u32 crc, const void* data, size_t n) {
    const u8* p = static_cast<const u8*>(data);
    crc = ~crc;
#if defined(__ARM_FEATURE_CRC32)
    for (; n && (reinterpret_cast<uintptr_t>(p) & 7); n--) crc = __builtin_aarch64_crc32b(crc, *p++);
    for (; n >= 8; n -= 8, p += 8) { u64 v; memcpy(&v, p, 8); crc = __builtin_aarch64_crc32x(crc, v); }
    while (n--) crc = __builtin_aarch64_crc32b(crc, *p++);
#else
    static u32 table[256];
    static std::once_flag once;
    std::call_once(once, [] {
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
            table[i] = c;
        }
    });
    while (n--) crc = table[(crc ^ *p++) & 255] ^ crc >> 8;
#endif
    return ~crc;
}

// ---- log ----

namespace {
std::mutex g_log_mutex;
std::vector<std::string> g_lines;
}

// A log goes to people who should not learn from it who plays here.
std::string withoutUser(const std::string& s) {
    std::string r = s;
    for (size_t at = 0; (at = r.find('[', at)) != r.npos; at++) {
        size_t end = at + 1;
        while (end < r.size() && isxdigit(u8(r[end]))) end++;
        if (end - at != 17 || end >= r.size() || r[end] != ']') continue;
        // "Game, Anna [0100000000010000].zip", the drive "Game Saves"
        if (r.compare(end, 5, "].zip") == 0) {
            const size_t comma = r.rfind(", ", at), slash = r.rfind('/', at);
            if (comma != r.npos && at && (slash == r.npos || slash < comma)) { r.replace(comma + 2, at - comma - 2, "user "); at = r.find('[', comma); }
        } else if (r.compare(end, 2, "]/") == 0) {       // "Game [0100000000010000]/Anna, 2027-01-01, 9.45.00 PM.zip", the folder Saves
            const size_t comma = r.find(", ", end);
            if (comma != r.npos && r.find('/', end + 2) > comma) r.replace(end + 2, comma - end - 2, "user");
        }
    }
    return r;
}

void logLine(const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    std::lock_guard l(g_log_mutex);
    if (g_lines.size() >= 4000) g_lines.erase(g_lines.begin(), g_lines.begin() + 1000);
    char t[24];
    snprintf(t, sizeof t, "%9.2f  ", nowSeconds());
    g_lines.push_back(t + withoutUser(b));
}

std::vector<std::string> takeLog() {
    std::lock_guard l(g_log_mutex);
    return std::exchange(g_lines, {});
}

}  // namespace nxd
