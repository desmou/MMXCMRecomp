#include "graphics_menu.h"
#include "difficulty.h"
#include "rt.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {
// GXRP08 revision 0. Both parents use this input structure before calling
// subwin_config_menu; the title parent, in particular, handles B itself.
constexpr uint32_t menu_pad = 0x80478580, menu_language = 0x804a3934;
constexpr uint16_t up = 8, down = 4, left = 1, right = 2, accept = 0x100, back = 0x200;
constexpr uint16_t previous_tab = 0x40, next_tab = 0x20;      // L and R
PPCFunc title_original, title_options_original, camp_original, options_original;
PPCFunc movie_original, camera_original, battle_camera_original, si_response_original, field_eye_original;

// The field camera's task (eye) turns the view around the player by a fixed step for every frame the
// camera stick is held: 0x111 of a 65536-unit circle, 1.5 degrees, or half that in the game's slow
// case. A faster camera speed makes the rest of the turn here, before the task runs: the eye is moved
// round the player and the task's own heading with it, so the task's following, wall and floor checks
// start from a camera that is simply further round. The conditions are the task's own.
void turn_field_camera(int percent) {
    constexpr uint32_t eye = 0x803E7658, player = 0x803E75A0, pad = 0x80478580;
    if (ld32(0x804A2070)) return;                                   // the task is switched off
    const int state = static_cast<int8_t>(ld8(player));
    if (state != 0 && state != 1) return;                           // the player is not walking the field
    if (static_cast<int16_t>(ld16(pad + 0xC)) <= 4) return;         // the camera stick is at rest
    const int heading = static_cast<int16_t>(ld16(pad + 0xE));
    const int way = heading >= 0x2000 && heading <= 0x6000 ? -1 : heading <= -0x2000 && heading >= -0x6000 ? 1 : 0;
    if (!way) return;
    const int step = static_cast<int16_t>(ld16(pad + 8)) ? 0x88 : 0x111;
    const int extra = way * step * (percent - 100) / 100;
    const float px = as_f32(ld32(player + 0x10)), pz = as_f32(ld32(player + 0x18));
    const float dx = px - as_f32(ld32(eye + 0x10)), dz = pz - as_f32(ld32(eye + 0x18));
    const float distance = std::sqrt(dx * dx + dz * dz);
    if (!(distance > 0.f) || !std::isfinite(distance)) return;
    const float angle = std::atan2(dx, dz) + static_cast<float>(extra) * (6.2831853f / 65536.f);
    st32(eye + 0x10, as_u32(px - distance * std::sin(angle)));
    st32(eye + 0x18, as_u32(pz - distance * std::cos(angle)));
    st16(eye + 0x2A, static_cast<uint16_t>(ld16(eye + 0x2A) + extra));
}
PPCFunc mode_question_original, archive_sync, end_task;
GraphicsMenu menu, published;
// The same page over a paused game, from F1 or the pause box. The window's thread owns it.
GraphicsMenu host_menu;
bool host_shown = false, host_applied = false;
std::mutex publish_mutex;
uint32_t owner = 0;
bool visited = false;
uint16_t pressed, repeating;
bool applied = false;

struct MuteMenuInput {
    uint16_t edge = ld16(menu_pad + 2), repeat = ld16(menu_pad + 4);
    bool mute;
    explicit MuteMenuInput(bool active) : mute(active) {
        if (mute) { st16(menu_pad + 2, 0); st16(menu_pad + 4, 0); }
    }
    ~MuteMenuInput() {
        if (mute) { st16(menu_pad + 2, edge); st16(menu_pad + 4, repeat); }
    }
};

template<size_t N> int cycle(int value, const std::array<int, N>& choices, int step) {
    constexpr int count = static_cast<int>(N);
    auto found = std::find(choices.begin(), choices.end(), value);
    int index = found == choices.end() ? 0 : static_cast<int>(found - choices.begin());
    return choices[(index + step + count) % count];
}

