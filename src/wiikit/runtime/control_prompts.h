#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace controls {
enum Action {
    A, B, X, Y, L, R, Z, Start, Up, Down, Left, Right,
    StickUp, StickDown, StickLeft, StickRight, CUp, CDown, CLeft, CRight, Count
};
// Original leaves the game's own button pictures alone; text prompts then follow the last device, as in Auto.
// The keys file stores the name, so new styles go at the end.
enum class Style { Auto, Keyboard, PlayStation, Xbox, Original, Switch };
inline constexpr const char* style_names[] = {"Auto", "Keyboard", "PlayStation", "Xbox", "Original", "Switch"};
using Labels = std::array<std::string, Count>;
struct PromptRect {
    int x, y, w, h;
    Action action;
    // Draw a round button over the game's art instead of replacing the rectangle, for a symbol inside a frame.
    bool over = false;
    // Paint the symbol at the centre out to the blue box around it, then draw the button in its place.
    bool erase = false;
};
using AtlasLookup = std::span<const PromptRect> (*)(uint64_t content, int width, int height);
// Accessed by the renderer and menu painter on the window thread.
const Labels& prompt_labels();
uint64_t prompt_revision();
bool invert_camera();
// Xbox, PlayStation and Switch labels with a picture are drawn as that picture; others as a text badge.
// A filled prompt uses the whole rectangle, with no transparent gutter.
std::vector<uint8_t> render_prompt(const std::string& label, int width, int height, Style style = Style::Keyboard,
                                   bool filled = false);
}
