// SPDX-License-Identifier: GPL-2.0-only
#include "ui/gfx.hpp"
#include "core/log.hpp"
#include "core/text.hpp"
#include "platform/platform.hpp"
#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace nxd {

bool Gfx::init(int h, const char* title) {
    k_ = float(h) / 720.f;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) || TTF_Init()) { logLine("gfx: %s", SDL_GetError()); return false; }
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    win_ = SDL_CreateWindow(title, 0, 0, h * 16 / 9, h, SDL_WINDOW_SHOWN);
    if (win_) r_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (win_ && !r_) r_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
    if (!r_) { logLine("gfx: %s", SDL_GetError()); return false; }
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
    fontData_ = plat::systemFonts();
    if (auto own = plat::asset("font.ttf"); !own.empty()) fontData_.push_back(std::move(own));
    fontsFor("en");
    return !fontData_.empty();
}

// plat::systemFonts(): 0 is the normal one, with the Japanese signs; then simplified Chinese (1, 2), traditional (3), Korean (4).
void Gfx::fontsFor(const std::string& l) {
    order_.clear();
    if (fontData_.size() > 4) {
        if (l == "zh-Hans") order_ = {1, 2};
        else if (l == "zh-Hant") order_ = {3};
        else if (l == "ko") order_ = {4};
    }
    for (size_t i = 0; i < fontData_.size(); i++) if (std::find(order_.begin(), order_.end(), i) == order_.end()) order_.push_back(i);
    glyphs_.clear();
    for (SDL_Texture* t : pages_) SDL_DestroyTexture(t);
    pages_.clear();
}

bool Gfx::canWrite(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const u32 c = nextChar(s, i);
        bool have = c < 0x80;
        for (size_t k = 0; k < fontData_.size() && !have; k++) {
            TTF_Font*& f = fonts_[{k, 20}];
            if (!f) f = TTF_OpenFontRW(SDL_RWFromConstMem(fontData_[k].data(), int(fontData_[k].size())), 1, 20);
            have = f && TTF_GlyphIsProvided32(f, c);
        }
        if (!have) return false;
    }
    return true;
}

void Gfx::exit() {
    for (auto& [k, t] : discs_) SDL_DestroyTexture(t);
    for (auto& [k, t] : pictures_) if (t) SDL_DestroyTexture(t);
    for (SDL_Texture* t : pages_) SDL_DestroyTexture(t);
    for (auto& [k, f] : fonts_) if (f) TTF_CloseFont(f);
    discs_.clear(); pictures_.clear(); pages_.clear(); fonts_.clear(); glyphs_.clear();
    if (r_) SDL_DestroyRenderer(r_);
    if (win_) SDL_DestroyWindow(win_);
    r_ = nullptr;
    win_ = nullptr;
    IMG_Quit();
    if (TTF_WasInit()) TTF_Quit();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void Gfx::begin(Color c) {
    layer_ = 0;
    clip_ = {0, 0, 1280, 720};
    if (record) record->clear();
    panel = {};
    SDL_RenderSetClipRect(r_, nullptr);
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, 255);
    SDL_RenderClear(r_);
}
void Gfx::end() { SDL_RenderPresent(r_); }

void Gfx::clip(const Rect* r) {
    clip_ = r ? *r : Rect{0, 0, 1280, 720};
    if (!r) { SDL_RenderSetClipRect(r_, nullptr); return; }
    const SDL_Rect q{int(r->x * k_), int(r->y * k_), int(std::ceil(r->w * k_)), int(std::ceil(r->h * k_))};
    SDL_RenderSetClipRect(r_, &q);
}

void Gfx::rect(Rect r, Color c) {
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    // whole pixels, so that thin lines stay sharp
    const float x0 = std::round(r.x * k_), y0 = std::round(r.y * k_);
    const SDL_FRect q{x0, y0, std::max(1.f, std::round((r.x + r.w) * k_) - x0), std::max(1.f, std::round((r.y + r.h) * k_) - y0)};
    if (r.w > 0 && r.h > 0) SDL_RenderFillRectF(r_, &q);
}