// False when Back leaves the page.
bool edit_page(GraphicsMenu& menu, bool& applied, uint16_t pressed, uint16_t repeating) {
    const auto status = video_graphics_status();
    menu.result = applied ? status.result : GraphicsResult::Ready;
    if (applied && status.result == GraphicsResult::LowerSamples) menu.draft.samples = status.active.samples;
    const auto rows = graphics_tab_rows(menu);
    const int count = static_cast<int>(rows.size());
    const GraphicsRow row = rows[menu.row];
    const bool opens = row == GraphicsRow::Controls || row == GraphicsRow::Cheats;   // rows that open a page
    if (pressed & back) {
        if (!menu.cheats) return false;
        // Back from the Cheats page to its row on Gameplay
        menu.cheats = false;
        const auto gameplay = graphics_tab_rows(menu);
        menu.row = static_cast<int>(std::find(gameplay.begin(), gameplay.end(), GraphicsRow::Cheats) - gameplay.begin());
    } else if (pressed & (previous_tab | next_tab)) {
        const int tabs = graphics_tab_count(menu);
        menu.cheats = false;
        menu.tab = (menu.tab + tabs + ((pressed & next_tab) ? 1 : -1)) % tabs;
        menu.row = 0;
    } else if (repeating & (up | down)) {
        menu.row = (menu.row + count + ((repeating & up) ? -1 : 1)) % count;
    } else if ((repeating & (left | right)) && !opens) {
        int step = (repeating & right) ? 1 : -1;
        auto& draft = menu.draft;
        switch (row) {
        case GraphicsRow::Resolution:
            draft.height = cycle(draft.height, std::array{0, 480, 720, 1080, 1440, 2160}, step);
            draft.supersampling = 0;
            break;
        case GraphicsRow::Msaa:
            do { draft.samples = cycle(draft.samples, msaa_levels, step); }
            while (!(status.sample_mask & (1u << draft.samples)));
            break;
        case GraphicsRow::Rate: draft.rate = cycle(draft.rate, std::array{0, 60, 120, 144, -1, -2}, step); break;
        case GraphicsRow::Aspect: {
            // 4:3, 16:9, then Ultrawide: the window's own shape, up to 32:9
            const int shape = cycle(!draft.widescreen ? 0 : draft.ultrawide ? 2 : 1, std::array{0, 1, 2}, step);
            draft.widescreen = shape > 0;
            draft.ultrawide = shape == 2;
            break;
        }
        case GraphicsRow::VSync: draft.vsync = !draft.vsync; break;
        case GraphicsRow::ShowFps: draft.show_fps = !draft.show_fps; break;
        case GraphicsRow::Anisotropy:
            do { draft.anisotropy = cycle(draft.anisotropy, anisotropy_levels, step); }
            while (draft.anisotropy > status.max_anisotropy);
            break;
        case GraphicsRow::Scale: draft.supersampling = cycle(draft.supersampling, render_percentages, step); break;
        case GraphicsRow::Filter: draft.linear_downsample = !draft.linear_downsample; break;
        case GraphicsRow::FrameTimes: draft.show_frame_times = !draft.show_frame_times; break;
        case GraphicsRow::Hdr: draft.hdr = !draft.hdr; break;
        case GraphicsRow::PaperWhite: draft.paper_white = cycle(draft.paper_white, paper_white_levels, step); break;
        case GraphicsRow::Peak: draft.peak_nits = cycle(draft.peak_nits, peak_levels, step); break;
        case GraphicsRow::Difficulty: draft.difficulty = cycle(draft.difficulty, std::array{0, 1, 2}, step); break;
        case GraphicsRow::CameraSpeed: draft.camera_speed = cycle(draft.camera_speed, camera_speeds, step); break;
        case GraphicsRow::Prompts:      // Auto, Original, PlayStation, Xbox, Switch, Keyboard
            menu.keys.style = cycle(menu.keys.style, std::array{0, 4, 2, 3, 5, 1}, step);
            break;
        case GraphicsRow::DeadZone: menu.keys.dead_zone = cycle(menu.keys.dead_zone, dead_zone_levels, step); break;
        case GraphicsRow::InvertCamera: menu.keys.invert = !menu.keys.invert; break;
        case GraphicsRow::WindowMode: draft.fullscreen = !draft.fullscreen; break;
        case GraphicsRow::Language: draft.language = cycle(draft.language, std::array{0, 1, 2}, step); break;
        case GraphicsRow::Controls: case GraphicsRow::Cheats: break;
        case GraphicsRow::ExpRate: draft.exp_rate = cycle(draft.exp_rate, reward_rates, step); break;
        case GraphicsRow::ZennyRate: draft.zenny_rate = cycle(draft.zenny_rate, reward_rates, step); break;
        case GraphicsRow::FmeRate: draft.fme_rate = cycle(draft.fme_rate, reward_rates, step); break;
        case GraphicsRow::DropRate: draft.drop_rate = cycle(draft.drop_rate, reward_rates, step); break;
        }
        applied = false;
        menu.result = GraphicsResult::Ready;
    } else if ((pressed & accept) && row == GraphicsRow::Controls) {
        video_edit_controls();
        menu.keys = video_key_preferences();    // the editor sets the same three
    } else if ((pressed & accept) && row == GraphicsRow::Cheats) {
        menu.cheats = true;
        menu.row = 0;
    } else if ((pressed & accept) && status.result != GraphicsResult::Applying) {
        video_apply_graphics(menu.draft);
        if (menu.host && menu.draft.difficulty != campaign_difficulty()) choose_campaign_difficulty(menu.draft.difficulty);
        if (menu.host) video_set_key_preferences(menu.keys);
        applied = true;
        menu.result = GraphicsResult::Applying;
    }
    return true;
}

