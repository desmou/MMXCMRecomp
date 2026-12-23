// Public Windows launcher. Game files are built from the player's disc.
#define WIN32_LEAN_AND_MEAN
#include "LauncherView.h"
#include "WindowsBundle.h"
#include "WindowsUpdates.h"
#include "channel.h"
#include "graphics_settings.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include "gl_msaa.h"
#include <algorithm>
#include <cmath>
#include <commdlg.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <shellapi.h>
#include <shlobj.h>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

namespace fs = std::filesystem;
namespace view = launcher_view;
using view::Page;
namespace {
fs::path source, data, root, region, previous, log_path, previous_installations, pending_disc;
bool portable, standalone, managed;
HWND main_window, status, action, languages, log_button, rebuild, choose_disc, check_update;
HWND resolution, antialiasing, frame_rate, anisotropy, render_scale, aspect, vsync, show_fps, frame_times, controls_button;
HWND hdr_output, paper_white, peak_brightness, texture_packs_button;
HWND exp_rate, zenny_rate, fme_rate, drop_rate, downsampling, camera_speed, prompts;
HWND window_mode, difficulty, dead_zone, invert_camera, cheats_button, saves_button;
HWND automatic_updates, change_folder, alternate_disc;
HWND gameplay_hint, cheats_hint, display_hint, graphics_hint, interface_hint, controls_hint;
HMENU options;
HANDLE child = nullptr, setup_job = nullptr;
bool preparing = false;
bool reserved = false;
const wchar_t* language_codes[] = {L"en", L"fr", L"de"};

std::wstring env(const wchar_t* key) {
    DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    DWORD used = GetEnvironmentVariableW(key, value.data(), size);
    value.resize(used);
    return value;
}

void paths() {
    auto app = bundle::executable().parent_path();
    source = app / L"Source";
    auto marker = app / L"installed.txt";
    portable = !fs::is_regular_file(marker);
    standalone = portable && !fs::is_regular_file(app / L"portable.txt") && !fs::is_regular_file(source / L"scripts/build_windows.py");
    data = (portable ? app : app.parent_path()) / L"Data";
    fs::path installations = env(L"MMXCM_INSTALL_ROOT");
    fs::path library_data = env(L"RECOMPLAUNCHER_DATA");
    managed = env(L"RECOMPLAUNCHER") == L"1" || !library_data.empty();
    if (managed) {
        if (!library_data.empty() && !library_data.is_absolute())
            throw std::runtime_error("RecompLauncher must supply an absolute data folder.");
        data = library_data.empty() ? app / L"recompdata" : library_data;
        // Sixteen digits name the folder, as for the tools, to leave room in Windows' 259-character
        // paths for a deep library folder. launcher-support.txt holds the whole digest.
        source = data / L"cache/support" / std::wstring(MMXCM_SUPPORT_SHA).substr(0, 16) / L"Source";
        portable = true;
        standalone = false;
        installations = data / L"Installations";
    } else if (!installations.empty()) {
        data = fs::absolute(installations).parent_path();
    } else if (!portable) {
        std::string prior;
        std::getline(std::ifstream(marker), prior);
        if (!prior.empty()) previous_installations = std::u8string(prior.begin(), prior.end());
        wchar_t appdata[MAX_PATH];
        if (!previous_installations.is_absolute() &&
            SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appdata)))
            previous_installations = fs::path(appdata) / L"Command Mission Recomp" / L"Installations";
    }
    if (installations.empty()) installations = data / L"Installations";
    updates::set_location(portable, data, managed);
    if (!SetEnvironmentVariableW(L"MMXCM_TOOL_CACHE", (data / (managed ? L"cache/tools" : L"Tools")).c_str()))
        throw std::runtime_error("Cannot set the build tools folder.");
    root = fs::absolute(installations) / MMXCM_RUNTIME_ID;
    region = root / L"GXRP08";
    auto setup_log = (managed ? data / L"logs" : root) / L"setup.log";
    if (fs::is_regular_file(setup_log)) log_path = setup_log;
}

bool ready(const fs::path& region) {
    std::string marker;
    std::ifstream file(region / L"ready");
    std::getline(file, marker);
    if (marker != "GXRP08" || !fs::is_regular_file(region / L"native/wiiboot.exe")) return false;
    for (auto name : {L"native/SDL3.dll", L"extract/sys/main.dol", L"extract/files/data/rkrpg_1.fst",
                      L"generated/symbols.tsv", L"fonts/dsp_coef.bin", L"fonts/font_western.bin", L"fonts/font_japanese.bin"})
        if (!fs::is_regular_file(region / name)) return false;
    return true;
}

void find_previous(const fs::path& base, fs::path& found, bool with_keys = false) {
    std::error_code ec;
    if (!fs::is_directory(base, ec)) return;
    for (const auto& entry : fs::directory_iterator(base, fs::directory_options::skip_permission_denied)) {
        auto name = entry.path().filename().wstring();
        if (name.size() != 16 || name.find_first_not_of(L"0123456789abcdef") != std::wstring::npos || entry.path() == root) continue;
        auto candidate = entry.path() / L"GXRP08";
        if (with_keys && !fs::is_regular_file(candidate / L"keys.txt")) continue;
        if (ready(candidate) && (found.empty() || fs::last_write_time(candidate / L"ready") > fs::last_write_time(found / L"ready")))
            found = candidate;
    }
}

fs::path playable() { return ready(region) ? region : fs::path{}; }

using bundle::quote;

bool have_support() {
    std::string digest;
    std::getline(std::ifstream(source.parent_path() / L"launcher-support.txt"), digest);
    return std::wstring(digest.begin(), digest.end()) == MMXCM_SUPPORT_SHA &&
        fs::is_regular_file(source / L"scripts/build_windows.py") && fs::is_regular_file(source / L"scripts/prepare_windows.ps1")
        && fs::is_regular_file(source.parent_path() / L"WinSparkle.dll");
}


bool install_location(const fs::path& disc = {}, bool interactive = true, bool choose_again = false) {
    if (!choose_again && have_support()) return true;
    if (managed) {
        if (choose_again) return false;
        bundle::install(L"Managed", source.parent_path());
        if (!have_support()) throw std::runtime_error("Reinstall the game package from RecompLauncher.");
        return true;
    }
    auto app = source.parent_path();
    bool prompt = interactive && (standalone || choose_again);
    auto exe = prompt ? bundle::install() : bundle::install(portable ? L"Portable" : L"Standard", portable ? app : app.parent_path());
    if (exe.empty()) return false;
    if (interactive && !fs::equivalent(exe.parent_path(), app)) {
        bundle::open_launcher(exe, disc);
        DestroyWindow(main_window);
        return false;
    }
    paths();
    return true;
}

void open_text(HWND owner, const fs::path& path) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", path.c_str(), nullptr, nullptr, SW_SHOW)) > 32) return;
    wchar_t system[MAX_PATH];
    UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (length && length < MAX_PATH) {
        fs::path editor = fs::path(system) / L"notepad.exe";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", editor.c_str(),
                quote(path.wstring()).c_str(), nullptr, SW_SHOW)) > 32) return;
    }
    throw std::runtime_error("Windows could not open the text file. Install Notepad or choose a default text editor.");
}

fs::path choose(HWND owner, const wchar_t* title, const wchar_t* filter) {
    wchar_t path[32768]{};
    OPENFILENAMEW dlg{sizeof(dlg)};
    dlg.hwndOwner = owner;
    dlg.lpstrTitle = title;
    dlg.lpstrFilter = filter;
    dlg.lpstrFile = path;
    dlg.nMaxFile = 32768;
    dlg.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (portable) dlg.Flags |= OFN_DONTADDTORECENT;
    return GetOpenFileNameW(&dlg) ? fs::path(path) : fs::path{};
}

