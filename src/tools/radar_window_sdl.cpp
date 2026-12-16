// The Treasure Radar's screen in a window of SDL's own (Linux). It opens beside the
// game when the game starts the handheld, and again with Ctrl+Shift+R. Click it to
// use its A, B, L and R keys; the game keeps every other key.
//
// The window is the game window's child: it stays above it, and closing the game
// still ends the game. Its picture is a plain window surface, drawn on the main
// thread between the game's frames; the game's OpenGL context is made current again
// afterwards, in case SDL draws that surface with OpenGL itself.
#include <SDL3/SDL.h>
#include "radar.h"
#include "radar_window.h"
#include "rt.h"
#include <array>
#include <atomic>

namespace {
constexpr int lcd_width = TreasureRadar::width, lcd_height = TreasureRadar::height;
SDL_Window* panel = nullptr;               // these four on the main thread only
SDL_WindowID panel_id = 0;
std::array<uint32_t, lcd_width * lcd_height> lcd;
bool watching = false;
std::atomic<uint32_t> keys{0};
std::atomic<bool> show_wanted{false}, hide_wanted{false}, keys_released{false}, tick_queued{false};

SDL_Window* game_window() {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_Window* game = nullptr;
    for (int i = 0; windows && i < count && !game; ++i)
        if (windows[i] != panel) game = windows[i];
    SDL_free(windows);
    return game;
}

void paint() {
    if (!panel || (SDL_GetWindowFlags(panel) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) return;
    read_radar_lcd(lcd, keys.load());
    SDL_Window* gl_window = SDL_GL_GetCurrentWindow();
    SDL_GLContext gl_context = SDL_GL_GetCurrentContext();
    if (SDL_Surface* screen = SDL_GetWindowSurface(panel)) {
        // The handheld's pixels are bytes R, G, B and an unused fourth.
        if (SDL_Surface* image = SDL_CreateSurfaceFrom(lcd_width, lcd_height, SDL_PIXELFORMAT_XBGR8888,
                                                       lcd.data(), lcd_width * 4)) {
            SDL_BlitSurfaceScaled(image, nullptr, screen, nullptr, SDL_SCALEMODE_NEAREST);
            SDL_DestroySurface(image);
        }
        SDL_UpdateWindowSurface(panel);
    }
    if (gl_context && SDL_GL_GetCurrentContext() != gl_context) SDL_GL_MakeCurrent(gl_window, gl_context);
}

void release_keys() {
    keys = 0;
    read_radar_lcd(lcd, 0);
}

void show() {
    if (!panel) {
        panel = SDL_CreateWindow("Treasure Radar", 2 * lcd_width, 2 * lcd_height, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
        if (!panel) {
            rt_log("Treasure Radar: could not create the LCD window: %s", SDL_GetError());
            return;
        }
        panel_id = SDL_GetWindowID(panel);
        SDL_SetWindowMinimumSize(panel, lcd_width, lcd_height);
        SDL_SetWindowAspectRatio(panel, float(lcd_width) / lcd_height, float(lcd_width) / lcd_height);
        if (SDL_Window* game = game_window()) {
            int x = 0, y = 0, w = 0, h = 0;
            if (SDL_GetWindowPosition(game, &x, &y) && SDL_GetWindowSize(game, &w, &h))
                SDL_SetWindowPosition(panel, x + w + 8, y);
            if (!SDL_SetWindowParent(panel, game)) rt_log("Treasure Radar: %s", SDL_GetError());
        }
    }
    // Shown without taking the keyboard from the game, as on Windows.
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    SDL_ShowWindow(panel);
    SDL_ResetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN);
    paint();
}

// On the main thread, about 30 times a second while the radar exists.
void SDLCALL tick(void*) {
    tick_queued = false;
    if (show_wanted.exchange(false)) show();
    if (hide_wanted.exchange(false) && panel) {
        SDL_HideWindow(panel);
        release_keys();
    }
    if (keys_released.exchange(false)) release_keys();
    paint();
}

Uint32 SDLCALL timer(void*, SDL_TimerID, Uint32 interval) {
    if (!tick_queued.exchange(true) && !SDL_RunOnMainThread(tick, nullptr, false)) tick_queued = false;
    return interval;
}

// Runs as SDL reads events, so it only notes what to do; tick() does it.
bool SDLCALL watch(void*, SDL_Event* event) {
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
        const auto& key = event->key;
        if (key.type == SDL_EVENT_KEY_DOWN && !key.repeat && key.scancode == SDL_SCANCODE_R &&
            (key.mod & SDL_KMOD_CTRL) && (key.mod & SDL_KMOD_SHIFT)) {
            show_wanted = true;
            break;
        }
        if (key.windowID != panel_id) break;
        const uint32_t mask = key.key == SDLK_A ? 1 : key.key == SDLK_B ? 2 : key.key == SDLK_R ? 0x100
                            : key.key == SDLK_L ? 0x200 : 0;
        if (key.down) keys |= mask; else keys &= ~mask;
        break;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (event->window.windowID == panel_id) keys_released = true;
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (event->window.windowID == panel_id) hide_wanted = true;
        break;
    default:
        break;
    }
    return true;
}

void SDLCALL first_show(void*) {
    show();
    if (panel && !watching) {
        watching = true;
        SDL_AddEventWatch(watch, nullptr);
        if (!SDL_AddTimer(33, timer, nullptr)) rt_log("Treasure Radar: %s", SDL_GetError());
    }
}
}  // namespace

void show_radar_window() {
    if (!SDL_RunOnMainThread(first_show, nullptr, false)) rt_log("Treasure Radar: %s", SDL_GetError());
}