void trace_page(const char* name, const GraphicsMenu& menu) {
    if (std::getenv("WIIKIT_GRAPHICS_TRACE"))
        rt_log("%s: page=%d language=%d row=%d height=%d samples=%d rate=%d result=%d wide=%d vsync=%d fps=%d tab=%d cheats=%d "
               "difficulty=%d prompts=%d dead_zone=%d invert=%d fullscreen=%d console_language=%d",
               name, int(menu.page), menu.language, menu.row, menu.draft.height, menu.draft.samples, menu.draft.rate, int(menu.result),
               menu.draft.widescreen, menu.draft.vsync, menu.draft.show_fps, menu.tab, menu.cheats, menu.draft.difficulty,
               menu.keys.style, menu.keys.dead_zone, menu.keys.invert, menu.draft.fullscreen, menu.draft.language);
}

bool open_host_page() {
    const auto status = video_graphics_status();
    {
        std::lock_guard lock(publish_mutex);
        if (published.page == GraphicsPage::Graphics) return false;      // on screen already, from the game's Options
    }
    host_menu = {};
    host_menu.page = GraphicsPage::Graphics;
    host_menu.language = std::min(ld32(menu_language), 2u);
    host_menu.draft = status.active;
    host_menu.host = true;
    host_menu.draft.difficulty = campaign_difficulty();
    host_menu.keys = video_key_preferences();
    host_applied = false;
    host_shown = true;
    trace_page("settings-page", host_menu);
    return true;
}

bool host_page_input(uint16_t pressed, uint16_t repeating) {
    static constexpr uint16_t map[][2] = {{SETTINGS_UP, up}, {SETTINGS_DOWN, down}, {SETTINGS_LEFT, left},
                                          {SETTINGS_RIGHT, right}, {SETTINGS_ACCEPT, accept}, {SETTINGS_BACK, back},
                                          {SETTINGS_PREVIOUS, previous_tab}, {SETTINGS_NEXT, next_tab}};
    uint16_t new_presses = 0, repeats = 0;
    for (const auto& m : map) {
        if (pressed & m[0]) new_presses |= m[1];
        if (repeating & m[0]) repeats |= m[1];
    }
    const auto before = host_menu;
    if (host_shown && !edit_page(host_menu, host_applied, new_presses, repeats)) {
        host_shown = false;
        host_menu.page = GraphicsPage::Hidden;
    }
    if (!(host_menu == before)) trace_page("settings-page", host_menu);
    return host_shown;
}