std::vector<std::wstring> setup(const fs::path& input, const fs::path& sys, bool reuse = false) {
    if (!have_support()) install_location({}, false);
    std::wstring python = env(L"MMXCM_PYTHON");
    std::vector<std::wstring> command;
    if (!python.empty()) {
        command = {python, L"-X", L"utf8", L"-B", L"-u", (source / L"scripts/build_windows.py").wstring()};
    } else {
        wchar_t system[MAX_PATH];
        UINT length = GetSystemDirectoryW(system, MAX_PATH);
        if (!length || length >= MAX_PATH) throw std::runtime_error("Cannot locate Windows PowerShell.");
        auto worker = source / L"scripts/prepare_windows.ps1";
        command = {(fs::path(system) / L"WindowsPowerShell/v1.0/powershell.exe").wstring(),
                   L"-NoLogo", L"-NoProfile", L"-NonInteractive", L"-ExecutionPolicy", L"Bypass", L"-File", worker.wstring()};
    }
    if (managed) {
        command.push_back(L"--managed");
        if (ready(region)) command.push_back(L"--built");
    }
    if (reuse) command.push_back(L"--reuse-install");
    command.insert(command.end(), {fs::absolute(input).wstring(), L"--build-root", root.wstring()});
    if (!sys.empty()) command.insert(command.end(), {L"--dolphin-sys", fs::absolute(sys).wstring()});
    return command;
}

fs::path graphics_file();
fs::path controls_file(const fs::path& selected) {
    auto path = graphics_file().parent_path() / L"keys.txt";
    fs::create_directories(path.parent_path());
    if (fs::exists(path)) return path;
    // Older versions kept this file beside each generated game. Import it once.
    auto old = selected;
    if (!fs::is_regular_file(old / L"keys.txt")) {
        old.clear();
        find_previous(root.parent_path(), old, true);
        if (!previous_installations.empty()) find_previous(previous_installations, old, true);
    }
    if (!old.empty()) {
        auto stage = path; stage += L"." + std::to_wstring(GetCurrentProcessId()) + L".import";
        fs::copy_file(old / L"keys.txt", stage, fs::copy_options::overwrite_existing);
        if (!MoveFileExW(stage.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
            auto error = GetLastError();
            DeleteFileW(stage.c_str());
            if (!fs::is_regular_file(path)) throw std::system_error(error,std::system_category(),"Importing game controls");
        }
    }
    return path;
}

std::vector<std::wstring> game(const wchar_t* language, bool verify) {
    auto selected = playable();
    if (selected.empty()) throw std::runtime_error("Choose your European disc to complete setup first.");
    std::vector<std::wstring> args{(selected / L"native/wiiboot.exe").wstring(), L"extract", L"--symbols", L"generated/symbols.tsv",
                                   L"--fonts", L"fonts", L"--language", language};
    if (verify) args.insert(args.end(), {L"--no-video", L"--no-audio", L"--no-card", L"--graphics-config",
                                         L"smoke-graphics.cfg", L"--quit-after", L"15"});
    else if (portable) {
        auto prefs = data.lexically_relative(selected);
        if (prefs.empty()) prefs = data;
        args.insert(args.end(), {L"--card", (prefs / L"Memory Cards/GXRP08.raw").wstring(),
                                 L"--graphics-config", (prefs / L"graphics.cfg").wstring()});
    }
    if (managed) {
        auto cache = (data / L"cache/shaders" / MMXCM_RUNTIME_ID).lexically_relative(selected);
        args.insert(args.end(), {L"--shader-cache", cache.wstring()});
    }
    if (!verify) {
        args.insert(args.end(), {L"--keys", controls_file(selected).wstring()});
        if (env(L"MMXCM_NO_AUDIO") == L"1") args.emplace_back(L"--no-audio");
    }
    return args;
}

void start(const std::vector<std::wstring>& args, bool install, bool verify = false, const wchar_t* run_log = L"play.log") {
    updates::cancel();
    auto logs = managed ? data / L"logs" : root;
    fs::create_directories(logs);
    log_path = logs / (install ? L"setup.log" : verify ? L"verify.log" : run_log);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write the log in the game data folder.");
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = input;
    si.hStdOutput = si.hStdError = log;
    std::wstring line;
    for (const auto& arg : args) { if (!line.empty()) line += L' '; line += quote(arg); }
    PROCESS_INFORMATION pi{};
    auto working = install ? source : playable();
    if (working.empty()) working = source;
    BOOL ok = CreateProcessW(args[0].c_str(), line.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, working.c_str(), &si, &pi);
    CloseHandle(log);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!ok) throw std::runtime_error("Windows could not start the program. Check the selected game folder and its log.");
    if (install) {
        setup_job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!setup_job || !SetInformationJobObject(setup_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))
            || !AssignProcessToJobObject(setup_job, pi.hProcess)) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            if (setup_job) CloseHandle(setup_job);
            setup_job = nullptr;
            throw std::runtime_error("Windows could not start a cancellable setup process.");
        }
    }
    child = pi.hProcess;
    preparing = install;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
}

DWORD finish() {
    DWORD code = 1;
    GetExitCodeProcess(child, &code);
    CloseHandle(child);
    child = nullptr;
    if (setup_job) { CloseHandle(setup_job); setup_job = nullptr; }
    return code;
}

fs::path account_graphics_file() {
    wchar_t roaming[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, roaming)))
        throw std::runtime_error("Windows could not locate this account's game settings.");
    return fs::path(roaming) / L"Mega Man X Command Mission" / L"graphics.cfg";
}

fs::path graphics_file() {
    return portable ? data / L"graphics.cfg" : account_graphics_file();
}

void write_setting(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    stream << text;
    stream.close();
    DWORD failure = stream ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
    if (stream) {
        for (int i = 0; i < 6; ++i) {
            if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
            failure = GetLastError();
            if (failure != ERROR_SHARING_VIOLATION && failure != ERROR_ACCESS_DENIED) break;
            Sleep(20);
        }
    }
    if (failure != ERROR_SUCCESS) {
        std::error_code ec;
        fs::remove(temp, ec);
        throw std::system_error(failure, std::system_category(), "Windows could not save the setting to the game folder");
    }
}

// RecompLauncher captures the prepare process's standard output and tracks Play until exit.
int managed_prepare(const std::vector<std::wstring>& args) {
    fs::path image;
    if (args.size() == 2 && args[1].starts_with(L"--game=")) image = args[1].substr(7);
    else if (args.size() != 1) throw std::runtime_error("Use --prepare-content --game=PATH.");
    if (image.empty() && ready(region)) {
        std::puts("progress 1 Already built");
        return 0;
    }
    auto retained = fs::is_regular_file(region / L"extract/sys/main.dol") ? region : previous;
    if (image.empty() && retained.empty()) throw std::runtime_error("Select your European GameCube disc (GXRP08) to build.");
    std::puts("progress 0.01 Preparing build tools");
    std::fflush(stdout);
    start(setup(image.empty() ? retained : image, {}, image.empty()), true);
    std::ifstream log(log_path, std::ios::binary);
    if (!log) throw std::runtime_error("Could not read the setup log.");
    char buffer[8192];
    DWORD state;
    do {
        state = WaitForSingleObject(child, 200);
        log.clear();
        while (log.read(buffer, sizeof(buffer)) || log.gcount()) {
            std::fwrite(buffer, 1, log.gcount(), stdout);
        }
        std::fflush(stdout);
    } while (state == WAIT_TIMEOUT);
    if (state != WAIT_OBJECT_0) throw std::runtime_error("Could not wait for disc setup.");
    return int(finish());
}