SDL_Texture* Gfx::disc(int radius, int width) {
    SDL_Texture*& t = discs_[{radius, width}];
    if (t) return t;
    const int n = radius * 2;
    std::vector<u32> p(size_t(n) * size_t(n));
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            const float d = std::hypot(float(x) + 0.5f - float(radius), float(y) + 0.5f - float(radius));
            float a = std::clamp(float(radius) - d + 0.5f, 0.f, 1.f);
            if (width) a = std::min(a, std::clamp(d - float(radius - width) + 0.5f, 0.f, 1.f));
            p[size_t(y * n + x)] = u32(a * 255 + 0.5f) << 24 | 0xFFFFFF;
        }
    t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, n, n);
    SDL_UpdateTexture(t, nullptr, p.data(), n * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

void Gfx::corners(SDL_Texture* t, Rect r, float, Color c) {
    int n = 0;
    SDL_QueryTexture(t, nullptr, nullptr, &n, nullptr);
    const int k = n / 2;
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    const float x0 = std::round(r.x * k_), y0 = std::round(r.y * k_), x1 = std::round((r.x + r.w) * k_), y1 = std::round((r.y + r.h) * k_);
    for (int i = 0; i < 4; i++) {
        const SDL_Rect s{i & 1 ? k : 0, i & 2 ? k : 0, k, k};
        const SDL_FRect d{i & 1 ? x1 - float(k) : x0, i & 2 ? y1 - float(k) : y0, float(k), float(k)};
        SDL_RenderCopyF(r_, t, &s, &d);
    }
}

void Gfx::round(Rect r, float radius, Color c) {
    if (r.w <= 0 || r.h <= 0) return;
    if (record && layer_ && !panel.w) panel = r;
    radius = std::min({radius, r.w / 2, r.h / 2});
    const int k = int(std::round(radius * k_));
    if (k < 1) { rect(r, c); return; }
    corners(disc(k, 0), r, radius, c);
    const float x0 = std::round(r.x * k_), y0 = std::round(r.y * k_), x1 = std::round((r.x + r.w) * k_), y1 = std::round((r.y + r.h) * k_), f = float(k);
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    const SDL_FRect q[3] = {{x0 + f, y0, x1 - x0 - 2 * f, y1 - y0}, {x0, y0 + f, f, y1 - y0 - 2 * f}, {x1 - f, y0 + f, f, y1 - y0 - 2 * f}};
    for (const SDL_FRect& a : q) if (a.w > 0 && a.h > 0) SDL_RenderFillRectF(r_, &a);
}

void Gfx::ring(Rect r, float radius, float width, Color c) {
    const int k = std::max(1, int(std::round(radius * k_))), w = std::max(1, int(std::round(width * k_)));
    corners(disc(k, w), r, radius, c);
    const float x0 = std::round(r.x * k_), y0 = std::round(r.y * k_), x1 = std::round((r.x + r.w) * k_), y1 = std::round((r.y + r.h) * k_), f = float(k), v = float(w);
    SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
    const SDL_FRect q[4] = {{x0 + f, y0, x1 - x0 - 2 * f, v}, {x0 + f, y1 - v, x1 - x0 - 2 * f, v}, {x0, y0 + f, v, y1 - y0 - 2 * f}, {x1 - v, y0 + f, v, y1 - y0 - 2 * f}};
    for (const SDL_FRect& a : q) if (a.w > 0 && a.h > 0) SDL_RenderFillRectF(r_, &a);
}

// ---- text ----

const Gfx::Glyph& Gfx::glyph(u32 c, int size) {
    const u64 key = u64(size) << 32 | c;
    if (const auto it = glyphs_.find(key); it != glyphs_.end()) return it->second;
    auto font = [&](size_t i) {
        TTF_Font*& f = fonts_[{i, size}];
        if (!f) f = TTF_OpenFontRW(SDL_RWFromConstMem(fontData_[i].data(), int(fontData_[i].size())), 1, size);
        return f;
    };
    Glyph g;
    TTF_Font* use = nullptr;
    for (size_t k = 0; k < fontData_.size() && !use; k++) if (TTF_Font* f = font(c >= 0x1100 ? order_[k] : k); f && TTF_GlyphIsProvided32(f, c)) use = f;
    if (!use) {
        if (c != '?' && c != ' ') return glyphs_[key] = glyph('?', size);
        g.advance = float(size) / 3;
        return glyphs_[key] = g;
    }
    int minx = 0, adv = 0;
    TTF_GlyphMetrics32(use, c, &minx, nullptr, nullptr, nullptr, &adv);
    g.advance = float(adv) * widen;
    // Letters from different fonts stand on one line.
    TTF_Font* first = font(0);
    g.dy = first ? float(TTF_FontAscent(first) - TTF_FontAscent(use)) - float(TTF_FontHeight(first)) / 2 : -float(size) / 2;
    g.dx = float(std::min(minx, 0));
    if (c != ' ' && c != 0xA0) {
        if (SDL_Surface* raw = TTF_RenderGlyph32_Blended(use, c, {255, 255, 255, 255})) {
            SDL_Surface* s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
            SDL_FreeSurface(raw);
            constexpr int kPage = 1024;
            if (s && s->w < kPage && s->h < kPage) {
                if (pages_.empty() || penX_ + s->w + 1 > kPage) { penX_ = 0; penY_ += rowH_; rowH_ = 0; }
                if (pages_.empty() || penY_ + s->h + 1 > kPage) {
                    SDL_Texture* t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, kPage, kPage);
                    const std::vector<u32> clear(size_t(kPage) * kPage, 0x00FFFFFF);
                    SDL_UpdateTexture(t, nullptr, clear.data(), kPage * 4);
                    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
                    pages_.push_back(t);
                    penX_ = penY_ = rowH_ = 0;
                }
                g.page = pages_.back();
                g.src = {penX_, penY_, s->w, s->h};
                SDL_UpdateTexture(g.page, &g.src, s->pixels, s->pitch);
                penX_ += s->w + 1;
                rowH_ = std::max(rowH_, s->h + 1);
            }
            if (s) SDL_FreeSurface(s);
        }
    }
    return glyphs_[key] = g;
}

