#include "control_prompts.h"
#include "prompt_icons.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace controls {
namespace {
float segment(float x, float y, float ax, float ay, float bx, float by) {
    const float dx = bx - ax, dy = by - ay;
    const float t = std::clamp(((x-ax)*dx + (y-ay)*dy) / (dx*dx + dy*dy), 0.f, 1.f);
    return std::hypot(x - ax - t*dx, y - ay - t*dy);
}

struct Edge { float x0, y0, x1, y1; };

// The icon paths hold only plain decimal numbers, so this avoids the C library's locale.
bool number(const char*& p, float& value) {
    while (*p == ' ') ++p;
    const bool negative = *p == '-';
    if (negative) ++p;
    if ((*p < '0' || *p > '9') && *p != '.') return false;
    float whole = 0, scale = 1;
    for (; *p >= '0' && *p <= '9'; ++p) whole = whole * 10 + float(*p - '0');
    if (*p == '.') for (++p; *p >= '0' && *p <= '9'; ++p) whole += float(*p - '0') * (scale *= .1f);
    value = negative ? -whole : whole;
    return true;
}

// Flatten one path of absolute M, L and Q commands into closed outlines of straight edges.
void outline(const char* p, float scale, float ox, float oy, std::vector<Edge>& edges) {
    char command = 'M';
    float cx = 0, cy = 0, sx = 0, sy = 0;
    bool open = false;
    auto line = [&](float x, float y) {
        edges.push_back({cx*scale + ox, cy*scale + oy, x*scale + ox, y*scale + oy});
        cx = x; cy = y;
    };
    auto close = [&] { if (open && (cx != sx || cy != sy)) line(sx, sy); };
    for (;;) {
        while (*p == ' ') ++p;
        if (*p == 'M' || *p == 'L' || *p == 'Q') { command = *p++; continue; }
        float x, y, qx, qy;
        if (command == 'Q') {
            if (!number(p, qx) || !number(p, qy) || !number(p, x) || !number(p, y)) break;
            const float ax = cx, ay = cy;
            for (int k = 1; k <= 8; ++k) {
                const float t = k / 8.f, u = 1 - t;
                line(u*u*ax + 2*t*u*qx + t*t*x, u*u*ay + 2*t*u*qy + t*t*y);
            }
            continue;
        }
        if (!number(p, x) || !number(p, y)) break;
        if (command == 'M') {
            close();
            cx = sx = x; cy = sy = y;
            open = true;
            command = 'L';
        } else line(x, y);
    }
    close();
}

// Coverage of each pixel by the outlines (nonzero rule), measured on five rows per pixel.
std::vector<float> fill(const std::vector<Edge>& edges, int width, int height) {
    constexpr int rows = 5;
    std::vector<float> coverage(size_t(width) * height);
    std::vector<std::pair<float, int>> crossings;
    for (int row = 0; row < height * rows; ++row) {
        const float y = (row + .5f) / rows;
        crossings.clear();
        for (const auto& e : edges)
            if ((e.y0 <= y) != (e.y1 <= y))
                crossings.emplace_back(e.x0 + (y - e.y0) * (e.x1 - e.x0) / (e.y1 - e.y0), e.y1 > e.y0 ? 1 : -1);
        std::sort(crossings.begin(), crossings.end());
        int winding = 0;
        float begin = 0;
        for (auto [x, direction] : crossings) {
            const bool inside = winding != 0;
            winding += direction;
            if (!inside && winding) begin = x;
            if (inside && !winding) {
                const float a = std::max(0.f, begin), b = std::min(float(width), x);
                for (int px = int(a); px < width && px < b; ++px) {
                    const float part = std::min(b, px + 1.f) - std::max(a, float(px));
                    if (part > 0) coverage[size_t(row / rows) * width + px] += part / rows;
                }
            }
        }
    }
    return coverage;
}

// Draw a 64-unit icon centred in the rectangle, with a dark edge so white pictures read on light art.
std::vector<uint8_t> render_icon(const PromptIcon& icon, int width, int height, bool filled) {
    const float size = float(std::min(width, height));
    const float edge = std::max(1.f, size * .04f), gutter = filled ? 0.f : 1.f;
    const float drawn = std::max(1.f, size - 2 * (edge + gutter));
    // The pictures sit in 8..56; stick arrows reach a little further. Show 54 units around the picture,
    // or only the 48 of a button that should fill its rectangle.
    const float window = filled ? 48.f : 54.f;
    std::vector<Edge> edges;
    for (int i = 0; i < icon.count; ++i) outline(icon_shapes[icon.first + i].path, 1, 0, 0, edges);
    float low[2] = {filled ? 8.f : 5.f, filled ? 8.f : 5.f};
    for (int axis = 0; axis < 2; ++axis) {
        float a = 64, b = 0;
        for (const auto& e : edges) {
            a = std::min({a, axis ? e.y0 : e.x0, axis ? e.y1 : e.x1});
            b = std::max({b, axis ? e.y0 : e.x0, axis ? e.y1 : e.x1});
        }
        low[axis] = std::min(low[axis], a);
        low[axis] = std::max(low[axis], b - window);
    }
    const float scale = drawn / window;
    const float ox = (width - drawn) / 2 - low[0] * scale, oy = (height - drawn) / 2 - low[1] * scale;
    const size_t pixels = size_t(width) * height;
    std::vector<float> color(pixels * 3), alpha(pixels);
    for (int i = 0; i < icon.count; ++i) {
        const auto& shape = icon_shapes[icon.first + i];
        edges.clear();
        outline(shape.path, scale, ox, oy, edges);
        const auto coverage = fill(edges, width, height);
        const float rgb[] = {float(shape.rgb >> 16), float(shape.rgb >> 8 & 255), float(shape.rgb & 255)};
        for (size_t p = 0; p < pixels; ++p) {
            const float a = std::min(1.f, coverage[p]);
            if (a <= 0) continue;
            const float total = a + alpha[p] * (1 - a);
            for (int c = 0; c < 3; ++c) color[p*3 + c] = (rgb[c] * a + color[p*3 + c] * alpha[p] * (1 - a)) / total;
            alpha[p] = total;
        }
    }
    // Holes the outside cannot reach (the inside of a ring, say) count as part of the button.
    std::vector<uint8_t> outside(pixels);
    std::vector<std::pair<int, int>> stack;
    for (int x = 0; x < width; ++x) { stack.emplace_back(x, 0); stack.emplace_back(x, height - 1); }
    for (int y = 0; y < height; ++y) { stack.emplace_back(0, y); stack.emplace_back(width - 1, y); }
    while (!stack.empty()) {
        auto [x, y] = stack.back();
        stack.pop_back();
        if (x < 0 || y < 0 || x >= width || y >= height) continue;
        const size_t p = size_t(y) * width + x;
        if (outside[p] || alpha[p] >= .5f) continue;
        outside[p] = 1;
        stack.insert(stack.end(), {{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}});
    }
    const int reach = int(std::ceil(edge)) + 1;
    std::vector<uint8_t> result(pixels * 4);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        float dark = 0;
        for (int v = std::max(0, y - reach); v < std::min(height, y + reach + 1); ++v)
            for (int u = std::max(0, x - reach); u < std::min(width, x + reach + 1); ++u) {
                const size_t q = size_t(v) * width + u;
                const float solid = outside[q] ? alpha[q] : 1.f;
                if (solid > 0)
                    dark = std::max(dark, solid * std::clamp(edge + .5f - std::hypot(float(u - x), float(v - y)), 0.f, 1.f));
            }
        const size_t p = size_t(y) * width + x;
        const float a = alpha[p], total = a + dark * (1 - a);
        if (total <= 0) continue;
        static constexpr float ink[] = {20, 20, 28};
        for (int c = 0; c < 3; ++c)
            result[p*4 + c] = uint8_t(std::lround(std::clamp((color[p*3 + c] * a + ink[c] * dark * (1 - a)) / total, 0.f, 255.f)));
        result[p*4 + 3] = uint8_t(std::lround(std::clamp(total, 0.f, 1.f) * 255));
    }
    return result;
}
}

