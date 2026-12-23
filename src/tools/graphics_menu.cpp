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
// The quick menu over a paused game. The window's thread owns it.
GraphicsMenu host_menu;
bool host_shown = false;
std::mutex publish_mutex;
uint32_t owner = 0;
bool visited = false;
uint16_t pressed, repeating;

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

// The quick menu over the paused game (recomp-launcher's docs/IN_GAME_MENU.md). A change takes effect at once and is
// saved where the launchers read it.
using enum GraphicsRow;
bool first_open = true;
float pointer_x = -1, pointer_y = -1;   // where the pointer last moved to, on the page

void apply_changes(GraphicsMenu& m, const GraphicsMenu& before) {
    if (!(m.draft == before.draft)) {
        video_apply_graphics(m.draft);
        if (m.draft.difficulty != campaign_difficulty()) choose_campaign_difficulty(m.draft.difficulty);
        if (m.draft.language != before.draft.language) video_show_message({MessageKind::Language, m.draft.language});
    }
    if (!(m.keys == before.keys)) video_set_key_preferences(m.keys);
}
void refresh_bindings(GraphicsMenu& m) {
    const bool controller = m.sub == MenuPage::Controller;
    m.bindings = video_bindings(controller);
    for (int i = 0; i < controls::Count; ++i) m.defaults[i] = video_default_bindings(controller, i);
}
// The selected row stays on screen.
void keep_visible(GraphicsMenu& m) {
    const int count = graphics_page_rows(m);
    m.row = std::clamp(m.row, 0, std::max(0, count - 1));
    if (m.row < m.scroll) m.scroll = m.row;
    if (m.row >= m.scroll + menu_visible_rows) m.scroll = m.row - menu_visible_rows + 1;
    m.scroll = std::clamp(m.scroll, 0, std::max(0, count - menu_visible_rows));
}
void open_page(GraphicsMenu& m, MenuPage page) {
    m.sub = page;
    m.row = m.scroll = 0;
    m.command = -1;
    if (page == MenuPage::Keyboard || page == MenuPage::Controller) refresh_bindings(m);
}
// Back from a page, to its row on the tab
void leave_page(GraphicsMenu& m) {
    const GraphicsRow from = m.sub == MenuPage::Cheats ? Cheats : m.sub == MenuPage::Keyboard ? KeyboardKeys : ControllerButtons;
    m.sub = MenuPage::Tabs;
    m.listening = false;
    const auto rows = graphics_tab_rows(m);
    m.row = static_cast<int>(std::find(rows.begin(), rows.end(), from) - rows.begin());
    m.scroll = 0;
    keep_visible(m);
}
void change_tab(GraphicsMenu& m, int tab) {
    const int count = graphics_tab_count(m);
    m.sub = MenuPage::Tabs;
    m.listening = false;
    m.tab = (tab % count + count) % count;
    m.row = m.scroll = 0;
    m.command = -1;
    m.asked = -1;
}
// A value row one choice on: Left and Right stop at the first and last choice, OK goes round to the first.
void step(GraphicsMenu& m, GraphicsRow r, int direction, bool round) {
    const auto choices = graphics_row_choices(r, video_graphics_status());
    if (choices.empty()) return;
    const int count = static_cast<int>(choices.size());
    const auto at = std::find(choices.begin(), choices.end(), graphics_row_value(m, r));
    int index = at == choices.end() ? 0 : static_cast<int>(at - choices.begin()) + direction;
    index = round ? (index + count) % count : std::clamp(index, 0, count - 1);
    graphics_set_row_value(m, r, choices[index]);
}
// Every option to its default, the cheats off too. The 50 Hz fallback is for developers and tests, not an option.
void reset_all(GraphicsMenu& m) {
    GraphicsSettings fresh;
    fresh.sixty_hz = m.draft.sixty_hz;
    m.draft = fresh;
    m.keys = KeyPreferences{};
}
// The keys the program keeps, which a keys page does not bind: -1 free, 0 the quick menu, 1 fullscreen, 2 the program's own
// (F2 to F12, kept for the standard's keys).
int kept_by(const std::string& name, bool controller) {
    if (controller) return name == "Guide" ? 0 : -1;
    if (name == "Escape" || name == "F1") return 0;
    if (name == "F11") return 1;
    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'F' &&
        std::all_of(name.begin() + 1, name.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        const int n = std::atoi(name.c_str() + 1);
        if (n >= 2 && n <= 12) return 2;
    }
    return -1;
}

