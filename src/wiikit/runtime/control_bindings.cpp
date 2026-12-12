#include "control_bindings.h"
#include "default_keys.h"
#include "video.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string_view>

namespace controls {
const std::array<ActionInfo, Count> actions = {{{"A", "A", CL_A, "East"},
                                                {"B", "B", CL_B, "South"},
                                                {"X", "X", CL_X, "North"},
                                                {"Y", "Y", CL_Y, "West"},
                                                {"L", "L", CL_L, "Left shoulder"},
                                                {"R", "R", CL_R, "Right shoulder"},
                                                {"Z", "ZL", CL_ZL | CL_ZR, "Right trigger, Left trigger"},
                                                {"Start", "Plus", CL_PLUS, "Start"},
                                                {"D-pad up", "Up", CL_UP, "D-pad up"},
                                                {"D-pad down", "Down", CL_DOWN, "D-pad down"},
                                                {"D-pad left", "Left", CL_LEFT, "D-pad left"},
                                                {"D-pad right", "Right", CL_RIGHT, "D-pad right"},
                                                {"Main stick up", "Left Stick Up", 0, "Left stick up"},
                                                {"Main stick down", "Left Stick Down", 0, "Left stick down"},
                                                {"Main stick left", "Left Stick Left", 0, "Left stick left"},
                                                {"Main stick right", "Left Stick Right", 0, "Left stick right"},
                                                {"C-stick up", "Right Stick Up", 0, "Right stick up"},
                                                {"C-stick down", "Right Stick Down", 0, "Right stick down"},
                                                {"C-stick left", "Right Stick Left", 0, "Right stick left"},
                                                {"C-stick right", "Right Stick Right", 0, "Right stick right"}}};
const std::vector<Physical> pad_inputs = {
    {"South", SDL_GAMEPAD_BUTTON_SOUTH},
    {"East", SDL_GAMEPAD_BUTTON_EAST},
    {"West", SDL_GAMEPAD_BUTTON_WEST},
    {"North", SDL_GAMEPAD_BUTTON_NORTH},
    {"Left shoulder", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {"Right shoulder", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {"Left trigger", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFT_TRIGGER},
    {"Right trigger", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
    {"Start", SDL_GAMEPAD_BUTTON_START},
    {"Back", SDL_GAMEPAD_BUTTON_BACK},
    {"Guide", SDL_GAMEPAD_BUTTON_GUIDE},
    {"D-pad up", SDL_GAMEPAD_BUTTON_DPAD_UP},
    {"D-pad down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {"D-pad left", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {"D-pad right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {"Left stick click", SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {"Right stick click", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
    {"Left stick up", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFTY, -1},
    {"Left stick down", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFTY},
    {"Left stick left", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFTX, -1},
    {"Left stick right", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFTX},
    {"Right stick up", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHTY, -1},
    {"Right stick down", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHTY},
    {"Right stick left", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHTX, -1},
    {"Right stick right", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHTX},
    {"Touchpad", SDL_GAMEPAD_BUTTON_TOUCHPAD},
    {"Left paddle 1", SDL_GAMEPAD_BUTTON_LEFT_PADDLE1},
    {"Left paddle 2", SDL_GAMEPAD_BUTTON_LEFT_PADDLE2},
    {"Right paddle 1", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1},
    {"Right paddle 2", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2},
    {"Misc 1", SDL_GAMEPAD_BUTTON_MISC1},
    {"Misc 2", SDL_GAMEPAD_BUTTON_MISC2},
    {"Misc 3", SDL_GAMEPAD_BUTTON_MISC3},
    {"Misc 4", SDL_GAMEPAD_BUTTON_MISC4},
    {"Misc 5", SDL_GAMEPAD_BUTTON_MISC5},
    {"Misc 6", SDL_GAMEPAD_BUTTON_MISC6}};

namespace {
std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == s.npos ? std::string{} : s.substr(a, b - a + 1);
}
bool same(const std::string& a, const std::string& b) {
    return !SDL_strcasecmp(a.c_str(), b.c_str());
}
Names split(const std::string& value) {
    Names names;
    std::istringstream in(value);
    for (std::string part; std::getline(in, part, ',');) {
        part = trim(part);
        if (!part.empty() && std::none_of(names.begin(), names.end(), [&](const auto& n) { return same(n, part); }))
            names.push_back(part);
    }
    return names;
}
const char* section_name(Device d) {
    return d == Device::Keyboard ? "Classic Controller" : "GameCube Gamepad";
}
bool section_is(const std::string& value, Device d) {
    return same(value, section_name(d)) || (d == Device::Keyboard && same(value, "Classic"));
}
// Preserve unrelated keys, comments, and sections (including hand-edited Remote controls).
struct Field {
    bool section = false, present = false;
    Names values;
};
Field field(const std::string& text, Device device, const std::string& key) {
    Field result;
    bool active = false;
    std::istringstream in(text);
    for (std::string raw; std::getline(in, raw);) {
        auto line = trim(raw);
        if (line.starts_with('[')) {
            active = section_is(trim(line.substr(1, line.find(']') - 1)), device);
            result.section |= active;
        } else if (active) {
            auto eq = line.find('=');
            if (eq != line.npos && same(trim(line.substr(0, eq)), key)) {
                result.present = true;
                for (auto& n : split(line.substr(eq + 1)))
                    result.values.push_back(n);
            }
        }
    }
    return result;
}
void replace_field(std::string& text, Device device, const char* key, const std::optional<Names>& values) {
    std::string out, replacement = values ? std::string(key) + " = " + join(*values) + "\n" : "";
    bool active = false, found = false, section = false;
    std::istringstream in(text);
    for (std::string raw; std::getline(in, raw);) {
        auto line = trim(raw);
        if (line.starts_with('[')) {
            if (active && !found) {
                out += replacement;
                found = true;
            }
            active = section_is(trim(line.substr(1, line.find(']') - 1)), device);
            section |= active;
        } else if (active) {
            auto eq = line.find('=');
            if (eq != line.npos && same(trim(line.substr(0, eq)), key)) {
                if (!found) out += replacement;
                found = true;
                continue;
            }
        }
        out += raw + "\n";
    }
    if (!found && values) {
        if (!section) out += std::string("\n[") + section_name(device) + "]\n";
        out += replacement;
    }
    text = std::move(out);
}
} // namespace

std::string join(const Names& names) {
    std::string text;
    for (const auto& name : names) {
        if (!text.empty()) text += ", ";
        text += name;
    }
    return text;
}
SDL_Scancode scancode(const std::string& name) {
    if (name.starts_with("Scancode ")) {
        int n = 0;
        auto end = name.data() + name.size();
        auto result = std::from_chars(name.data() + 9, end, n);
        if (result.ec == std::errc{} && result.ptr == end && n > 0 && n < SDL_SCANCODE_COUNT)
            return SDL_Scancode(n);
    }
    return SDL_GetScancodeFromName(name.c_str());
}
std::string key_name(SDL_Scancode key) {
    std::string name = SDL_GetScancodeName(key);
    return name.empty() || name.find(',') != name.npos ? "Scancode " + std::to_string(int(key)) : name;
}

Names Document::get(Device d, Action a) const {
    if (d == Device::Gamepad) {
        auto row = field(text, d, actions[a].name);
        return row.present ? row.values : Names{"Default"};
    }
    auto row = field(text, d, actions[a].key_row);
    if (!row.section) return Document{DEFAULT_KEYS}.get(d, a);
    if (a == Z) {
        for (auto& n : field(text, d, "ZR").values)
            if (std::find(row.values.begin(), row.values.end(), n) == row.values.end()) row.values.push_back(n);
    }
    return row.values;
}
bool Document::labeled_faces() const {
    auto v = field(text, Device::Keyboard, "Face Buttons").values;
    return !v.empty() && same(v.back(), "Label");
}
Style Document::prompt_style() const {
    auto v = field(text, Device::Keyboard, "Button prompts").values;
    for (int i = 0; !v.empty() && i < static_cast<int>(std::size(style_names)); ++i)
        if (same(v.back(), style_names[i])) return Style(i);
    return Style::Auto;
}
bool Document::camera_inverted() const {
    auto v = field(text, Device::Keyboard, "Invert camera").values;
    return !v.empty() && same(v.back(), "On");
}
int Document::dead_zone_percent() const {
    auto v = field(text, Device::Keyboard, "Dead Zone").values;
    if (v.empty()) return 15;
    char* end = nullptr;
    double zone = std::strtod(v.back().c_str(), &end);
    if (end == v.back().c_str() || !std::isfinite(zone)) return 15;
    return int(std::lround(std::clamp(zone, 0., .9) * 100));
}
void Document::set_preferences(Style style, bool camera, int zone) {
    if (style == prompt_style() && camera == camera_inverted() && zone == dead_zone_percent()) return;
    if (!field(text, Device::Keyboard, "").section)
        text += "\n" + std::string(DEFAULT_KEYS).substr(std::string_view(DEFAULT_KEYS).find("[Classic Controller]"));
    if (style != prompt_style()) replace_field(text, Device::Keyboard, "Button prompts", Names{style_names[int(style)]});
    if (camera != camera_inverted()) replace_field(text, Device::Keyboard, "Invert camera", Names{camera ? "On" : "Off"});
    if (zone != dead_zone_percent()) {
        zone = std::clamp(zone, 0, 90);
        replace_field(text, Device::Keyboard, "Dead Zone", Names{(zone < 10 ? "0.0" : "0.") + std::to_string(zone)});
    }
}

Action default_face(SDL_Gamepad* pad, SDL_GamepadButton button, bool by_label) {
    if (by_label && pad) {
        switch (SDL_GetGamepadButtonLabel(pad, button)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return A;
        case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return B;
        case SDL_GAMEPAD_BUTTON_LABEL_X: case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return X;
        case SDL_GAMEPAD_BUTTON_LABEL_Y: case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return Y;
        default: break;
        }
    }
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return by_label && !pad ? A : B;
    case SDL_GAMEPAD_BUTTON_EAST: return by_label && !pad ? B : A;
    case SDL_GAMEPAD_BUTTON_WEST: return by_label && !pad ? X : Y;
    default: return by_label && !pad ? Y : X;
    }
}
Style gamepad_style(SDL_Gamepad* pad) {
    switch (SDL_GetGamepadType(pad)) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return Style::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Style::Switch;
    default: return Style::Xbox;
    }
}
void PromptProfile::load(const Document& doc, SDL_Gamepad* gamepad) {
    override_style = doc.prompt_style();
    const bool by_label = doc.labeled_faces();
    const auto mapping = read_pad_map(doc.text);
    for (int i = 0; i < Count; ++i) {
        auto a = Action(i);
        keys[i].clear();
        for (auto& name : doc.get(Device::Keyboard, a)) {
            const auto key = scancode(name);
            if (key != SDL_SCANCODE_UNKNOWN) keys[i].push_back(key_name(key));
            else for (auto m : {"Mouse Left", "Mouse Middle", "Mouse Right", "Mouse X1", "Mouse X2"})
                if (same(m, name)) keys[i].emplace_back(m);
        }
        pad[i].clear();
        auto add_default = [&] {
            if (i <= Y) {
                for (int j = 0; j < 4; ++j)
                    if (default_face(gamepad, pad_inputs[j].button, by_label) == a) pad[i].emplace_back(pad_inputs[j].name);
            } else {
                auto defaults = split(actions[i].pad_default);
                pad[i].insert(pad[i].end(), defaults.begin(), defaults.end());
            }
        };
        if (!mapping.inputs[i]) add_default();
        else for (auto index : *mapping.inputs[i]) {
            if (index < 0) add_default();
            else pad[i].emplace_back(pad_inputs[index].name);
        }
    }
}
bool PromptProfile::input(Style device, const std::string& physical) {
    bool used = false, changed = false;
    for (auto& names : device == Style::Keyboard ? keys : pad) {
        auto hit = std::find_if(names.begin(), names.end(), [&](auto& n){ return same(n, physical); });
        if (hit == names.end()) continue;
        used = true;
        if (hit != names.begin()) {
            std::rotate(names.begin(), hit, hit + 1);
            changed = true;
        }
    }
    if (used && last != device) { last = device; changed = true; }
    return changed;
}
Style PromptProfile::shown_style() const {
    return override_style == Style::Auto || override_style == Style::Original ? last : override_style;
}
Labels PromptProfile::labels() const {
    Labels result;
    const auto style = shown_style();
    const auto& rows = style == Style::Keyboard ? keys : pad;
    // SDL names face buttons by position. A Nintendo pad has B at the bottom and A on the right.
    static constexpr struct { const char *source, *ps, *xbox, *nintendo; } buttons[] = {
        {"South","×","A","B"},{"East","○","B","A"},{"West","□","X","Y"},{"North","△","Y","X"},
        {"Left shoulder","L1","LB","L"},{"Right shoulder","R1","RB","R"},{"Left trigger","L2","LT","ZL"},
        {"Right trigger","R2","RT","ZR"},{"Left stick click","L3","LS","LS"},{"Right stick click","R3","RS","RS"},
        {"Start","Options","Menu","+"},{"Back","Share","View","-"},{"Guide","PS","Xbox","Home"},
        {"D-pad up","↑","↑","↑"},{"D-pad down","↓","↓","↓"},{"D-pad left","←","←","←"},{"D-pad right","→","→","→"}
    };
    for (int i = 0; i < Count; ++i) {
        auto& label = result[i];
        label = rows[i].empty() ? "—" : rows[i].front();
        if (style == Style::Keyboard) {
            if (label == "Return") label = "Enter";
            if (label == "Left Ctrl") label = "LCtrl";
            if (label == "Right Ctrl") label = "RCtrl";
            continue;
        }
        for (auto& b : buttons)
            if (label == b.source) { label = style == Style::PlayStation ? b.ps : style == Style::Switch ? b.nintendo : b.xbox; break; }
        for (auto [prefix, replacement] : {std::pair{"Left stick ", "LS "}, std::pair{"Right stick ", "RS "}})
            if (label.starts_with(prefix)) label.replace(0, std::char_traits<char>::length(prefix), replacement);
    }
    return result;
}
void Document::set(Device d, Action a, const Names& values) {
    if (d == Device::Keyboard && !field(text, d, "").section)
        text +=
            "\n" + std::string(DEFAULT_KEYS).substr(std::string_view(DEFAULT_KEYS).find("[Classic Controller]"));
    replace_field(text, d, d == Device::Keyboard ? actions[a].key_row : actions[a].name, values);
    if (d == Device::Keyboard && a == Z) replace_field(text, d, "ZR", Names{});
}
void Document::defaults(Device d) {
    for (int i = 0; i < Count; ++i) {
        if (d == Device::Gamepad)
            replace_field(text, d, actions[i].name, std::nullopt);
        else
            set(d, Action(i), Document{DEFAULT_KEYS}.get(d, Action(i)));
    }
}
PadMap read_pad_map(const std::string& text) {
    PadMap map;
    if (!field(text, Device::Gamepad, "").section) return map;
    for (int a = 0; a < Count; ++a) {
        auto row = field(text, Device::Gamepad, actions[a].name);
        if (!row.present) continue;
        std::vector<int> inputs;
        for (const auto& name : row.values) {
            if (same(name, "Default"))
                inputs.push_back(-1);
            else {
                auto i = std::find_if(pad_inputs.begin(), pad_inputs.end(),
                                      [&](const auto& p) { return same(name, p.name); });
                if (i != pad_inputs.end()) inputs.push_back(int(i - pad_inputs.begin()));
            }
        }
        if (inputs.empty() && !row.values.empty()) continue;
        map.inputs[a] = std::move(inputs);
        map.customized = true;
    }
    return map;
}

void apply_pad_map(const PadMap& map, SDL_Gamepad* pad, ClassicState& state) {
    if (!map.customized) return;
    const ClassicState original = state;
    // The original stick values have already passed the configured radial dead zone.
    const float axes[] = {original.lx, -original.ly, original.rx, -original.ry};
    auto physical = [&](const Physical& p) {
        if (p.axis == SDL_GAMEPAD_AXIS_INVALID) return SDL_GetGamepadButton(pad, p.button) ? 1.f : 0.f;
        float value = p.axis <= SDL_GAMEPAD_AXIS_RIGHTY ? axes[p.axis] : SDL_GetGamepadAxis(pad, p.axis) / 32767.f;
        return std::clamp(value * p.sign, 0.f, 1.f);
    };
    float directions[] = {original.ly, -original.ly, -original.lx, original.lx,
                          original.ry, -original.ry, -original.rx, original.rx};
    for (float& value : directions)
        value = std::max(0.f, value);
    for (int a = 0; a < Count; ++a) {
        if (!map.inputs[a]) continue;
        float inherited = a >= StickUp ? directions[a - StickUp] : (original.buttons & actions[a].bits) ? 1.f : 0.f;
        if (a == L) inherited = original.lt;
        if (a == R) inherited = original.rt;
        float value = 0;
        for (int input : *map.inputs[a])
            value = std::max(value, input < 0 ? inherited : physical(pad_inputs[input]));
        if (a >= StickUp) {
            directions[a - StickUp] = value;
            continue;
        }
        state.buttons &= ~actions[a].bits;
        if (value > .5f) state.buttons |= actions[a].bits;
        if (a == L) state.lt = value;
        if (a == R) state.rt = value;
    }
    auto stick = [&](int base, float& x, float& y) {
        if (!(map.inputs[base] || map.inputs[base + 1] || map.inputs[base + 2] || map.inputs[base + 3])) return;
        auto d = directions + (base - StickUp);
        x = d[3] - d[2];
        y = d[0] - d[1];
        float m = std::hypot(x, y);
        if (m > 1.f) {
            x /= m;
            y /= m;
        }
    };
    stick(StickUp, state.lx, state.ly);
    stick(CUp, state.rx, state.ry);
}
} // namespace controls