// Play options are --name=value, each value one that RecompLauncher's settings (recomplauncher.json) pass.
struct Choice { std::wstring_view text; int value; };
std::optional<int> choice(const std::wstring& arg, std::wstring_view name, std::initializer_list<Choice> choices) {
    if (arg.size() <= name.size() || !arg.starts_with(name) || arg[name.size()] != L'=') return {};
    const auto value = std::wstring_view(arg).substr(name.size() + 1);
    for (const auto& c : choices)
        if (c.text == value) return c.value;
    return {};
}
std::optional<int> on_off(const std::wstring& arg, std::wstring_view name) { return choice(arg, name, {{L"off", 0}, {L"on", 1}}); }
// A number from the setting's own list, as graphics.cfg keeps it.
template <typename Values> std::optional<int> number(const std::wstring& arg, std::wstring_view name, const Values& values) {
    if (arg.size() <= name.size() || !arg.starts_with(name) || arg[name.size()] != L'=') return {};
    for (int value : values)
        if (std::wstring_view(arg).substr(name.size() + 1) == std::to_wstring(value)) return value;
    return {};
}

int managed_play(const std::vector<std::wstring>& args) {
    if (!ready(region)) throw std::runtime_error("Set up your European GameCube disc before pressing Play.");
    auto prefs = graphics_file();
    std::ifstream input(prefs);
    auto settings = read_graphics_settings(input);
    input.close();
    auto original = settings;
    std::vector<std::wstring> game_options;   // the key file's choices, which the game saves
    bool resolution = false, scale = false;
    std::optional<bool> window_choice;          // Window mode, when RecompLauncher's setting chooses one
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (auto v = choice(arg, L"--language", {{L"en", 0}, {L"fr", 1}, {L"de", 2}})) settings.language = *v;
        else if (arg == L"--fullscreen" || arg == L"--windowed") window_choice = arg == L"--fullscreen";
        else if (auto v = choice(arg, L"--difficulty", {{L"original", 0}, {L"hard", 1}, {L"nightmare", 2}})) settings.difficulty = *v;
        else if (arg == L"--aspect=16:9" || arg == L"--aspect=4:3" || arg == L"--aspect=ultrawide") {
            settings.widescreen = arg != L"--aspect=4:3";
            settings.ultrawide = arg == L"--aspect=ultrawide";
        }
        else if (arg == L"--vsync=on" || arg == L"--vsync=off") settings.vsync = arg == L"--vsync=on";
        // The 50 Hz fallback is for developers and tests, not a setting: no settings page offers it.
        else if (arg == L"--video-mode=50" || arg == L"--video-mode=60") settings.sixty_hz = arg == L"--video-mode=60";
        else if (arg == L"--msaa=0" || arg == L"--msaa=2" || arg == L"--msaa=4" || arg == L"--msaa=8")
            settings.samples = arg.back() - L'0';
        else if (auto v = number(arg, L"--render-scale", render_percentages)) { settings.supersampling = *v; scale = true; }
        else if (auto v = number(arg, L"--resolution", std::array{0, 480, 720, 1080, 1440, 2160})) { settings.height = *v; resolution = true; }
        else if (auto v = choice(arg, L"--frame-rate", {{L"original", 0}, {L"display", -1}, {L"60", 60}, {L"120", 120},
                                                        {L"144", 144}, {L"unlocked", -2}})) settings.rate = *v;
        else if (auto v = number(arg, L"--anisotropy", anisotropy_levels)) settings.anisotropy = *v;   // the game lowers it to the GPU's
        else if (auto v = choice(arg, L"--downsampling", {{L"area", 0}, {L"bilinear", 1}})) settings.linear_downsample = *v;
        else if (auto v = on_off(arg, L"--show-fps")) settings.show_fps = *v;
        else if (auto v = on_off(arg, L"--frame-times")) settings.show_frame_times = *v;
        else if (auto v = choice(arg, L"--hdr", {{L"off", 0}, {L"auto", 1}})) settings.hdr = *v;
        else if (auto v = number(arg, L"--paper-white", paper_white_levels)) settings.paper_white = *v;
        else if (auto v = number(arg, L"--peak-brightness", peak_levels)) settings.peak_nits = *v;
        else if (auto v = number(arg, L"--camera-speed", camera_speeds)) settings.camera_speed = *v;
        else if (auto v = number(arg, L"--exp-rate", reward_rates)) settings.exp_rate = *v;
        else if (auto v = number(arg, L"--zenny-rate", reward_rates)) settings.zenny_rate = *v;
        else if (auto v = number(arg, L"--fme-rate", reward_rates)) settings.fme_rate = *v;
        else if (auto v = number(arg, L"--drop-rate", reward_rates)) settings.drop_rate = *v;
        else if (choice(arg, L"--button-prompts", {{L"auto", 0}, {L"keyboard", 0}, {L"playstation", 0}, {L"xbox", 0},
                                                   {L"original", 0}, {L"switch", 0}}))
            game_options.insert(game_options.end(), {L"--button-prompts", arg.substr(17)});
        else if (on_off(arg, L"--invert-camera")) game_options.insert(game_options.end(), {L"--invert-camera", arg.substr(16)});
        else if (auto v = number(arg, L"--stick-dead-zone", dead_zone_levels))
            game_options.insert(game_options.end(), {L"--stick-dead-zone", std::to_wstring(*v)});
        else throw std::runtime_error("Unsupported Play option. Review your RecompLauncher launch options.");
    }
    // An internal resolution turns Render scale off, as on the settings pages.
    if (resolution && !scale) settings.supersampling = 0;
    if (window_choice) settings.fullscreen = *window_choice;
    if (settings != original) write_setting(prefs, graphics_settings_text(settings));
    auto command = game(language_codes[settings.language], false);
    command.insert(command.end(), game_options.begin(), game_options.end());
    // Big Picture opens fullscreen for this run, unless RecompLauncher's Window mode chose
    if (!window_choice && env(L"RECOMPLAUNCHER_MODE") == L"bigpicture") command.push_back(L"--fullscreen");
    start(command, false);
    WaitForSingleObject(child, INFINITE);
    return int(finish());
}

