#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include "control_bindings.h"
#include "control_dialog.h"
#include "default_keys.h"
#include "graphics_settings.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace controls {
namespace {
namespace fs = std::filesystem;
std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring value(n, L' ');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), value.data(), n);
    return value;
}
HWND native(SDL_Window* window) {
    return window ? static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                             SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))
                  : nullptr;
}
std::string read_file(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (!fs::exists(path)) return DEFAULT_KEYS;
        throw std::runtime_error("Could not read the controls file.");
    }
    return std::string(std::istreambuf_iterator<char>(file), {});
}
void save_file(const fs::path& path, const std::string& original, const std::string& text) {
    if (text == original) return;
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    auto lock_path = path;
    lock_path += L".lock";
    HANDLE lock = CreateFileW(lock_path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                              FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot save controls in this folder. Check write access and try again.");
    auto temp = path;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    try {
        if (read_file(path) != original)
            throw std::runtime_error("Another window changed these bindings. Reopen Controls to load them.");
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        stream << text;
        stream.close();
        if (!stream) throw std::runtime_error("Windows could not write the controls file.");
        for (int attempt = 1; !MoveFileExW(temp.c_str(), path.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); ++attempt) {
            const auto error = GetLastError();
            if (attempt == 6 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED))
                throw std::runtime_error("Windows could not replace the controls file.");
            Sleep(20);
        }
    } catch (...) {
        DeleteFileW(temp.c_str());
        CloseHandle(lock);
        throw;
    }
    CloseHandle(lock);
}
const char* const mouse_names[] = {"Mouse Left", "Mouse Middle", "Mouse Right", "Mouse X1", "Mouse X2"};
bool available_key(SDL_Scancode s) {
    // Esc and F1 to F12 are kept for the quick menu, fullscreen and the program (IN_GAME_MENU.md)
    return s != SDL_SCANCODE_UNKNOWN && s != SDL_SCANCODE_ESCAPE && !(s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F12);
}
std::string key_label(const std::string& name) {
    if (name.starts_with("Scancode ")) {
        const char* label = SDL_GetScancodeName(scancode(name));
        if (*label) return label;
    }
    return name;
}
struct Capture {
    SDL_Window* window;
    Device device;
    std::string result;
    bool done = false;
};
bool SDLCALL capture_event(void* userdata, SDL_Event* event) {
    auto& c = *static_cast<Capture*>(userdata);
    if (SDL_GetWindowFromEvent(event) != c.window) return true;
    if (!c.done && event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) c.done = true;
    if (!c.done && event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat) {
        const auto s = event->key.scancode;
        if (s == SDL_SCANCODE_ESCAPE)
            c.done = true;
        else if (c.device == Device::Keyboard && available_key(s) &&
                 !((s == SDL_SCANCODE_RETURN || s == SDL_SCANCODE_KP_ENTER) && (event->key.mod & SDL_KMOD_ALT))) {
            c.result = key_name(s);
            c.done = true;
        }
    }
    if (!c.done && c.device == Device::Keyboard && event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        const int b = event->button.button;
        if (b >= 1 && b <= 5) {
            c.result = mouse_names[b - 1];
            c.done = true;
        }
    }
    return false; // The game's own window and hotplug events stay queued.
}

