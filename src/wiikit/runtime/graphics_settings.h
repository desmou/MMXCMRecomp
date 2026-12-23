#pragma once
#include <array>
#include <istream>
#include <string>

struct GraphicsSettings {
    int height = 0;       // 0 matches the drawable, 480 is original
    int samples = 0;      // Exact samples per pixel; 0 disables multisampling
    int rate = 0;         // original, positive fps, -1 display, -2 unlocked
    bool widescreen = false;
    bool ultrawide = false; // with widescreen: the picture takes the window's own shape, from 16:9 up to 32:9
    bool vsync = false;
    bool show_fps = false;
    int anisotropy = 1;
    int supersampling = 0; // 0 keeps the existing render-resolution preset
    bool linear_downsample = false;
    bool show_frame_times = false;
    bool hdr = false;
    int paper_white = 200; // cd/m²
    int peak_nits = 0;     // 0 reads the display's peak
    int difficulty = 0;    // Original, Hard, Nightmare: every campaign, whichever save is loaded
    bool sixty_hz = true;  // the disc's own 60 Hz video mode, entered as the game starts; false is the 50 Hz fallback, for developers and tests
    bool fullscreen = false; // Window mode; --fullscreen and --windowed choose for one run
    int language = 0;      // the console language, English, French or German: used when the game next starts
    int camera_speed = 100; // percent of the game's own turning speed for the field camera
    int exp_rate = 100;     // percent of the EXP, Zenny, Force Metal Energy and drop chances defeated enemies give:
    int zenny_rate = 100;   // one of reward_rates, the Cheats page's choices
    int fme_rate = 100;
    int drop_rate = 100;
    bool operator==(const GraphicsSettings&) const = default;
};

inline constexpr std::array anisotropy_levels{1, 2, 4, 8, 16};
inline constexpr std::array render_percentages{0, 100, 150, 200};
inline constexpr std::array camera_speeds{100, 150, 200};
inline bool valid_camera_speed(int value) { return value == 100 || value == 150 || value == 200; }
inline constexpr std::array reward_rates{100, 200, 300, 500, 1000};
inline bool valid_reward_rate(int value) {
    for (int rate : reward_rates)
        if (value == rate) return true;
    return false;
}
inline constexpr std::array msaa_levels{0, 2, 4, 8};
inline constexpr std::array dead_zone_levels{0, 5, 10, 15, 20, 25, 30};   // the key file's Stick dead zone: 0 is the game's own
inline constexpr std::array paper_white_levels{80, 100, 120, 160, 200, 250, 300, 400};
inline constexpr std::array peak_levels{0, 400, 600, 800, 1000, 1200, 1500, 2000, 4000};
inline int available_samples(int requested, unsigned mask) {
    int best = 0;
    for (int n : msaa_levels)
        if (n <= requested && (mask & (1u << n))) best = n;
    return best;
}
inline bool valid_percentage(int value) { return value == 0 || value == 100 || value == 150 || value == 200; }
inline int supported_anisotropy(int limit) {
    int best = 1;
    for (int level : anisotropy_levels)
        if (level <= limit) best = level;
    return best;
}

inline bool valid_settings(const GraphicsSettings& s) {
    return (s.height == 0 || s.height == 720 || s.height == 1080 || s.height == 2160 ||
            (s.height >= 480 && s.height <= 7680 && s.height % 480 == 0)) &&
           s.anisotropy == supported_anisotropy(s.anisotropy) &&
           valid_percentage(s.supersampling) &&
           s.difficulty >= 0 && s.difficulty <= 2 && s.language >= 0 && s.language <= 2 && valid_camera_speed(s.camera_speed) &&
           valid_reward_rate(s.exp_rate) && valid_reward_rate(s.zenny_rate) && valid_reward_rate(s.fme_rate) &&
           valid_reward_rate(s.drop_rate) &&
           s.paper_white >= 80 && s.paper_white <= 400 && (s.peak_nits == 0 || (s.peak_nits >= 400 && s.peak_nits <= 10000)) &&
           (s.samples == 0 || s.samples == 2 || s.samples == 4 || s.samples == 8) &&
           (s.rate == 0 || s.rate == 60 || s.rate == 120 || s.rate == 144 || s.rate == -1 || s.rate == -2);
}

