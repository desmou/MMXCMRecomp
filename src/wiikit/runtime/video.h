// wiikit runtime — what the GX command processor (gx.cpp, guest threads) hands the
// renderer (video.cpp, the host's main thread).
//
// The command processor runs where the game writes the FIFO, and does there
// everything that reads guest memory: vertices are decoded through the vertex
// descriptor and the arrays into one fixed layout (GVtx), XF matrices are
// loaded from indexed arrays, textures are decoded to RGBA through TMEM's
// palettes. What it records reads no guest memory any more: the renderer can
// run behind the game on its own thread, and the game may reuse its buffers
// as soon as it believes the GP has consumed them, as on the console.
//
// The record is a byte stream of commands:
//   BP      u32 (reg << 24 | value): a BP register after its mask
//   XF      u16 addr, u16 n, n x u32
//   DRAW    u8 primitive (0x80..0xB8), u8 flags (VTX_*), u32 count, count x GVtx
//   TEXUP   u8 map, u32 id, u16 w, u16 h, u8 levels, u64 content hash, RGBA8 pixels of every level
//   TEXBIND u8 map, u32 id
//   TEXEFB  u8 map, u32 address: the EFB copy made to that address
//   FRAME   (an XFB copy was recorded: one frame)
//   DRAWDONE (the game asked to know when the GP has drawn everything so
//            far: the renderer, reaching it, raises PE's finish interrupt)
//   SCENE_CUT (discard presentation history for a room change, battle cut or movie frame)
#pragma once
#include "graphics_settings.h"
#include "control_prompts.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct GVtx {
    float pos[3];
    float nrm[3], bin[3], tan[3];
    float tc[8][2];
    uint8_t col[2][4];
    uint8_t mtx[12];                 // position matrix index, then TEX0..TEX7 matrix indices
};
static_assert(sizeof(GVtx) == 132, "GVtx layout");

enum : uint8_t { VC_BP = 1, VC_XF, VC_DRAW, VC_TEXUP, VC_TEXBIND, VC_TEXEFB, VC_FRAME, VC_DRAWDONE, VC_SCENE_CUT };
enum : uint8_t { VTX_COL0 = 1, VTX_COL1 = 2, VTX_NRM = 4, VTX_NBT = 8,
                 GX_LINE_SHADER = 16, GX_POINT_SHADER = 32 };

struct GxShaderSources {
    std::string vs, fs, gs;
    std::string cache_key() const {
        std::string key = vs + '\0' + fs;
        if (!gs.empty()) { key += '\0'; key += gs; }
        return key;
    }
};
GxShaderSources gx_shader_gen(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);

// gxshader.cpp: a register that shapes a program's code, masked to the bits
// the generator reads; space 'b' BP, 'x' XF, 'v' the draw's VTX_* flags
struct GxShaderReg { char space; uint16_t addr; uint32_t value; };
constexpr int GX_SHADER_REGS_MAX = 128;
int gx_shader_regs(const uint32_t* bp, const uint32_t* xf, uint8_t vflags, GxShaderReg* out);

// video.cpp
bool video_enabled();                       // false with --no-video: the stream is parsed only
bool video_async_draw_done();               // decoded draws already own all their guest inputs
void gx_break_frame_history();                // presentation marker in GX FIFO order
// Takes the record and leaves it empty; waits while the renderer has
// frames_ahead frames queued, at most wait_ms (-1: as long as it takes).
// False if the time ran out: the record is left as it was.
bool video_submit(std::vector<uint8_t>& rec, int frames, int wait_ms = -1);
void video_set_xfb(uint32_t top_field_addr); // VI: the XFB being scanned out (physical)
void video_retrace(int64_t period_ns);       // VI: a vertical retrace at the programmed field period
double video_field_rate();                  // the game's fields per second, from that period
void video_set_lines(uint32_t lines);        // VI: lines of picture scanned out (of 480 for NTSC)
// The EFB as the CPU reads it (GXPeekARGB, GXPeekZ at 0xC8000000): once
// everything submitted so far is drawn, the EFB read back at its native
// 640 x 528, ARGB and 24-bit Z per pixel, rows top first. Waits for the
// renderer; false with --no-video.
bool video_efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z);
// the EFB copy to texture at addr, at its native size w x h, as RGBA rows
// from the top (as a texture unit reads it); in the queue's order
bool video_copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba);