struct ListeningPad {
    SDL_Gamepad* pad;
    std::vector<bool> released;
};
std::string listen(HWND owner, Device device, Action action) {
    const std::string title = "Bind " + std::string(actions[action].name);
    SDL_Window* window = SDL_CreateWindow(title.c_str(), 440, 90, SDL_WINDOW_HIDDEN);
    if (!window) throw std::runtime_error(SDL_GetError());
    HWND h = native(window);
    SetWindowLongPtrW(h, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    RECT rect;
    GetWindowRect(owner, &rect);
    SDL_SetWindowPosition(window, (rect.left + rect.right - 440) / 2, (rect.top + rect.bottom - 90) / 2);
    EnableWindow(owner, FALSE);
    SDL_ShowWindow(window);
    SDL_RaiseWindow(window);
    SetActiveWindow(h);
    SetFocus(h);
    auto surface = SDL_GetWindowSurface(window);
    auto renderer = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    Capture c{window, device, {}};
    std::vector<ListeningPad> pads;
    bool focused_before = false;
    Uint64 next_scan = 0;
    do {
        SDL_PumpEvents();
        SDL_FilterEvents(capture_event, &c);
        bool focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
        if (device == Device::Gamepad && !c.done) {
            if (SDL_GetTicks() >= next_scan) {
                next_scan = SDL_GetTicks() + 200;
                std::erase_if(pads, [](auto& p) {
                    if (SDL_GamepadConnected(p.pad)) return false;
                    SDL_CloseGamepad(p.pad);
                    return true;
                });
                int count = 0;
                SDL_JoystickID* ids = SDL_GetGamepads(&count);
                for (int i = 0; i < count; ++i) {
                    if (std::any_of(pads.begin(), pads.end(),
                                    [&](const auto& p) { return SDL_GetGamepadID(p.pad) == ids[i]; }))
                        continue;
                    if (auto pad = SDL_OpenGamepad(ids[i]))
                        pads.push_back({pad, std::vector<bool>(pad_inputs.size(), false)});
                }
                SDL_free(ids);
            }
            for (auto& p : pads) {
                for (size_t i = 0; i < pad_inputs.size() && !c.done; ++i) {
                    auto& input = pad_inputs[i];
                    const float value = input.axis == SDL_GAMEPAD_AXIS_INVALID
                                            ? float(SDL_GetGamepadButton(p.pad, input.button))
                                            : input.sign * SDL_GetGamepadAxis(p.pad, input.axis) / 32767.f;
                    if (!focused || !focused_before) p.released[i] = false;
                    if (value < .30f) p.released[i] = true;
                    if (focused && focused_before && p.released[i] && value > .65f) {
                        c.result = input.name;
                        c.done = true;
                    }
                }
            }
        }
        focused_before = focused;
        if (renderer) {
            SDL_SetRenderDrawColor(renderer, 30, 34, 42, 255);
            SDL_RenderClear(renderer);
            SDL_SetRenderDrawColor(renderer, 245, 245, 245, 255);
            SDL_SetRenderScale(renderer, 1.3f, 1.3f);
            SDL_RenderDebugText(renderer, 12, 17,
                                device == Device::Keyboard ? "Press a key or click a mouse button."
                                : pads.empty()             ? "Connect a controller to bind an input."
                                                           : "Press a button or move a stick.");
            SDL_RenderDebugText(renderer, 12, 40, "Esc to cancel");
            SDL_FlushRenderer(renderer);
            SDL_UpdateWindowSurface(window);
        }
        if (!c.done) SDL_Delay(12);
    } while (!c.done);
    for (auto& p : pads)
        SDL_CloseGamepad(p.pad);
    if (renderer) SDL_DestroyRenderer(renderer);
    EnableWindow(owner, TRUE);
    SDL_DestroyWindow(window);
    SetActiveWindow(owner);
    return c.result;
}

struct Editor {
    fs::path path;
    std::string original;
    Document draft;
    HWND h = nullptr, list = nullptr, choices = nullptr;
    Device device = Device::Keyboard;
    Names options;
    bool saved = false;

    void status(const std::string& s) { SetDlgItemTextW(h, IDC_CONTROLS_STATUS, wide(s).c_str()); }
    Action selected() const {
        int row = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        return row >= 0 && row < Count ? Action(row) : Count;
    }
    std::string binding_label(Action a) const {
        auto values = draft.get(device, a);
        for (auto& value : values) {
            if (device == Device::Gamepad && value == "Default") {
                value = draft.labeled_faces() && a <= Y ? std::string("Button label ") + actions[a].name
                                                        : actions[a].pad_default;
            } else if (device == Device::Keyboard)
                value = key_label(value);
        }
        return values.empty() ? "Unbound" : join(values);
    }
    void refresh_rows() {
        for (int row = 0; row < Count; ++row) {
            auto value = wide(binding_label(Action(row)));
            ListView_SetItemText(list, row, 1, value.data());
        }
    }
    void select_device(Device value) {
        device = value;
        CheckRadioButton(h, IDC_KEYBOARD, IDC_GAMEPAD, device == Device::Keyboard ? IDC_KEYBOARD : IDC_GAMEPAD);
        options.clear();
        SendMessageW(choices, CB_RESETCONTENT, 0, 0);
        SendMessageW(choices, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Listen for input…"));
        if (device == Device::Gamepad) {
            for (const auto& input : pad_inputs)
                options.emplace_back(input.name);
        } else {
            for (const auto* name : mouse_names)
                options.emplace_back(name);
            for (int i = 1; i < SDL_SCANCODE_COUNT; ++i) {
                auto s = SDL_Scancode(i);
                if (available_key(s) && *SDL_GetScancodeName(s)) options.push_back(key_name(s));
            }
            std::sort(options.begin() + 5, options.end());
        }
        for (auto& s : options)
            SendMessageW(choices, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide(key_label(s)).c_str()));
        SendMessageW(choices, CB_SETCURSEL, 0, 0);
        refresh_rows();
        status("Select a control. Bind replaces its inputs. Add keeps the existing inputs.");
    }
    void bind(bool add) {
        Action a = selected();
        if (a == Count) return;
        auto sel = SendMessageW(choices, CB_GETCURSEL, 0, 0);
        auto name = sel > 0 && size_t(sel) <= options.size() ? options[sel - 1] : listen(h, device, a);
        if (name.empty()) return;
        auto values = add ? draft.get(device, a) : Names{};
        if (std::find(values.begin(), values.end(), name) == values.end()) values.push_back(name);
        draft.set(device, a, values);
        refresh_rows();
        std::string message = std::string(actions[a].name) + " bound to " + key_label(name) + ".";
        for (int i = 0; i < Count; ++i) {
            if (i == a) continue;
            auto other = draft.get(device, Action(i));
            bool bound = std::find(other.begin(), other.end(), name) != other.end();
            if (device == Device::Gamepad && std::find(other.begin(), other.end(), "Default") != other.end() &&
                !(i <= Y && draft.labeled_faces())) {
                std::string defaults = ", " + std::string(actions[i].pad_default) + ", ";
                bound |= defaults.find(", " + name + ", ") != std::string::npos;
            }
            if (bound) {
                message += " Also assigned to " + std::string(actions[i].name) + ".";
                break;
            }
        }
        status(message);
        SetFocus(list);
    }
    void initialize(HWND window) {
        h = window;
        list = GetDlgItem(h, IDC_ACTIONS);
        choices = GetDlgItem(h, IDC_INPUT);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        RECT r;
        GetClientRect(list, &r);
        int width = r.right - GetSystemMetrics(SM_CXVSCROLL) - 4;
        LVCOLUMNW col{};
        col.mask = LVCF_WIDTH | LVCF_TEXT;
        col.cx = width / 3;
        col.pszText = const_cast<wchar_t*>(L"GameCube control");
        ListView_InsertColumn(list, 0, &col);
        col.cx = width - col.cx;
        col.pszText = const_cast<wchar_t*>(L"Binding");
        ListView_InsertColumn(list, 1, &col);
        for (int i = 0; i < Count; ++i) {
            auto name = wide(actions[i].name);
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = name.data();
            ListView_InsertItem(list, &item);
        }
        ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        select_device(Device::Keyboard);
        for (int i = 0; i < int(std::size(style_order)); ++i) {
            SendDlgItemMessageW(h, IDC_PROMPT_STYLE, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(wide(style_labels[int(style_order[i])]).c_str()));
            if (style_order[i] == draft.prompt_style()) SendDlgItemMessageW(h, IDC_PROMPT_STYLE, CB_SETCURSEL, i, 0);
        }
        // Stick dead zone: the quick menu's, the launcher's and RecompLauncher's choices. A value the file holds
        // otherwise is listed too, so Save keeps it.
        const int zone = draft.dead_zone_percent();
        std::vector<int> zones(dead_zone_levels.begin(), dead_zone_levels.end());
        if (std::find(zones.begin(), zones.end(), zone) == zones.end())
            zones.insert(std::upper_bound(zones.begin(), zones.end(), zone), zone);
        for (int z : zones) {
            const std::wstring label = z ? std::to_wstring(z) + L"%" : L"The game's own";
            const auto i = SendDlgItemMessageW(h, IDC_DEAD_ZONE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            SendDlgItemMessageW(h, IDC_DEAD_ZONE, CB_SETITEMDATA, i, z);
            if (z == zone) SendDlgItemMessageW(h, IDC_DEAD_ZONE, CB_SETCURSEL, i, 0);
        }
        CheckDlgButton(h, IDC_INVERT_CAMERA, draft.camera_inverted() ? BST_CHECKED : BST_UNCHECKED);
    }
};

INT_PTR CALLBACK dialog(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* e = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, DWLP_USER));
    try {
        if (msg == WM_INITDIALOG) {
            e = reinterpret_cast<Editor*>(lp);
            SetWindowLongPtrW(h, DWLP_USER, lp);
            e->initialize(h);
            SetFocus(e->list);
            return FALSE;
        }
        if (!e) return FALSE;
        if (msg == WM_CLOSE) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        if (msg == WM_NOTIFY) {
            auto hdr = reinterpret_cast<NMHDR*>(lp);
            if (hdr->idFrom == IDC_ACTIONS && hdr->code == NM_DBLCLK) {
                e->bind(false);
                return TRUE;
            }
        }
        if (msg != WM_COMMAND) return FALSE;
        switch (LOWORD(wp)) {
        case IDC_KEYBOARD:
            e->select_device(Device::Keyboard);
            break;
        case IDC_GAMEPAD:
            e->select_device(Device::Gamepad);
            break;
        case IDC_BIND:
        case IDC_ADD_BINDING:
            e->bind(LOWORD(wp) == IDC_ADD_BINDING);
            break;
        case IDC_CLEAR_BINDING:
            if (auto a = e->selected(); a != Count) {
                e->draft.set(e->device, a, {});
                e->refresh_rows();
                e->status("Binding cleared.");
            }
            break;
        case IDC_DEFAULT_BINDINGS:
            e->draft.defaults(e->device);
            e->refresh_rows();
            e->status("Defaults restored for this input device. Save to apply.");
            break;
        case IDOK: {
            const auto picked = SendDlgItemMessageW(h, IDC_DEAD_ZONE, CB_GETCURSEL, 0, 0);
            const int zone = picked >= 0 ? int(SendDlgItemMessageW(h, IDC_DEAD_ZONE, CB_GETITEMDATA, picked, 0))
                                         : e->draft.dead_zone_percent();
            const auto chosen = SendDlgItemMessageW(h, IDC_PROMPT_STYLE, CB_GETCURSEL, 0, 0);
            const auto style = chosen >= 0 && chosen < LRESULT(std::size(style_order)) ? style_order[chosen] : Style::Auto;
            e->draft.set_preferences(style, IsDlgButtonChecked(h, IDC_INVERT_CAMERA) == BST_CHECKED, zone);
            save_file(e->path, e->original, e->draft.text);
            e->saved = true;
            EndDialog(h, IDOK);
            break;
        }
        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            break;
        default:
            return FALSE;
        }
        return TRUE;
    } catch (const std::exception& ex) {
        MessageBoxW(h, wide(ex.what()).c_str(), L"Control bindings", MB_ICONERROR);
        return TRUE;
    }
}
} // namespace

bool edit(const fs::path& path, SDL_Window* game_window) {
    HWND owner = native(game_window);
    bool saved = false;
    auto context = game_window ? SDL_GL_GetCurrentContext() : nullptr;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        MessageBoxW(owner, wide(SDL_GetError()).c_str(), L"Control bindings", MB_ICONERROR);
        return false;
    }
    const bool cursor = SDL_CursorVisible();
    SDL_ShowCursor();
    try {
        INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&common);
        const auto text = read_file(path);
        Editor e{path, text, {text}};
        if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CONTROLS), owner, dialog,
                            reinterpret_cast<LPARAM>(&e)) == -1)
            throw std::runtime_error("Windows could not open the control bindings window.");
        saved = e.saved;
    } catch (const std::exception& ex) {
        MessageBoxW(owner, wide(ex.what()).c_str(), L"Control bindings", MB_ICONERROR);
    }
    if (!cursor) SDL_HideCursor();
    if (context && SDL_GL_GetCurrentContext() != context) SDL_GL_MakeCurrent(game_window, context);
    SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
    return saved;
}
} // namespace controls