void item(HWND box, int value, const wchar_t* label) {
    LRESULT index = SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    SendMessageW(box, CB_SETITEMDATA, index, value);
}
struct DisplayLimits { int anisotropy = 1; unsigned samples = 1; };
DisplayLimits display_limits(const GraphicsSettings& settings) {
    // The game opens a 720-line window. Fixed presets scale the console EFB
    // uniformly, while percentage presets follow the picture's aspect ratio.
    const int height = settings.supersampling ? 720 * settings.supersampling / 100 : settings.height ? settings.height : 720;
    // Ultrawide follows the window; 21:9 stands for it here.
    const int width = !settings.supersampling || !settings.widescreen ? MulDiv(height, 4, 3) :
                      settings.ultrawide ? MulDiv(height, 64, 27) : MulDiv(height, 16, 9);
    const int efb_height = MulDiv(height, 528, 480);
    static int last_width = 0, last_height = 0;
    static DisplayLimits limits;
    if (width == last_width && efb_height == last_height) return limits;
    limits = {};
    HWND parent = main_window;
    HWND probe = CreateWindowW(L"STATIC", nullptr, WS_CHILD, 0, 0, 1, 1, parent, nullptr, nullptr, nullptr);
    if (!probe) return limits;
    HDC dc = GetDC(probe);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    int format = dc ? ChoosePixelFormat(dc, &pfd) : 0;
    HGLRC context = format && SetPixelFormat(dc, format, &pfd) ? wglCreateContext(dc) : nullptr;
    GLint limit = 1;
    if (context && wglMakeCurrent(dc, context)) {
        glGetIntegerv(0x84ff, &limit); // GL_MAX_TEXTURE_MAX_ANISOTROPY
        if (glGetError() != GL_NO_ERROR) limit = 1;
        limits.anisotropy = supported_anisotropy(limit);
        GLint max_samples = 0;
        glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
        MultisampleTargets targets(wglGetProcAddress);
        limits.samples = targets.probe(width, efb_height, max_samples);
        last_width = width; last_height = efb_height;
        wglMakeCurrent(nullptr, nullptr);
    }
    if (context) wglDeleteContext(context);
    if (dc) ReleaseDC(probe, dc);
    DestroyWindow(probe);
    return limits;
}
int index_of(HWND box, int value) {
    int count = static_cast<int>(SendMessageW(box, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i)
        if (static_cast<int>(SendMessageW(box, CB_GETITEMDATA, i, 0)) == value) return i;
    return -1;
}
int selected(HWND box) {
    return static_cast<int>(SendMessageW(box, CB_GETITEMDATA, SendMessageW(box, CB_GETCURSEL, 0, 0), 0));
}
void refresh_samples(GraphicsSettings& s) {
    const unsigned mask = display_limits(s).samples;
    SendMessageW(antialiasing, CB_RESETCONTENT, 0, 0);
    for (int n : msaa_levels)
        if (mask & (1u << n)) item(antialiasing, n, n ? (std::to_wstring(n) + L"× MSAA").c_str() : L"Off");
    s.samples = available_samples(s.samples, mask);
    SendMessageW(antialiasing, CB_SETCURSEL, index_of(antialiasing, s.samples), 0);
}
// Button prompts is a line of the keys file's [Classic Controller] section, which the game and its bindings editor
// read and write too. A file or section without the line means Automatic, and every line not written here stays.
const char* const prompt_words[] = {"Auto", "Keyboard", "PlayStation", "Xbox", "Original", "Switch"};
std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r"), last = text.find_last_not_of(" \t\r");
    return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
}
bool same_words(const std::string& a, const char* b) { return _stricmp(a.c_str(), b) == 0; }
bool prompt_section(const std::string& line) {
    if (line.size() < 2 || line.front() != '[' || line.find(']') == std::string::npos) return false;
    const auto name = trimmed(line.substr(1, line.find(']') - 1));
    return same_words(name, "Classic Controller") || same_words(name, "Classic");
}
// The style's number (the order of prompt_words), from the file.
// A line of keys.txt's keyboard section ([Classic Controller]), where the game keeps Button prompts, Dead Zone and
// Invert camera; empty when there is none. A line of several values gives its last.
std::string read_key(const fs::path& path, const char* key) {
    std::ifstream in(path, std::ios::binary);
    bool active = false;
    std::string found;
    for (std::string raw; std::getline(in, raw);) {
        const auto line = trimmed(raw);
        if (!line.empty() && line.front() == '[') active = prompt_section(line);
        else if (active && line.find('=') != std::string::npos && same_words(trimmed(line.substr(0, line.find('='))), key)) {
            found = trimmed(line.substr(line.find('=') + 1));
            if (found.find(',') != std::string::npos) found = trimmed(found.substr(found.rfind(',') + 1));
        }
    }
    return found;
}
int read_prompts(const fs::path& path) {
    const auto value = read_key(path, "Button prompts");
    for (int i = 0; i < 6; ++i) if (same_words(value, prompt_words[i])) return i;
    return 0;
}
// Dead Zone is kept as a share of the stick's travel (0.15); the settings show it in percent. 15 when there is none.
int read_dead_zone(const fs::path& path) {
    const auto value = read_key(path, "Dead Zone");
    char* end = nullptr;
    const double zone = std::strtod(value.c_str(), &end);
    if (value.empty() || end == value.c_str() || !(zone >= 0)) return 15;
    return static_cast<int>(std::lround(std::min(zone, .9) * 100));
}
bool read_inverted(const fs::path& path) { return same_words(read_key(path, "Invert camera"), "On"); }
// Writes the line right under the keyboard section's heading, in place of the old one, keeping every other line.
void write_key(const fs::path& path, const char* key, const std::string& value) {
    std::string text, out;
    {
        std::ifstream in(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const std::string line = std::string(key) + " = " + value + "\n";
    bool active = false, written = false;
    std::istringstream lines(text);
    for (std::string raw; std::getline(lines, raw);) {
        const auto trim = trimmed(raw);
        if (!trim.empty() && trim.front() == '[') {
            active = prompt_section(trim);
            out += raw + "\n";
            if (active && !written) { out += line; written = true; }
        } else if (active && trim.find('=') != std::string::npos && same_words(trimmed(trim.substr(0, trim.find('='))), key)) {
            continue;   // the line written under the section's heading replaces it
        } else {
            out += raw + "\n";
        }
    }
    if (!written) out += (out.empty() || out.ends_with("\n\n") ? "" : "\n") + std::string("[Classic Controller]\n") + line;
    write_setting(path, out);
}
std::string dead_zone_text(int percent) { return (percent < 10 ? "0.0" : "0.") + std::to_string(percent); }

void read_graphics() {
    std::ifstream file(graphics_file());
    auto s = read_graphics_settings(file);
    file.close();
    // Earlier launchers kept Language in language.txt beside the installations. It moves into graphics.cfg, where the
    // game's settings page keeps it too, and the old file goes.
    if (!standalone && !root.empty())
        for (const auto& old : {root.parent_path() / L"language.txt",
                                (previous.empty() ? root : previous.parent_path()) / L"language.txt"}) {
            int lang = 0;
            if (!(std::ifstream(old) >> lang)) continue;
            if (!s.language && lang > 0 && lang < 3) {
                s.language = lang;
                write_setting(graphics_file(), graphics_settings_text(s));
            }
            std::error_code ignored;
            fs::remove(old, ignored);
        }
    if (index_of(resolution, s.height) == -1) item(resolution, s.height, (std::to_wstring(s.height) + L"p").c_str());
    SendMessageW(resolution, CB_SETCURSEL, index_of(resolution, s.height), 0);
    SendMessageW(render_scale, CB_SETCURSEL, index_of(render_scale, s.supersampling), 0);
    refresh_samples(s);
    SendMessageW(frame_rate, CB_SETCURSEL, index_of(frame_rate, s.rate), 0);
    const int last = int(SendMessageW(anisotropy, CB_GETCOUNT, 0, 0)) - 1;
    const int level = index_of(anisotropy, s.anisotropy);
    SendMessageW(anisotropy, CB_SETCURSEL, level < 0 ? last : level, 0);
    SendMessageW(aspect, CB_SETCURSEL, index_of(aspect, !s.widescreen ? 0 : s.ultrawide ? 2 : 1), 0);
    SendMessageW(hdr_output, CB_SETCURSEL, s.hdr ? 1 : 0, 0);
    auto brightness = [](HWND box, int n) {
        if (index_of(box,n)<0) item(box,n,(std::to_wstring(n)+L" cd/m²").c_str());
        SendMessageW(box, CB_SETCURSEL, index_of(box,n), 0);
    };
    brightness(paper_white,s.paper_white); brightness(peak_brightness,s.peak_nits);
    const std::pair<HWND, int> choices[] = {{exp_rate, s.exp_rate}, {zenny_rate, s.zenny_rate}, {fme_rate, s.fme_rate},
                                            {drop_rate, s.drop_rate}, {downsampling, s.linear_downsample},
                                            {camera_speed, s.camera_speed}, {vsync, s.vsync}, {show_fps, s.show_fps},
                                            {frame_times, s.show_frame_times}, {window_mode, s.fullscreen},
                                            {difficulty, s.difficulty}, {languages, s.language}};
    for (auto [box, value] : choices) SendMessageW(box, CB_SETCURSEL, index_of(box, value), 0);
    // Button prompts, Stick dead zone and Invert horizontal camera are in the key file
    const auto keys = graphics_file().parent_path() / L"keys.txt";
    SendMessageW(prompts, CB_SETCURSEL, index_of(prompts, read_prompts(keys)), 0);
    const int zone = read_dead_zone(keys);
    if (index_of(dead_zone, zone) < 0) item(dead_zone, zone, (std::to_wstring(zone) + L"%").c_str());
    SendMessageW(dead_zone, CB_SETCURSEL, index_of(dead_zone, zone), 0);
    SendMessageW(invert_camera, CB_SETCURSEL, index_of(invert_camera, read_inverted(keys)), 0);
}
void save_graphics() {
    std::ifstream in(graphics_file());
    auto s = read_graphics_settings(in); // keeps what has no control here: the 50 Hz fallback, for developers and tests
    in.close();
    s.height = selected(resolution); s.samples = selected(antialiasing); s.rate = selected(frame_rate);
    s.widescreen = selected(aspect) > 0; s.ultrawide = selected(aspect) == 2; s.vsync = selected(vsync) == 1; s.show_fps = selected(show_fps) == 1;
    s.anisotropy = selected(anisotropy); s.supersampling = selected(render_scale);
    s.show_frame_times = selected(frame_times) == 1;
    s.hdr = selected(hdr_output) == 1;
    s.paper_white = selected(paper_white); s.peak_nits = selected(peak_brightness);
    s.exp_rate = selected(exp_rate); s.zenny_rate = selected(zenny_rate); s.fme_rate = selected(fme_rate); s.drop_rate = selected(drop_rate);
    s.linear_downsample = selected(downsampling) == 1; s.camera_speed = selected(camera_speed);
    s.fullscreen = selected(window_mode) == 1; s.difficulty = selected(difficulty); s.language = selected(languages);
    refresh_samples(s);
    write_setting(graphics_file(), graphics_settings_text(s));
}

void refresh(const wchar_t* message = nullptr) {
    bool current = ready(region);
    bool installed = current || !previous.empty();
    SetWindowTextW(status, message ? message : current ? L"Your European disc is installed on this PC."
        : installed ? L"Use Update Game to build this version from your installed disc files."
        : standalone ? L"Choose RVZ… for a new installation, or use an existing Standard or Portable installation."
        : L"Click Choose RVZ… to select your European GameCube disc image (GXRP08).");
    bool idle = !child && !reserved;
    EnableWindow(action, current && idle);
    EnableWindow(choose_disc, idle && !current);
    EnableWindow(check_update, idle && !managed);
    if (managed) SetWindowTextW(check_update, L"Updated by RecompLauncher");
    EnableWindow(texture_packs_button, idle && !standalone);
    SetWindowTextW(rebuild, standalone ? L"Use existing installation…" : L"Update Game");
    EnableWindow(change_folder, idle && !managed);
    EnableWindow(alternate_disc, idle && !current);
    EnableWindow(automatic_updates, idle && updates::configured());
    SendMessageW(automatic_updates, BM_SETCHECK, updates::automatic() ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(rebuild, idle && !managed);
    EnableMenuItem(options, 104, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 105, MF_BYCOMMAND | (updates::configured() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 106, MF_BYCOMMAND | (idle && !current ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 107, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(options, 105, MF_BYCOMMAND | (updates::automatic() ? MF_CHECKED : MF_UNCHECKED));
    for (auto control : {languages, resolution, antialiasing, frame_rate, anisotropy, render_scale, aspect, vsync, show_fps, frame_times,
                         hdr_output,paper_white,peak_brightness,exp_rate,zenny_rate,fme_rate,drop_rate,downsampling,camera_speed,prompts,
                         window_mode,difficulty,dead_zone,invert_camera})
        EnableWindow(control, idle && !standalone);
    EnableWindow(saves_button, !standalone);
    EnableWindow(log_button, !log_path.empty());
    EnableWindow(controls_button, current && idle);
    SetWindowTextW(gameplay_hint, standalone ? L"Gameplay settings unlock after disc setup." : L"");
    SetWindowTextW(cheats_hint, standalone ? L"Cheats unlock after disc setup." : L"");
    SetWindowTextW(display_hint, standalone ? L"Display settings unlock after disc setup." : L"");
    SetWindowTextW(graphics_hint, standalone ? L"Graphics settings unlock after disc setup." : L"");
    SetWindowTextW(interface_hint, standalone ? L"Interface settings unlock after disc setup." : L"");
    SetWindowTextW(controls_hint, current ? L"During play, Esc and Controls opens the same editor."
                                          : L"Complete disc setup to edit your keys.");
    view::set_install_state(installed, current, standalone, portable);
}

void click(bool disc = false, bool reuse = false, fs::path input = {}) {
    if (child || reserved) return;
    if (!disc && !reuse) {
        if (playable().empty()) return;
        std::ifstream file(graphics_file());   // Language, as the game's settings page may have changed it
        const int lang = read_graphics_settings(file).language;
        file.close();
        start(game(language_codes[lang], false), false);
        refresh(L"Playing. Close the game to return here.");
        ShowWindow(main_window, SW_MINIMIZE);
    } else {
        if (ready(region)) { refresh(); return; }
        if (input.empty()) input = reuse ? previous : choose(main_window, L"Choose your European GameCube disc", L"GameCube disc images (*.rvz; *.iso; *.gcm; *.gcz)\0*.rvz;*.iso;*.gcm;*.gcz\0All files\0*.*\0");
        if (input.empty()) return;
        if (!install_location(input)) return;
        read_graphics();
        start(setup(input, {}, reuse), true);
        refresh(L"Verifying game files and compiling. Open Log shows progress.");
    }
    SetTimer(main_window, 1, 300, nullptr);
}

void build_progress(bool failed = false) {
    std::ifstream stream(log_path, std::ios::binary | std::ios::ate);
    if (!stream || stream.tellg() <= 0) return;
    auto size = static_cast<std::streamoff>(stream.tellg());
    stream.seekg(size > 4096 ? size - 4096 : 0);
    std::string line, last;
    while (std::getline(stream, line)) if (!line.empty() && line != "\r") last = line;
    if (!last.empty() && last.back() == '\r') last.pop_back();
    if (last.empty()) return;
    wchar_t label[512]{};
    int used = MultiByteToWideChar(CP_UTF8, 0, last.data(), static_cast<int>(last.size() > 160 ? 160 : last.size()), label, 511);
    if (used) SetWindowTextW(status, (std::wstring(failed ? L"Setup stopped. Open Log for details.\r\n" : L"Building from your disc\r\n") + label).c_str());
}

void show_page(int command) {
    if (command >= view::Home && command <= view::Cheats) view::change_page(static_cast<Page>(command - view::Home));
}
LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        switch (msg) {
        case WM_CREATE: {
            main_window = h;
            view::initialize(h);
            options = CreatePopupMenu();
            AppendMenuW(options, MF_STRING, 104, L"Check for Updates…");
            AppendMenuW(options, MF_STRING, 105, L"Check Automatically");
            AppendMenuW(options, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(options, MF_STRING, 106, L"Set Up from Disc…");
            AppendMenuW(options, MF_STRING, 107, L"Choose Installation Folder…");

            action = view::button(Page::All, L"Play", IDOK, 28, 204, 265, 49);
            choose_disc = view::button(Page::All, L"Choose RVZ…", 106, 28, 204, 265, 49);
            rebuild = view::button(Page::All, L"Use existing installation…", 103, 28, 261, 265, 29);
            {
                // The sidebar: Home, the settings tabs in the shared standard's order, Build & updates; the entries
                // share the room above the status line.
                const std::pair<const wchar_t*, Page> entries[] = {
                    {L"Home", Page::Home}, {L"Gameplay", Page::Gameplay}, {L"Controls", Page::Controls},
                    {L"Display", Page::Display}, {L"Graphics", Page::Graphics}, {L"Interface", Page::Interface},
                    {L"Build & updates", Page::Build}};
                const int step = std::min(37, (518 - 300) / static_cast<int>(std::size(entries)));
                for (int i = 0; i < static_cast<int>(std::size(entries)); ++i)
                    view::button(Page::All, entries[i].first, view::Home + static_cast<int>(entries[i].second), 28,
                                 300 + step * i, 265, step - 3);
            }
            status = view::label(Page::All, L"", 48, 522, 922, 43);
            SetWindowLongPtrW(status, GWLP_ID, 150);

            // Each tab's settings in the order of the in-game page's tab of the same name, one row every 42.
            auto off_on = [](HWND box) { item(box, 0, L"Off"); item(box, 1, L"On"); };
            // Gameplay: the game's settings, then its saves and the keys that belong to the program
            difficulty = view::field(Page::Gameplay, L"Difficulty", 132, 135);
            item(difficulty, 0, L"Original"); item(difficulty, 1, L"Hard"); item(difficulty, 2, L"Nightmare");
            view::label(Page::Gameplay, L"Every save plays at this difficulty. The game's settings page changes it too.",
                        376, 177, 550, 24);
            cheats_button = view::button(Page::Gameplay, L"Cheats…", 135, 375, 213, 222, 38);
            view::label(Page::Gameplay, L"More EXP, Zenny, Force Metal Energy and enemy drops from each battle.", 615, 213,
                        323, 42);
            view::label(Page::Gameplay, L"Your saves are on the memory card in the saves folder. Close the game before "
                        L"you copy or replace it.", 376, 273, 550, 42);
            saves_button = view::button(Page::Gameplay, L"Open saves folder", 136, 375, 321, 222, 38);
            view::label(Page::Gameplay, L"During play: F1 settings, Esc pause menu, F11 or Alt+Enter fullscreen.",
                        376, 377, 562, 24);
            gameplay_hint = view::label(Page::Gameplay, L"", 376, 421, 548, 35);

            // Gameplay > Cheats
            exp_rate = view::field(Page::Cheats, L"EXP", 124, 135);
            zenny_rate = view::field(Page::Cheats, L"Zenny", 125, 177);
            fme_rate = view::field(Page::Cheats, L"Force Metal Energy", 126, 219);
            drop_rate = view::field(Page::Cheats, L"Enemy drops", 127, 261);
            for (HWND box : {exp_rate, zenny_rate, fme_rate, drop_rate})
                for (int rate : reward_rates)
                    item(box, rate, rate == 100 ? L"Original" : (std::to_wstring(rate / 100) + L"×").c_str());
            view::label(Page::Cheats, L"Each defeated enemy gives more, up to the game's limits. A drop's chance stops at "
                        L"100%. Each is Original by default.", 376, 311, 550, 42);
            view::button(Page::Cheats, L"Back to Gameplay", 137, 375, 365, 222, 38);
            cheats_hint = view::label(Page::Cheats, L"", 376, 421, 548, 35);

            // Controls: below the two device cards
            camera_speed = view::field(Page::Controls, L"Camera speed", 129, 250);
            item(camera_speed, 100, L"Original");
            item(camera_speed, 150, L"1.5×");
            item(camera_speed, 200, L"2×");
            dead_zone = view::field(Page::Controls, L"Stick dead zone", 133, 292);
            for (int zone : dead_zone_levels)
                item(dead_zone, zone, zone ? (std::to_wstring(zone) + L"%").c_str() : L"The game's own");
            invert_camera = view::field(Page::Controls, L"Invert horizontal camera", 134, 334);
            off_on(invert_camera);
            view::label(Page::Controls, L"Bind keys, buttons and alternates for the keyboard and the controller.",
                        376, 380, 562, 24);
            controls_button = view::button(Page::Controls, L"Edit keys…", 108, 375, 412, 240, 40);
            controls_hint = view::label(Page::Controls, L"", 632, 412, 306, 42);

            window_mode = view::field(Page::Display, L"Window mode", 131, 135);
            item(window_mode, 0, L"Windowed"); item(window_mode, 1, L"Fullscreen");
            frame_rate = view::field(Page::Display, L"Frame rate", 113, 177);
            item(frame_rate, 0, L"Original");
            item(frame_rate, -1, L"Match display");
            for (int rate : {60, 120, 144})
                item(frame_rate, rate, (std::to_wstring(rate) + L" fps").c_str());
            item(frame_rate, -2, L"Unlocked");
            aspect = view::field(Page::Display, L"Aspect ratio", 114, 219);
            item(aspect, 0, L"Original (4:3)");
            item(aspect, 1, L"Widescreen (16:9)");
            item(aspect, 2, L"Ultrawide (fills the window)");
            vsync = view::field(Page::Display, L"VSync", 115, 261);
            off_on(vsync);
            hdr_output = view::field(Page::Display, L"HDR", 120, 303);
            item(hdr_output, 0, L"Off"); item(hdr_output, 1, L"Auto");
            paper_white = view::field(Page::Display, L"HDR paper white", 121, 345);
            for (int n : paper_white_levels) item(paper_white, n, (std::to_wstring(n) + L" cd/m²").c_str());
            peak_brightness = view::field(Page::Display, L"HDR highlights", 122, 387);
            for (int n : peak_levels)
                item(peak_brightness, n, n ? (std::to_wstring(n) + L" cd/m²").c_str() : L"From display");
            view::label(Page::Display, L"HDR's Auto uses HDR when Windows HDR is on for the display.", 376, 431, 550, 26);
            display_hint = view::label(Page::Display, L"", 376, 459, 548, 28);

            resolution = view::field(Page::Graphics, L"Internal resolution", 111, 135);
            for (int height : {0, 480, 720, 1080, 1440, 2160})
                item(resolution, height, height == 0     ? L"Match window"
                                         : height == 480  ? L"Original"
                                         : height == 2160 ? L"2160p (4K)"
                                                          : (std::to_wstring(height) + L"p").c_str());
            render_scale = view::field(Page::Graphics, L"Render scale", 118, 177);
            for (int percent : render_percentages)
                item(render_scale, percent, percent ? (std::to_wstring(percent) + L"%").c_str() : L"Off");
            downsampling = view::field(Page::Graphics, L"Downsampling", 128, 219);
            item(downsampling, 0, L"Area average");
            item(downsampling, 1, L"Bilinear");
            antialiasing = view::field(Page::Graphics, L"Anti-aliasing", 112, 261);
            anisotropy = view::field(Page::Graphics, L"Texture filtering", 117, 303);
            const int limit = display_limits({}).anisotropy;
            for (int level : anisotropy_levels)
                if (level <= limit)
                    item(anisotropy, level,
                         level == 1 ? L"Original" : (std::to_wstring(level) + L"× anisotropic").c_str());
            texture_packs_button = view::button(Page::Graphics, L"Texture packs…", 123, 375, 353, 222, 38);
            view::label(Page::Graphics, L"Install, enable or reorder texture packs for this installation.", 615, 353,
                        323, 42);
            graphics_hint = view::label(Page::Graphics, L"", 376, 421, 548, 35);

            show_fps = view::field(Page::Interface, L"FPS counter", 116, 135);
            off_on(show_fps);
            prompts = view::field(Page::Interface, L"Button prompts", 130, 177);
            for (auto [style, name] : std::initializer_list<std::pair<int, const wchar_t*>>{
                     {0, L"Automatic (as your controller)"}, {4, L"The game's own"}, {2, L"PlayStation"}, {3, L"Xbox"},
                     {5, L"Nintendo Switch"}, {1, L"Keyboard"}})
                item(prompts, style, name);
            frame_times = view::field(Page::Interface, L"Frame-time graph", 119, 219);
            off_on(frame_times);
            languages = view::field(Page::Interface, L"Language", 110, 261);
            item(languages, 0, L"English"); item(languages, 1, L"Français"); item(languages, 2, L"Deutsch");
            view::label(Page::Interface, L"Language is used when the game next starts. A new memory card uses it; existing "
                        L"saves restore their own.", 376, 311, 550, 42);
            interface_hint = view::label(Page::Interface, L"", 376, 421, 548, 35);

            change_folder = view::button(Page::Build, L"Choose installation folder…", 107, 375, 140, 270, 38);
            alternate_disc = view::button(Page::Build, L"Set up from disc…", 151, 653, 140, 285, 38);
            check_update = view::button(Page::Build, L"Check for Updates…", 104, 375, 202, 270, 38);
            automatic_updates = view::checkbox(Page::Build, L"Check automatically", 105, 655, 207, 282);
            log_button = view::button(Page::Build, L"Open Log", 102, 375, 270, 270, 38);
            view::button(Page::Build, L"Setup Guide", 101, 653, 270, 285, 38);
            read_graphics();
            view::layout();
            refresh();
            return 0;
        }
        case WM_SIZE:
            view::layout();
            return 0;
        case WM_PAINT:
            view::paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT:
            view::paint(reinterpret_cast<HDC>(wp));
            return 0;
        case WM_DRAWITEM:
            if (lp && view::draw_item(*reinterpret_cast<DRAWITEMSTRUCT *>(lp)))
                return TRUE;
            break;
        case WM_MEASUREITEM: {
            auto m = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
            if (m && m->CtlType == ODT_COMBOBOX) {
                m->itemHeight = 25;
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORLISTBOX:
            return view::colors(reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp));
        case WM_DPICHANGED: {
            const RECT &r = *reinterpret_cast<const RECT *>(lp);
            SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto limits = reinterpret_cast<MINMAXINFO *>(lp);
            MONITORINFO m{sizeof(m)};
            GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &m);
            const int dpi = view::window_dpi(h);
            limits->ptMinTrackSize.x = std::min<LONG>(MulDiv(740, dpi, 96), m.rcWork.right - m.rcWork.left);
            limits->ptMinTrackSize.y = std::min<LONG>(MulDiv(455, dpi, 96), m.rcWork.bottom - m.rcWork.top);
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (main_window)
                view::theme_changed();
            break;
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU && (lp == 'o' || lp == 'O')) {
                POINT p{0, 0};
                ClientToScreen(h, &p);
                TrackPopupMenu(options, TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, h, nullptr);
                return 0;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wp) >= view::Home && LOWORD(wp) <= view::Cheats) {
                show_page(LOWORD(wp));
                return 0;
            }
            if (LOWORD(wp) == 135 || LOWORD(wp) == 137) {      // Cheats… and Back to Gameplay
                show_page(LOWORD(wp) == 135 ? view::Cheats : view::Gameplay);
                return 0;
            }
            if (LOWORD(wp) == 136 && !standalone) {            // Open saves folder: the memory cards' folder
                auto folder = graphics_file().parent_path() / L"Memory Cards";
                if (!fs::is_directory(folder)) folder = folder.parent_path();
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(h, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                    refresh((L"Open " + folder.wstring() + L" in File Explorer to find your saves.").c_str());
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL && view::current_page() != Page::Home) {
                view::change_page(Page::Home);
                SetFocus(IsWindowEnabled(action) ? action : choose_disc);
                return 0;
            }
            if (LOWORD(wp) == IDOK) click();
            if (LOWORD(wp) == 101) {
                if (standalone)
                    MessageBoxW(h,
                                L"Select Choose RVZ… and open an RVZ, ISO, GCM or GCZ image made from your European "
                                L"GameCube disc (GXRP08).\n\n"
                                L"Choose a writable folder. Portable keeps the game and saves together. Standard "
                                L"adds a Start menu shortcut and stores your saves in your Windows profile.\n\n"
                                L"Allow about 5 GB beyond the disc image and internet access for the first build. "
                                L"If the game is already installed, select Use existing installation… on Home.",
                                L"Setup Guide", MB_OK | MB_ICONINFORMATION);
                else
                    open_text(h, source / L"README.md");
            }
            if (LOWORD(wp) == 102) open_text(h, log_path);
            if (LOWORD(wp) == 123 && !standalone && !child && !reserved) {
                wchar_t system[MAX_PATH];
                if (!GetSystemDirectoryW(system,MAX_PATH)) throw std::runtime_error("Cannot locate Windows PowerShell.");
                start({(fs::path(system)/L"WindowsPowerShell/v1.0/powershell.exe").wstring(),L"-NoLogo",L"-NoProfile",L"-ExecutionPolicy",
                       L"Bypass",L"-STA",L"-File",(source/L"scripts/texture_packs.ps1").wstring(),L"-PackRoot",
                       (graphics_file().parent_path()/L"Texture Packs").wstring()},false,false,L"texture-packs.log");
                refresh(L"Managing texture packs."); SetTimer(h,1,300,nullptr);
            }
            if (LOWORD(wp) == 108 && !child && !reserved && ready(region)) {
                start({(region / L"native/wiiboot.exe").wstring(), L"--configure-controls", controls_file(region).wstring()},
                      false, false, L"controls.log");
                refresh(L"Editing keys.");
                SetTimer(h, 1, 300, nullptr);
            }
            if (LOWORD(wp) == 103 && !managed && !child && !reserved) {
                if (standalone) {
                    auto installed = bundle::install(L"Existing");
                    if (!installed.empty()) {
                        bundle::open_launcher(installed);
                        DestroyWindow(h);
                    }
                } else click(false, true);
            }
            if (LOWORD(wp) == 104 && !managed && !child && !reserved) {
                if (!updates::configured()) {
                    if (reinterpret_cast<INT_PTR>(ShellExecuteW(h, L"open",
                            L"https://github.com/desmou/MMXCMRecomp/releases", nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                        refresh(L"Open github.com/desmou/MMXCMRecomp/releases in a browser to check for updates.");
                }
                else if (install_location()) updates::check(h, true);
            }
            if (LOWORD(wp) == 105 && updates::configured()) {
                updates::set_automatic(!updates::automatic());
                if (!updates::automatic()) updates::cancel();
                refresh();
            }
            if (LOWORD(wp) == 106 || LOWORD(wp) == 151)
                click(true);
            if (LOWORD(wp) == 107 && !child && !reserved && install_location({}, true, true)) {
                read_graphics();
                refresh();
            }
            if (HIWORD(wp) == CBN_SELCHANGE && !child && !standalone) {
                const int id = LOWORD(wp);
                if (id == 111) SendMessageW(render_scale, CB_SETCURSEL, 0, 0);
                if ((id >= 110 && id <= 122) || (id >= 124 && id <= 129) || id == 131 || id == 132) save_graphics();
                // the key file's three
                if (id == 130 && selected(prompts) >= 0 && selected(prompts) < 6)
                    write_key(controls_file(region), "Button prompts", prompt_words[selected(prompts)]);
                if (id == 133 && SendMessageW(dead_zone, CB_GETCURSEL, 0, 0) >= 0)
                    write_key(controls_file(region), "Dead Zone", dead_zone_text(selected(dead_zone)));
                if (id == 134) write_key(controls_file(region), "Invert camera", selected(invert_camera) == 1 ? "On" : "Off");
            }
            return 0;
        case WM_APP + 1:
            if (!standalone && !install_location()) return 0;
            if (!pending_disc.empty()) click(true, false, pending_disc);
            else if (!managed && !standalone && !ready(region) && !previous.empty() && !fs::exists(root / L"setup.log"))
                click(false, true);
            if (IsWindow(h) && !child && !standalone) updates::check(h, false);
            return 0;
        case WM_COPYDATA: {
            auto packet = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (packet->dwData != 1 || !packet->lpData || packet->cbData > 65536 || packet->cbData < sizeof(wchar_t) ||
                packet->cbData % sizeof(wchar_t) || child || reserved) return FALSE;
            auto str = static_cast<const wchar_t*>(packet->lpData);
            std::wstring path(str, packet->cbData / sizeof(wchar_t));
            if (path.back() != L'\0') return FALSE;
            path.pop_back();
            if (path.find(L'\0') != std::wstring::npos || !fs::path(path).is_absolute() || !fs::is_regular_file(path)) return FALSE;
            pending_disc = path;
            PostMessageW(h, WM_APP + 2, 0, 0);
            return TRUE;
        }
        case WM_APP + 2:
            click(true, false, pending_disc);
            return 0;
        case updates::reserve_install:
            if (child || !updates::owns_check(static_cast<DWORD>(wp))) return FALSE;
            reserved = true;
            refresh(L"Installing the launcher update…");
            SetTimer(h, 2, 500, nullptr);
            return TRUE;
        case updates::installer_started:
            if (reserved && updates::owns_check(static_cast<DWORD>(wp))) DestroyWindow(h);
            return 0;
        case WM_TIMER:
            if (wp == 2) {
                if (!updates::running()) { KillTimer(h, 2); reserved = false; refresh(); }
                return 0;
            }
            if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
                DWORD code = finish();
                KillTimer(h, 1);
                ShowWindow(h, SW_RESTORE);
                read_graphics();
                refresh(code ? L"The process stopped. Open Log for the error." :
                        preparing ? L"Setup complete. Select Play." : nullptr);
                if (code && preparing) build_progress(true);
                updates::check(h, false);
            } else if (child && preparing) build_progress();
            return 0;
        case WM_CLOSE:
            if (child && !preparing) { ShowWindow(h, SW_MINIMIZE); return 0; }
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            if (options)
                DestroyMenu(options);
            view::destroy();
            updates::cancel();
            if (setup_job) { CloseHandle(setup_job); setup_job = nullptr; }
            PostQuitMessage(0);
            return 0;
        }
    } catch (const std::exception& e) { MessageBoxA(h, e.what(), "Command Mission Recomp", MB_ICONERROR); }
    return DefWindowProcW(h, msg, wp, lp);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int n = 0;
    auto raw = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!raw) return 1;
    std::vector<std::wstring> args(raw + 1, raw + n);
    LocalFree(raw);
    try {
        paths();
        if (managed && !args.empty() && (args[0] == L"--apply-update" || args[0] == L"--install" ||
                args[0] == L"--check-release" || args[0] == L"/S")) {
            std::fprintf(stderr, "RecompLauncher manages this installation and its updates.\n");
            return 2;
        }
        if (args.size() == 5 && args[0] == L"--apply-update" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute()) {
            // The portable launcher and the updater DLL may both be locked until these processes exit.
            for (size_t i : {3, 4}) {
                DWORD pid = std::stoul(args[i]);
                HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, pid);
                if (!old && GetLastError() == ERROR_INVALID_PARAMETER) continue;
                if (!old) throw std::runtime_error("Windows could not wait for the open launcher to exit.");
                DWORD result = WaitForSingleObject(old, 30000);
                CloseHandle(old);
                if (result != WAIT_OBJECT_0) throw std::runtime_error("Close the running launcher and retry the update.");
            }
            bundle::open_launcher(bundle::install(args[1], args[2]));
            return 0;
        }
        // Previously released WinSparkle launchers pass the original installer arguments.
        if (args == std::vector<std::wstring>{L"/S", L"/RELAUNCH"}) {
            auto installed = bundle::install(L"Standard");
            for (int i = 0; i < 100; ++i) {
                HANDLE running = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CommandMissionRecompLauncher");
                if (!running) break;
                CloseHandle(running);
                Sleep(100);
            }
            bundle::open_launcher(installed);
            return 0;
        }
        if (args.size() == 3 && args[0] == L"--install" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute())
            return bundle::install(args[1], args[2]).empty() ? 1 : 0;
        if (args.size() == 4 && args[0] == L"--check-release")
            return updates::worker(reinterpret_cast<HWND>(std::stoull(args[1])), args[2] == L"manual", std::stoul(args[3]));
        find_previous(root.parent_path(), previous);
        if (!previous_installations.empty() && previous_installations != root.parent_path())
            find_previous(previous_installations, previous);
        if (managed && !args.empty() && args[0] == L"--prepare-content") return managed_prepare(args);
        if (managed && !args.empty() && args[0] == L"--play") return managed_play(args);
        if (args.size() == 2 && args[0] == L"--setup-disc") pending_disc = fs::absolute(args[1]);
        else if (!args.empty()) {
            if (args[0] == L"--prepare" && (args.size() == 2 || (args.size() == 4 && args[2] == L"--dolphin-sys")))
                start(setup(args[1], args.size() == 4 ? fs::path(args[3]) : fs::path{}), true);
            else if (args[0] == L"--update-game" && ready(region) && args.size() == 1) return 0;
            else if (args[0] == L"--update-game" && !previous.empty() &&
                     (args.size() == 1 || (args.size() == 3 && args[1] == L"--dolphin-sys")))
                start(setup(previous, args.size() == 3 ? fs::path(args[2]) : fs::path{}, true), true);
            else if (args[0] == L"--verify" && args.size() == 1) start(game(L"en", true), false, true);
            else throw std::runtime_error("Use --prepare IMAGE for first setup, --update-game to rebuild an installation, or --verify.");
            WaitForSingleObject(child, INFINITE);
            return int(finish());
        }
        if (pending_disc.empty() && !portable && updates::open_installed_version()) return 0;
        std::wstring window_class = L"CommandMissionRecompLauncher";
        if (portable) {
            auto folder = source.parent_path().wstring();
            CharLowerBuffW(folder.data(), static_cast<DWORD>(folder.size()));
            window_class += L".Portable." + std::to_wstring(std::hash<std::wstring>{}(folder));
        }
        HANDLE single = CreateMutexW(nullptr, FALSE, (L"Local\\" + window_class).c_str());
        if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (auto other = FindWindowW(window_class.c_str(), nullptr)) {
                ShowWindow(other, SW_RESTORE); SetForegroundWindow(other);
                if (!pending_disc.empty()) {
                    auto path = pending_disc.wstring();
                    COPYDATASTRUCT packet{1, static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)), path.data()};
                    SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&packet), SMTO_ABORTIFHUNG, 2000, nullptr);
                }
            }
            return 0;
        }
        view::enable_dpi();
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance;
        auto window_icon = [&](int width, int height) {
            return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                 GetSystemMetrics(width), GetSystemMetrics(height), LR_SHARED));
        };
        wc.hIcon = window_icon(SM_CXICON, SM_CYICON);
        wc.hIconSm = window_icon(SM_CXSMICON, SM_CYSMICON);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = nullptr;
        wc.lpszClassName = window_class.c_str();
        if (!RegisterClassExW(&wc)) return 1;
        const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        const RECT r = view::initial_bounds(style);
        auto h = CreateWindowW(wc.lpszClassName, L"Command Mission Recomp " MMXCM_VERSION_W, style, r.left, r.top,
                               r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr);
        if (!h) return 1;
        ShowWindow(h, show);
        PostMessageW(h, WM_APP + 1, 0, 0);
        SetFocus(IsWindowEnabled(action) ? action : choose_disc);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd) {
                wchar_t cls[16]{};
                GetClassNameW(msg.hwnd, cls, 16);
                if (_wcsicmp(cls, L"BUTTON") == 0) {
                    SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
                    continue;
                }
            }
            if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        return 0;
    } catch (const std::exception& e) {
        if (args.empty() || (!managed && (args[0] == L"--setup-disc" || args[0] == L"--apply-update" || args[0] == L"/S")))
            MessageBoxA(nullptr, e.what(), "Command Mission Recomp", MB_ICONERROR);
        else std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
