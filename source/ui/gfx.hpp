// NXDrop: drawing. All positions are for a screen of 1280 x 720; docked it is drawn at 1920 x 1080.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <map>
#include <unordered_map>

namespace nxd {

struct Color {
    u8 r = 0, g = 0, b = 0, a = 255;
    Color fade(float f) const { return {r, g, b, u8(float(a) * f)}; }
    static Color mix(Color x, Color y, float t) { auto m = [t](u8 p, u8 q) { return u8(float(p) + (float(q) - float(p)) * t + 0.5f); }; return {m(x.r, y.r), m(x.g, y.g), m(x.b, y.b), m(x.a, y.a)}; }
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect grow(float d) const { return {x - d, y - d, w + 2 * d, h + 2 * d}; }
};

enum class Align { Left, Center, Right };

class Gfx {
public:
    bool init(int pixelHeight, const char* title);     // 720 or 1080
    void exit();
    SDL_Renderer* renderer() { return r_; }
    void begin(Color background);
    void end();

    void rect(Rect r, Color c);
    void round(Rect r, float radius, Color c);
    void ring(Rect r, float radius, float width, Color c);
    void clip(const Rect* r);                          // nullptr: everything

    float textWidth(std::string_view s, float size);
    // y is the middle of the line. maxWidth > 0: too long texts end with "..."; returns the width drawn.
    float text(std::string_view s, float x, float y, float size, Color c, Align a = Align::Left, float maxWidth = 0);
    // For words of our own: made smaller until they fit, at most to two thirds. Only what is still too long ends with "...".
    float fit(std::string_view s, float x, float y, float size, Color c, Align a = Align::Left, float maxWidth = 0) { return text(s, x, y, maxWidth > 0 ? fitSize(s, size, maxWidth) : size, c, a, maxWidth); }
    float fitSize(std::string_view s, float size, float maxWidth);
    bool canWrite(const std::string& text);            // is there a font with all these signs?
    void fontsFor(const std::string& language);        // Chinese, Japanese and Korean write the same signs differently
    // For the tests: every text that was drawn, and where.
    struct Drawn { std::string text, whole; Rect box; Rect clip; bool cut; int layer; float size; };
    std::vector<Drawn>* record = nullptr;
    Rect panel;                                        // the box that lies on top
    float widen = 1;                                   // letters a little wider than they are, to be on the safe side
    void layer() { layer_++; panel = {}; }
    // Breaks the text into lines; returns how many. Draws nothing if draw is false.
    int paragraph(std::string_view s, float x, float y, float width, float size, float lineHeight, Color c, Align a = Align::Left, int maxLines = 99, bool draw = true);

    void icon(const std::string& name, float cx, float cy, float size, Color c);
    void picture(const std::string& name, Rect r, float alpha = 1);
    SDL_Texture* decode(const std::vector<u8>& image);  // JPEG or PNG; the caller frees it
    void image(SDL_Texture* t, Rect r);

private:
    struct Glyph { SDL_Texture* page = nullptr; SDL_Rect src{}; float dx = 0, dy = 0, advance = 0; };
    const Glyph& glyph(u32 c, int px);
    std::string cut(std::string_view s, float size, float maxWidth);
    SDL_Texture* disc(int radiusPx, int widthPx);       // width 0: filled
    SDL_Texture* load(const std::string& name);
    void corners(SDL_Texture* t, Rect r, float radius, Color c);
    SDL_FRect px(Rect r) const { return {r.x * k_, r.y * k_, r.w * k_, r.h * k_}; }

    SDL_Window* win_ = nullptr;
    SDL_Renderer* r_ = nullptr;
    float k_ = 1;                                       // pixels per unit
    int layer_ = 0;
    Rect clip_{0, 0, 1280, 720};
    std::vector<size_t> order_;                         // of the fonts, for signs of East Asia
    std::vector<std::vector<u8>> fontData_;
    std::map<std::pair<size_t, int>, TTF_Font*> fonts_;
    std::unordered_map<u64, Glyph> glyphs_;
    std::vector<SDL_Texture*> pages_;
    int penX_ = 0, penY_ = 0, rowH_ = 0;
    std::map<std::pair<int, int>, SDL_Texture*> discs_;
    std::map<std::string, SDL_Texture*> pictures_;
};

}  // namespace nxd
