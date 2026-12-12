#pragma once
#include <SDL3/SDL.h>
#include "control_prompts.h"
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <cstdint>

// the Classic's buttons (KPAD_CL_*), and its sticks pushed to the full by a key
enum : uint32_t {
    CL_UP = 0x0001,
    CL_LEFT = 0x0002,
    CL_ZR = 0x0004,
    CL_X = 0x0008,
    CL_A = 0x0010,
    CL_Y = 0x0020,
    CL_B = 0x0040,
    CL_ZL = 0x0080,
    CL_R = 0x0200,
    CL_PLUS = 0x0400,
    CL_HOME = 0x0800,
    CL_MINUS = 0x1000,
    CL_L = 0x2000,
    CL_DOWN = 0x4000,
    CL_RIGHT = 0x8000
};
constexpr uint32_t kStick = 1u << 16; // L up, down, left, right, then R's: kStick << 0..7

struct ClassicState;
namespace controls {
struct ActionInfo {
    const char* name;
    const char* key_row;
    uint32_t bits;
    const char* pad_default;
};
extern const std::array<ActionInfo, Count> actions;
using Names = std::vector<std::string>;
enum class Device { Keyboard, Gamepad };
struct Physical {
    const char* name;
    SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_INVALID;
    SDL_GamepadAxis axis = SDL_GAMEPAD_AXIS_INVALID;
    int sign = 1;
};
extern const std::vector<Physical> pad_inputs;
struct PadMap {
    // Unspecified actions keep the runtime's existing position/label and analog behavior.
    // An index of -1 adds that default alongside another physical input.
    std::array<std::optional<std::vector<int>>, Count> inputs;
    bool customized = false;
};
PadMap read_pad_map(const std::string& text);
void apply_pad_map(const PadMap& map, SDL_Gamepad* pad, ClassicState& state);
SDL_Scancode scancode(const std::string& name);
std::string key_name(SDL_Scancode key);
std::string join(const Names& names);

struct Document {
    std::string text;
    Names get(Device device, Action action) const;
    void set(Device device, Action action, const Names& values);
    void defaults(Device device);
    bool labeled_faces() const;
    Style prompt_style() const;
    bool camera_inverted() const;
    int dead_zone_percent() const;
    void set_preferences(Style style, bool camera, int zone);
};

struct PromptProfile {
    std::array<Names, Count> keys, pad;
    Style override_style = Style::Auto, last = Style::Keyboard;
    void load(const Document& document, SDL_Gamepad* gamepad);
    bool input(Style device, const std::string& physical);
    Labels labels() const;
    Style shown_style() const;   // the style labels() uses: Auto and Original follow the last device
};
Action default_face(SDL_Gamepad* pad, SDL_GamepadButton button, bool by_label);
Style gamepad_style(SDL_Gamepad* pad);

#ifdef _WIN32
// A cancelled editor returns false. Save errors are displayed inside the editor.
bool edit(const std::filesystem::path& path, SDL_Window* game_window = nullptr);
#endif
} // namespace controls