float Gfx::textWidth(std::string_view s, float size) {
    float w = 0;
    const int px = int(std::round(size * k_));
    for (size_t i = 0; i < s.size();) w += glyph(nextChar(s, i), px).advance;
    return w / k_;
}

std::string Gfx::cut(std::string_view s, float size, float maxWidth) {
    if (textWidth(s, size) <= maxWidth) return std::string(s);
    const float dots = textWidth("...", size);
    const int px = int(std::round(size * k_));
    float w = 0;
    size_t i = 0;
    while (i < s.size()) {
        size_t next = i;
        w += glyph(nextChar(s, next), px).advance / k_;
        if (w + dots > maxWidth) break;
        i = next;
    }
    while (i && s[i - 1] == ' ') i--;
    return std::string(s.substr(0, i)) + "...";
}

float Gfx::fitSize(std::string_view s, float size, float maxWidth) {
    const float least = std::max(13.f, size * 0.66f);
    while (size > least && textWidth(s, size) > maxWidth) size -= 1;
    return size;
}

float Gfx::text(std::string_view str, float x, float y, float size, Color c, Align a, float maxWidth) {
    const std::string s = maxWidth > 0 ? cut(str, size, maxWidth) : std::string(str);
    const float w = textWidth(s, size);
    if (record && !s.empty()) record->push_back({s, std::string(str), {a == Align::Center ? x - w / 2 : a == Align::Right ? x - w : x, y - size * 0.45f, w, size * 0.9f}, clip_, s != str, layer_, size});
    float pen = std::round((a == Align::Center ? x - w / 2 : a == Align::Right ? x - w : x) * k_);
    const float mid = std::round(y * k_);
    const int px = int(std::round(size * k_));
    for (size_t i = 0; i < s.size();) {
        const Glyph& g = glyph(nextChar(s, i), px);
        if (g.page) {
            SDL_SetTextureColorMod(g.page, c.r, c.g, c.b);
            SDL_SetTextureAlphaMod(g.page, c.a);
            const SDL_FRect d{pen + g.dx, mid + g.dy, float(g.src.w), float(g.src.h)};
            SDL_RenderCopyF(r_, g.page, &g.src, &d);
        }
        pen += g.advance;
    }
    return w;
}

