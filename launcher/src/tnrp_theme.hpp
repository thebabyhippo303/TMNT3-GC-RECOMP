// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Eye-of-Providence-family visual theme, stb_truetype Lato font renderer,
// procedural astral observatory backdrop (dynamic banner-tinted sky, rotating
// astrolabe rings, per-game constellation), and crisp SDL_RenderGeometry UI primitives.

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "tnrp_fonts.inc"

namespace tnrp::ui {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = 6.28318530717958647692f;

struct Color {
    float r, g, b, a;
    SDL_FColor sdl() const { return SDL_FColor{r, g, b, a}; }
};

inline Color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return {r / 255.f, g / 255.f, b / 255.f, a / 255.f};
}
inline Color with_a(Color c, float a) { return {c.r, c.g, c.b, std::clamp(a, 0.f, 1.f)}; }
inline Color lerp(Color a, Color b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

// Eye of Providence core palette — familiar family, original launcher composition.
inline const Color kNight0  = rgba(7, 11, 30);      // deep obsidian sky
inline const Color kNight1  = rgba(14, 21, 52);     // mid astral navy
inline const Color kCardBg  = rgba(15, 22, 50, 224);// frosted obsidian glass
inline const Color kCardHi  = rgba(26, 37, 78, 235);
inline const Color kGold    = rgba(255, 210, 142);  // EoP antique gold
inline const Color kGoldDim = rgba(196, 156, 98);
inline const Color kIvory   = rgba(255, 241, 207);  // EoP warm ivory
inline const Color kMint    = rgba(122, 235, 218);  // EoP luminous mint
inline const Color kTeal    = rgba(52, 178, 172);
inline const Color kText    = rgba(242, 245, 253);
inline const Color kText2   = rgba(180, 193, 224);
inline const Color kText3   = rgba(128, 144, 182);
inline const Color kCoral   = rgba(255, 148, 134);
inline const Color kTrack   = rgba(44, 55, 88);

struct Rect {
    float x, y, w, h;
    bool contains(float px, float py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

struct GameArtTheme {
    Color primary;    // vivid signature jewel tone
    Color secondary;  // warm/cool metallic foil companion
    Color hi;         // specular highlight top of metallic wordmark
    Color lo;         // metallic gradient bottom of wordmark
    int crest_kind;   // 0..5 distinct geometric heraldic emblem
    uint32_t seed;
};

inline uint32_t fnv1a_str(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h;
}

// Deterministic per-game visual identity derived strictly from core game_id + game title (zero retail art).
inline GameArtTheme derive_game_theme(const std::string& game_id, const std::string& title) {
    const uint32_t h = fnv1a_str(game_id + "|" + title);
    struct Palette { Color pri, sec, hi, lo; };
    static const Palette kPalettes[6] = {
        // 0: Solar Amber & Antique Gold
        {rgba(232, 168, 86),  rgba(122, 224, 210), rgba(255, 248, 224), rgba(226, 174, 96)},
        // 1: Celestial Sapphire & Platinum
        {rgba(110, 188, 255), rgba(255, 212, 146), rgba(242, 250, 255), rgba(132, 198, 255)},
        // 2: Aether Mint & Burnished Gold
        {rgba(96, 228, 210),  rgba(255, 208, 136), rgba(238, 255, 250), rgba(114, 224, 206)},
        // 3: Royal Amethyst & Rose Champagne
        {rgba(188, 142, 255), rgba(255, 196, 152), rgba(250, 240, 255), rgba(196, 156, 255)},
        // 4: Crimson Eclipse & Brass
        {rgba(248, 128, 118), rgba(255, 210, 138), rgba(255, 242, 232), rgba(244, 156, 118)},
        // 5: Aurora Emerald & Citrine
        {rgba(118, 232, 168), rgba(244, 208, 122), rgba(242, 255, 244), rgba(138, 226, 172)},
    };
    const auto& p = kPalettes[h % 6];
    return GameArtTheme{p.pri, p.sec, p.hi, p.lo, int((h >> 8) % 6), h};
}

inline Color extract_game_accent(const std::string& game_id, const std::vector<uint8_t>&) {
    return derive_game_theme(game_id, "").primary;
}

// ---------------------------------------------------------------------------
// Geometry helpers (SDL_RenderGeometry: gradients, rounded rects, rings, stars)
// ---------------------------------------------------------------------------
inline void fill_grad_v(SDL_Renderer* r, Rect rc, Color top, Color bot) {
    SDL_Vertex v[4]{
        {{rc.x, rc.y}, top.sdl(), {0, 0}},
        {{rc.x + rc.w, rc.y}, top.sdl(), {0, 0}},
        {{rc.x + rc.w, rc.y + rc.h}, bot.sdl(), {0, 0}},
        {{rc.x, rc.y + rc.h}, bot.sdl(), {0, 0}},
    };
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

inline void fill_grad_h(SDL_Renderer* r, Rect rc, Color left, Color right) {
    SDL_Vertex v[4]{
        {{rc.x, rc.y}, left.sdl(), {0, 0}},
        {{rc.x + rc.w, rc.y}, right.sdl(), {0, 0}},
        {{rc.x + rc.w, rc.y + rc.h}, right.sdl(), {0, 0}},
        {{rc.x, rc.y + rc.h}, left.sdl(), {0, 0}},
    };
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

inline void fill_rrect(SDL_Renderer* r, Rect rc, float rad, Color top, Color bot) {
    rad = std::min({rad, rc.w * 0.5f, rc.h * 0.5f});
    if (rad < 1.f) {
        fill_grad_v(r, rc, top, bot);
        return;
    }
    constexpr int kSeg = 8;
    std::vector<SDL_Vertex> verts;
    std::vector<int> idx;
    const float cx = rc.x + rc.w * 0.5f, cy = rc.y + rc.h * 0.5f;
    auto col_at = [&](float y) {
        float t = (rc.h > 0.f) ? (y - rc.y) / rc.h : 0.f;
        return lerp(top, bot, t).sdl();
    };
    verts.push_back({{cx, cy}, col_at(cy), {0, 0}});
    const float cxs[4] = {rc.x + rc.w - rad, rc.x + rc.w - rad, rc.x + rad, rc.x + rad};
    const float cys[4] = {rc.y + rad, rc.y + rc.h - rad, rc.y + rc.h - rad, rc.y + rad};
    const float a0s[4] = {-kPi * 0.5f, 0.f, kPi * 0.5f, kPi};
    for (int c = 0; c < 4; ++c) {
        for (int s = 0; s <= kSeg; ++s) {
            float a = a0s[c] + (kPi * 0.5f) * (float(s) / kSeg);
            float px = cxs[c] + std::cos(a) * rad;
            float py = cys[c] + std::sin(a) * rad;
            verts.push_back({{px, py}, col_at(py), {0, 0}});
        }
    }
    const int ring_n = int(verts.size()) - 1;
    for (int i = 0; i < ring_n; ++i) {
        idx.push_back(0);
        idx.push_back(1 + i);
        idx.push_back(1 + ((i + 1) % ring_n));
    }
    SDL_RenderGeometry(r, nullptr, verts.data(), int(verts.size()), idx.data(), int(idx.size()));
}

inline void stroke_rrect(SDL_Renderer* r, Rect rc, float rad, float thick, Color col) {
    rad = std::min({rad, rc.w * 0.5f, rc.h * 0.5f});
    constexpr int kSeg = 8;
    std::vector<SDL_FPoint> pts;
    const float cxs[4] = {rc.x + rc.w - rad, rc.x + rc.w - rad, rc.x + rad, rc.x + rad};
    const float cys[4] = {rc.y + rad, rc.y + rc.h - rad, rc.y + rc.h - rad, rc.y + rad};
    const float a0s[4] = {-kPi * 0.5f, 0.f, kPi * 0.5f, kPi};
    for (int c = 0; c < 4; ++c) {
        for (int s = 0; s <= kSeg; ++s) {
            float a = a0s[c] + (kPi * 0.5f) * (float(s) / kSeg);
            pts.push_back({cxs[c] + std::cos(a) * rad, cys[c] + std::sin(a) * rad});
        }
    }
    const int n = int(pts.size());
    std::vector<SDL_Vertex> verts;
    std::vector<int> idx;
    verts.reserve(n * 2);
    const float ht = std::max(0.6f, thick * 0.5f);
    for (int i = 0; i < n; ++i) {
        const auto& p0 = pts[(i + n - 1) % n];
        const auto& p1 = pts[i];
        const auto& p2 = pts[(i + 1) % n];
        float tx = p2.x - p0.x, ty = p2.y - p0.y;
        float len = std::hypot(tx, ty);
        if (len < 1e-4f) { tx = 1; ty = 0; len = 1; }
        float nx = -ty / len, ny = tx / len;
        verts.push_back({{p1.x - nx * ht, p1.y - ny * ht}, col.sdl(), {0, 0}});
        verts.push_back({{p1.x + nx * ht, p1.y + ny * ht}, col.sdl(), {0, 0}});
    }
    for (int i = 0; i < n; ++i) {
        int a = i * 2, b = i * 2 + 1;
        int c = ((i + 1) % n) * 2, d = ((i + 1) % n) * 2 + 1;
        idx.insert(idx.end(), {a, b, c, b, d, c});
    }
    SDL_RenderGeometry(r, nullptr, verts.data(), int(verts.size()), idx.data(), int(idx.size()));
}

inline void draw_line(SDL_Renderer* r, float x0, float y0, float x1, float y1, float thick, Color col) {
    float dx = x1 - x0, dy = y1 - y0, len = std::hypot(dx, dy);
    if (len < 0.5f) return;
    float nx = -dy / len * (thick * 0.5f), ny = dx / len * (thick * 0.5f);
    SDL_Vertex v[4]{
        {{x0 - nx, y0 - ny}, col.sdl(), {0, 0}},
        {{x0 + nx, y0 + ny}, col.sdl(), {0, 0}},
        {{x1 + nx, y1 + ny}, col.sdl(), {0, 0}},
        {{x1 - nx, y1 - ny}, col.sdl(), {0, 0}},
    };
    int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

inline void draw_circle_ring(SDL_Renderer* r, float cx, float cy, float radius, float thick, Color col, int segs = 72) {
    const float r0 = std::max(0.f, radius - thick * 0.5f), r1 = radius + thick * 0.5f;
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    v.reserve(segs * 2);
    for (int i = 0; i < segs; ++i) {
        float a = kTau * float(i) / segs;
        float ca = std::cos(a), sa = std::sin(a);
        v.push_back({{cx + ca * r0, cy + sa * r0}, col.sdl(), {0, 0}});
        v.push_back({{cx + ca * r1, cy + sa * r1}, col.sdl(), {0, 0}});
    }
    for (int i = 0; i < segs; ++i) {
        int a = i * 2, b = i * 2 + 1, c = ((i + 1) % segs) * 2, d = ((i + 1) % segs) * 2 + 1;
        idx.insert(idx.end(), {a, b, c, b, d, c});
    }
    SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

inline void draw_circle_filled(SDL_Renderer* r, float cx, float cy, float radius, Color center, Color edge, int segs = 36) {
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    v.push_back({{cx, cy}, center.sdl(), {0, 0}});
    for (int i = 0; i < segs; ++i) {
        float a = kTau * float(i) / segs;
        v.push_back({{cx + std::cos(a) * radius, cy + std::sin(a) * radius}, edge.sdl(), {0, 0}});
    }
    for (int i = 0; i < segs; ++i) {
        idx.insert(idx.end(), {0, 1 + i, 1 + ((i + 1) % segs)});
    }
    SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

inline void draw_star4(SDL_Renderer* r, float cx, float cy, float rad, Color col) {
    SDL_Vertex v[8]{
        {{cx, cy - rad}, col.sdl(), {0, 0}},
        {{cx + rad * 0.22f, cy}, col.sdl(), {0, 0}},
        {{cx, cy + rad}, col.sdl(), {0, 0}},
        {{cx - rad * 0.22f, cy}, col.sdl(), {0, 0}},
        {{cx - rad * 0.78f, cy}, col.sdl(), {0, 0}},
        {{cx, cy - rad * 0.18f}, col.sdl(), {0, 0}},
        {{cx + rad * 0.78f, cy}, col.sdl(), {0, 0}},
        {{cx, cy + rad * 0.18f}, col.sdl(), {0, 0}},
    };
    int idx[12] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    SDL_RenderGeometry(r, nullptr, v, 8, idx, 12);
}

// ---------------------------------------------------------------------------
// Crisp stb_truetype Font Atlas (Lato Regular + Lato Bold, UTF-8 Latin 32..0x17F)
// ---------------------------------------------------------------------------
inline uint32_t next_utf8(const std::string& s, size_t& i) {
    const unsigned char c0 = static_cast<unsigned char>(s[i++]);
    if (c0 < 0x80) return c0;
    if ((c0 & 0xE0) == 0xC0 && i < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i]);
        if ((c1 & 0xC0) == 0x80) { ++i; return ((uint32_t(c0 & 0x1F) << 6) | uint32_t(c1 & 0x3F)); }
    } else if ((c0 & 0xF0) == 0xE0 && i + 1 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i]), c2 = static_cast<unsigned char>(s[i + 1]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
            i += 2;
            return ((uint32_t(c0 & 0x0F) << 12) | (uint32_t(c1 & 0x3F) << 6) | uint32_t(c2 & 0x3F));
        }
    } else if ((c0 & 0xF8) == 0xF0 && i + 2 < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i]), c2 = static_cast<unsigned char>(s[i + 1]), c3 = static_cast<unsigned char>(s[i + 2]);
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
            i += 3;
            return ((uint32_t(c0 & 0x07) << 18) | (uint32_t(c1 & 0x3F) << 12) | (uint32_t(c2 & 0x3F) << 6) | uint32_t(c3 & 0x3F));
        }
    }
    return '?';
}

inline void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(static_cast<char>(0xE0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else { out.push_back(static_cast<char>(0xF0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
}

inline uint32_t map_glyph_cp(uint32_t cp) {
    if (cp >= 32 && cp <= 0x17F) return cp;
    if (cp == 0x2013 || cp == 0x2014 || cp == 0x2010 || cp == 0x2011 || cp == 0x2012 || cp == 0x2212) return '-';
    if (cp == 0x2018 || cp == 0x2019) return '\'';
    if (cp == 0x201C || cp == 0x201D) return '"';
    if (cp == 0x2022) return 0x00B7;
    if (cp == 0x00A0) return ' ';
    return ' ';
}

struct FontAtlas {
    static constexpr int kFirstCp = 32;
    static constexpr int kNumCps = 0x180 - 32; // ASCII + Latin-1 + Latin Extended-A
    SDL_Texture* tex = nullptr;
    int atlas_w = 512, atlas_h = 512;
    float px = 18.f;
    float ascent = 14.f;
    float k = 1.f;                  // screen pixels for one of the layout: the letters are baked at that size, so they stay sharp
    stbtt_bakedchar chars[kNumCps]{};

    void quad(uint32_t cp, float& x, float& y, stbtt_aligned_quad& q) const {
        cp = map_glyph_cp(cp);
        float bx = x * k, by = y * k;
        stbtt_GetBakedQuad(chars, atlas_w, atlas_h, int(cp) - kFirstCp, &bx, &by, &q, 1);
        x = bx / k;
        y = by / k;
        q.x0 /= k; q.x1 /= k; q.y0 /= k; q.y1 /= k;
    }

    bool init(SDL_Renderer* r, const uint8_t* ttf, float layout_height, float scale) {
        px = layout_height;
        k = scale;
        const float pixel_height = layout_height * k;
        int dim = pixel_height > 56.f ? 4096 : pixel_height > 28.f ? 2048 : pixel_height > 14.f ? 1024 : 512;
        std::vector<uint8_t> alpha;
        int res = 0;
        for (; dim <= 4096; dim *= 2) {
            atlas_w = atlas_h = dim;
            alpha.assign(size_t(atlas_w) * atlas_h, 0);
            res = stbtt_BakeFontBitmap(ttf, 0, pixel_height, alpha.data(), atlas_w, atlas_h, kFirstCp, kNumCps, chars);
            if (res > 0) break;
        }
        if (res <= 0) return false;
        stbtt_fontinfo fi{};
        if (stbtt_InitFont(&fi, ttf, 0)) {
            int asc = 0, desc = 0, gap = 0;
            stbtt_GetFontVMetrics(&fi, &asc, &desc, &gap);
            ascent = asc * stbtt_ScaleForPixelHeight(&fi, pixel_height) / k;
        }
        std::vector<uint8_t> rgba_buf(size_t(atlas_w) * atlas_h * 4, 255);
        for (size_t i = 0; i < size_t(atlas_w) * atlas_h; ++i) {
            rgba_buf[i * 4 + 3] = alpha[i];
        }
        tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, atlas_w, atlas_h);
        if (!tex) return false;
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(tex, nullptr, rgba_buf.data(), atlas_w * 4);
        return true;
    }

    void destroy() {
        if (tex) { SDL_DestroyTexture(tex); tex = nullptr; }
    }

    float measure(const std::string& text) const {
        float x = 0.f, y = 0.f;
        for (size_t i = 0; i < text.size();) {
            const uint32_t cp = next_utf8(text, i);
            if (cp == 0x00B7) { x += px * 0.48f; continue; }
            if (cp == 0x2026) {
                for (int d = 0; d < 3; ++d) { stbtt_aligned_quad q; quad('.', x, y, q); }
                continue;
            }
            stbtt_aligned_quad q;
            quad(cp, x, y, q);
        }
        return x;
    }

    std::string fit(const std::string& text, float max_w) const {
        if (measure(text) <= max_w) return text;
        const float ell = measure("...");
        if (max_w <= ell) return "";
        std::string cur;
        for (size_t i = 0; i < text.size();) {
            const size_t start = i;
            next_utf8(text, i);
            const std::string step = text.substr(start, i - start);
            if (measure(cur + step) + ell > max_w) break;
            cur += step;
        }
        return cur + "...";
    }

    void draw(SDL_Renderer* r, float x, float y, const std::string& text, Color col) const {
        if (!tex || text.empty()) return;
        float cx = std::round(x * k) / k, cy = std::round((y + ascent) * k) / k;
        std::vector<SDL_Vertex> verts;
        std::vector<int> idx;
        std::vector<std::pair<float, float>> dots;
        verts.reserve(text.size() * 4);
        idx.reserve(text.size() * 6);
        const SDL_FColor fc = col.sdl();
        auto emit_cp = [&](uint32_t cp) {
            stbtt_aligned_quad q;
            quad(cp, cx, cy, q);
            int base = int(verts.size());
            verts.push_back({{q.x0, q.y0}, fc, {q.s0, q.t0}});
            verts.push_back({{q.x1, q.y0}, fc, {q.s1, q.t0}});
            verts.push_back({{q.x1, q.y1}, fc, {q.s1, q.t1}});
            verts.push_back({{q.x0, q.y1}, fc, {q.s0, q.t1}});
            idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        };
        for (size_t i = 0; i < text.size();) {
            const uint32_t cp = next_utf8(text, i);
            if (cp == 0x00B7) {
                dots.push_back({cx + px * 0.24f, y + ascent * 0.68f});
                cx += px * 0.48f;
                continue;
            }
            if (cp == 0x2026) { for (int d = 0; d < 3; ++d) emit_cp('.'); continue; }
            emit_cp(cp);
        }
        if (!verts.empty()) {
            SDL_RenderGeometry(r, tex, verts.data(), int(verts.size()), idx.data(), int(idx.size()));
        }
        const float dot_r = std::max(1.3f, px * 0.105f);
        for (const auto& d : dots) {
            draw_circle_filled(r, d.first, d.second, dot_r, with_a(col, col.a * 0.85f), with_a(col, col.a * 0.85f), 10);
        }
    }

    float measure_tracked(const std::string& text, float tracking) const {
        float x = 0.f, y = 0.f;
        int n = 0;
        for (size_t i = 0; i < text.size();) {
            const uint32_t cp = next_utf8(text, i);
            stbtt_aligned_quad q;
            quad(cp, x, y, q);
            ++n;
        }
        return x + (n > 1 ? tracking * float(n - 1) : 0.f);
    }

    void draw_gradient(SDL_Renderer* r, float x, float y, const std::string& text,
                       Color top_col, Color bot_col, float tracking = 0.f,
                       bool flip_y = false, float ref_top_y = 0.f) const {
        if (!tex || text.empty()) return;
        float cx = std::round(x * k) / k, cy = std::round((y + ascent) * k) / k;
        std::vector<SDL_Vertex> verts;
        std::vector<int> idx;
        verts.reserve(text.size() * 4);
        idx.reserve(text.size() * 6);
        const SDL_FColor tc = top_col.sdl(), bc = bot_col.sdl();
        const float baseline = cy;
        for (size_t i = 0; i < text.size();) {
            const uint32_t cp = next_utf8(text, i);
            stbtt_aligned_quad q;
            quad(cp, cx, cy, q);
            cx += tracking;
            float y0 = q.y0, y1 = q.y1;
            SDL_FColor c0 = tc, c1 = bc;
            if (flip_y) {
                y0 = ref_top_y + (baseline - q.y0) * 0.48f;
                y1 = ref_top_y + (baseline - q.y1) * 0.48f;
                c0 = bc;
                c1 = tc;
            }
            int base = int(verts.size());
            verts.push_back({{q.x0, y0}, c0, {q.s0, q.t0}});
            verts.push_back({{q.x1, y0}, c0, {q.s1, q.t0}});
            verts.push_back({{q.x1, y1}, c1, {q.s1, q.t1}});
            verts.push_back({{q.x0, y1}, c1, {q.s0, q.t1}});
            idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        if (!verts.empty()) {
            SDL_RenderGeometry(r, tex, verts.data(), int(verts.size()), idx.data(), int(idx.size()));
        }
    }
};

struct FontBank {
    FontAtlas wordmark_lg;  // 58 px bold (stylized vector lockup)
    FontAtlas wordmark_md;  // 40 px bold (longer titles)
    FontAtlas hero;         // 32 px bold
    FontAtlas h2;           // 22 px bold
    FontAtlas body_b;       // 16 px bold
    FontAtlas body;         // 15 px regular
    FontAtlas small_b;      // 12 px bold
    FontAtlas small;        // 13 px regular

    bool init(SDL_Renderer* r, float k = 1.f) {
        return wordmark_lg.init(r, kFontBold, 58.f, k) &&
               wordmark_md.init(r, kFontBold, 40.f, k) &&
               hero.init(r, kFontBold, 32.f, k) &&
               h2.init(r, kFontBold, 22.f, k) &&
               body_b.init(r, kFontBold, 16.f, k) &&
               body.init(r, kFontRegular, 15.f, k) &&
               small_b.init(r, kFontBold, 12.f, k) &&
               small.init(r, kFontRegular, 13.f, k);
    }
    void destroy() {
        wordmark_lg.destroy(); wordmark_md.destroy();
        hero.destroy(); h2.destroy(); body_b.destroy();
        body.destroy(); small_b.destroy(); small.destroy();
    }
};

// Pure-vector filled polygon helper (convex fan around center)
inline void fill_poly_fan(SDL_Renderer* r, float cx, float cy, const std::vector<SDL_FPoint>& pts, Color center_col, Color edge_col) {
    if (pts.size() < 3) return;
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    v.reserve(pts.size() + 1);
    v.push_back({{cx, cy}, center_col.sdl(), {0, 0}});
    for (const auto& p : pts) v.push_back({p, edge_col.sdl(), {0, 0}});
    const int n = int(pts.size());
    for (int i = 0; i < n; ++i) idx.insert(idx.end(), {0, 1 + i, 1 + ((i + 1) % n)});
    SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

inline void stroke_poly(SDL_Renderer* r, const std::vector<SDL_FPoint>& pts, float thick, Color col) {
    const int n = int(pts.size());
    if (n < 2) return;
    for (int i = 0; i < n; ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % n];
        draw_line(r, a.x, a.y, b.x, b.y, thick, col);
    }
}

// Procedural Vector Heraldic Crest — 6 distinct geometric collector-edition emblems (zero retail art).
inline void draw_vector_crest(SDL_Renderer* r, float cx, float cy, float rad, const GameArtTheme& th, float t) {
    const float breathe = 0.94f + 0.06f * std::sin(t * 1.5f);
    const Color g_hi = with_a(kGold, 0.34f * breathe);
    const Color g_lo = with_a(kGold, 0.14f * breathe);
    const Color acc_hi = with_a(th.primary, 0.28f * breathe);
    const Color acc_fill = with_a(th.primary, 0.12f);

    // Subtle radial bloom behind emblem
    draw_circle_filled(r, cx, cy, rad * 1.45f, with_a(th.primary, 0.16f), with_a(th.primary, 0.f), 40);
    draw_circle_ring(r, cx, cy, rad * 1.05f, 1.0f, g_lo, 64);

    if (th.crest_kind == 0) {
        // Astral Diamond Prism
        std::vector<SDL_FPoint> outer = {{cx, cy - rad}, {cx + rad * 0.72f, cy}, {cx, cy + rad}, {cx - rad * 0.72f, cy}};
        std::vector<SDL_FPoint> inner = {{cx, cy - rad * 0.62f}, {cx + rad * 0.44f, cy}, {cx, cy + rad * 0.62f}, {cx - rad * 0.44f, cy}};
        fill_poly_fan(r, cx, cy, outer, acc_fill, with_a(kNight0, 0.0f));
        stroke_poly(r, outer, 1.4f, g_hi);
        stroke_poly(r, inner, 1.1f, acc_hi);
        for (int i = 0; i < 8; ++i) {
            float a = i * (kPi * 0.25f) + t * 0.08f;
            float r0 = rad * 0.76f, r1 = rad * (i % 2 == 0 ? 1.24f : 0.98f);
            draw_line(r, cx + std::cos(a) * r0, cy + std::sin(a) * r0, cx + std::cos(a) * r1, cy + std::sin(a) * r1, 1.0f, g_lo);
        }
    } else if (th.crest_kind == 1) {
        // Celestial Compass Rose
        std::vector<SDL_FPoint> star;
        for (int i = 0; i < 16; ++i) {
            float a = -kPi * 0.5f + i * (kTau / 16.f);
            float rr = (i % 4 == 0) ? rad * 1.12f : ((i % 2 == 0) ? rad * 0.76f : rad * 0.32f);
            star.push_back({cx + std::cos(a) * rr, cy + std::sin(a) * rr});
        }
        fill_poly_fan(r, cx, cy, star, with_a(th.primary, 0.16f), with_a(kGold, 0.05f));
        stroke_poly(r, star, 1.1f, g_hi);
        draw_circle_ring(r, cx, cy, rad * 0.56f, 1.2f, acc_hi, 48);
    } else if (th.crest_kind == 2) {
        // Heraldic Shield & Twin Wing Chevrons
        std::vector<SDL_FPoint> shield = {
            {cx, cy - rad * 0.95f}, {cx + rad * 0.78f, cy - rad * 0.55f},
            {cx + rad * 0.64f, cy + rad * 0.35f}, {cx, cy + rad * 1.02f},
            {cx - rad * 0.64f, cy + rad * 0.35f}, {cx - rad * 0.78f, cy - rad * 0.55f},
        };
        fill_poly_fan(r, cx, cy, shield, acc_fill, with_a(kNight0, 0.0f));
        stroke_poly(r, shield, 1.5f, g_hi);
        draw_line(r, cx - rad * 1.25f, cy - rad * 0.12f, cx - rad * 0.78f, cy - rad * 0.42f, 1.2f, acc_hi);
        draw_line(r, cx + rad * 1.25f, cy - rad * 0.12f, cx + rad * 0.78f, cy - rad * 0.42f, 1.2f, acc_hi);
        draw_line(r, cx - rad * 1.10f, cy + rad * 0.10f, cx - rad * 0.68f, cy - rad * 0.18f, 1.0f, g_lo);
        draw_line(r, cx + rad * 1.10f, cy + rad * 0.10f, cx + rad * 0.68f, cy - rad * 0.18f, 1.0f, g_lo);
    } else if (th.crest_kind == 3) {
        // Solar Eclipse Astrolabe
        draw_circle_ring(r, cx, cy, rad * 0.88f, 1.8f, g_hi, 64);
        draw_circle_ring(r, cx + rad * 0.16f, cy - rad * 0.06f, rad * 0.72f, 1.2f, acc_hi, 56);
        for (int k = 0; k < 2; ++k) {
            std::vector<SDL_FPoint> ell;
            float tilt = (k == 0 ? 0.38f : -0.38f) + t * 0.06f * (k == 0 ? 1.f : -1.f);
            float ct = std::cos(tilt), st = std::sin(tilt);
            for (int i = 0; i < 40; ++i) {
                float a = kTau * i / 40.f;
                float lx = std::cos(a) * rad * 1.25f, ly = std::sin(a) * rad * 0.36f;
                ell.push_back({cx + lx * ct - ly * st, cy + lx * st + ly * ct});
            }
            stroke_poly(r, ell, 1.0f, g_lo);
        }
    } else if (th.crest_kind == 4) {
        // Twin-Vane Vortex Seal
        draw_circle_ring(r, cx, cy, rad * 0.92f, 1.4f, g_hi, 60);
        for (int i = 0; i < 6; ++i) {
            float a = i * (kTau / 6.f) + t * 0.18f;
            float a2 = a + 0.52f;
            std::vector<SDL_FPoint> vane = {
                {cx + std::cos(a) * rad * 0.25f, cy + std::sin(a) * rad * 0.25f},
                {cx + std::cos(a + 0.18f) * rad * 0.96f, cy + std::sin(a + 0.18f) * rad * 0.96f},
                {cx + std::cos(a2) * rad * 0.72f, cy + std::sin(a2) * rad * 0.72f},
            };
            fill_poly_fan(r, cx, cy, vane, with_a(th.primary, 0.16f), with_a(kGold, 0.05f));
            stroke_poly(r, vane, 1.0f, acc_hi);
        }
    } else {
        // Hexagonal Relic Sigil
        for (int k = 0; k < 2; ++k) {
            std::vector<SDL_FPoint> hex;
            float rr = k == 0 ? rad * 0.96f : rad * 0.68f;
            float off = k == 0 ? (kPi / 6.f) : 0.f;
            for (int i = 0; i < 6; ++i) {
                float a = off + i * (kTau / 6.f) + (k == 1 ? t * 0.05f : -t * 0.03f);
                hex.push_back({cx + std::cos(a) * rr, cy + std::sin(a) * rr});
            }
            if (k == 0) fill_poly_fan(r, cx, cy, hex, acc_fill, with_a(kNight0, 0.f));
            stroke_poly(r, hex, k == 0 ? 1.4f : 1.0f, k == 0 ? g_hi : acc_hi);
        }
    }
    draw_star4(r, cx, cy, rad * 0.22f * breathe, with_a(kIvory, 0.42f));
}

// Split any game title into an editorial stylized lockup: (eyebrow, main_hero, subtitle).
struct WordmarkLockup {
    std::string eyebrow;
    std::string main_text;
    std::string subtitle;
};

inline std::string to_upper_ascii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = next_utf8(s, i);
        if (cp >= 'a' && cp <= 'z') cp -= 32;
        else if ((cp >= 0xE0 && cp <= 0xF6) || (cp >= 0xF8 && cp <= 0xFE)) cp -= 32;
        else if (cp == 0xFF) cp = 0x178;
        else if (cp >= 0x101 && cp <= 0x12F && (cp & 1)) cp -= 1;
        else if (cp >= 0x133 && cp <= 0x137 && (cp & 1)) cp -= 1;
        else if (cp >= 0x13A && cp <= 0x148 && !(cp & 1)) cp -= 1;
        else if (cp >= 0x14B && cp <= 0x177 && (cp & 1)) cp -= 1;
        else if (cp >= 0x17A && cp <= 0x17E && !(cp & 1)) cp -= 1;
        append_utf8(out, cp);
    }
    return out;
}

inline WordmarkLockup split_wordmark(const std::string& raw_title) {
    WordmarkLockup lk;
    std::string t = raw_title;
    while (!t.empty() && t.front() == ' ') t.erase(t.begin());
    while (!t.empty() && t.back() == ' ') t.pop_back();
    if (t.empty()) { lk.main_text = "GAMECUBE"; return lk; }

    // 1. Explicit colon or dash subtitle: "Beyblade VForce: Super Tournament Battle"
    size_t sep = t.find(':');
    size_t sep_len = 1;
    if (sep == std::string::npos) { sep = t.find(" - "); sep_len = 3; }
    if (sep != std::string::npos && sep >= 2 && sep + sep_len < t.size()) {
        lk.main_text = to_upper_ascii(t.substr(0, sep));
        std::string sub = t.substr(sep + sep_len);
        while (!sub.empty() && sub.front() == ' ') sub.erase(sub.begin());
        lk.subtitle = to_upper_ascii(sub);
        return lk;
    }

    // Split into words
    std::vector<std::string> words;
    size_t pos = 0;
    while (pos < t.size()) {
        while (pos < t.size() && t[pos] == ' ') ++pos;
        size_t end = pos;
        while (end < t.size() && t[end] != ' ') ++end;
        if (end > pos) words.push_back(t.substr(pos, end - pos));
        pos = end;
    }
    if (words.size() == 2) {
        // Dramatic two-word lockup: e.g. "DARKENED" eyebrow + sculpted "SKYE" hero!
        if (words[1].size() <= 10) {
            lk.eyebrow = to_upper_ascii(words[0]);
            lk.main_text = to_upper_ascii(words[1]);
        } else {
            lk.main_text = to_upper_ascii(words[0] + " " + words[1]);
        }
        return lk;
    }
    if (words.size() >= 3) {
        // e.g. "Super Mario Sunshine" -> eyebrow "SUPER MARIO" + hero "SUNSHINE", or balanced 2-line split
        if (words.size() == 3 && words[2].size() <= 10 && (words[0].size() + words[1].size()) <= 14) {
            lk.eyebrow = to_upper_ascii(words[0] + " " + words[1]);
            lk.main_text = to_upper_ascii(words[2]);
            return lk;
        }
        size_t mid = words.size() / 2;
        std::string a, b;
        for (size_t i = 0; i < words.size(); ++i) {
            std::string& dst = (i < mid) ? a : b;
            if (!dst.empty()) dst.push_back(' ');
            dst += words[i];
        }
        lk.main_text = to_upper_ascii(a);
        lk.subtitle = to_upper_ascii(b);
        return lk;
    }
    lk.main_text = to_upper_ascii(t);
    return lk;
}

// Render the luxury procedural Vector Wordmark & Heraldic Crest Plate (zero retail bitmap art).
inline void draw_vector_wordmark_plate(SDL_Renderer* r, const FontBank& fonts, Rect rc,
                                       const std::string& game_id, const std::string& title,
                                       const GameArtTheme& th, float t) {
    // 1. Soft outer jewel halo + double-beveled obsidian-gold collector plate
    fill_rrect(r, {rc.x - 5.f, rc.y - 5.f, rc.w + 10.f, rc.h + 10.f}, 18.f,
               with_a(th.primary, 0.14f), with_a(kGold, 0.05f));
    fill_rrect(r, rc, 14.f, rgba(13, 20, 48, 242), rgba(7, 11, 28, 250));
    // Subtle vertical ambient accent gradient inside the plate
    Rect inner{rc.x + 9.f, rc.y + 9.f, rc.w - 18.f, rc.h - 18.f};
    fill_rrect(r, inner, 8.f, with_a(th.primary, 0.10f), with_a(kNight0, 0.0f));
    stroke_rrect(r, rc, 14.f, 1.6f, with_a(kGold, 0.72f));
    stroke_rrect(r, inner, 8.f, 1.0f, with_a(kGold, 0.28f));

    // Corner star filigree ticks
    const float cm = 6.f;
    draw_star4(r, rc.x + cm, rc.y + cm, 3.5f, with_a(kGold, 0.80f));
    draw_star4(r, rc.x + rc.w - cm, rc.y + cm, 3.5f, with_a(kGold, 0.80f));
    draw_star4(r, rc.x + cm, rc.y + rc.h - cm, 3.5f, with_a(kGold, 0.80f));
    draw_star4(r, rc.x + rc.w - cm, rc.y + rc.h - cm, 3.5f, with_a(kGold, 0.80f));

    const float cx = rc.x + rc.w * 0.5f;
    const float cy = rc.y + rc.h * 0.5f;

    // 2. Procedural Vector Heraldic Crest behind the stylized wordmark
    draw_vector_crest(r, cx, cy, std::min(inner.h * 0.44f, 84.f), th, t);

    // 3. Subtle animated diagonal specular light ribbon sweeping inside plate
    float sweep = std::fmod(t * 0.22f, 1.6f) - 0.3f;
    if (sweep > 0.f && sweep < 1.f) {
        float sx = inner.x + sweep * inner.w;
        float sw = std::min(72.f, inner.w * 0.16f);
        float a = 0.07f * std::sin(sweep * kPi);
        fill_grad_h(r, {std::max(inner.x, sx - sw), inner.y + 2.f, sw, inner.h - 4.f}, with_a(kIvory, 0.f), with_a(kIvory, a));
        fill_grad_h(r, {sx, inner.y + 2.f, std::min(sw, inner.x + inner.w - sx), inner.h - 4.f}, with_a(kIvory, a), with_a(kIvory, 0.f));
    }

    // 4. Sculpted Stylized Wordmark Lockup
    const WordmarkLockup lk = split_wordmark(title);
    const float max_w = inner.w - 36.f;

    // Pick largest wordmark font that fits cleanly with generous luxury tracking
    const FontAtlas* mf = &fonts.wordmark_lg;
    float main_track = 4.5f;
    if (mf->measure_tracked(lk.main_text, main_track) > max_w) {
        main_track = 2.0f;
        if (mf->measure_tracked(lk.main_text, main_track) > max_w) {
            mf = &fonts.wordmark_md;
            main_track = 3.0f;
            if (mf->measure_tracked(lk.main_text, main_track) > max_w) {
                main_track = 1.2f;
                if (mf->measure_tracked(lk.main_text, main_track) > max_w) {
                    mf = &fonts.hero;
                    main_track = 0.8f;
                }
            }
        }
    }
    std::string main_fit = lk.main_text;
    if (mf->measure_tracked(main_fit, main_track) > max_w) {
        main_fit = mf->fit(main_fit, max_w);
        main_track = 0.f;
    }

    const bool has_eye = !lk.eyebrow.empty();
    const bool has_sub = !lk.subtitle.empty();
    const float eye_h = has_eye ? 24.f : 0.f;
    const float sub_h = has_sub ? 30.f : 0.f;
    const float total_h = eye_h + mf->px + sub_h + 10.f;
    float ycur = cy - total_h * 0.5f;

    // Optional tracked antique-gold eyebrow line with flanking ornamental hairlines
    if (has_eye) {
        const float et = 4.2f;
        std::string ef = (fonts.small_b.measure_tracked(lk.eyebrow, et) <= max_w - 60.f)
                       ? lk.eyebrow : fonts.small_b.fit(lk.eyebrow, max_w - 20.f);
        float ew = fonts.small_b.measure_tracked(ef, et);
        float ex = cx - ew * 0.5f;
        fonts.small_b.draw_gradient(r, ex, ycur + 1.5f, ef, rgba(4, 6, 16, 200), rgba(4, 6, 16, 200), et);
        fonts.small_b.draw_gradient(r, ex, ycur, ef, kIvory, kGold, et);
        float line_w = std::min(56.f, std::max(14.f, (inner.w - ew - 64.f) * 0.35f));
        if (line_w >= 14.f) {
            float ly = ycur + fonts.small_b.px * 0.55f;
            fill_grad_h(r, {ex - 14.f - line_w, ly, line_w, 1.2f}, with_a(kGold, 0.f), with_a(kGold, 0.72f));
            fill_grad_h(r, {ex + ew + 14.f, ly, line_w, 1.2f}, with_a(kGold, 0.72f), with_a(kGold, 0.f));
        }
        ycur += eye_h;
    }

    // Main sculpted metallic wordmark (3D drop extrusion + soft glow + vertical metallic foil gradient)
    const float mw = mf->measure_tracked(main_fit, main_track);
    const float mx = cx - mw * 0.5f;
    mf->draw_gradient(r, mx + 2.5f, ycur + 3.5f, main_fit, rgba(3, 5, 16, 225), rgba(3, 5, 16, 225), main_track);
    mf->draw_gradient(r, mx, ycur + 1.5f, main_fit, with_a(th.primary, 0.55f), with_a(kGoldDim, 0.45f), main_track);
    mf->draw_gradient(r, mx, ycur, main_fit, th.hi, th.lo, main_track);
    const float main_bot = ycur + mf->px;
    ycur = main_bot + 8.f;

    // Ornamental divider line + center diamond gem
    const float div_w = std::min(inner.w * 0.56f, std::max(110.f, mw * 0.78f));
    fill_grad_h(r, {cx - div_w * 0.5f, ycur, div_w * 0.5f - 8.f, 1.4f}, with_a(th.primary, 0.f), with_a(kGold, 0.80f));
    fill_grad_h(r, {cx + 8.f, ycur, div_w * 0.5f - 8.f, 1.4f}, with_a(kGold, 0.80f), with_a(th.primary, 0.f));
    draw_star4(r, cx, ycur + 0.7f, 4.5f, kIvory);

    // Optional tracked subtitle beneath divider
    if (has_sub) {
        ycur += 10.f;
        const float st = 2.6f;
        std::string sf = lk.subtitle;
        float st_eff = st;
        if (fonts.small_b.measure_tracked(sf, st_eff) > max_w) {
            st_eff = 0.8f;
            if (fonts.small_b.measure_tracked(sf, st_eff) > max_w) {
                sf = fonts.small_b.fit(sf, max_w);
                st_eff = 0.f;
            }
        }
        float sw = fonts.small_b.measure_tracked(sf, st_eff);
        fonts.small_b.draw_gradient(r, cx - sw * 0.5f, ycur + 1.f, sf, rgba(4, 6, 16, 190), rgba(4, 6, 16, 190), st_eff);
        fonts.small_b.draw_gradient(r, cx - sw * 0.5f, ycur, sf, kIvory, th.secondary, st_eff);
    }

    // Subtle engraved game ID stamp at bottom-right inside bezel
    std::string stamp = game_id + "  ·  NATIVE RECOMPILATION";
    float stw = fonts.small_b.measure(stamp);
    fonts.small_b.draw(r, inner.x + inner.w - stw - 10.f, inner.y + inner.h - 17.f, stamp, with_a(kGoldDim, 0.55f));

    // 5. Inverted shimmering obsidian-water typography reflection tightly beneath the gold bezel
    const float ref_top = rc.y + rc.h + 10.f;
    const float wave_dx = std::sin(t * 1.8f) * 2.0f;
    mf->draw_gradient(r, mx + wave_dx, main_bot - mf->px, main_fit,
                      with_a(th.hi, 0.22f), with_a(th.primary, 0.0f),
                      main_track, true, ref_top);
}

// Living Astral Observatory background — tinted by each game's unique banner accent + per-game constellation.
inline void draw_observatory_backdrop(SDL_Renderer* r, float w, float h, const std::string& game_id, Color accent, float t) {
    // 1. Deep night-to-tinted-horizon gradient
    const Color top_col = kNight0;
    const Color mid_col = lerp(kNight1, accent, 0.14f);
    const Color bot_col = lerp(kNight0, accent, 0.08f);
    fill_grad_v(r, {0, 0, w, h * 0.62f}, top_col, mid_col);
    fill_grad_v(r, {0, h * 0.62f, w, h * 0.38f}, mid_col, bot_col);

    // 2. Soft celestial aura behind the left hero stage
    const float hx = w * 0.31f, hy = h * 0.44f;
    draw_circle_filled(r, hx, hy, std::min(w, h) * 0.52f, with_a(accent, 0.16f), with_a(accent, 0.0f), 48);
    draw_circle_filled(r, hx, hy, std::min(w, h) * 0.28f, with_a(kGold, 0.09f), with_a(kGold, 0.0f), 40);

    // 3. Concentric rotating golden astrolabe rings & celestial degree ticks
    const float r1 = std::min(w, h) * 0.31f;
    const float r2 = std::min(w, h) * 0.43f;
    const float r3 = std::min(w, h) * 0.56f;
    draw_circle_ring(r, hx, hy, r1, 1.1f, with_a(kGold, 0.16f), 96);
    draw_circle_ring(r, hx, hy, r2, 0.9f, with_a(kGold, 0.10f), 108);
    draw_circle_ring(r, hx, hy, r3, 0.8f, with_a(accent, 0.09f), 120);
    for (int i = 0; i < 36; ++i) {
        float a = kTau * (float(i) / 36.f) + t * 0.025f;
        float len = (i % 3 == 0) ? 10.f : 5.f;
        draw_line(r, hx + std::cos(a) * r2, hy + std::sin(a) * r2,
                  hx + std::cos(a) * (r2 + len), hy + std::sin(a) * (r2 + len),
                  (i % 3 == 0) ? 1.2f : 0.7f, with_a(kGold, (i % 3 == 0) ? 0.26f : 0.13f));
    }
    // Orbiting star beads on the inner astrolabe ring
    for (int k = 0; k < 3; ++k) {
        float a = t * (0.11f + 0.03f * k) + k * 2.094f;
        draw_star4(r, hx + std::cos(a) * r1, hy + std::sin(a) * r1, 5.5f, with_a(kIvory, 0.65f));
    }

    // 4. Ambient starfield + unique per-game constellation derived from game_id hash
    uint32_t seed = 0x811C9DC5u;
    for (char ch : game_id) seed = (seed ^ uint8_t(ch)) * 16777619u;
    auto rnd = [&]() -> float {
        seed = seed * 1664525u + 1013904223u;
        return float((seed >> 8) & 0xFFFFFFu) / 16777216.f;
    };
    for (int i = 0; i < 68; ++i) {
        float sx = rnd() * w, sy = rnd() * h * 0.72f;
        float twinkle = 0.50f + 0.50f * std::sin(t * 1.4f + i * 1.9f);
        if (i % 11 == 0) {
            draw_star4(r, sx, sy, 3.8f + 1.8f * twinkle, with_a(kIvory, 0.45f * twinkle));
        } else {
            float rad = 1.0f + 0.8f * twinkle;
            draw_circle_filled(r, sx, sy, rad, with_a(kIvory, 0.35f * twinkle), with_a(kIvory, 0.f), 8);
        }
    }

    // Unique per-game 8-star constellation in upper-left observatory sky
    struct Pt { float x, y; };
    std::array<Pt, 8> cst{};
    for (int i = 0; i < 8; ++i) {
        float ang = (float(i) / 8.f) * kTau + rnd() * 0.45f;
        float rad = (0.18f + 0.24f * rnd()) * std::min(w, h);
        cst[i] = {hx + std::cos(ang) * rad, hy * 0.72f + std::sin(ang) * rad * 0.46f};
    }
    for (int i = 0; i < 7; ++i) {
        draw_line(r, cst[i].x, cst[i].y, cst[i + 1].x, cst[i + 1].y, 0.9f, with_a(kGold, 0.22f));
    }
    draw_line(r, cst[2].x, cst[2].y, cst[6].x, cst[6].y, 0.7f, with_a(accent, 0.18f));
    for (int i = 0; i < 8; ++i) {
        float pulse = 0.72f + 0.28f * std::sin(t * 2.1f + i * 1.3f);
        draw_star4(r, cst[i].x, cst[i].y, (i == 0 || i == 4) ? 6.5f * pulse : 4.2f * pulse,
                   with_a((i % 2 == 0) ? kIvory : kGold, 0.82f * pulse));
    }

    // 5. Subtle obsidian mirror water horizon band at bottom
    const float water_y = h * 0.79f;
    draw_line(r, 0, water_y, w, water_y, 1.0f, with_a(kGold, 0.16f));
    fill_grad_v(r, {0, water_y, w, h - water_y}, with_a(kNight0, 0.45f), with_a(kNight0, 0.92f));
    for (int i = 0; i < 24; ++i) {
        float ry = water_y + 8.f + float(i) * ((h - water_y - 12.f) / 24.f);
        float rx = hx + std::sin(t * 0.9f + i * 1.7f) * 34.f;
        float rlen = (110.f - float(i) * 3.5f) * (0.7f + 0.3f * std::sin(t * 1.6f + i));
        draw_line(r, rx - rlen, ry, rx + rlen, ry, 1.2f, with_a(lerp(kGold, accent, 0.45f), 0.14f * (1.f - float(i) / 26.f)));
    }
}

}  // namespace tnrp::ui