void trace_page(const char* name, const GraphicsMenu& menu) {
    if (std::getenv("WIIKIT_GRAPHICS_TRACE"))
        rt_log("%s: page=%d language=%d row=%d height=%d samples=%d rate=%d result=%d wide=%d vsync=%d fps=%d tab=%d sub=%d "
               "command=%d asked=%d listening=%d scroll=%d difficulty=%d prompts=%d dead_zone=%d invert=%d fullscreen=%d "
               "console_language=%d exp=%d",
               name, int(menu.page), menu.language, menu.row, menu.draft.height, menu.draft.samples, menu.draft.rate, int(menu.result),
               menu.draft.widescreen, menu.draft.vsync, menu.draft.show_fps, menu.tab, int(menu.sub), menu.command, menu.asked,
               menu.listening, menu.scroll, menu.draft.difficulty, menu.keys.style, menu.keys.dead_zone, menu.keys.invert,
               menu.draft.fullscreen, menu.draft.language, menu.draft.exp_rate);
}

// False when the menu closes.
bool quick_menu_input(GraphicsMenu& m, const SettingsInput& in) {
    const auto close = [](const char* why) {
        if (std::getenv("WIIKIT_GRAPHICS_TRACE")) rt_log("settings-page: closed by %s", why);
        return false;
    };
    const auto status = video_graphics_status();
    if (status.result != m.result) {           // what a change came to
        if (status.result == GraphicsResult::LowerSamples) m.draft.samples = status.active.samples;
        m.result = status.result;
    }
    m.draft.fullscreen = status.active.fullscreen;   // F11 and Alt+Enter switch it too
    const auto before = m;
    const bool keys_page = m.sub == MenuPage::Keyboard || m.sub == MenuPage::Controller;
    const bool controller = m.sub == MenuPage::Controller;
    if (m.listening) {
        // The next key or button is bound; Esc cancels. A key the program keeps is refused with a message.
        const std::string& name = controller ? in.pad : in.key;
        if (in.key == "Escape") {
            m.listening = false;
        } else if (!name.empty()) {
            if (const int kept = kept_by(name, controller); kept >= 0) {
                video_show_message({MessageKind::KeyKept, kept, name, true});
                if (controller) m.listening = false;      // Guide, the controller's own way out
            } else {
                const bool saved = video_bind(controller, m.row, name);
                refresh_bindings(m);
                m.listening = false;
                if (saved) video_show_message({MessageKind::Bound, (controller ? 100 : 0) + m.row, m.bindings[m.row]});
                else video_show_message({MessageKind::KeysFailed, 0, {}, true});
            }
        }
        if (!(m == before)) trace_page("settings-page", m);
        return true;
    }
    if (in.pressed & SETTINGS_CLOSE) return close("Esc, F1 or the controller");
    uint16_t pressed = in.pressed, repeating = in.repeating;
    const auto rows = graphics_tab_rows(m);
    const int count = graphics_page_rows(m);
    // The pointer: hovering selects, a click is OK, a right-click is Back, the wheel moves through the rows or the tabs.
    if (in.x >= 0) { pointer_x = in.x; pointer_y = in.y; }
    const auto hit = graphics_menu_hit(m, pointer_x, pointer_y);
    if (in.x >= 0 || in.click) {
        if (hit.kind == MenuHit::Command && m.command != hit.index) {
            m.command = hit.index;
            m.asked = -1;
        } else if (hit.kind == MenuHit::Row && (m.command >= 0 || m.row != hit.index)) {
            m.command = -1;
            m.row = hit.index;
            m.asked = -1;
        }
        if (in.click && hit.kind == MenuHit::Tab) change_tab(m, hit.index);
        else if (in.click && hit.kind != MenuHit::None) pressed |= SETTINGS_ACCEPT;
    }
    if (in.wheel && hit.kind == MenuHit::Tab) change_tab(m, m.tab + (in.wheel > 0 ? 1 : -1));
    else if (in.wheel) repeating |= in.wheel > 0 ? SETTINGS_DOWN : SETTINGS_UP;
    if (in.right_click) pressed |= SETTINGS_BACK;
    if (pressed & SETTINGS_BACK) {
        if (m.asked >= 0) m.asked = -1;
        else if (m.sub != MenuPage::Tabs) leave_page(m);
        else return close(in.right_click ? "right-click" : "Back");
    } else if (pressed & (SETTINGS_PREVIOUS | SETTINGS_NEXT)) {
        change_tab(m, m.tab + ((pressed & SETTINGS_NEXT) ? 1 : -1));
    } else if (repeating & (SETTINGS_UP | SETTINGS_DOWN)) {
        m.asked = -1;
        const bool up = repeating & SETTINGS_UP;
        if (m.command >= 0) {
            if (!up && count > 0) m.command = -1;
        } else if (up) {
            if (m.row == 0) m.command = Resume;
            else --m.row;
        } else if (m.row + 1 < count) {
            ++m.row;
        }
        keep_visible(m);
    } else if (repeating & (SETTINGS_LEFT | SETTINGS_RIGHT)) {
        const int direction = (repeating & SETTINGS_RIGHT) ? 1 : -1;
        if (m.command >= 0) {
            m.asked = -1;
            m.command = std::clamp(m.command + direction, 0, CommandCount - 1);
        } else if (!keys_page && m.row < static_cast<int>(rows.size())) {
            m.asked = -1;
            step(m, rows[m.row], direction, false);
        }
    } else if (pressed & SETTINGS_ACCEPT) {
        if (m.command == Resume) return close(in.click ? "a click on Resume" : "Resume");
        if (m.command == QuitGame) {
            if (m.asked == QuitGame) video_quit();
            else m.asked = QuitGame;
        } else if (keys_page) {
            m.listening = true;
        } else if (m.row < static_cast<int>(rows.size())) {
            const GraphicsRow r = rows[m.row];
            if (r == Cheats) open_page(m, MenuPage::Cheats);
            else if (r == KeyboardKeys) open_page(m, MenuPage::Keyboard);
            else if (r == ControllerButtons) open_page(m, MenuPage::Controller);
            else if (r == ResetAll) {
                if (m.asked == 100 + m.row) { reset_all(m); m.asked = -1; }
                else m.asked = 100 + m.row;
            } else step(m, r, 1, true);
        }
    } else if (pressed & SETTINGS_DEFAULT) {
        if (keys_page && m.command < 0) {
            if (!video_default_binding(controller, m.row)) video_show_message({MessageKind::KeysFailed, 0, {}, true});
            refresh_bindings(m);
        } else if (m.command < 0 && m.row < static_cast<int>(rows.size()) && !graphics_row_opens(rows[m.row]) && rows[m.row] != ResetAll) {
            graphics_set_row_value(m, rows[m.row], graphics_row_default(rows[m.row]));
        }
    }
    apply_changes(m, before);
    if (!(m == before)) trace_page("settings-page", m);
    return true;
}