namespace {
bool asian(u32 c) { return (c >= 0x2E80 && c < 0xAC00) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFE0) || c >= 0x20000; }      // not Korean: it has spaces
bool notFirst(u32 c) { return std::u32string_view(U"、。，．・：；？！）」』】〕》〉”’ーぁぃぅぇぉっゃゅょァィゥェォッャュョ％%)]}.,!?:;").find(char32_t(c)) != std::u32string_view::npos; }
bool notLast(u32 c) { return std::u32string_view(U"（「『【〔《〈“‘([{").find(char32_t(c)) != std::u32string_view::npos; }
// Up to where nothing may be broken: a space, or in Chinese and Japanese nearly every sign.
size_t wordEnd(std::string_view s, size_t i) {
    u32 before = 0;
    for (const size_t start = i; i < s.size();) {
        if (s[i] == ' ' || s[i] == '\n') return i;
        size_t next = i;
        const u32 c = nextChar(s, next);
        if (i > start && (asian(c) || asian(before)) && !notFirst(c) && !notLast(before)) return i;
        before = c;
        i = next;
    }
    return s.size();
}
}

int Gfx::paragraph(std::string_view s, float x, float y, float width, float size, float lineHeight, Color c, Align a, int maxLines, bool draw) {
    int lines = 0;
    while (!s.empty() && lines < maxLines) {
        size_t end = 0, fits = 0;
        while (end < s.size() && s[end] != '\n') {                    // word by word
            size_t next = wordEnd(s, end);
            if (textWidth(s.substr(0, next), size) > width) break;
            fits = next;
            end = next < s.size() && s[next] == ' ' ? next + 1 : next;
        }
        if (!fits && s[0] != '\n') {                                  // one word that is too long: break inside it
            size_t i = 0;
            while (i < s.size()) { size_t n = i; nextChar(s, n); if (textWidth(s.substr(0, n), size) > width && i) break; i = n; }
            fits = i;
        }
        std::string line(s.substr(0, fits));
        s.remove_prefix(std::min(s.size(), fits + (fits < s.size() && (s[fits] == ' ' || s[fits] == '\n') ? 1 : 0)));
        if (lines == maxLines - 1 && !s.empty()) { line += " "; line += s; line = cut(line, size, width); }
        const float at = a == Align::Center ? x + width / 2 : a == Align::Right ? x + width : x;
        if (draw) text(line, at, y + lineHeight * (float(lines) + 0.5f), size, c, a);
        lines++;
    }
    return lines;
}

// ---- pictures ----

SDL_Texture* Gfx::decode(const std::vector<u8>& b) {
    if (b.empty()) return nullptr;
    SDL_Surface* s = IMG_Load_RW(SDL_RWFromConstMem(b.data(), int(b.size())), 1);
    if (!s) return nullptr;
    SDL_Texture* t = SDL_CreateTextureFromSurface(r_, s);
    SDL_FreeSurface(s);
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

SDL_Texture* Gfx::load(const std::string& name) {
    const auto it = pictures_.find(name);
    if (it != pictures_.end()) return it->second;
    SDL_Texture* t = decode(plat::asset(name + ".png"));
    if (!t) logLine("gfx: picture %s is missing", name.c_str());
    return pictures_[name] = t;
}

void Gfx::icon(const std::string& name, float cx, float cy, float size, Color c) {
    SDL_Texture* t = load("icons/" + name);
    if (!t) return;
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    const float n = std::round(size * k_);
    const SDL_FRect d{std::round(cx * k_ - n / 2), std::round(cy * k_ - n / 2), n, n};
    SDL_RenderCopyF(r_, t, nullptr, &d);
}

void Gfx::picture(const std::string& name, Rect r, float alpha) {
    SDL_Texture* t = load(name);
    if (!t) return;
    SDL_SetTextureAlphaMod(t, u8(alpha * 255));
    const SDL_FRect d = px(r);
    SDL_RenderCopyF(r_, t, nullptr, &d);
}

void Gfx::image(SDL_Texture* t, Rect r) {
    const SDL_FRect d = px(r);
    SDL_RenderCopyF(r_, t, nullptr, &d);
}

}  // namespace nxd