inline GraphicsSettings read_graphics_settings(std::istream& input) {
    std::string version;
    GraphicsSettings s;
    if (!std::getline(input, version) || version != "MMXCM-graphics-v1" ||
        !(input >> s.height >> s.samples >> s.rate) || !valid_settings(s)) return {};
    // Older players read just the first three fields. Their files have no display flags.
    bool wide, sync, fps;
    if (input >> wide >> sync >> fps) {
        s.widescreen = wide;
        s.vsync = sync;
        s.show_fps = fps;
    } else {
        input.clear(); // A key a player adds by hand can follow the first three fields directly.
    }
    std::string key;
    int value;
    while (input >> key >> value) {
        if (key == "anisotropy" && value == supported_anisotropy(value)) s.anisotropy = value;
        if (key == "supersampling" && valid_percentage(value)) s.supersampling = value;
        if (key == "linear_downsample" && (value == 0 || value == 1)) s.linear_downsample = value != 0;
        if (key == "frame_times" && (value == 0 || value == 1)) s.show_frame_times = value != 0;
        if (key == "hdr" && (value == 0 || value == 1)) s.hdr = value != 0;
        // new_game_difficulty: older builds, where it chose only a new campaign's
        if ((key == "difficulty" || key == "new_game_difficulty") && value >= 0 && value <= 2) s.difficulty = value;
        if (key == "fullscreen" && (value == 0 || value == 1)) s.fullscreen = value != 0;
        if (key == "language" && value >= 0 && value <= 2) s.language = value;
        if (key == "paper_white" && value >= 80 && value <= 400) s.paper_white = value;
        if (key == "peak_nits" && (value == 0 || (value >= 400 && value <= 10000))) s.peak_nits = value;
        if (key == "sixty_hz" && (value == 0 || value == 1)) s.sixty_hz = value != 0;
        if (key == "camera_speed" && valid_camera_speed(value)) s.camera_speed = value;
        if (key == "ultrawide" && (value == 0 || value == 1)) s.ultrawide = value != 0;
        if (key == "exp_rate" && valid_reward_rate(value)) s.exp_rate = value;
        if (key == "zenny_rate" && valid_reward_rate(value)) s.zenny_rate = value;
        if (key == "fme_rate" && valid_reward_rate(value)) s.fme_rate = value;
        if (key == "drop_rate" && valid_reward_rate(value)) s.drop_rate = value;
    }
    // Older builds read only the widescreen flag, and show 16:9.
    if (!s.widescreen) s.ultrawide = false;
    return s;
}

inline std::string graphics_settings_text(const GraphicsSettings& s) {
    std::string text = "MMXCM-graphics-v1\n" + std::to_string(s.height) + " " +
                       std::to_string(s.samples) + " " + std::to_string(s.rate) + "\n";
    if (s.widescreen || s.vsync || s.show_fps || s.anisotropy > 1 || s.supersampling || s.linear_downsample || s.show_frame_times ||
        s.hdr || s.paper_white != 200 || s.peak_nits || s.difficulty || !s.sixty_hz || s.fullscreen || s.language || s.camera_speed != 100 || s.ultrawide ||
        s.exp_rate != 100 || s.zenny_rate != 100 || s.fme_rate != 100 || s.drop_rate != 100)
        text += std::to_string(s.widescreen) + " " + std::to_string(s.vsync) + " " + std::to_string(s.show_fps) + "\n";
    if (s.anisotropy > 1) text += "anisotropy " + std::to_string(s.anisotropy) + "\n";
    if (s.supersampling) text += "supersampling " + std::to_string(s.supersampling) + "\n";
    if (s.linear_downsample) text += "linear_downsample 1\n";
    if (s.show_frame_times) text += "frame_times 1\n";
    if (s.hdr) text += "hdr 1\n";
    if (s.paper_white != 200) text += "paper_white " + std::to_string(s.paper_white) + "\n";
    if (s.peak_nits) text += "peak_nits " + std::to_string(s.peak_nits) + "\n";
    if (s.difficulty) text += "difficulty " + std::to_string(s.difficulty) + "\n";
    if (s.fullscreen) text += "fullscreen 1\n";
    if (s.language) text += "language " + std::to_string(s.language) + "\n";
    if (!s.sixty_hz) text += "sixty_hz 0\n";
    if (s.camera_speed != 100) text += "camera_speed " + std::to_string(s.camera_speed) + "\n";
    if (s.widescreen && s.ultrawide) text += "ultrawide 1\n";
    if (s.exp_rate != 100) text += "exp_rate " + std::to_string(s.exp_rate) + "\n";
    if (s.zenny_rate != 100) text += "zenny_rate " + std::to_string(s.zenny_rate) + "\n";
    if (s.fme_rate != 100) text += "fme_rate " + std::to_string(s.fme_rate) + "\n";
    if (s.drop_rate != 100) text += "drop_rate " + std::to_string(s.drop_rate) + "\n";
    return text;
}