struct VideoOptions {
    bool enabled = true;
    int scale = 0;                           // internal resolution: EFB x scale; 0 = from the window's height
    int frames_ahead = 0;                    // 0 selects the renderer's bounded automatic queue
    const char* dump_dir = nullptr;          // PNGs of presented frames
    int dump_every = 60;                     // one PNG every N retraces
    double quit_after = 0;                   // seconds; 0 = run until the window closes
    bool widescreen = false;                 // the console's screen is 16:9 (SYSCONF), else 4:3
    bool fullscreen = false;                 // start fullscreen (borderless, at the desktop's mode) this run
    bool windowed = false;                   // start in a window this run; neither: the settings file's Window mode
    int window_w = 0, window_h = 0;          // the window's size; 0 = 720 lines at the screen's shape
    std::string graphics_file;              // optional per-user graphics preferences override
    std::string keys;                        // the key file: the Remote's buttons on keys and mouse buttons
    std::string shader_cache;                // a directory for linked programs' binaries; empty = none
    // The shader list: each program the game has used, as the registers that
    // shape it (one line each). Those not in the shader cache are linked in
    // the background as the game starts, before it first draws with them.
    std::string shader_list;                 // the list this machine's runs add to; empty = none
    std::vector<std::string> shader_lists;   // lists only read (--shader-list): a port's own
    int input = -1;                          // channel 1's sources, INPUT_MODE_* (windows.h has INPUT_*); -1: the key file's
    // Saved to the key file as the game starts (a launcher's Play options): a controls::Style's number,
    // the inverted camera and the stick dead zone in percent, -1 to keep the file's.
    int prompt_style = -1, invert_camera = -1, dead_zone = -1;
};