std::vector<uint8_t> render_prompt(const std::string& label, int width, int height, Style style, bool filled) {
    if (style == Style::Xbox || style == Style::PlayStation || style == Style::Switch)
        for (const auto& icon : prompt_icons)
            if (icon.style == style && label == icon.label) return render_icon(icon, width, height, filled);
    // Keep a transparent gutter between neighboring sprites. Draw the symbols
    // geometrically so a system font is never required for controller prompts.
    std::vector<uint8_t> result(size_t(width) * height * 4);
    std::string text = label;
    if (text == "—") text = "-";
    if (text == "↑") text = "Up";
    if (text == "↓") text = "Dn";
    if (text == "←") text = "Lt";
    if (text == "→") text = "Rt";
    const int symbol = text == "×" ? 1 : text == "○" ? 2 : text == "□" ? 3 : text == "△" ? 4 : 0;
    SDL_Surface* font = nullptr;
    if (!symbol && !text.empty()) {
        constexpr int em = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
        font = SDL_CreateSurface(int(text.size()) * em, em, SDL_PIXELFORMAT_RGBA32);
        if (font) {
            auto* renderer = SDL_CreateSoftwareRenderer(font);
            if (renderer) {
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
                SDL_RenderClear(renderer);
                SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
                SDL_RenderDebugText(renderer, 0, 0, text.c_str());
                SDL_FlushRenderer(renderer);
                SDL_DestroyRenderer(renderer);
            }
        }
    }
    const float w = float(width), h = float(height);
    const float border = std::max(.9f, std::min(w,h)*.067f);
    const float radius = std::min(w,h)*.19f, inset = 1.f;
    const float size = std::min(w,h)*.45f;
    const float scale = font ? std::min((w-2*border-3)/font->w, (h-2*border-3)/font->h) : 1.f;
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        int covered = 0, light = 0;
        for (int sy = 0; sy < 3; ++sy) for (int sx = 0; sx < 3; ++sx) {
            const float u = x + (sx+.5f)/3 - w/2, v = y + (sy+.5f)/3 - h/2;
            const float dx = std::abs(u) - (w/2-radius-inset), dy = std::abs(v) - (h/2-radius-inset);
            const float edge = std::hypot(std::max(dx,0.f),std::max(dy,0.f)) + std::min(std::max(dx,dy),0.f) - radius;
            if (edge > 0) continue;
            ++covered;
            const float a = u/size, b = v/size;
            bool ink = false;
            switch (symbol) {
            case 1: ink = std::min(segment(a,b,-.51f,-.51f,.51f,.51f),segment(a,b,.51f,-.51f,-.51f,.51f)) < .13f; break;
            case 2: ink = std::abs(std::hypot(a,b)-.59f) < .12f; break;
            case 3: ink = std::abs(std::max(std::abs(a),std::abs(b))-.53f) < .12f; break;
            case 4: ink = std::min({segment(a,b,0,-.65f,.65f,.50f),segment(a,b,.65f,.50f,-.65f,.50f),
                                    segment(a,b,-.65f,.50f,0,-.65f)}) < .12f; break;
            default:
                if (font && scale > 0) {
                    const int tx = int(std::floor(u/scale + font->w/2.f)), ty = int(std::floor(v/scale + font->h/2.f));
                    if (tx >= 0 && ty >= 0 && tx < font->w && ty < font->h)
                        ink = static_cast<const uint8_t*>(font->pixels)[ty*font->pitch+4*tx] > 127;
                }
            }
            light += ink ? 255 : edge > -border ? 166 : 29;
        }
        if (!covered) continue;
        auto* pixel = &result[(size_t(y)*width+x)*4];
        pixel[0] = pixel[1] = pixel[2] = uint8_t(light/covered);
        pixel[3] = uint8_t(255*covered/9);
    }
    if (font) SDL_DestroySurface(font);
    return result;
}
}
