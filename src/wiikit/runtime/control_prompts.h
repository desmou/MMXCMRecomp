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
enum class Style { Auto, Keyboard, PlayStation, Xbox, Original };
inline constexpr const char* style_names[] = {"Auto", "Keyboard", "PlayStation", "Xbox", "Original"};
using Labels = std::array<std::string, Count>;
struct PromptRect {
    int x, y, w, h;
    Action action;
};
using AtlasLookup = std::span<const PromptRect> (*)(uint64_t content, int width, int height);
// Accessed by the renderer and menu painter on the window thread.
const Labels& prompt_labels();
uint64_t prompt_revision();
bool invert_camera();
std::vector<uint8_t> render_prompt(const std::string& label, int width, int height);
}