bool open_host_page() {
    const auto status = video_graphics_status();
    if (first_open) { host_menu = {}; host_menu.command = Resume; first_open = false; }
    host_menu.page = GraphicsPage::Graphics;
    host_menu.language = std::min(ld32(menu_language), 2u);
    host_menu.draft = status.active;
    host_menu.draft.difficulty = campaign_difficulty();
    host_menu.keys = video_key_preferences();
    host_menu.result = status.result;
    host_menu.listening = false;
    host_menu.asked = -1;
    if (host_menu.sub == MenuPage::Keyboard || host_menu.sub == MenuPage::Controller) refresh_bindings(host_menu);
    keep_visible(host_menu);
    host_shown = true;
    trace_page("settings-page", host_menu);
    return true;
}

bool host_page_input(const SettingsInput& input) {
    if (!host_shown) return false;
    if (!quick_menu_input(host_menu, input)) {
        host_shown = false;
        host_menu.page = GraphicsPage::Hidden;
        trace_page("settings-page", host_menu);
    }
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
        if (menu.page == GraphicsPage::Selected) {
            if (repeating & (up | down)) {
                st8(work + 0x17b, (repeating & up) ? 6 : 0);
                menu.page = GraphicsPage::Options;
            } else if (pressed & accept) {
                video_open_quick_menu();      // the row opens the quick menu, as F1 does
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
    bool capture = owner == task && menu.page == GraphicsPage::Selected && !(pressed & back);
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
    auto menu = published;
    if (menu.page == GraphicsPage::Hidden) menu.language = std::min(ld32(menu_language), 2u);   // for a message over the game
    return menu;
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
