// The quick menu's picture on Linux: rectangles, and labels FreeType draws in the
// semibold sans-serif face Fontconfig picks (Segoe UI on Windows). The pixels are
// RGBA with premultiplied alpha, as the overlay is blended.
#include "graphics_menu.h"
#include "rt.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>

namespace {
std::mutex font_mutex;   // FreeType's objects are used from one thread at a time
FT_Library library = nullptr;
FT_Face face = nullptr;
bool font_looked_up = false;

FT_Face menu_face() {
    if (font_looked_up) return face;
    font_looked_up = true;
    if (FT_Init_FreeType(&library)) {
        rt_log("graphics menu: FreeType did not start");
        return nullptr;
    }
    if (!FcInit()) {
        rt_log("graphics menu: Fontconfig did not start");
        return nullptr;
    }
    FcPattern* wanted = FcNameParse(reinterpret_cast<const FcChar8*>("sans-serif:weight=semibold"));
    FcConfigSubstitute(nullptr, wanted, FcMatchPattern);
    FcDefaultSubstitute(wanted);
    FcResult result;
    FcPattern* match = FcFontMatch(nullptr, wanted, &result);
    FcChar8* file = nullptr;
    int index = 0;
    if (match && FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch) {
        FcPatternGetInteger(match, FC_INDEX, 0, &index);
        if (FT_New_Face(library, reinterpret_cast<const char*>(file), index, &face)) face = nullptr;
    }
    if (face) rt_log("graphics menu: %s %s", face->family_name, face->style_name ? face->style_name : "");
    else rt_log("graphics menu: Fontconfig found no font to draw the menu with");
    if (match) FcPatternDestroy(match);
    FcPatternDestroy(wanted);
    return face;
}

// The next code point of UTF-8 text; a malformed byte stands for itself.
char32_t next_code_point(const std::string& text, size_t& i) {
    const auto byte = [&](size_t k) { return static_cast<unsigned char>(text[k]); };
    const unsigned char lead = byte(i);
    const int extra = lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : lead >= 0xc0 ? 1 : 0;
    if (!extra || i + extra >= text.size()) return byte(i++);
    char32_t value = lead & (0x3f >> extra);
    for (int k = 1; k <= extra; ++k) {
        if ((byte(i + k) & 0xc0) != 0x80) return byte(i++);
        value = (value << 6) | (byte(i + k) & 0x3f);
    }
    i += extra + 1;
    return value;
}

struct Box { int left, top, right, bottom; };

struct FreeTypeCanvas : GraphicsCanvas {
    std::vector<uint8_t>& pixels;
    int width, height;
    FreeTypeCanvas(std::vector<uint8_t>& p, int w, int h) : pixels(p), width(w), height(h) {}

    // The menu is laid out on a 480 x 360 page, scaled to the picture, as on Windows.
    Box box(int x, int top, int w, int h) const {
        return {int(int64_t(x) * width / 480), int(int64_t(top) * height / 360),
                int(int64_t(x + w) * width / 480), int(int64_t(top + h) * height / 360)};
    }
    void fill(int x, int top, int w, int h, uint32_t rgb) override {
        Box b = box(x, top, w, h);
        for (int py = std::max(0, b.top); py < std::min(height, b.bottom); ++py)
            for (int px = std::max(0, b.left); px < std::min(width, b.right); ++px) {
                uint8_t* p = &pixels[(size_t(py) * width + px) * 4];
                p[0] = uint8_t(rgb >> 16); p[1] = uint8_t(rgb >> 8); p[2] = uint8_t(rgb); p[3] = 255;
            }
    }
    int text_width(const std::string& text, int size) override {
        FT_Face f = menu_face();
        const int pixel_size = int(int64_t(size) * height / 360);
        if (!f || pixel_size <= 0 || width <= 0 || FT_Set_Pixel_Sizes(f, 0, pixel_size)) return 0;
        long advance = 0;
        for (size_t i = 0; i < text.size();)
            if (!FT_Load_Char(f, next_code_point(text, i), FT_LOAD_DEFAULT)) advance += f->glyph->advance.x;
        return int((((advance + 63) >> 6) * 480 + width - 1) / width);
    }
    // Text in the colour given, one line, centred in a box 1.5 times the size high and clipped to it.
    void label(const std::string& text, int x, int top, int w, int size, bool right, uint32_t rgb) override {
        const uint8_t colour[4] = {uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 255};
        FT_Face f = menu_face();
        const int pixel_size = int(int64_t(size) * height / 360);
        if (!f || pixel_size <= 0 || FT_Set_Pixel_Sizes(f, 0, pixel_size)) return;
        const Box b = box(x, top, w, size * 3 / 2);
        std::u32string chars;
        for (size_t i = 0; i < text.size();) chars.push_back(next_code_point(text, i));
        long advance = 0;
        for (char32_t c : chars)
            if (!FT_Load_Char(f, c, FT_LOAD_DEFAULT)) advance += f->glyph->advance.x;
        const int ascent = int(f->size->metrics.ascender >> 6), descent = int(-f->size->metrics.descender >> 6);
        const int baseline = b.top + (b.bottom - b.top - ascent - descent) / 2 + ascent;
        long pen = (right ? b.right * 64 - advance : b.left * 64);
        for (char32_t c : chars) {
            if (FT_Load_Char(f, c, FT_LOAD_RENDER)) continue;
            const FT_GlyphSlot g = f->glyph;
            const FT_Bitmap& bitmap = g->bitmap;
            const int gx = int(pen >> 6) + g->bitmap_left, gy = baseline - g->bitmap_top;
            for (unsigned row = 0; row < bitmap.rows; ++row) {
                const int py = gy + int(row);
                if (py < std::max(0, b.top) || py >= std::min(height, b.bottom)) continue;
                for (unsigned col = 0; col < bitmap.width; ++col) {
                    const int px = gx + int(col);
                    if (px < std::max(0, b.left) || px >= std::min(width, b.right)) continue;
                    const unsigned cover = bitmap.buffer[row * bitmap.pitch + col];
                    if (!cover) continue;
                    uint8_t* p = &pixels[(size_t(py) * width + px) * 4];
                    for (int k = 0; k < 4; ++k) p[k] = uint8_t(colour[k] * cover / 255 + p[k] * (255 - cover) / 255);
                }
            }
            pen += g->advance.x;
        }
    }
};
}  // namespace

bool rasterize_graphics_menu(const GraphicsMenu& menu, int width, int height, std::vector<uint8_t>& pixels) {
    if (width <= 0 || height <= 0) return false;
    std::lock_guard lock(font_mutex);
    if (!menu_face()) return false;
    pixels.assign(size_t(width) * height * 4, 0);
    FreeTypeCanvas canvas(pixels, width, height);
    draw_graphics_menu(menu, canvas);
    return true;
}