enum class GraphicsResult { Ready, Applying, Applied, Unsupported, SaveFailed, LowerSamples };
struct GraphicsStatus {
    GraphicsSettings active;
    unsigned sample_mask = 1;               // bit n means exact n-sample color and depth are supported
    int max_anisotropy = 1;
    GraphicsResult result = GraphicsResult::Ready;
};
// The game supplies a premultiplied RGBA overlay, top row first. Return true
// when its pixels change, including when clearing it on leaving the menu.
using GraphicsOverlay = bool (*)(int width, int height, std::vector<uint8_t>& pixels);
void video_install_graphics(const char* app_name, GraphicsOverlay overlay, controls::AtlasLookup prompts = nullptr);
GraphicsStatus video_graphics_status();
void video_preview_samples(const GraphicsSettings& draft);
bool video_hdr_active();
// The saved difficulty, read before the window opens
int video_install_difficulty(const char* app_name);
void video_difficulty_notice(const char* event, int mode);
struct PictureSize {
    int internal_w, internal_h, output_w, output_h;
    bool operator==(const PictureSize&) const = default;
};
// Input and output picture excluding letterbox bars, in physical pixels.
PictureSize video_picture_size(const GraphicsSettings& draft);
void video_apply_graphics(GraphicsSettings settings);
// The quick menu over the paused game (recomp-launcher's docs/IN_GAME_MENU.md). F1 and Esc open and close it, and so
// do a controller's Guide and Back + Start. The game paints it with its overlay. open: called on the window's thread.
// input: the menu's actions, new ones and those that repeat while held; false once the menu has closed.
// The keys are the standard's: arrows, Enter or Space (OK), Backspace (back), Q and E (tabs), Delete (default); on a
// controller the D-pad or left stick, the bottom, right and left face buttons and the shoulder buttons.
enum : uint16_t {
    SETTINGS_UP = 1, SETTINGS_DOWN = 2, SETTINGS_LEFT = 4, SETTINGS_RIGHT = 8, SETTINGS_ACCEPT = 16, SETTINGS_BACK = 32,
    SETTINGS_PREVIOUS = 64, SETTINGS_NEXT = 128, SETTINGS_DEFAULT = 256, SETTINGS_CLOSE = 512
};
struct SettingsInput {
    uint16_t pressed = 0, repeating = 0;
    std::string key;           // a key or mouse button just pressed, by its key-file name, for a keys page to bind
    std::string pad;           // a controller button or stick direction just pressed, by its key-file name
    float x = -1, y = -1;      // where the pointer moved to on the 480 x 360 page; -1 when it did not move
    bool click = false, right_click = false;
    int wheel = 0;             // rows down (positive) or up
};
struct SettingsPage {
    bool (*open)() = nullptr;
    bool (*input)(const SettingsInput& input) = nullptr;
};
void video_install_settings_page(SettingsPage page);
// The game's own Options menu opens the quick menu too: from any thread.
void video_open_quick_menu();
// Quit game, from the quick menu.
void video_quit();
// A message over the game for about 2 seconds, 5 when something failed; while the quick menu is open it shows in
// the menu's description area. The game's painter words it in the game's language.
enum class MessageKind : int { None, Difficulty, WindowMode, Language, SaveFailed, KeysFailed, KeyKept, Bound };
struct VideoMessage {
    MessageKind kind = MessageKind::None;
    int value = 0;             // a choice's number, a control's, or for KeyKept what keeps it (0 menu, 1 fullscreen, 2 the program)
    std::string detail;        // a key's or button's name
    bool failed = false;
    bool operator==(const VideoMessage&) const = default;
};
void video_show_message(const VideoMessage& message);
VideoMessage video_message();  // the one showing now, or MessageKind::None
// The quick menu's keys pages: each GameCube control's keys and mouse buttons, or controller inputs, by their key-file
// names. Binding replaces a control's inputs; false when the key file could not be saved. On the window's thread.
std::array<std::string, controls::Count> video_bindings(bool controller);
bool video_bind(bool controller, int action, const std::string& input);
bool video_default_binding(bool controller, int action);
std::string video_default_bindings(bool controller, int action);
// The controller's button names: controls::Style's PlayStation, Xbox or Switch, as Button prompts draws them.
int video_controller_style();
// The key file's Button prompts (controls::Style's number), Stick dead zone (percent) and Invert horizontal
// camera. Setting them rewrites that file and repaints the prompts. Both on the window's thread.
struct KeyPreferences {
    int style = 0, dead_zone = 15;
    bool invert = false;
    bool operator==(const KeyPreferences&) const = default;
};
KeyPreferences video_key_preferences();
void video_set_key_preferences(const KeyPreferences& preferences);
enum { INPUT_MODE_AUTO, INPUT_MODE_PAD, INPUT_MODE_KEYBOARD };
void video_configure(const VideoOptions& o);
// The host's input as a Wii Remote (read by wpad.cpp): WPAD core button
// bits; the pointer over the picture VI shows, -1..1 with y down, when the
// mouse is inside it; shake while the Remote is to be shaken.
// tilt: 0 level, pointing at the screen; +1 or -1 raised, pointing up (the
// sign of KPAD's acc.z then, while a game's expectation is found out)
// The Nunchuk (for a game that plays with one: wpad_set_nunchuk): C and Z in
// buttons (KPAD's 0x4000, 0x2000), its stick sx, sy (-1..1, y up).
struct PadState { uint32_t buttons = 0; float x = 0, y = 0; bool pointer = false, shake = false; int tilt = 0; float sx = 0, sy = 0; };
PadState video_pad();
// A Classic Controller on each of the four channels (for a game that plays
// with one: wpad_set_classic). Gamepads (SDL's: XInput, DualShock and
// DualSense, Switch Pro...) are Classic Controllers, on channels in the
// order they are plugged in; channel 1 (chan 0) is also the keyboard and
// the mouse buttons (the key file's [Classic Controller]), merged with its
// pad: buttons OR'd, each stick from whichever source is deflected more.
// Buttons are KPAD's Classic bits; sticks -1..1, y up; triggers 0..1.
struct ClassicState { bool connected = false; uint32_t buttons = 0; float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0; };
ClassicState video_classic(int chan);
// The Remote's motor on a channel: its pad rumbles (the Remote's own on
// channel 1 when a pad is there).
void video_set_rumble(int chan, bool on);
// Relative mouse, for a port that turns the mouse's motion into a stick or a
// view: the cursor is captured while the window has the focus (released for
// the quick menu), and the motion is summed until taken.
void video_set_relative_mouse(bool on);
void video_take_mouse_motion(float& dx, float& dy);

// WIIKIT_PERF=1: where a frame's time goes, reported every second by the
// renderer. Nanoseconds, summed since the last report.
struct VideoPerf {
    std::atomic<uint64_t> vtx{0};       // guest side: decoding vertices
    std::atomic<uint64_t> tex{0};       // guest side: decoding textures
    std::atomic<uint64_t> wait{0};      // guest side: waiting for the renderer to take a record
    std::atomic<uint64_t> draw{0};      // the renderer: executing records
    std::atomic<uint64_t> present{0};   // the renderer: presenting (the swap waits for the GPU)
};
extern VideoPerf g_vperf;
extern bool g_vperf_on;

void write_png(const std::string& path, int w, int h, const uint8_t* rgba);   // RGBA8, top row first
// Runs the window and the renderer on the calling thread (the process's main
// thread) until the window is closed; the game runs on its own threads.
void video_run(const char* title);
// Pump SDL gamepads on the main thread for --no-video --input pad.
void video_run_headless_pad();
