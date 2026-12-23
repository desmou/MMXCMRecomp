// wiiboot — run a recompiled Wii or GameCube disc game.
//
//     wiiboot EXTRACT_DIR [--nand DIR] [--fonts DIR] [--symbols symbols.tsv] [--mmio-log] [--watch SECONDS]
//                         [--no-video] [--no-audio] [--scale N] [--frames-ahead N] [--dump DIR]
//                         [--dump-every N] [--quit-after SECONDS] [--aspect 16:9|4:3]
//                         [--language en|fr|es|de|it|nl|ja] [--fullscreen | --windowed] [--window WxH] [--keys FILE]
//                         [--input auto|pad|keyboard] [--shader-list FILE]...
//                         [--button-prompts STYLE] [--invert-camera on|off] [--stick-dead-zone PERCENT]
//                         [--card FILE | --no-card]
//
// EXTRACT_DIR comes from `python -m wiikit.disc GAME --extract`. The Wii NAND
// (saves, SYSCONF) is a host folder, EXTRACT_DIR/../nand by default; its
// SYSCONF is written on the first run (16:9, English), and --aspect and
// --language change it for this run and the next ones. The key map is
// EXTRACT_DIR/../keys.txt unless --keys says otherwise; a missing one is
// written with the defaults. For a game played with the Classic Controller,
// --input says what channel 1 is: the keyboard, the mouse and the first
// gamepad at once (auto, the default, unless the key file says otherwise),
// the pad alone or the keyboard and mouse alone. --button-prompts (auto,
// keyboard, playstation, xbox, original or switch), --invert-camera and
// --stick-dead-zone (0 to 90) save those choices in the key map as the game
// starts. --fullscreen and --windowed choose the window for this run only;
// the settings file's Window mode chooses it otherwise. The
// boot ROM's fonts (font_western.bin, font_japanese.bin) and the DSP ROM's
// resampling table (dsp_coef.bin) are looked for in EXTRACT_DIR/../fonts:
// Dolphin's Sys/GC has free ones.
//
// Linked programs are kept in EXTRACT_DIR/../shadercache; the programs the
// game has used are listed in EXTRACT_DIR/../shaderlist.txt, and those of
// that list and of each --shader-list (a port's own, say) that the cache
// lacks are linked in the background at the start (video.h).
//
// On GameCube, --language sets the console language in IPL SRAM for this run.
// The default for a PAL console is English.
//
// The game runs on its own threads; the main thread runs the window and the
// renderer (video.cpp). Headless runs with explicit pad input still poll SDL.
#include "boot.h"
#include "disc.h"
#include "mem.h"
#include "padrecord.h"
#include "rt.h"
#include "video.h"
#ifdef _WIN32
#include "control_bindings.h"
#endif
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#ifndef WIIKIT_APP_NAME
#define WIIKIT_APP_NAME "wiikit"
#endif

#ifdef _WIN32
// On a laptop with two GPUs, the NVIDIA and AMD drivers give the faster one
// to a program whose EXE exports these.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    if (argc == 3 && !std::strcmp(argv[1], "--configure-controls")) {
        std::string path = argv[2];
        controls::edit(std::u8string(path.begin(), path.end()));
        return 0;
    }
