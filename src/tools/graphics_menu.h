#pragma once
#include "video.h"
#include <array>
#include <span>
#include <string>
#include <vector>

// Hidden: nothing of ours on screen. Options and Selected: the game's own Options menu, with the "Quick menu…" row
// added and selected. Graphics: the quick menu over the paused game (recomp-launcher's docs/IN_GAME_MENU.md).
// NewGameDifficulty: the difficulty screen after New Game.
enum class GraphicsPage { Hidden, Options, Selected, Graphics, NewGameDifficulty };
enum class GraphicsRow {
    Resolution, Scale, Filter, Aspect, VSync, Msaa, Anisotropy, Rate, ShowFps, FrameTimes,
    Hdr, PaperWhite, Peak, Difficulty, CameraSpeed, Prompts, ExpRate, ZennyRate, FmeRate, DropRate,
    Cheats, WindowMode, Language, DeadZone, InvertCamera, KeyboardKeys, ControllerButtons, ResetAll
};
// The pages opened from a tab: the cheats from Gameplay, the keys and the buttons from Controls.
enum class MenuPage { Tabs, Cheats, Keyboard, Controller };
// The command row: Resume and Quit game. The game has no save states and no reset.
enum MenuCommand { Resume, QuitGame, CommandCount };
struct GraphicsMenu {
    GraphicsPage page = GraphicsPage::Hidden;
    int language = 0, row = 0;
    int tab = 0;                 // the standard's settings tabs, in order
    MenuPage sub = MenuPage::Tabs;
    int command = Resume;        // the selected command on the command row, or -1 when a row below is selected
    int asked = -1;              // asked once, waiting for a second OK: a command, or 100 + a row
    bool listening = false;      // a keys page waits for the key or button to bind
    int scroll = 0;              // a long page's first row on screen
    std::array<std::string, controls::Count> bindings{};   // the keys page's inputs for each control
    std::array<std::string, controls::Count> defaults{};   // and their defaults
    int pad_style = 0;           // the controller's button names: controls::Style's PlayStation, Xbox or Switch
    GraphicsSettings draft;
    GraphicsResult result = GraphicsResult::Ready;
    KeyPreferences keys;         // the key file's Button prompts, Stick dead zone and Invert horizontal camera
    VideoMessage message;        // over the game, or in the description area while the menu is open
    bool operator==(const GraphicsMenu&) const = default;
};
inline constexpr int menu_visible_rows = 7;
int graphics_tab_count(const GraphicsMenu& menu);
std::vector<GraphicsRow> graphics_tab_rows(const GraphicsMenu& menu);
int graphics_page_rows(const GraphicsMenu& menu);   // the rows of the tab or page shown
GraphicsMenu graphics_menu_snapshot();
bool paint_graphics_menu(int width, int height, std::vector<uint8_t>& pixels);
void install_graphics_menu();
std::span<const controls::PromptRect> game_prompt_atlas(uint64_t content, int width, int height);

// The value rows: their choices in the launcher's order, the value chosen, the default, and a row that cannot work now.
std::vector<int> graphics_row_choices(GraphicsRow row, const GraphicsStatus& status);
int graphics_row_value(const GraphicsMenu& menu, GraphicsRow row);
void graphics_set_row_value(GraphicsMenu& menu, GraphicsRow row, int value);
int graphics_row_default(GraphicsRow row);
bool graphics_row_dimmed(const GraphicsMenu& menu, GraphicsRow row);
bool graphics_row_opens(GraphicsRow row);       // a row ending in ">"

// What is under the pointer, on the 480 x 360 page, as the menu was last drawn.
struct MenuHit {
    enum Kind { None, Command, Tab, Row } kind = None;
    int index = -1;
};
MenuHit graphics_menu_hit(const GraphicsMenu& menu, float x, float y);

struct GraphicsCanvas {
    virtual void fill(int x, int top, int w, int h, uint32_t rgb) = 0;
    virtual void label(const std::string& text, int x, int top, int w, int size, bool right = false, uint32_t rgb = 0xffffff) = 0;
    virtual int text_width(const std::string& text, int size) = 0;   // in the page's units, rounded up
};

void draw_graphics_menu(const GraphicsMenu& menu, GraphicsCanvas& canvas);
bool rasterize_graphics_menu(const GraphicsMenu& menu, int width, int height, std::vector<uint8_t>& pixels);
