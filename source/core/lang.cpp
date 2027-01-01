// SPDX-License-Identifier: GPL-2.0-only
#include "core/lang.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace nxd {

namespace {

struct Pattern { std::vector<std::string> fixed; std::vector<bool> inner; const std::string* to; size_t weight; };
struct Table {
    std::string code, raw = "{}";
    std::unordered_map<std::string, std::string> words;
    std::unordered_map<std::string, std::string> notes;     // those of lang/notes.txt: only these for trText(), or names of games could match
    std::vector<Pattern> patterns;                  // the keys with values in them, the most exact first
    std::map<std::string, std::string> seen;        // sentences that were asked for already; under g_seen
};

std::mutex g_load, g_seen;
std::function<std::vector<u8>(const std::string&)> g_read;
std::string g_console;
std::map<std::string, std::unique_ptr<Table>> g_tables;     // never thrown away: others may still be reading
Table g_english{"en", "{}", {}, {}, {}, {}};
std::atomic<Table*> g_now{&g_english};
std::atomic<u32> g_changes{1};

// Only what our files are: one object with strings in it.
bool parse(const std::string& s, std::unordered_map<std::string, std::string>& out) {
    size_t i = 0;
    auto space = [&] { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++; };
    auto text = [&](std::string& o) {
        if (i >= s.size() || s[i] != '"') return false;
        for (i++; i < s.size() && s[i] != '"'; i++) {
            if (s[i] != '\\') { o += s[i]; continue; }
            if (++i >= s.size()) return false;
            if (s[i] == 'n') o += '\n';
            else if (s[i] == 't') o += '\t';
            else if (s[i] == 'u') {
                if (i + 4 >= s.size()) return false;
                const u16 c = u16(strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16));
                o += utf16to8(&c, 1);
                i += 4;
            } else o += s[i];
        }
        return i++ < s.size();
    };
    if (s.starts_with("\xEF\xBB\xBF")) i = 3;
    space();
    if (i >= s.size() || s[i++] != '{') return false;
    for (space(); i < s.size() && s[i] != '}'; space()) {
        std::string k, v;
        if (!text(k)) return false;
        space();
        if (i >= s.size() || s[i++] != ':') return false;
        space();
        if (!text(v)) return false;
        if (!v.empty()) out[k] = v;
        space();
        if (i < s.size() && s[i] == ',') i++;
    }
    return i < s.size();
}

void makePatterns(Table& t) {
    for (const auto& [k, v] : t.notes) {
        if (k.find('{') == std::string::npos) continue;
        Pattern p{{}, {}, &v, 0};
        size_t at = 0;
        for (;;) {
            const size_t a = k.find('{', at), b = a == std::string::npos ? a : k.find('}', a);
            p.fixed.push_back(k.substr(at, a == std::string::npos ? a : a - at));
            p.weight += p.fixed.back().size();
            if (b == std::string::npos) break;
            p.inner.push_back(k.compare(a, 3, "{t}") == 0);
            at = b + 1;
        }
        if (p.weight >= 4) t.patterns.push_back(std::move(p));
    }
    std::sort(t.patterns.begin(), t.patterns.end(), [](const Pattern& a, const Pattern& b) { return a.weight != b.weight ? a.weight > b.weight : a.fixed < b.fixed; });
}

bool fits(const Pattern& p, const std::string& s, std::vector<std::string>& values) {
    if (!s.starts_with(p.fixed[0]) || s.size() < p.weight) return false;
    values.clear();
    size_t at = p.fixed[0].size();
    for (size_t i = 1; i < p.fixed.size(); i++) {
        const std::string& f = p.fixed[i];
        const bool last = i + 1 == p.fixed.size();
        const size_t to = last ? (s.size() >= at + f.size() && s.ends_with(f) ? s.size() - f.size() : std::string::npos) : s.find(f, at);
        if (to == std::string::npos || to < at) return false;
        values.push_back(s.substr(at, to - at));
        at = to + f.size();
    }
    return at == s.size();
}

// Which form does this number take?
size_t formOf(const std::string& code, u64 n) {
    if (code == "ja" || code == "ko" || code.starts_with("zh")) return 0;
    if (code == "fr" || code == "pt-BR") return n < 2 ? 0 : 1;
    if (code == "ru") return n % 10 == 1 && n % 100 != 11 ? 0 : n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14) ? 1 : 2;
    return n == 1 ? 0 : 1;
}

const std::string* find(const Table& t, const std::string& k) { const auto it = t.words.find(k); return it == t.words.end() ? nullptr : &it->second; }
const std::string* note(const Table& t, const std::string& k) { const auto it = t.notes.find(k); return it == t.notes.end() ? nullptr : &it->second; }

}  // namespace

const std::vector<Language>& languages() {
    static const std::vector<Language> all = {{"en", "English"}, {"de", "Deutsch"}, {"es", "Español"}, {"fr", "Français"}, {"it", "Italiano"}, {"nl", "Nederlands"}, {"pt", "Português (Portugal)"}, {"pt-BR", "Português (Brasil)"},
        {"ru", "Русский"}, {"ja", "日本語"}, {"ko", "한국어"}, {"zh-Hans", "简体中文"}, {"zh-Hant", "繁體中文"}};
    return all;
}

std::string languageFor(const std::string& s) {
    for (const Language& l : languages()) if (lower(l.code) == lower(s)) return l.code;
    const std::string x = lower(s);
    if (x.starts_with("zh")) return x == "zh-tw" || x == "zh-hk" || x == "zh-mo" || x.starts_with("zh-hant") ? "zh-Hant" : "zh-Hans";
    const std::string first = x.substr(0, x.find_first_of("-_"));       // es-419, fr-CA, en-GB
    for (const Language& l : languages()) if (l.code == first) return l.code;
    return "en";
}