void options(PPCContext& c) {
    const uint32_t task = c.r[3], work = task + 0x18;
    const auto interactive = [&] {
        return ld8(work + 1) == 0 && ld8(work + 7) == 1 && ld8(work + 0x37) == 0;
    };
    visited = true;
    owner = task;
    bool intercept = false;
    if (interactive()) {
        uint8_t stock_row = ld8(work + 0x17b); // volume has two selectable rows, last stock index is 6
        if (menu.page == GraphicsPage::Graphics) {
            if (!edit_page(menu, applied, pressed, repeating)) menu.page = GraphicsPage::Selected;
        } else if (menu.page == GraphicsPage::Selected) {
            if (repeating & (up | down)) {
                st8(work + 0x17b, (repeating & up) ? 6 : 0);
                menu.page = GraphicsPage::Options;
            } else if (pressed & accept) {
                menu.page = GraphicsPage::Graphics;
                menu.row = menu.tab = 0;
                menu.cheats = false;
                menu.draft = video_graphics_status().active;
                menu.result = GraphicsResult::Ready;
                applied = false;
            }
        } else if ((stock_row == 6 && (repeating & down)) || (stock_row == 0 && (repeating & up))) {
            menu.page = GraphicsPage::Selected;
            intercept = true;
        }
    }
    MuteMenuInput mute(intercept);
    options_original(c);
    if (!interactive()) menu.page = GraphicsPage::Hidden;
    else if (menu.page == GraphicsPage::Hidden) menu.page = GraphicsPage::Options;
    menu.language = std::min(ld32(menu_language), 2u);
}

void publish_menu() {
    std::lock_guard lock(publish_mutex);
    if (menu == published) return;
    published = menu;
    trace_page("graphics-menu", menu);
}

bool handle_new_game_input(uint32_t task) {
    // GXRP08 title state 3 accepts A on row 0 to start a campaign.
    const bool open = menu.page == GraphicsPage::NewGameDifficulty;
    if (ld8(task + 0x18) != 3 || ld16(task + 0x28) != 0) {
        if (open) {
            menu.page = GraphicsPage::Hidden;
            publish_menu();
        }
        return false;
    }
    const auto edge = ld16(menu_pad + 2);
    const auto direction = ld16(menu_pad + 4) & (up | down);
    bool consume = true;
    if (!open) {
        // The title handles navigation before confirmation on the same tick.
        if (direction || !(edge & accept)) return false;
        menu.page = GraphicsPage::NewGameDifficulty;
        menu.row = campaign_difficulty();
        menu.language = std::min(ld32(menu_language), 2u);
    } else if (edge & back) {
        menu.page = GraphicsPage::Hidden;
    } else if (direction) {
        menu.row = cycle(menu.row, std::array{0, 1, 2}, (direction & up) ? -1 : 1);
    } else if (edge & accept) {
        choose_new_game_difficulty(menu.row);
        menu.page = GraphicsPage::Hidden;
        consume = false; // Let this fresh A press run the original New Game transition.
    }
    st32(task + 0x20, 0); // Keep the title's idle demo timer paused while choosing.
    publish_menu();
    return consume;
}

// GXRP08 revision 0. With the 60 Hz preference in SRAM the boot task asks
// "Would you like to display in 60Hz mode?", Yes selected. The port has
// answered already: wait for the question's text archive as the original
// does, run its own Yes step, then end the task as its last step does. The
// screen stays as a boot without the question leaves it.
void mode_question(PPCContext& c) {
    const uint32_t task = c.r[3];
    c.r[3] = 0;
    archive_sync(c);
    const bool loading = c.r[3] != 0;
    c.r[3] = task;
    if (loading) return;
    st16(task + 0x28, 0);                // the cursor: Yes
    st8(task + 0x18, 2);                 // the step that applies the answer
    mode_question_original(c);
    st32(ld32(task + 0xc) + 0x10, 1);    // the boot task goes on
    c.r[3] = task;
    end_task(c);
}

