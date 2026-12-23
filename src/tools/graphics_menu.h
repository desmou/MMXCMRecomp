#pragma once
#include "video.h"
#include <span>
#include <string>
#include <vector>

enum class GraphicsPage { Hidden, Options, Selected, Graphics, NewGameDifficulty };
enum class GraphicsRow {
    Resolution, Scale, Filter, Aspect, VSync, Msaa, Anisotropy, Rate, ShowFps, FrameTimes,
    Hdr, PaperWhite, Peak, Difficulty, CameraSpeed, Prompts, Controls, ExpRate, ZennyRate, FmeRate, DropRate,
    Cheats, WindowMode, Language, DeadZone, InvertCamera
};
struct GraphicsMenu {
    GraphicsPage page = GraphicsPage::Hidden;
    int language = 0, row = 0;
    int tab = 0;                 // the standard's settings tabs that have rows here; the shoulder buttons change it
    bool cheats = false;         // on the Cheats page, opened from Gameplay
    GraphicsSettings draft;
    GraphicsResult result = GraphicsResult::Ready;
    KeyPreferences keys;         // the key file's Button prompts, Stick dead zone and Invert horizontal camera
    bool host = false;           // over the paused game (F1): Gameplay, Controls and Button prompts are there too
    bool operator==(const GraphicsMenu&) const = default;
};
int graphics_tab_count(const GraphicsMenu& menu);
std::vector<GraphicsRow> graphics_tab_rows(const GraphicsMenu& menu);
GraphicsMenu graphics_menu_snapshot();
bool paint_graphics_menu(int width, int height, std::vector<uint8_t>& pixels);
void install_graphics_menu();
std::span<const controls::PromptRect> game_prompt_atlas(uint64_t content, int width, int height);

struct GraphicsCanvas {
    virtual void fill(int x, int top, int w, int h, uint32_t rgb) = 0;
    virtual void label(const std::string& text, int x, int top, int w, int size, bool right = false) = 0;
    virtual int text_width(const std::string& text, int size) = 0;   // in the page's units, rounded up
};

void draw_graphics_menu(const GraphicsMenu& menu, GraphicsCanvas& canvas);
bool rasterize_graphics_menu(const GraphicsMenu& menu, int width, int height, std::vector<uint8_t>& pixels);