void languageFiles(std::function<std::vector<u8>(const std::string&)> read) { std::lock_guard g(g_load); g_read = std::move(read); }

void setLanguage(const std::string& wanted) {
    const std::string code = languageFor(wanted);
    std::lock_guard g(g_load);
    Table* t = &g_english;
    if (code != "en") {
        auto& slot = g_tables[code];
        if (!slot) {
            auto fresh = std::make_unique<Table>();
            fresh->code = code;
            const std::vector<u8> d = g_read ? g_read("lang/" + code + ".json") : std::vector<u8>();
            fresh->raw.assign(d.begin(), d.end());
            if (d.empty() || !parse(fresh->raw, fresh->words)) { logLine("language: %s can't be read", code.c_str()); fresh->words.clear(); fresh->raw = "{}"; }
            const std::vector<u8> n = g_read ? g_read("lang/notes.txt") : std::vector<u8>();
            const std::string list(n.begin(), n.end());
            for (size_t at = 0; at < list.size();) {
                const size_t end = std::min(list.find('\n', at), list.size());
                std::string k = list.substr(at, end - at);
                if (!k.empty() && k.back() == '\r') k.pop_back();
                if (const auto it = fresh->words.find(k); it != fresh->words.end()) fresh->notes[k] = it->second;
                at = end + 1;
            }
            makePatterns(*fresh);
            slot = std::move(fresh);
        }
        t = slot.get();
        if (t->words.empty()) t = &g_english;
    }
    if (g_now.exchange(t) != t) { g_changes++; logLine("language: %s", t->code.c_str()); }
}

void consoleLanguage(const std::string& c) { std::lock_guard g(g_load); g_console = c; }
std::string consoleLanguage() { std::lock_guard g(g_load); return g_console; }

std::string language() { return g_now.load()->code; }
u32 languageChanges() { return g_changes; }
std::string languageTable() { return g_now.load()->raw; }

std::string tr(const char* s) {
    const Table& t = *g_now.load();
    if (&t == &g_english) return s;
    const std::string* v = find(t, s);
    return v ? *v : s;
}

std::string fillIn(const std::string& p, const std::vector<std::string>& v) {
    std::string o;
    size_t next = 0;
    for (size_t i = 0; i < p.size(); i++) {
        const size_t end = p[i] == '{' ? p.find('}', i) : std::string::npos;
        if (end == std::string::npos || end > i + 2) { o += p[i]; continue; }
        const size_t k = end == i + 1 || p[i + 1] == 't' ? next++ : size_t(p[i + 1] - '1');
        if (k < v.size()) o += v[k];
        i = end;
    }
    return o;
}

std::string trMany(const char* s, u64 n, const std::vector<std::string>& v) {
    const Table& t = *g_now.load();
    const std::string* found = &t == &g_english ? nullptr : find(t, s);
    const std::string forms = found ? *found : s;
    size_t want = formOf(found ? t.code : "en", n), at = 0;
    for (; want; want--) { const size_t next = forms.find('|', at); if (next == std::string::npos) break; at = next + 1; }
    return fillIn(forms.substr(at, forms.find('|', at) - at), v);
}

namespace {
// Of several patterns that fit, the one counts whose inner sentences are known, too: "Installed on the SD Card. File
// deleted" is not "Installed on the {t}".
bool translate(const Table& t, const std::string& s, std::string& out, int depth = 0) {
    if (const std::string* v = note(t, s)) { out = *v; return true; }
    std::string second;
    std::vector<std::string> v;
    for (const Pattern& p : t.patterns) {
        if (depth > 4 || !fits(p, s, v)) continue;
        bool all = true;
        for (size_t i = 0; i < v.size(); i++) if (p.inner[i]) { std::string in = v[i]; all &= translate(t, v[i], in, depth + 1); v[i] = in; }
        out = fillIn(*p.to, v);
        if (all) return true;
        if (second.empty()) second = out;
    }
    out = second.empty() ? s : second;
    return false;
}
}

std::string trText(const std::string& s) {
    Table& t = *g_now.load();
    if (&t == &g_english || s.empty()) return s;
    if (const std::string* v = note(t, s)) return *v;
    {
        std::lock_guard g(g_seen);
        if (const auto it = t.seen.find(s); it != t.seen.end()) return it->second;
    }
    std::string out;
    translate(t, s, out);
    std::lock_guard g(g_seen);
    if (t.seen.size() > 1000) t.seen.clear();
    return t.seen[s] = out;
}

void textSeen([[maybe_unused]] const std::string& s) {
#ifndef __SWITCH__
    static const char* const to = getenv("NXD_SEEN");
    if (!to || s.empty()) return;
    std::lock_guard g(g_seen);
    if (FILE* f = fopen(to, "a")) { fprintf(f, "%s\n", s.c_str()); fclose(f); }
#endif
}

std::string clockText(int h, int m) {
    char b[24];
    if (language() == "en") snprintf(b, sizeof b, "%d:%02d %s", h % 12 ? h % 12 : 12, m, h < 12 ? "AM" : "PM");
    else snprintf(b, sizeof b, "%d:%02d", h, m);            // everywhere else the clock has 24 hours
    return b;
}

std::string dateText(const std::string& s, bool withTime) {
    if (s.size() != 15) return s;
    static const char* const months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    auto n = [&](size_t at, size_t k) { return atoi(s.substr(at, k).c_str()); };
    const int m = n(4, 2);
    if (m < 1 || m > 12) return s;
    const std::string day = trf("{1} {2}, {3}", tr(months[m - 1]), n(6, 2), n(0, 4));
    return withTime ? day + ", " + clockText(n(9, 2), n(11, 2)) : day;
}

}  // namespace nxd