#endif
    if (argc < 2) {
        std::fprintf(stderr, "usage: wiiboot EXTRACT_DIR [--nand DIR] [--fonts DIR] [--symbols symbols.tsv] "
                             "[--mmio-log] [--watch SECONDS]\n"
                             "                            [--no-video] [--no-audio] [--scale N] [--frames-ahead N] "
                             "[--dump DIR] [--dump-every N] [--quit-after SECONDS]\n"
                             "                            [--aspect 16:9|4:3] [--language en|fr|es|de|it|nl|ja] "
                             "[--fullscreen | --windowed] [--window WxH] [--graphics-config FILE] [--keys FILE]\n"
                             "                            [--input auto|pad|keyboard] [--record-input FILE] [--replay-input FILE]\n"
                             "                            [--button-prompts STYLE] [--invert-camera on|off] [--stick-dead-zone PERCENT]\n"
                             "                            [--card FILE | --no-card]\n");
        return 2;
    }
    int watch = 0;
    bool audio = true;
    bool no_card = false;
    const char* card_path = nullptr;
    const char* record_input = nullptr;
    const char* replay_input = nullptr;
    VideoOptions vo;
    SysconfOptions so;
    std::string root = argv[1], nand = root + "/../nand", fonts = root + "/../fonts";
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--nand") && i + 1 < argc) nand = argv[++i];
        else if (!std::strcmp(argv[i], "--fonts") && i + 1 < argc) fonts = argv[++i];
        else if (!std::strcmp(argv[i], "--card") && i + 1 < argc) card_path = argv[++i];
        else if (!std::strcmp(argv[i], "--no-card")) no_card = true;
        else if (!std::strcmp(argv[i], "--record-input") && i + 1 < argc) record_input = argv[++i];
        else if (!std::strcmp(argv[i], "--replay-input") && i + 1 < argc) replay_input = argv[++i];
        else if (!std::strcmp(argv[i], "--symbols") && i + 1 < argc) rt_load_symbols(argv[++i]);
        else if (!std::strcmp(argv[i], "--mmio-log")) g_mmio_log = true;
        else if (!std::strcmp(argv[i], "--watch") && i + 1 < argc) watch = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--no-video")) vo.enabled = false;
        else if (!std::strcmp(argv[i], "--no-audio")) audio = false;
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) vo.scale = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--graphics-config") && i + 1 < argc) vo.graphics_file = argv[++i];
        else if (!std::strcmp(argv[i], "--frames-ahead") && i + 1 < argc) vo.frames_ahead = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) vo.dump_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-every") && i + 1 < argc) vo.dump_every = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--quit-after") && i + 1 < argc) vo.quit_after = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--aspect") && i + 1 < argc) {
            std::string a = argv[++i];
            if (a == "16:9") so.aspect = 1;
            else if (a == "4:3") so.aspect = 0;
            else { std::fprintf(stderr, "wiiboot: --aspect is 16:9 or 4:3\n"); return 2; }
        } else if (!std::strcmp(argv[i], "--language") && i + 1 < argc) {
            static const char* codes[] = {"ja", "en", "de", "fr", "es", "it", "nl"};   // IPL.LNG's order
            so.language = -1;
            for (int l = 0; l < 7; ++l)
                if (!std::strcmp(argv[i + 1], codes[l])) so.language = l;
            if (so.language < 0) { std::fprintf(stderr, "wiiboot: --language is one of en fr es de it nl ja\n"); return 2; }
            ++i;
        } else if (!std::strcmp(argv[i], "--fullscreen")) vo.fullscreen = true;
        else if (!std::strcmp(argv[i], "--windowed")) vo.windowed = true;
        else if (!std::strcmp(argv[i], "--keys") && i + 1 < argc) vo.keys = argv[++i];
        else if (!std::strcmp(argv[i], "--shader-cache") && i + 1 < argc) vo.shader_cache = argv[++i];
        else if (!std::strcmp(argv[i], "--shader-list") && i + 1 < argc) vo.shader_lists.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--input") && i + 1 < argc) {
            std::string m = argv[++i];
            vo.input = m == "auto" ? INPUT_MODE_AUTO : m == "pad" ? INPUT_MODE_PAD : m == "keyboard" ? INPUT_MODE_KEYBOARD : -2;
            if (vo.input == -2) {
                std::fprintf(stderr, "wiiboot: --input is auto, pad or keyboard\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--button-prompts") && i + 1 < argc) {
            const char* style = argv[++i];
            for (int s = 0; s < static_cast<int>(std::size(controls::style_names)); ++s)
                if (!SDL_strcasecmp(style, controls::style_names[s])) vo.prompt_style = s;
            if (vo.prompt_style < 0) {
                std::fprintf(stderr, "wiiboot: --button-prompts is auto, keyboard, playstation, xbox, original or switch\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--invert-camera") && i + 1 < argc) {
            const std::string on = argv[++i];
            vo.invert_camera = on == "on" ? 1 : on == "off" ? 0 : -2;
            if (vo.invert_camera == -2) {
                std::fprintf(stderr, "wiiboot: --invert-camera is on or off\n");
                return 2;
            }
        }
        else if (!std::strcmp(argv[i], "--stick-dead-zone") && i + 1 < argc) {
            char* end = nullptr;
            const long zone = std::strtol(argv[++i], &end, 10);
            if (!*argv[i] || *end || zone < 0 || zone > 90) {
                std::fprintf(stderr, "wiiboot: --stick-dead-zone is a percentage from 0 to 90\n");
                return 2;
            }
            vo.dead_zone = static_cast<int>(zone);
        }
        else if (!std::strcmp(argv[i], "--window") && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%dx%d", &vo.window_w, &vo.window_h) != 2 || vo.window_w < 64 || vo.window_h < 48) {
                std::fprintf(stderr, "wiiboot: --window is WIDTHxHEIGHT\n");
                return 2;
            }
        }
        else { std::fprintf(stderr, "wiiboot: unknown option %s\n", argv[i]); return 2; }
    }
    if (card_path && no_card) {
        std::fprintf(stderr, "wiiboot: choose one of --card and --no-card\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 1 << 16);
    if (!mem_init()) rt_die("cannot reserve the guest address space");
    if (vo.keys.empty()) vo.keys = root + "/../keys.txt";
    if (vo.shader_cache.empty()) {
        vo.shader_cache = root + "/../shadercache";
        vo.shader_list = root + "/../shaderlist.txt";
    } else {
        vo.shader_list = vo.shader_cache + "/shaderlist.txt";
    }
    const bool gamecube = disc_open(root.c_str()) && disc_is_gamecube();
    if (!gamecube) vo.widescreen = sysconf_prepare(nand.c_str(), so);
    uint32_t entry = boot_disc(root.c_str(), g_sysconf_eurgb60);
    video_configure(vo);
    gx_init();
    // Wii IPL.LNG starts with Japanese. GameCube PAL SRAM starts with
    // English (0), German (1) and French (2).
    hw_init(gamecube && so.language > 0 ? static_cast<uint8_t>(so.language - 1) : 0);
    if (!hw_load_fonts(fonts.c_str())) rt_log("wiiboot: no boot ROM fonts in %s", fonts.c_str());
    if (!ax_load_coefs(fonts.c_str())) rt_log("wiiboot: no dsp_coef.bin in %s: linear resampling", fonts.c_str());
    audio_init(audio);
    if (!gamecube) ios_init(root.c_str(), nand.c_str());
    os_install();
    rso_install();
    if (!gamecube) wpad_install();
    rt_game_install();
    if (watch) os_watch(watch);
    if (std::getenv("WIIKIT_PROFILE")) os_profile();
    char id[7] = {}, name[65] = {};                           // the disc header: game id and name
    std::memcpy(id, host(0x80000000), 6);
    if (gamecube && !no_card) {
        try {
            std::filesystem::path path;
            if (card_path) path = card_path;
            else {
                // Only use a disc ID as a path component after checking its characters.
                if (std::strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != 6)
                    throw std::runtime_error("invalid game ID for the default card path");
                char* prefs = SDL_GetPrefPath(nullptr, WIIKIT_APP_NAME);
                if (!prefs) throw std::runtime_error(SDL_GetError());
                path = std::filesystem::path(prefs) / "Memory Cards" / (std::string(id) + ".raw");
                SDL_free(prefs);
            }
            hw_attach_card(path.string().c_str(), id[3] == 'J');
        } catch (const std::exception& e) {
            std::fprintf(stderr, "wiiboot: cannot open slot A: %s\n", e.what());
            return 1;
        }
    }
    if (record_input || replay_input) {
        if (!gamecube) rt_die("input: GameCube recordings require a GameCube disc");
        gc_input_open(id, replay_input, record_input);
    }
    if (FILE* f = std::fopen((root + "/sys/boot.bin").c_str(), "rb")) {
        if (std::fseek(f, 0x20, SEEK_SET) == 0 && std::fread(name, 1, 64, f)) {}
        std::fclose(f);
    }
    std::string title = std::string(name[0] ? name : "wiiboot") + " [" + id + "]";
    rt_log("wiiboot: %s, entry %08X", title.c_str(), entry);
    os_start_main(entry);
    if (vo.enabled) video_run(title.c_str());                 // does not return
    if (vo.input == INPUT_MODE_PAD) {
        video_run_headless_pad();
    } else if (vo.quit_after > 0) {
        std::this_thread::sleep_for(std::chrono::duration<double>(vo.quit_after));
    } else {
        for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
    }
    gx_report();
    std::fflush(stdout);
    std::_Exit(0);
}