void parent(PPCContext& c, PPCFunc original) {
    const uint32_t task = c.r[3];
    pressed = ld16(menu_pad + 2); repeating = ld16(menu_pad + 4);
    visited = false;
    bool capture = owner == task && (menu.page == GraphicsPage::Graphics ||
                                     (menu.page == GraphicsPage::Selected && !(pressed & back)));
    MuteMenuInput mute(capture);
    original(c);
    if (owner != task) return;
    if (!visited) { owner = 0; menu.page = GraphicsPage::Hidden; }
    publish_menu();
}
}

GraphicsMenu graphics_menu_snapshot() {
    if (host_shown) return host_menu;        // the window's thread asks, and owns both
    std::lock_guard lock(publish_mutex);
    return published;
}

void install_graphics_menu() {
    if (!video_enabled() || std::memcmp(host(0x80000000), "GXRP08", 6)) return;
    title_original = ppc_hook("title__FP7task_st", [](PPCContext& c) {
        MuteMenuInput mute(handle_new_game_input(c.r[3]));
        title_original(c);
    });
    title_options_original = ppc_hook("config_option__FP7task_st", [](PPCContext& c){ parent(c, title_options_original); });
    camp_original = ppc_hook("cockpit__FP7task_st", [](PPCContext& c){ parent(c, camp_original); });
    options_original = ppc_hook("subwin_config_menu__FP7task_st", options);
    movie_original = ppc_hook("draw_movie__FP6cmd_st", [](PPCContext& c) {
        gx_break_frame_history();
        movie_original(c);
    });
    camera_original = ppc_hook("set_camera__FP6MATRIXf", [](PPCContext& c) {
        // GXRP08 field work. walltrg's lis/addi addresses the stage and room here.
        static uint64_t previous_room = UINT64_MAX;
        const uint64_t room = (uint64_t(ld32(0x804a2074)) << 32) | ld32(0x804a207c);
        if (room != previous_room) {
            gx_break_frame_history();
            previous_room = room;
        }
        camera_original(c);
    });
    field_eye_original = ppc_hook("eye__FP7task_st", [](PPCContext& c) {
        if (const int speed = video_graphics_status().active.camera_speed; speed > 100) turn_field_camera(speed);
        field_eye_original(c);
        static const bool trace = std::getenv("WIIKIT_GRAPHICS_TRACE");
        static int frames = 0;
        if (trace && ++frames % 30 == 0) rt_log("field-camera: heading=%d", static_cast<int16_t>(ld16(0x803E7658 + 0x2A)));
    });
    battle_camera_original = ppc_hook("b_camera_reset__Fv", [](PPCContext& c) {
        gx_break_frame_history();
        battle_camera_original(c);
    });
    si_response_original = ppc_hook("SIGetResponse", [](PPCContext& c) {
        // The retail main loop reads PAD once after VIWaitForRetrace. Anchor
        // that read to its field even if enhanced rendering delayed the host.
        // The SDK still checks status, origin, calibration and connection.
        uint32_t words[2], destination = c.r[4];
        const bool field_reply = c.lr == 0x801e23d4 && video_async_draw_done() && hw_vi_pad_response(c.r[3], words);
        si_response_original(c);
        if (field_reply && c.r[3]) {
            st32(destination, words[0]);
            st32(destination + 4, words[1]);
        }
    });
    video_install_graphics("Mega Man X Command Mission", paint_graphics_menu, game_prompt_atlas);
    video_install_settings_page({open_host_page, host_page_input});
    // 60 Hz unless graphics.cfg holds "sixty_hz 0", the 50 Hz fallback, kept for developers and tests (not a setting).
    if (video_graphics_status().active.sixty_hz) {
        // Generated code from before this hook asks the retail question.
        hw_set_eurgb60(true);
        const uint32_t sync = ppc_symbol("arc_sync__Fi"), end = ppc_symbol("kill_task__FP7task_st");
        archive_sync = sync ? ppc_lookup(sync) : nullptr;
        end_task = end ? ppc_lookup(end) : nullptr;
        if (archive_sync && end_task) mode_question_original = ppc_hook("eurgb60_check__FP7task_st", mode_question);
    }
}
