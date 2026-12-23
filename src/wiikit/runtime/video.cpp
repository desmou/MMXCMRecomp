// wiikit runtime — the renderer: a window, and the GX record drawn with OpenGL.
//
// It runs on the host's main thread, which owns the window and the GL
// context; the game runs on its own threads and hands over its GX record
// (video.h) in chunks, at most --frames-ahead frames ahead. The renderer keeps a mirror
// of the BP and XF registers from the record and turns each draw into GL
// state and a program generated from the TEV configuration (gxshader.cpp).
//
// The EFB is a framebuffer of 640 x 528 (times --scale), stored top row
// first as on the console. EFB copies stay on the host GPU: to the XFB they
// become the frames VI shows, by address; to textures they are converted to
// what the target format would decode to, and the game's later binds of that
// address find them (gx.cpp). On each VI retrace the XFB that VI's top-field
// register names is presented on a 4:3 or 16:9 screen (SYSCONF), as large as
// the window allows.
#include "video.h"
#include "control_bindings.h"
#include "default_keys.h"
#include "frame_times.h"
#include "gl.h"
#include "gl_msaa.h"
#include "hdr_output.h"
#include "texture_packs.h"
#include "gx_motion.h"
#include "rt.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <string_view>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define WIIKIT_GL_DEFINE(T, n) T n = nullptr;
WIIKIT_GL_FUNCS(WIIKIT_GL_DEFINE)
#undef WIIKIT_GL_DEFINE

std::string gx_shader_key(const uint32_t* bp, const uint32_t* xf, uint8_t vflags);

namespace {

VideoOptions opt;
constexpr int EFB_W = 640, EFB_H = 528;
using Clock = std::chrono::steady_clock;

// ---- the queue from the game ------------------------------------------------------------------
struct Chunk { std::vector<uint8_t> data; int frames; bool readback = false; uint32_t copy = 0; };   // copy: video_copy_read's
std::mutex qmx;
std::condition_variable q_space;
std::deque<Chunk> q;
std::vector<std::vector<uint8_t>> spare;           // record buffers to reuse (under qmx)
int q_frames = 0;
SDL_Semaphore* wake = nullptr;
std::atomic<uint32_t> xfb_addr{0}, retraces{0}, vi_lines{480};
std::atomic<int64_t> field_ns{20000000};
// an EFB read-back asked for by the CPU (video_efb_read), done in the queue's order
std::mutex rb_mx;
std::condition_variable rb_cv;
bool rb_ready = false;
std::vector<uint32_t>*rb_argb = nullptr, *rb_z = nullptr;
std::vector<uint8_t>* rb_rgba = nullptr;           // video_copy_read's
int rb_w = 0, rb_h = 0;
std::mutex pad_mx;
PadState pad;
ClassicState classic[4];

// ---- GX state, as the record left it --------------------------------------------------------
uint32_t bp[0x100], xf[0x1058];
uint32_t xf_lo = 0, xf_hi = 0x1058;                // XF words not yet uploaded
int32_t tev_reg[4][4], tev_konst[4][4];

struct PSUniforms {                                // gxshader.cpp's uniform block PS (std140)
    int32_t reg[4][4], konst[4][4], alpha[4];
    float texdim[8][4];
    int32_t indscale[4][4], indmtx[6][4];
    int32_t fogi[4];
    float fogf[4], fogk[3][4];
};

// ---- GL objects -------------------------------------------------------------------------------
SDL_Window* win = nullptr;
struct PixelScale {
    float x, y;
    constexpr PixelScale(float uniform = 1) : x(uniform), y(uniform) {}
    constexpr PixelScale(float x, float y) : x(x), y(y) {}
    bool operator==(const PixelScale&) const = default;
    bool above(float value) const { return std::max(x, y) > value; }
};
PixelScale efb_scale;
int scanout_w = 640, scanout_h = 480;
PictureSize displayed_picture{};
int scaled_x(int x) { return int(std::lround(x * efb_scale.x)); }
int scaled_y(int y) { return int(std::lround(y * efb_scale.y)); }
GLuint efb_fbo, efb_col, efb_dep, copy_fbo, vao, empty_vao, vbo, quad_ibo, xf_ubo, ps_ubo, samplers[8];
GLuint resolved_fbo, ms_color, ms_depth, transfer_prog, overlay_prog;
GLuint downsample_prog;
GLint downsample_output;
int ms_samples = 0;
bool want_highlights = false, has_highlights = false;
GLuint highlight_transfer, hdr_prog;
size_t highlight_bytes = 0;
bool needs_resolve = true, drawable_changed = false, redraw_window = true;
std::atomic<bool> async_draw_done{false};
GraphicsOverlay paint_overlay = nullptr;
// The quick menu over the paused game. Opening lasts until the renderer has finished the frame
// it is drawing; while the page is open no record is executed, and the game waits as its queue fills.
SettingsPage settings_page;
SettingsInput menu_events;       // the quick menu's input since it last took it
enum class Settings { Closed, Opening, Open } settings_state = Settings::Closed;
float settings_aspect = 4.f / 3; // the held picture keeps the shape it was drawn for
bool frame_reached = false;      // exec stopped at the end of a frame
int resumed_frames = 0;          // frames that queued up behind the page: no sign of a slow GPU
bool pad_withheld = false;       // the page has the pad, and then until its buttons are released
ClassicState host_classic;       // channel 1 as the host reads it
controls::AtlasLookup lookup_prompts = nullptr;
TexturePacks texture_packs;
controls::Document prompt_bindings;
controls::PromptProfile prompt_profile;
controls::Labels active_labels;
uint64_t label_revision = 0;
std::atomic<bool> camera_inverted = false;
GraphicsStatus graphics;
int max_samples = 0;
unsigned device_sample_mask = 1;
std::mutex graphics_mutex;
std::optional<GraphicsSettings> requested_graphics;
constexpr const char* mode_names[]{"Original","Hard","Nightmare"};
// The message over the game (IN_GAME_MENU.md): about 2 seconds, 5 when something failed.
std::mutex message_mutex;
VideoMessage current_message;
uint64_t message_until = 0;
std::atomic<bool> quit_requested{false}, quick_menu_requested{false};
constexpr float original_aspect = 4.f / 3, wide_aspect = 16.f / 9, ultrawide_window = 64.f / 27, widest_aspect = 32.f / 9;
// The picture's shape: 4:3, 16:9, or with Ultrawide the window's own between 16:9 and 32:9
float screen_aspect(const GraphicsSettings& s, float w = 0, float h = 0) {
    if (!opt.widescreen && !s.widescreen) return original_aspect;
    if (!s.ultrawide) return wide_aspect;
    if (w <= 0 || h <= 0) {
        int pw = 0, ph = 0;
        if (win) SDL_GetWindowSizeInPixels(win, &pw, &ph);
        w = float(pw), h = float(ph);
    }
    return h > 0 ? std::clamp(w / h, wide_aspect, widest_aspect) : wide_aspect;
}
float picture_aspect = original_aspect;   // the shape the game's frames are drawn for now
GLuint copy_prog;
GLint copy_rect_loc, copy_mode_loc;
constexpr size_t VBO_CAP = 64u << 20;
size_t vbo_off = 0, vbo_quarter = 0;
// The vertex buffer is fenced in quarters. Desktop GL maps the whole ring
// persistently. The GL 4.1 renderer maps each unused range until its vertices are copied.
#ifndef WIIKIT_GL41
uint8_t* vbo_ptr = nullptr;
#endif
GLsync vbo_fence[4] = {};
constexpr size_t VBO_QUARTER = VBO_CAP / 4;
static_assert(65535 * sizeof(GVtx) <= VBO_QUARTER - sizeof(GVtx));
PSUniforms ps_last;
bool ps_valid = false;
#ifdef WIIKIT_GL41
// Separate backing stores let a queued draw keep its matrices and pixel state
// while later draws bind new snapshots. Orphan the store when all slots are used.
struct UniformRing {
    static constexpr size_t slots = 256;
    size_t alignment = 1, next = 0;

    void upload(GLuint buffer, GLuint binding, const void* data, size_t size) {
        const size_t stride = (size + alignment - 1) / alignment * alignment;
        const GLintptr offset = (GLintptr)(next * stride);
        glBindBuffer(GL_UNIFORM_BUFFER, buffer);
        if (next == 0) glBufferData(GL_UNIFORM_BUFFER, slots * stride, nullptr, GL_STREAM_DRAW);
        void* dest = glMapBufferRange(GL_UNIFORM_BUFFER, offset, size,
                                      GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (!dest) rt_die("video: cannot stream GX uniforms");
        std::memcpy(dest, data, size);
        if (!glUnmapBuffer(GL_UNIFORM_BUFFER)) rt_die("video: invalid GX uniform buffer");
        glBindBufferRange(GL_UNIFORM_BUFFER, binding, buffer, offset, size);
        next = (next + 1) % slots;
    }
};
UniformRing xf_ring, ps_ring;
#endif
uint32_t sampler_mode[8][2];
bool sampler_set[8];
int sampler_anisotropy[8];
std::unordered_set<GLuint> generated_mips;

struct Tex {
    GLuint name = 0; int w = 0, h = 0, levels = 0; PixelScale scale;
    std::shared_ptr<GLuint> storage;
    std::shared_ptr<Tex> highlights;
    bool white = false;
    int prompt_scale = 1;
    std::span<const controls::PromptRect> prompts;
    std::shared_ptr<std::vector<uint8_t>> unpainted;   // level 0 as the game drew it, for the Original prompt style
};
struct Xfb : Tex { uint64_t frame = 0; };
std::unordered_map<uint32_t, Tex> texs;            // decoded textures, by id
std::unordered_map<uint32_t, Tex> efb_copies;      // EFB copies to texture, by address
std::unordered_map<uint32_t, Xfb> xfbs;            // EFB copies to the XFB, by address
uint64_t map_src[8];                               // per map: texture id, or 1 << 32 | EFB copy address
uint32_t last_xfb = 0;
struct RegisterState {
    decltype(bp) b; decltype(xf) x; decltype(tev_reg) reg, konst; decltype(map_src) maps;
    void save() {
        std::memcpy(b, bp, sizeof b); std::memcpy(x, xf, sizeof x);
        std::memcpy(reg, tev_reg, sizeof reg); std::memcpy(konst, tev_konst, sizeof konst);
        std::memcpy(maps, map_src, sizeof maps);
    }
    void restore() const {
        std::memcpy(bp, b, sizeof b); std::memcpy(xf, x, sizeof x);
        std::memcpy(tev_reg, reg, sizeof reg); std::memcpy(tev_konst, konst, sizeof konst);
        std::memcpy(map_src, maps, sizeof maps);
        xf_lo = 0; xf_hi = std::size(xf); ps_valid = false;
    }
};
struct EfbTarget {
    GLuint draw = 0, flat = 0, color = 0, depth = 0, ms_col = 0, ms_z = 0;
    PixelScale scale; int samples = 0; bool dirty = true, highlights = false;
    void exchange() {
        std::swap(draw, efb_fbo); std::swap(flat, resolved_fbo); std::swap(color, efb_col);
        std::swap(depth, efb_dep); std::swap(ms_col, ms_color); std::swap(ms_z, ms_depth);
        std::swap(scale, efb_scale); std::swap(samples, ms_samples); std::swap(dirty, needs_resolve);
        std::swap(highlights, has_highlights);
    }
    void release() {
        if (samples) glDeleteFramebuffers(1, &draw);
        glDeleteFramebuffers(1, &flat); glDeleteTextures(1, &color); glDeleteTextures(1, &depth);
        glDeleteRenderbuffers(1, &ms_col); glDeleteRenderbuffers(1, &ms_z);
        *this = {};
    }
};
struct SceneFrame {
    RegisterState start{};
    EfbTarget seed;
    std::vector<uint8_t> commands;
    std::vector<GxPose> poses;
    std::vector<std::array<GLuint, 8>> textures;
    std::unordered_map<GLuint, std::shared_ptr<GLuint>> retained;
    bool complete = false, posed = false, cut = false;
};
SceneFrame recording_scene, display_scene;
std::vector<GxPose> previous_poses;
EfbTarget display_efb;
EfbTarget alternate_efb;
struct EfbRegion { int x, y, w, h; };
std::optional<EfbRegion> xfb_clear;
bool native_only_frame = false;
Clock::time_point catch_up_until;
// When the renderer fell a whole frame behind and has stayed behind (zero while it keeps up), when the
// catch-up began, and until when undisplayed frames draw at the native size.
Clock::time_point behind_since, catch_up_since, reduce_until;
uint64_t reduced_frames = 0;
int consecutive_native_frames = 0;
std::unordered_map<uint32_t, Tex> display_copies;
std::unordered_set<uint32_t> replay_writes;
Xfb intermediate;
Tex previous_output, current_output;
bool replaying = false, scene_moves = false, recording_valid = false;
size_t pose_index = 0;
float previous_weight = 0;
GLuint motion_vbo = 0;
Clock::time_point scene_time;
double source_interval = .020;
float display_refresh = 60;
uint64_t extra_presents = 0, moving_scenes = 0, repeated_presents = 0;
Clock::time_point last_swap;
std::unordered_map<std::string, GLuint> programs;       // by the registers that shape the code (gx_shader_key)
// by the code itself: registers a game rewrites with bits the generator
// ignores give new keys for the same code, and a link costs milliseconds
// (Crystal Bearers: 1 160 keys for 396 programs in its title's first minute)
std::unordered_map<std::string, GLuint> programs_by_source;

struct Counters { uint64_t frames, scanouts, presents, draws, programs, linked, cached; } cnt;
bool dump_ps = false;                              // WIIKIT_SHADERDUMP: log the next uniforms

int32_t s11(uint32_t v) { return (int32_t)((v & 0x7FF) << 21) >> 21; }
int32_t s10(uint32_t v) { return (int32_t)((v & 0x3FF) << 22) >> 22; }
float fx(uint32_t a) { float f; std::memcpy(&f, &xf[a], 4); return f; }

// ---- GL helpers ---------------------------------------------------------------------------------
bool gl_load() {
    bool ok = true;
#define WIIKIT_GL_LOAD(T, n)                                                   \
    n = reinterpret_cast<T>(SDL_GL_GetProcAddress(#n));                        \
    if (!n) { rt_log("video: no %s", #n); ok = false; }
    WIIKIT_GL_FUNCS(WIIKIT_GL_LOAD)
#undef WIIKIT_GL_LOAD
    return ok;
}

// A link in two halves: started, the driver may compile on its own threads
// (GL_KHR_parallel_shader_compile) while the renderer goes on; finished, it
// waits for the driver if it has to.
struct Linking { GLuint p = 0, v = 0, f = 0, g = 0; };
std::unordered_map<GLuint, GLint> raster_locations;
struct VertexUniforms { GLint motion, projection; float x_scale; };
std::unordered_map<GLuint, VertexUniforms> vertex_uniforms;

// GLSL 4.10 sets texture units and uniform block bindings after linking.
// Loading a program binary resets its uniforms as well.
void bind_program_inputs(GLuint program) {
    const GLint motion = glGetUniformLocation(program, "previous_weight");
    if (motion >= 0) {
        GLint projection = glGetUniformLocation(program, "projection_x_scale");
        glProgramUniform1f(program, projection, 1.f);
        vertex_uniforms.emplace(program, VertexUniforms{motion, projection, 1.f});
    }
    GLint raster = glGetUniformLocation(program, "raster");
    if (raster >= 0) raster_locations.emplace(program, raster);
    for (auto [name, binding] : {std::pair{"XFMem", 0u}, {"PS", 1u}}) {
        GLuint index = glGetUniformBlockIndex(program, name);
        if (index != GL_INVALID_INDEX) glUniformBlockBinding(program, index, binding);
    }
    for (int unit = 0; unit < 8; ++unit) {
        char name[] = {'s', char('0' + unit), 0};
        GLint location = glGetUniformLocation(program, name);
        if (location >= 0) glProgramUniform1i(program, location, unit);
    }
}

Linking link_start(const GxShaderSources& s) {
    Linking l;
    auto shader = [](GLenum type, const std::string& src) {
        GLuint sh = glCreateShader(type);
        const char* c = src.c_str();
        glShaderSource(sh, 1, &c, nullptr);
        glCompileShader(sh);
        return sh;
    };
    l.v = shader(GL_VERTEX_SHADER, s.vs);
    l.f = shader(GL_FRAGMENT_SHADER, s.fs);
    l.p = glCreateProgram();
    glAttachShader(l.p, l.v);
    glAttachShader(l.p, l.f);
    if (!s.gs.empty()) {
        l.g = shader(GL_GEOMETRY_SHADER, s.gs);
        glAttachShader(l.p, l.g);
    }
    glProgramParameteri(l.p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);   // for the shader cache
    glLinkProgram(l.p);
    return l;
}

GLuint link_finish(Linking& l, const GxShaderSources& s) {
    GLint ok = 0;
    for (auto [sh, src] : {std::pair<GLuint, const std::string*>{l.v, &s.vs}, {l.f, &s.fs}, {l.g, &s.gs}}) {
        if (!sh) continue;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(sh, sizeof log, nullptr, log);
            rt_log("video: shader does not compile:\n%s\n%s", log, src->c_str());
        }
        glDeleteShader(sh);
    }
    glGetProgramiv(l.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(l.p, sizeof log, nullptr, log);
        rt_log("video: program does not link: %s", log);
        glDeleteProgram(l.p);
        return 0;
    }
    bind_program_inputs(l.p);
    return l.p;
}

GLuint link(const GxShaderSources& s) {
    Linking l = link_start(s);
    return link_finish(l, s);
}

// The shader cache: each program linked is kept on disk as the driver's
// binary (VideoOptions::shader_cache, EXTRACT_DIR/../shadercache), named by
// a hash of its source and of the driver. The next time the game asks for
// it, it loads in microseconds where a link takes milliseconds: a scene seen
// once no longer stutters the first time it is drawn again. A driver that
// changed gives other names; one that refuses a binary gets the program
// linked anew.
uint64_t source_hash(const std::string& source) {
    static const std::string driver = std::string((const char*)glGetString(GL_RENDERER)) + '\0' +
                                      (const char*)glGetString(GL_VERSION) + '\0';
    uint64_t h = 0xCBF29CE484222325ull;                                  // FNV-1a
    for (const std::string* s : {&driver, &source})
        for (unsigned char ch : *s) h = (h ^ ch) * 0x100000001B3ull;
    return h;
}

std::string cache_path(uint64_t hash) {
    char name[32];
    std::snprintf(name, sizeof name, "/%016llx.bin", (unsigned long long)hash);
    return opt.shader_cache + name;
}

GLuint load_program(uint64_t hash) {
    if (opt.shader_cache.empty()) return 0;
    FILE* f = std::fopen(cache_path(hash).c_str(), "rb");
    if (!f) return 0;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    if (data.size() <= 4) return 0;
    GLenum format;
    std::memcpy(&format, data.data(), 4);
    GLuint p = glCreateProgram();
    glProgramBinary(p, format, data.data() + 4, (GLsizei)(data.size() - 4));
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    bind_program_inputs(p);
    return p;
}

void save_program(GLuint p, uint64_t hash) {
    if (opt.shader_cache.empty()) return;
    static bool made = false;
    if (!made) { made = true; std::error_code ec; std::filesystem::create_directories(opt.shader_cache, ec); }
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0) return;
    std::vector<uint8_t> data(4 + (size_t)len);
    GLenum format = 0;
    glGetProgramBinary(p, len, nullptr, &format, data.data() + 4);
    std::memcpy(data.data(), &format, 4);
    if (FILE* f = std::fopen(cache_path(hash).c_str(), "wb")) {
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
}

void bind_texture(unsigned unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

GLuint make_texture(int w, int h, int levels, GLenum format) {
    GLuint texture;
    glGenTextures(1, &texture);
    bind_texture(8, texture); // maps 0–7 remain available to the GX texture units
    const bool depth = format == GL_DEPTH_COMPONENT32F;
    const bool packed = format == GL_DEPTH32F_STENCIL8;
    for (int l = 0; l < levels; ++l)
        glTexImage2D(GL_TEXTURE_2D, l, format, std::max(1, w >> l), std::max(1, h >> l), 0,
                     packed ? GL_DEPTH_STENCIL : depth ? GL_DEPTH_COMPONENT : GL_RGBA,
                     packed ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : depth ? GL_FLOAT : GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return texture;
}

bool original_prompts = false;   // what the prompt textures hold now
controls::Style active_style = controls::Style::Keyboard;   // which pictures the labels are drawn with

// Replace the non-blue shape at the centre of a prompt rectangle with the blue of its row, so a
// button can be drawn in place of the game's symbol inside one of its blue boxes.
void erase_prompt_symbol(std::vector<uint8_t>& rgba, int w, int h) {
    auto blue = [&](size_t p) { return rgba[p*4 + 2] > rgba[p*4] + 40; };
    std::vector<uint8_t> shape(size_t(w) * h);
    std::vector<std::pair<int, int>> stack{{w / 2, h / 2}};
    while (!stack.empty()) {
        auto [x, y] = stack.back();
        stack.pop_back();
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        const size_t p = size_t(y) * w + x;
        if (shape[p] || blue(p)) continue;
        shape[p] = 1;
        stack.insert(stack.end(), {{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}});
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!shape[size_t(y) * w + x]) continue;
            int end = x;
            while (end < w && shape[size_t(y) * w + end]) ++end;
            const int left = x - 1, right = end;
            const bool has_left = left >= 0 && blue(size_t(y) * w + left), has_right = right < w && blue(size_t(y) * w + right);
            for (int i = x; i < end; ++i) {
                const float t = has_left && has_right ? float(i - left) / float(right - left) : has_right ? 1.f : 0.f;
                for (int c = 0; c < 4; ++c) {
                    const float a = has_left ? rgba[(size_t(y) * w + left) * 4 + c] : 0.f;
                    const float b = has_right ? rgba[(size_t(y) * w + right) * 4 + c] : a;
                    rgba[(size_t(y) * w + i) * 4 + c] = uint8_t(std::lround(has_left || has_right ? (has_left ? a : b) * (1 - t) + b * t
                                                                                                 : rgba[(size_t(y) * w + i) * 4 + c]));
                }
            }
            x = end;
        }
}

void paint_prompt_texture(const Tex& texture, const controls::Labels* previous = nullptr) {
    if (texture.prompts.empty()) return;
    bind_texture(8, texture.name);
    for (const auto& r : texture.prompts) {
        const int k=texture.prompt_scale;
        if (original_prompts) {
            if (!texture.unpainted) continue;
            glPixelStorei(GL_UNPACK_ROW_LENGTH, texture.w);
            glTexSubImage2D(GL_TEXTURE_2D, 0, r.x*k, r.y*k, r.w*k, r.h*k, GL_RGBA, GL_UNSIGNED_BYTE,
                            texture.unpainted->data() + (size_t(r.y)*k*texture.w + size_t(r.x)*k) * 4);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            continue;
        }
        if (previous && (*previous)[r.action] == active_labels[r.action]) continue;
        auto badge = controls::render_prompt(active_labels[r.action], r.w*k, r.h*k, active_style, r.over || r.erase);
        if ((r.over || r.erase) && texture.unpainted) {
            std::vector<uint8_t> art(size_t(r.w*k) * r.h*k * 4);
            for (int y = 0; y < r.h*k; ++y)
                std::memcpy(&art[size_t(y) * r.w*k * 4], texture.unpainted->data() + ((size_t(r.y*k + y))*texture.w + r.x*k) * 4,
                            size_t(r.w*k) * 4);
            if (r.erase) erase_prompt_symbol(art, r.w*k, r.h*k);
            // Blend the button over the game's own pixels, so the frame around it stays.
            for (int y = 0; y < r.h*k; ++y) for (int x = 0; x < r.w*k; ++x) {
                uint8_t* top = &badge[(size_t(y)*r.w*k + x) * 4];
                const uint8_t* base = &art[(size_t(y)*r.w*k + x) * 4];
                const int a = top[3], b = base[3] * (255 - a) / 255, total = a + b;
                for (int c = 0; c < 3; ++c) top[c] = uint8_t(total ? (top[c]*a + base[c]*b) / total : 0);
                top[3] = uint8_t(total);
            }
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, r.x*k, r.y*k, r.w*k, r.h*k, GL_RGBA, GL_UNSIGNED_BYTE, badge.data());
    }
}

void refresh_prompt_labels() {
    auto labels = prompt_profile.labels();
    const bool original = prompt_profile.override_style == controls::Style::Original;
    const auto style = prompt_profile.shown_style();
    // Xbox and Switch share the letters A, B, X and Y but not their pictures.
    if (labels == active_labels && original == original_prompts && style == active_style) return;
    const bool all = original != original_prompts || style != active_style;
    original_prompts = original;
    active_style = style;
    active_labels.swap(labels);
    ++label_revision;
    for (const auto& [id, t] : texs) paint_prompt_texture(t, all ? nullptr : &labels);
    if (std::getenv("WIIKIT_GRAPHICS_TRACE"))
        rt_log("controls: prompt style %s, A=%s B=%s", controls::style_names[int(original ? controls::Style::Original : style)],
               active_labels[controls::A].c_str(), active_labels[controls::B].c_str());
}

void ensure_tex(Tex& t, int w, int h, int levels) {
    if (t.name && t.w == w && t.h == h && t.levels == levels && t.storage.use_count() == 1) return;
    t.name = make_texture(w, h, levels, GL_RGBA8);
    t.storage.reset(new GLuint(t.name), [](GLuint* name) {
        generated_mips.erase(*name);
        glDeleteTextures(1, name);
        delete name;
    });
    t.w = w; t.h = h; t.levels = levels;
}

void APIENTRY gl_debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    rt_log("gl: %s%s", type == GL_DEBUG_TYPE_ERROR ? "error: " : "", msg);
}

// ---- the EFB copy pass --------------------------------------------------------------------------
const char* FULLSCREEN_VS = R"(#version 410 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* SCREEN_VS = R"(#version 410 core
out vec2 uv;
void main() {
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)";
const char* TRANSFER_FS = R"(#version 410 core
in vec2 uv; uniform sampler2D color_image, depth_image; out vec4 color;
void main() { color = texture(color_image, uv); gl_FragDepth = texture(depth_image, uv).r; }
)";
const char* OVERLAY_FS = R"(#version 410 core
in vec2 uv; uniform sampler2D color_image; out vec4 color;
void main() { color = texture(color_image, vec2(uv.x, 1.0 - uv.y)); }
)";
// Exact pixel-area average for the 150% and 200% modes. A destination pixel
// intersects at most three source texels per axis, including fractional edges.
const char* DOWNSAMPLE_FS = R"(#version 410 core
in vec2 uv; uniform sampler2D image; uniform ivec4 output_dims; out vec4 color;
void main() {
    ivec2 size = textureSize(image, 0);
    vec2 extent = min(vec2(2.0), vec2(size) / vec2(output_dims.xy));
    vec2 center = vec2(uv.x, 1.0 - uv.y) * vec2(size);
    vec2 lo = center - extent * 0.5, hi = center + extent * 0.5;
    ivec2 base = ivec2(floor(lo));
    color = vec4(0);
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) {
        ivec2 p = base + ivec2(x,y);
        vec2 overlap = max(vec2(0), min(hi, vec2(p+1)) - max(lo, vec2(p)));
        color += texelFetch(image, clamp(p, ivec2(0), size-1), 0) * overlap.x * overlap.y;
    }
    color /= extent.x * extent.y;
}
)";

void resolve_efb() {
    if (!ms_samples || !needs_resolve) return;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_fbo);
    glBlitFramebuffer(0, 0, scaled_x(EFB_W), scaled_y(EFB_H), 0, 0, scaled_x(EFB_W), scaled_y(EFB_H),
                      GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (has_highlights ? GL_STENCIL_BUFFER_BIT : 0), GL_NEAREST);
    needs_resolve = false;
}

void resolve_region(int x, int y, int w, int h, GLbitfield mask) {
    if (!ms_samples || !needs_resolve || w <= 0 || h <= 0) return;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, efb_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_fbo);
    glBlitFramebuffer(x, y, x+w, y+h, x, y, x+w, y+h, mask, GL_NEAREST);
}

const MultisampleTargets& multisample_targets() {
    static const MultisampleTargets api(SDL_GL_GetProcAddress);
    return api;
}

void transfer_efb(GLuint color, GLuint depth, int width, int height, const EfbRegion* region = nullptr) {
    glViewport(0, 0, width, height);
    if (region) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(scaled_x(region->x), scaled_y(region->y),
                  scaled_x(region->x + region->w) - scaled_x(region->x), scaled_y(region->y + region->h) - scaled_y(region->y));
    } else glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND); glDisable(GL_COLOR_LOGIC_OP); glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1); glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS);
    glUseProgram(transfer_prog);
    bind_texture(0, color); bind_texture(1, depth);
    glBindSampler(0, 0); glBindSampler(1, 0);
    glBindVertexArray(empty_vao); glDrawArrays(GL_TRIANGLES, 0, 3); glBindVertexArray(vao);
}

// Allocate the replacement first. An unsuccessful change leaves the old EFB,
// its cached copies and the last displayed image available to the game.
bool replace_efb(PixelScale scale, int samples, bool report = true) {
    const int width = std::lround(EFB_W * scale.x), height = std::lround(EFB_H * scale.y);
    GLuint flat, multi = 0, renderbuffers[2]{};
    GLuint color = make_texture(width, height, 1, GL_RGBA8);
    GLuint depth = make_texture(width, height, 1, want_highlights ? GL_DEPTH32F_STENCIL8 : GL_DEPTH_COMPONENT32F);
    glGenFramebuffers(1, &flat);
    glBindFramebuffer(GL_FRAMEBUFFER, flat);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, want_highlights ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok && samples) ok = multisample_targets().allocate(width, height, samples, multi, renderbuffers, want_highlights);
    if (!ok) {
        glDeleteTextures(1, &color); glDeleteTextures(1, &depth);
        glDeleteFramebuffers(1, &flat); glDeleteFramebuffers(1, &multi);
        glDeleteRenderbuffers(2, renderbuffers);
        glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
        return false;
    }
    if (efb_fbo) resolve_efb();
    glBindFramebuffer(GL_FRAMEBUFFER, multi ? multi : flat);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glDepthMask(GL_TRUE);
    if (want_highlights) glClear(GL_STENCIL_BUFFER_BIT);
    if (efb_fbo) {
        transfer_efb(efb_col, efb_dep, width, height);
        glDeleteTextures(1, &efb_col); glDeleteTextures(1, &efb_dep);
        if (ms_samples) glDeleteFramebuffers(1, &efb_fbo);
        glDeleteFramebuffers(1, &resolved_fbo);
        glDeleteRenderbuffers(1, &ms_color); glDeleteRenderbuffers(1, &ms_depth);
    } else {
        glClearColor(0, 0, 0, 1); glClearDepth(1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    resolved_fbo = flat; efb_fbo = multi ? multi : flat;
    efb_col = color; efb_dep = depth; ms_color = renderbuffers[0]; ms_depth = renderbuffers[1];
    ms_samples = samples; efb_scale = scale; needs_resolve = true; has_highlights = want_highlights;
    if (report) rt_log("video: internal resolution x%g by %g (EFB %d x %d), MSAA %d", scale.x, scale.y, width, height, samples);
    return true;
}

bool select_efb(PixelScale scale, int& samples) {
    const int requested = samples;
    unsigned mask = device_sample_mask;
    for (;;) {
        int n = available_samples(requested, mask);
        if ((efb_fbo && scale == efb_scale && n == ms_samples && has_highlights == want_highlights) || replace_efb(scale, n)) {
            if (n != requested) rt_log("video: %dx MSAA unavailable at %d x %d, using %dx", requested,
                                       scaled_x(EFB_W), scaled_y(EFB_H), n);
            samples = n;
            return true;
        }
        if (!n) return false;
        mask &= ~(1u << n);
    }
}

// what a copy to each texture copy format (Dolphin's EFBCopyFormat numbering)
// reads back as when the game samples it
const char* COPY_FS = R"(#version 410 core
uniform sampler2D efb_color;
uniform sampler2D efb_depth;
uniform ivec4 u_rect;   // source x, y (EFB pixels at scale), half size, -
uniform ivec4 u_mode;   // format, from depth, intensity, EFB has alpha
out vec4 o;
vec4 src(ivec2 p) {
    if (u_mode.y != 0) {
        uint z = uint(clamp(texelFetch(efb_depth, p, 0).r, 0.0, 1.0) * 16777215.0);
        return vec4(float(z >> 16), float((z >> 8) & 255u), float(z & 255u), 255.0) / 255.0;
    }
    vec4 c = texelFetch(efb_color, p, 0);
    if (u_mode.w == 0) c.a = 1.0;
    return c;
}
float q(float v, float n) { return floor(v * n + 0.5) / n; }
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c;
    if (u_rect.z != 0) {
        ivec2 s = u_rect.xy + p * 2;
        c = (src(s) + src(s + ivec2(1, 0)) + src(s + ivec2(0, 1)) + src(s + ivec2(1, 1))) * 0.25;
    } else {
        c = src(u_rect.xy + p);
    }
    float i = (u_mode.z != 0 && u_mode.y == 0) ? clamp(0.257 * c.r + 0.504 * c.g + 0.098 * c.b + 16.0 / 255.0, 0.0, 1.0) : c.r;
    switch (u_mode.x) {
    case 0: o = vec4(q(i, 15.0)); break;                                  // R4 / Z4
    case 1: case 8: o = vec4(i); break;                                   // R8 / Z8
    case 2: o = vec4(vec3(q(i, 15.0)), q(c.a, 15.0)); break;              // RA4
    case 3: o = u_mode.y != 0 ? vec4(c.ggg, c.r) : vec4(vec3(i), c.a); break;   // RA8 / Z16
    case 4: o = vec4(q(c.r, 31.0), q(c.g, 63.0), q(c.b, 31.0), 1.0); break;
    case 5: o = c.a >= 0.875 ? vec4(q(c.r, 31.0), q(c.g, 31.0), q(c.b, 31.0), 1.0)
                             : vec4(q(c.r, 15.0), q(c.g, 15.0), q(c.b, 15.0), q(c.a, 7.0)); break;
    case 7: o = vec4(c.a); break;                                         // A8
    case 9: o = vec4(c.g); break;                                         // G8 / Z8M
    case 10: o = vec4(c.b); break;                                        // B8 / Z8L
    // RG8 and GB8 are two channels in an IA8-shaped texture: the second
    // channel first in memory, so it is the alpha (read as IA8: RG8 is
    // I = R, A = G; GB8 is I = G, A = B). A colour-grading pass reads G as
    // the intensity and B as the alpha of a GB8 copy, as Dolphin encodes it.
    case 11: o = vec4(c.rrr, c.g); break;                                 // RG8
    case 12: o = u_mode.y != 0 ? vec4(c.bbb, c.g) : vec4(c.ggg, c.b); break;   // Z16L / GB8
    default: o = c; break;                                                // RGBA8 / Z24X8
    }
}
)";

// ---- register side effects ----------------------------------------------------------------------
void efb_clear(int x, int y, int w, int h) {
    bool has_alpha = (bp[0x43] & 7) == 1;
    bool cu = bp[0x41] >> 3 & 1, au = bp[0x41] >> 4 & 1, zu = bp[0x40] >> 4 & 1;
    if (!cu && !au && !zu) return;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(scaled_x(x), scaled_y(y), scaled_x(x + w) - scaled_x(x), scaled_y(y + h) - scaled_y(y));
    needs_resolve = true;
    glColorMask(cu, cu, cu, au || !has_alpha);
    glDepthMask(zu);
    float a = (bp[0x4F] >> 8 & 255) / 255.0f, r = (bp[0x4F] & 255) / 255.0f;
    float g = (bp[0x50] >> 8 & 255) / 255.0f, b = (bp[0x50] & 255) / 255.0f;
    glClearColor(r, g, b, has_alpha ? a : 1.0f);
    glClearDepth((bp[0x51] & 0xFFFFFF) / 16777215.0);
    glClear((cu || au ? GL_COLOR_BUFFER_BIT : 0) | (zu ? GL_DEPTH_BUFFER_BIT : 0) |
            (cu && has_highlights ? GL_STENCIL_BUFFER_BIT : 0));
}

// The tag follows the XFB address just like its color. The PBO stays on the
// graphics device. CPU EFB reads and textures sampled by the game retain SDR.
void copy_highlights(Xfb& xfb, int x, int y) {
    if (!has_highlights) { xfb.highlights.reset(); return; }
    if (!xfb.highlights || xfb.highlights.use_count() > 1) xfb.highlights = std::make_shared<Tex>();
    auto& mask = *xfb.highlights;
    ensure_tex(mask, xfb.w, xfb.h, 1);
    resolve_region(x, y, xfb.w, xfb.h, GL_STENCIL_BUFFER_BIT);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved_fbo);
    if (!highlight_transfer) glGenBuffers(1, &highlight_transfer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, highlight_transfer);
    const auto bytes = size_t(xfb.w) * xfb.h;
    if (bytes > highlight_bytes) {
        glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_COPY);
        highlight_bytes = bytes;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x, y, xfb.w, xfb.h, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, highlight_transfer);
    bind_texture(8, mask.name);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, xfb.w, xfb.h, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
}

// WIIKIT_EFBDUMP=N: the EFB as PNGs during frame N (counted in XFB copies):
// before each EFB copy, and every WIIKIT_EFBDUMP_EVERY draws (debugging)
long efb_dump_frame = std::getenv("WIIKIT_EFBDUMP") ? std::atol(std::getenv("WIIKIT_EFBDUMP")) : -1;
long efb_dump_every = std::getenv("WIIKIT_EFBDUMP_EVERY") ? std::atol(std::getenv("WIIKIT_EFBDUMP_EVERY")) : 0;
bool efb_dumping() { return !replaying && (long)cnt.frames == efb_dump_frame; }
void efb_dump(const char* tag) {
    static int k = 0;
    resolve_efb();
    std::vector<uint8_t> px((size_t)scaled_x(EFB_W) * scaled_y(EFB_H) * 4);   // top row first, as the EFB is kept
    bind_texture(8, efb_col);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    char name[160];
    std::snprintf(name, sizeof name, "efb_%ld_%04d_%s.png", efb_dump_frame, k++, tag);
    write_png(name, scaled_x(EFB_W), scaled_y(EFB_H), px.data());
}

void efb_copy(uint32_t v) {
    int x = (int)(bp[0x49] & 0x3FF), y = (int)(bp[0x49] >> 10 & 0x3FF);
    int w = (int)(bp[0x4A] & 0x3FF) + 1, h = (int)(bp[0x4A] >> 10 & 0x3FF) + 1;
    uint32_t dest = (bp[0x4B] & 0xFFFFFF) << 5;
    glDisable(GL_SCISSOR_TEST);
    if (efb_dumping()) {
        char tag[64];
        std::snprintf(tag, sizeof tag, "copy_%06X_%d_%d_%dx%d", v, x, y, w, h);
        efb_dump(tag);
    }
    if (v >> 14 & 1) {                                           // to the XFB
        if (!replaying) {
            xfb_clear.reset();
            const bool color = (bp[0x41] & 8) && ((bp[0x41] & 16) || (bp[0x43] & 7) != 1);
            if ((v & (1 << 11)) && color && (bp[0x40] & 16) && x < EFB_W && y < EFB_H)
                xfb_clear = EfbRegion{x, y, std::min(w, EFB_W - x), std::min(h, EFB_H - y)};
        }
        if (!replaying && (scanout_w != w || scanout_h != h)) {
            scanout_w = w;
            scanout_h = h;
            if (graphics.active.supersampling) drawable_changed = true;
        }
        if (!replaying && native_only_frame) {
            ++cnt.frames;
            if (v >> 11 & 1) efb_clear(x, y, w, h);
            return;
        }
        Xfb& t = replaying ? intermediate : xfbs[dest];
        ensure_tex(t, scaled_x(w), scaled_y(h), 1);
        // GL can resolve color straight into the XFB when the rectangles
        // match. The console's display copy never consumes the depth image.
        bool direct = scaled_x(x+w) - scaled_x(x) == t.w && scaled_y(y+h) - scaled_y(y) == t.h;
        if (!direct) resolve_region(scaled_x(x), scaled_y(y), scaled_x(x+w)-scaled_x(x), scaled_y(y+h)-scaled_y(y), GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, direct ? efb_fbo : resolved_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copy_fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.name, 0);
        glBlitFramebuffer(scaled_x(x), scaled_y(y), scaled_x(x + w), scaled_y(y + h), 0, 0, t.w, t.h,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        copy_highlights(t, scaled_x(x), scaled_y(y));
        if (!replaying) { last_xfb = dest; t.frame = ++cnt.frames; }
    } else {                                                     // to a texture
        bool half = v >> 9 & 1;
        int tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        uint32_t tpf = v >> 3 & 15, fmt = tpf / 2 + (tpf & 1) * 8;
        if (replaying) replay_writes.insert(dest);
        Tex& t = (replaying ? display_copies : efb_copies)[dest];
        ensure_tex(t, scaled_x(tw), scaled_y(th), 1);
        t.scale = efb_scale;
        resolve_region(scaled_x(x), scaled_y(y), std::min(scaled_x(EFB_W)-scaled_x(x), t.w * (half ? 2 : 1)),
                       std::min(scaled_y(EFB_H)-scaled_y(y), t.h * (half ? 2 : 1)),
                       (bp[0x43] & 7) == 3 ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, copy_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.name, 0);
        glViewport(0, 0, t.w, t.h);
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(1, 1, 1, 1);
        glUseProgram(copy_prog);
        glProgramUniform4i(copy_prog, copy_rect_loc, scaled_x(x), scaled_y(y), half, 0);
        glProgramUniform4i(copy_prog, copy_mode_loc, (int)fmt, (bp[0x43] & 7) == 3, (int)(v >> 15 & 1),
                           (bp[0x43] & 7) == 1);
        bind_texture(0, efb_col);
        bind_texture(1, efb_dep);
        glBindSampler(0, 0);
        glBindSampler(1, 0);
        glBindVertexArray(empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(vao);
    }
    if (v >> 11 & 1) efb_clear(x, y, w, h);
}

void bp_set(uint32_t v) {
    uint32_t reg = v >> 24, val = v & 0xFFFFFF;
    bp[reg] = val;
    if (reg >= 0xE0 && reg < 0xE8) {                             // TEV colour and konst registers
        int32_t* r = (val >> 23 & 1) ? tev_konst[(reg - 0xE0) / 2] : tev_reg[(reg - 0xE0) / 2];
        if (!(reg & 1)) { r[0] = s11(val); r[3] = s11(val >> 12); }   // RA
        else { r[2] = s11(val); r[1] = s11(val >> 12); }              // BG
    }
    if (reg == 0x52) efb_copy(val);
}

// ---- the shader list ----------------------------------------------------------------------------
// A link costs 25-200 ms on a desktop driver (The Last Story: 183 in a
// quarter of an hour of play, each one a stall where something came into
// view). The cache keeps them for the next time, but only on that machine and
// that driver, and a change to the generator (fog) makes them new again. The
// list keeps what is the game's own: for each program, the registers that
// shape it (gx_shader_regs), one line of "b00=... x1009=... v=..." in hex.
// At the start, the list's programs that the cache lacks are generated again
// with today's generator and linked in the background, the driver compiling
// on its own threads (GL_KHR_parallel_shader_compile), a few at a time;
// a draw that needs one before it is ready waits only for what is left.
struct Warm { GxShaderSources shaders; uint64_t hash; Linking l; bool started = false; };
std::unordered_map<std::string, Warm> warming;     // by source: listed, not linked yet
std::deque<std::string> warm_order;                // sources to start, in the list's order
std::unordered_set<uint64_t> listed;               // sources (source_hash) already in a list
int warm_running = 0, warm_total = 0, warm_done = 0;
Clock::time_point warm_t0;

std::string list_line(const GxShaderReg* r, int n) {
    std::string line;
    char buf[24];
    for (int i = 0; i < n; ++i) {
        if (r[i].space == 'v') std::snprintf(buf, sizeof buf, "%sv=%X", i ? " " : "", r[i].value);
        else std::snprintf(buf, sizeof buf, "%s%c%02X=%X", i ? " " : "", r[i].space, r[i].addr, r[i].value);
        line += buf;
    }
    return line;
}

// the code a list line gives, on registers that are zero but for its own
bool list_source(const std::string& line, GxShaderSources& shaders) {
    static uint32_t lbp[0x100], lxf[0x1058];
    std::memset(lbp, 0, sizeof lbp);
    std::memset(lxf, 0, sizeof lxf);
    uint8_t vflags = 0;
    const char* p = line.c_str();
    int n = 0;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        char space = *p++;
        unsigned addr = 0, value = 0;
        int used = 0;
        if (space == 'v' ? std::sscanf(p, "=%x%n", &value, &used) != 1
                         : std::sscanf(p, "%x=%x%n", &addr, &value, &used) != 2) return false;
        p += used;
        if (space == 'b' && addr < 0x100) lbp[addr] = value;
        else if (space == 'x' && addr >= 0x1000 && addr < 0x1058) lxf[addr] = value;
        else if (space == 'v') vflags = (uint8_t)value;
        else return false;
        ++n;
    }
    if (!n) return false;
    shaders = gx_shader_gen(lbp, lxf, vflags);
    return true;
}

// a program the game uses for the first time in this run, into the list
void list_add(uint8_t vflags, const std::string& source, uint64_t hash) {
    if (opt.shader_list.empty() || !listed.insert(hash).second) return;
    GxShaderReg r[GX_SHADER_REGS_MAX];
    std::string line = list_line(r, gx_shader_regs(bp, xf, vflags, r));
    GxShaderSources shaders;
    // the line must give this code back, or it is no use
    if (!list_source(line, shaders) || shaders.cache_key() != source) {
        static bool told = false;
        if (!told) { told = true; rt_log("video: shader list: a program its registers do not give back (not listed)"); }
        return;
    }
    if (FILE* f = std::fopen(opt.shader_list.c_str(), "ab")) {
        std::fprintf(f, "%s\n", line.c_str());
        std::fclose(f);
    }
}

void warm_read(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    std::string text;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    size_t lines = 0, bad = 0, queued = 0;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        ++lines;
        Warm w;
        if (!list_source(line, w.shaders)) { ++bad; continue; }
        std::string source = w.shaders.cache_key();
        w.hash = source_hash(source);
        if (!listed.insert(w.hash).second) continue;              // in a list already
        if (std::filesystem::exists(cache_path(w.hash))) continue;  // the cache has it
        warm_order.push_back(source);
        warming.emplace(std::move(source), std::move(w));
        ++queued;
    }
    rt_log("video: shader list %s: %zu programs, %zu to link%s", path.c_str(), lines, queued,
           bad ? (", " + std::to_string(bad) + " lines not understood").c_str() : "");
}

void warm_start() {
    if (opt.shader_cache.empty()) return;
    for (const std::string& path : opt.shader_lists) warm_read(path);
    if (!opt.shader_list.empty()) warm_read(opt.shader_list);
    warm_total = (int)warming.size();
    if (!warm_total) return;
    bool parallel = SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") ||
                    SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile");
    if (parallel) {
        using MaxThreads = void(APIENTRY*)(GLuint);
        auto max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR"));
        if (!max_threads) max_threads = reinterpret_cast<MaxThreads>(SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB"));
        if (max_threads) max_threads(0xFFFFFFFF);            // as many as the driver likes
    } else {
        rt_log("video: shader list: the driver cannot link in the background; the programs link when first drawn");
        warming.clear();
        warm_order.clear();
        warm_total = 0;
        return;
    }
    warm_t0 = Clock::now();
}

// once per turn of the renderer's loop: start a few, finish the ready ones
void warm_poll() {
    if (!warm_total) return;
    constexpr int RUNNING = 16, STARTS = 4;
    for (int k = 0; k < STARTS && warm_running < RUNNING && !warm_order.empty();) {
        std::string source = std::move(warm_order.front());
        warm_order.pop_front();
        auto w = warming.find(source);
        if (w == warming.end()) continue;                       // a draw took it
        w->second.l = link_start(w->second.shaders);
        w->second.started = true;
        ++warm_running;
        ++k;
    }
    for (auto w = warming.begin(); w != warming.end();) {
        if (!w->second.started) { ++w; continue; }
        GLint done = 0;
        glGetProgramiv(w->second.l.p, GL_COMPLETION_STATUS_KHR, &done);
        if (!done) { ++w; continue; }
        GLuint p = link_finish(w->second.l, w->second.shaders);
        if (p) save_program(p, w->second.hash);
        programs_by_source.emplace(w->first, p);                // where the first draw with it looks
        --warm_running;
        ++warm_done;
        w = warming.erase(w);
    }
    if (warming.empty()) {
        rt_log("video: shader list: %d of %d programs linked in the background in %.1f s", warm_done, warm_total,
               std::chrono::duration<double>(Clock::now() - warm_t0).count());
        warm_total = 0;
    }
}

// ---- draws --------------------------------------------------------------------------------------
GLuint program_for(uint8_t vflags) {
    std::string key = gx_shader_key(bp, xf, vflags);
    auto it = programs.find(key);
    if (it != programs.end()) return it->second;
    GxShaderSources shaders = gx_shader_gen(bp, xf, vflags);
    std::string source = shaders.cache_key();
    if (auto same = programs_by_source.find(source); same != programs_by_source.end()) {
        programs.emplace(std::move(key), same->second);
        return same->second;
    }
    uint64_t hash = source_hash(source);
    // WIIKIT_PERF=1: links that hold up the frame (a scene's first sight)
    static const bool tell = std::getenv("WIIKIT_PERF") != nullptr;
    auto t0 = Clock::now();
    GLuint p = 0;
    const char* how = "linked";
    if (auto w = warming.find(source); w != warming.end()) {
        // in the shader list, not linked yet: the draw waits for the rest
        if (w->second.started) { p = link_finish(w->second.l, shaders); how = "waited for (listed)"; --warm_running; }
        else p = link(shaders);
        warming.erase(w);
        if (p) { ++cnt.linked; save_program(p, hash); }
    } else if ((p = load_program(hash))) {
        ++cnt.cached;
    } else if ((p = link(shaders))) {
        ++cnt.linked;
        save_program(p, hash);
    }
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (tell && ms >= 20) rt_log("video: program %llu %s in %.1f ms", (unsigned long long)cnt.programs, how, ms);
    list_add(vflags, source, hash);
    programs_by_source.emplace(std::move(source), p);
    if (const char* dir = std::getenv("WIIKIT_SHADERDUMP")) {           // debugging: the sources
        std::string path = std::string(dir) + "/prog_" + std::to_string(cnt.programs) + ".glsl";
        if (FILE* f = std::fopen(path.c_str(), "w")) {
            std::fprintf(f, "%s\n%s\n// ---- fragment\n%s", shaders.vs.c_str(), shaders.gs.c_str(), shaders.fs.c_str());
            std::fclose(f);
        }
        dump_ps = true;
    }
    programs.emplace(std::move(key), p);
    ++cnt.programs;
    return p;
}

uint32_t used_maps() {
    uint32_t gen = bp[0x00], used = 0;
    int ntev = (int)(gen >> 10 & 15) + 1, nind = (int)(gen >> 16 & 7);
    for (int s = 0; s < ntev; ++s) {
        uint32_t t = bp[0x28 + s / 2] >> (12 * (s & 1));
        if (t & 0x40) used |= 1u << (t & 7);
    }
    for (int i = 0; i < nind && i < 4; ++i) used |= 1u << (bp[0x27] >> (6 * i) & 7);
    return used;
}

void set_ps_uniforms() {
    PSUniforms u{};
    std::memcpy(u.reg, tev_reg, sizeof u.reg);
    std::memcpy(u.konst, tev_konst, sizeof u.konst);
    u.alpha[0] = (int32_t)(bp[0xF3] & 255);
    u.alpha[1] = (int32_t)(bp[0xF3] >> 8 & 255);
    u.alpha[2] = (int32_t)(bp[0x42] & 255);
    for (int m = 0; m < 8; ++m) {
        uint32_t img0 = bp[0x88 + (m & 3) + (m >= 4 ? 0x20 : 0)];
        u.texdim[m][0] = 1.0f / (float)(((img0 & 0x3FF) + 1) * 128);
        u.texdim[m][1] = 1.0f / (float)(((img0 >> 10 & 0x3FF) + 1) * 128);
        u.texdim[m][2] = (float)(((bp[0x30 + 2 * m] & 0xFFFF) + 1) * 128);
        u.texdim[m][3] = (float)(((bp[0x31 + 2 * m] & 0xFFFF) + 1) * 128);
    }
    for (int i = 0; i < 4; ++i) {
        uint32_t r = bp[0x25 + i / 2] >> (8 * (i & 1));
        u.indscale[i][0] = (int32_t)(r & 15);
        u.indscale[i][1] = (int32_t)(r >> 4 & 15);
    }
    for (int m = 0; m < 3; ++m) {
        uint32_t c0 = bp[0x06 + 3 * m], c1 = bp[0x07 + 3 * m], c2 = bp[0x08 + 3 * m];
        int32_t scale = (int32_t)((c0 >> 22 & 3) | (c1 >> 22 & 3) << 2 | (c2 >> 22 & 3) << 4);
        int32_t r0[4] = {s11(c0), s11(c1), s11(c2), 17 - scale};
        int32_t r1[4] = {s11(c0 >> 11), s11(c1 >> 11), s11(c2 >> 11), 17 - scale};
        std::memcpy(u.indmtx[2 * m], r0, sizeof r0);
        std::memcpy(u.indmtx[2 * m + 1], r1, sizeof r1);
    }
    if (bp[0xF1] >> 21 & 7) {                                  // fog (gxshader.cpp)
        // A and C: a sign, an 8-bit exponent and an 11-bit mantissa, a float's
        // top 20 bits
        uint32_t a = (bp[0xEE] & 0xFFFFF) << 12, c = (bp[0xF1] & 0xFFFFF) << 12;
        std::memcpy(&u.fogf[0], &a, 4);
        std::memcpy(&u.fogf[1], &c, 4);
        // the range's centre is in the viewport's coordinates, the scissor offset in
        u.fogf[2] = (float)((int)(bp[0xE8] & 0x3FF) - s10(bp[0x59]) * 2);
        u.fogf[3] = std::fabs(fx(0x101A));
        u.fogi[0] = (int32_t)(bp[0xEF] & 0xFFFFFF);
        u.fogi[1] = (int32_t)(bp[0xF0] & 31);
        u.fogi[2] = (int32_t)(bp[0xF2] & 0xFFFFFF);
        std::memcpy(&u.fogi[3], &efb_scale.x, sizeof(float));
        for (int i = 0; i < 12; ++i) {
            int j = i < 10 ? i : 9;
            u.fogk[i / 4][i % 4] = (float)(bp[0xE9 + j / 2] >> (12 * (j & 1)) & 0xFFF) / 256.0f;
        }
    }
    if (dump_ps) {
        dump_ps = false;
        std::string t = "video: program " + std::to_string(cnt.programs - 1) + " uniforms:";
        for (int i = 0; i < 4; ++i) t += " reg" + std::to_string(i) + "(" + std::to_string(u.reg[i][0]) + "," + std::to_string(u.reg[i][1]) + "," + std::to_string(u.reg[i][2]) + "," + std::to_string(u.reg[i][3]) + ")";
        for (int i = 0; i < 4; ++i) t += " k" + std::to_string(i) + "(" + std::to_string(u.konst[i][0]) + "," + std::to_string(u.konst[i][1]) + "," + std::to_string(u.konst[i][2]) + "," + std::to_string(u.konst[i][3]) + ")";
        for (int i = 0; i < 8; ++i) t += " td" + std::to_string(i) + "(" + std::to_string(1 / u.texdim[i][0] / 128) + "," + std::to_string(1 / u.texdim[i][1] / 128) + "," + std::to_string(u.texdim[i][2] / 128) + "," + std::to_string(u.texdim[i][3] / 128) + ")";
        for (int i = 0; i < 4; ++i) t += " is" + std::to_string(i) + "(" + std::to_string(u.indscale[i][0]) + "," + std::to_string(u.indscale[i][1]) + ")";
        for (int i = 0; i < 6; ++i) t += " im" + std::to_string(i) + "(" + std::to_string(u.indmtx[i][0]) + "," + std::to_string(u.indmtx[i][1]) + "," + std::to_string(u.indmtx[i][2]) + "," + std::to_string(u.indmtx[i][3]) + ")";
        rt_log("%s", t.c_str());
    }
    if (ps_valid && !std::memcmp(&u, &ps_last, sizeof u)) return;
#ifdef WIIKIT_GL41
    ps_ring.upload(ps_ubo, 1, &u, sizeof u);
#else
    glBindBuffer(GL_UNIFORM_BUFFER, ps_ubo);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof u, &u);
#endif
    ps_last = u;
    ps_valid = true;
}

void bind_textures(bool world_view) {
    static const GLint wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    static const GLint minf[8] = {GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST,
                                  GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR};
    uint32_t used = used_maps();
    for (int m = 0; m < 8; ++m) {
        if (!(used >> m & 1)) continue;
        GLuint name = 0;
        if (replaying) {
            const uint32_t addr = static_cast<uint32_t>(map_src[m]);
            name = ((map_src[m] >> 32) && replay_writes.contains(addr))
                ? display_copies.at(addr).name : display_scene.textures[pose_index][m];
        } else if (map_src[m] >> 32) {
            auto it = efb_copies.find((uint32_t)map_src[m]);
            if (it != efb_copies.end()) name = it->second.name;
        } else {
            auto it = texs.find((uint32_t)map_src[m]);
            if (it != texs.end()) name = it->second.name;
        }
        bind_texture(m, name);
        int off = (m & 3) + (m >= 4 ? 0x20 : 0);
        uint32_t m0 = bp[0x80 + off], m1 = bp[0x84 + off];
        // Replayed draws restore the same GX texture source and LOD registers. Small
        // viewports (including the minimap), HUD quads and EFB copies use stock sampling.
        const unsigned min_filter = m0 >> 5 & 7;
        const bool world = world_view && !(map_src[m] >> 32) && name && graphics.active.anisotropy > 1;
        const bool authored = (min_filter & 3) && (m1 >> 8 & 255);
        // The European Lagrano floor uses a single bilinear level. Build its chain
        // lazily; orthographic draws sharing this texture still sample level zero.
        const bool generate = world && min_filter == 4 && (bp[0x88 + off] & 0xfffff);
        const int aniso = world && (authored || generate) ? graphics.active.anisotropy : 1;
        if (generate && generated_mips.insert(name).second) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 10); // GX textures are at most 1024 square
            glGenerateMipmap(GL_TEXTURE_2D);
        }
        if (!sampler_set[m] || sampler_mode[m][0] != m0 || sampler_mode[m][1] != m1 || sampler_anisotropy[m] != aniso) {
            GLuint s = samplers[m];
            if (graphics.max_anisotropy > 1 && sampler_anisotropy[m] != aniso)
                glSamplerParameterf(s, GL_TEXTURE_MAX_ANISOTROPY, float(aniso));
            sampler_anisotropy[m] = aniso;
            glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap[m0 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap[m0 >> 2 & 3]);
            glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, (m0 >> 4 & 1) ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, generate ? GL_LINEAR_MIPMAP_LINEAR : minf[min_filter]);
            glSamplerParameterf(s, GL_TEXTURE_LOD_BIAS, (float)(int8_t)(m0 >> 9 & 0xFF) / 32.0f);
            glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, (float)(m1 & 0xFF) / 16.0f);
            glSamplerParameterf(s, GL_TEXTURE_MAX_LOD, generate ? 10.f : (float)(m1 >> 8 & 0xFF) / 16.0f);
            sampler_mode[m][0] = m0;
            sampler_mode[m][1] = m1;
            sampler_set[m] = true;
        }
        glBindSampler(m, samplers[m]);
    }
}

// Cinematic bars, fades and full-screen EFB copies cover the whole display.
// Smaller EFB copies, such as the moving minimap, belong with their HUD artwork.
bool full_width_overlay(const uint8_t* piece, int viewport_offset) {
    const uint32_t maps = used_maps();
    bool samples_screen = false, vertex_color_only = true;
    for (int m = 0; m < 8; ++m) {
        if (!(maps & (1u << m))) continue;
        if (map_src[m] >> 32) samples_screen = true;
        else {
            auto texture = texs.find(uint32_t(map_src[m]));
            if (texture == texs.end() || !texture->second.white) vertex_color_only = false;
        }
    }
    if (!samples_screen && !vertex_color_only) return false;

    uint32_t count;
    std::memcpy(&count, piece, sizeof count);
    float left = EFB_W, right = 0;
    // The game also tiles a full-screen gradient from four quads in a single draw.
    for (uint32_t i = 0; i < count; ++i) {
        GVtx v;
        std::memcpy(&v, piece + sizeof count + i * sizeof v, sizeof v);
        const int m = v.mtx[0] * 4;
        const float eye_x = fx(m) * v.pos[0] + fx(m + 1) * v.pos[1] + fx(m + 2) * v.pos[2] + fx(m + 3);
        const float clip_x = fx(0x1020) * eye_x + fx(0x1021);
        const float x = fx(0x101D) - viewport_offset + fx(0x101A) * clip_x;
        left = std::min(left, x);
        right = std::max(right, x);
        if (left <= 2 && right >= EFB_W - 2) return true;
    }
    return false;
}

// A quad flat to the screen in the 3D view, as tall as the frame and reaching a side of it: the
// tint behind a close-up in dialogue, or the static over a character speaking by hologram, which
// the depth test keeps to the character. The game makes the tint a little wider than 16:9 and
// the static reach just the edge of 4:3, so a wider picture draws each out to its own edges
// rather than narrowed with the scene. Returns the horizontal scale that does so, or 0 for any
// other draw.
float screen_overlay_scale(const uint8_t* piece) {
    const uint32_t maps = used_maps();
    for (int m = 0; m < 8; ++m)
        if ((maps & (1u << m)) && (map_src[m] >> 32)) return 0;
    uint32_t count;
    std::memcpy(&count, piece, sizeof count);
    if (count != 4) return 0;
    float left = 0, right = 0, bottom = 0, top = 0, depth = 0;
    for (uint32_t i = 0; i < count; ++i) {
        GVtx v;
        std::memcpy(&v, piece + sizeof count + i * sizeof v, sizeof v);
        const int m = v.mtx[0] * 4;
        float eye[3];
        for (int r = 0; r < 3; ++r)
            eye[r] = fx(m + r * 4) * v.pos[0] + fx(m + r * 4 + 1) * v.pos[1] + fx(m + r * 4 + 2) * v.pos[2] + fx(m + r * 4 + 3);
        if (eye[2] >= 0 || (i && std::fabs(eye[2] - depth) > std::fabs(depth) * 1e-3f)) return 0;
        depth = eye[2];
        const float x = (fx(0x1020) * eye[0] + fx(0x1021) * eye[2]) / -eye[2];
        const float y = (fx(0x1022) * eye[1] + fx(0x1023) * eye[2]) / -eye[2];
        left = std::min(left, x); right = std::max(right, x);
        bottom = std::min(bottom, y); top = std::max(top, y);
    }
    const float reach = std::max(-left, right);
    if (reach < .99f || bottom > -.99f || top < .99f) return 0;
    return 1 / std::min(reach, 1.f);
}

// A VC_DRAW's pieces (each n, then n vertices), drawn with one call.
void draw(uint8_t prim, uint8_t vflags, const uint8_t* pieces, uint32_t npieces, size_t pose_offset = 0) {
    uint32_t n = 0;
    const uint8_t* vtx = pieces + 4;                           // the first vertex
    for (uint32_t i = 0, k; i < npieces; ++i) {
        std::memcpy(&k, pieces + (size_t)n * sizeof(GVtx) + 4 * i, 4);
        n += k;
    }
    if ((size_t)n * sizeof(GVtx) > VBO_QUARTER - sizeof(GVtx)) {
        // A single GX primitive has a 16-bit vertex count. A group can be larger.
        for (uint32_t i = 0, k; i < npieces; ++i) {
            std::memcpy(&k, pieces, 4);
            draw(prim, vflags, pieces, 1, pose_offset);
            pieces += 4 + (size_t)k * sizeof(GVtx);
            pose_offset += k;
        }
        return;
    }
    uint32_t cull = bp[0x00] >> 14 & 3;
    bool tri = prim < 0xA8;
    if (tri && cull == 3) return;
    if (prim == 0xA8 || prim == 0xB0) vflags |= GX_LINE_SHADER;
    if (prim == 0xB8) vflags |= GX_POINT_SHADER;
    GLuint prog = program_for(vflags);
    if (!prog) return;
    if (!replaying) ++cnt.draws;
    needs_resolve = true;
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    glUseProgram(prog);
    if (vflags & (GX_LINE_SHADER | GX_POINT_SHADER)) {
        const bool point = (vflags & GX_POINT_SHADER) != 0;
        const uint32_t reg = bp[0x22];
        const int size = (reg >> (point ? 8 : 0)) & 255;
        static constexpr int divisor[] = {0, 16, 8, 4, 2, 1, 1, 1};
        const int offset = divisor[(reg >> (point ? 19 : 16)) & 7];
        unsigned mask = 0;
        for (int i = 0; i < 8; ++i) mask |= ((bp[0x30 + 2 * i] >> (point ? 19 : 18)) & 1u) << i;
        glProgramUniform4i(prog, raster_locations.at(prog), size, offset, (int)mask, 0);
    }

    int offx = s10(bp[0x59]) * 2, offy = s10(bp[0x59] >> 10) * 2;
    float wd = std::fabs(fx(0x101A)), ht = std::fabs(fx(0x101B));
    const bool perspective = xf[0x1026] == 0;
    const float center_x = fx(0x101D) - offx;
    // The minimap uses its own small perspective viewport inside a 2D frame.
    const bool scene_view = perspective && center_x - wd <= 2 && center_x + wd >= EFB_W - 2;
    const bool wide = picture_aspect > original_aspect;
    auto& uniforms = vertex_uniforms.at(prog);
    // Wider than 4:3, the 3D view widens and the HUD keeps its own shape in the middle.
    const float original_width = original_aspect / picture_aspect;
    const float overlay = wide && scene_view && prim == 0x80 && npieces == 1 ? screen_overlay_scale(pieces) : 0.f;
    const float x_scale = wide && scene_view ? (overlay ? overlay : original_width) : 1.f;
    if (x_scale != uniforms.x_scale) {
        glProgramUniform1f(prog, uniforms.projection, x_scale);
        uniforms.x_scale = x_scale;
    }
    const bool frame_ui = wide && !scene_view && (perspective || !full_width_overlay(pieces, offx));
    const float ui_scale = frame_ui ? original_width : 1.f;
    auto target_x = [&](float x) { return (x * ui_scale + EFB_W * .5f * (1 - ui_scale)) * efb_scale.x; };
    glViewportIndexedf(0, target_x(center_x - wd), (fx(0x101E) - ht - offy) * efb_scale.y,
                       2 * wd * ui_scale * efb_scale.x, 2 * ht * efb_scale.y);
    int sx0 = (int)(bp[0x20] >> 12 & 0x7FF) - offx, sy0 = (int)(bp[0x20] & 0x7FF) - offy;
    int sx1 = (int)(bp[0x21] >> 12 & 0x7FF) - offx + 1, sy1 = (int)(bp[0x21] & 0x7FF) - offy + 1;
    sx0 = std::max(sx0, 0); sy0 = std::max(sy0, 0); sx1 = std::min(sx1, EFB_W); sy1 = std::min(sy1, EFB_H);
    if (sx1 <= sx0 || sy1 <= sy0) return;
    glEnable(GL_SCISSOR_TEST);
    int left = std::lround(target_x(sx0)), right = std::lround(target_x(sx1));
    glScissor(left, scaled_y(sy0), right - left, scaled_y(sy1) - scaled_y(sy0));

    static const GLenum zf[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    uint32_t zm = bp[0x40];
    if (zm & 1) { glEnable(GL_DEPTH_TEST); glDepthFunc(zf[zm >> 1 & 7]); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(zm >> 4 & 1);

    uint32_t cm = bp[0x41];
    // GX additive particles carry emission. The main 3D viewport excludes the
    // minimap, menus and the Charge Shot gauge. Later opaque fragments replace
    // the tag only if they pass the game's depth and alpha tests.
    if (has_highlights) {
        const bool additive = (cm & 1) && !(cm & 0x800) && ((cm >> 5) & 7) == 1;
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, scene_view && additive ? 255 : 0, 255);
        glStencilOp(GL_KEEP, GL_KEEP, (cm & 8) ? GL_REPLACE : GL_KEEP);
    }
    bool has_alpha = (bp[0x43] & 7) == 1;
    glColorMask(cm >> 3 & 1, cm >> 3 & 1, cm >> 3 & 1, (cm >> 4 & 1) && has_alpha);
    if (cm & 1) {
        glDisable(GL_COLOR_LOGIC_OP);
        glEnable(GL_BLEND);
        if (cm >> 11 & 1) {                                      // subtract: dst - src
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        } else {
            GLenum da = has_alpha ? GL_DST_ALPHA : GL_ONE, ida = has_alpha ? GL_ONE_MINUS_DST_ALPHA : GL_ZERO;
            const GLenum src[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            const GLenum dst[8] = {GL_ZERO, GL_ONE, GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR,
                                   GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, da, ida};
            GLenum sf = src[cm >> 8 & 7], df = dst[cm >> 5 & 7];
            glBlendEquation(GL_FUNC_ADD);
            glBlendFuncSeparate(sf, df, sf, df);
        }
    } else if (cm >> 1 & 1) {
        static const GLenum lo[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_AND_INVERTED, GL_NOOP,
                                      GL_XOR, GL_OR, GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                                      GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET};
        glDisable(GL_BLEND);
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(lo[cm >> 12 & 15]);
    } else {
        glDisable(GL_BLEND);
        glDisable(GL_COLOR_LOGIC_OP);
    }
    // GX's front faces are clockwise on screen: counter-clockwise for GL,
    // whose y runs the other way over the same rows
    if (tri && cull) { glEnable(GL_CULL_FACE); glCullFace(cull == 1 ? GL_BACK : GL_FRONT); }
    else glDisable(GL_CULL_FACE);

    if (xf_lo < xf_hi) {
#ifdef WIIKIT_GL41
        xf_ring.upload(xf_ubo, 0, xf, sizeof xf);
#else
        glBindBuffer(GL_UNIFORM_BUFFER, xf_ubo);
        glBufferSubData(GL_UNIFORM_BUFFER, xf_lo * 4, (xf_hi - xf_lo) * 4, &xf[xf_lo]);
#endif
        xf_lo = 0x1058;
        xf_hi = 0;
    }
    set_ps_uniforms();
    bind_textures(scene_view);

    if (efb_dumping() && std::getenv("WIIKIT_DRAWLOG")) {         // debugging: where each draw lands
        static FILE* lf = std::fopen("drawlog.txt", "w");
        const GVtx& v0 = *reinterpret_cast<const GVtx*>(vtx);
        uint32_t pm = v0.mtx[0] * 4u;
        float pos[3];
        for (int r = 0; r < 3; ++r)
            pos[r] = fx(pm + r * 4) * v0.pos[0] + fx(pm + r * 4 + 1) * v0.pos[1] + fx(pm + r * 4 + 2) * v0.pos[2] + fx(pm + r * 4 + 3);
        float c[4];
        if (xf[0x1026] == 0) { c[0] = fx(0x1020) * pos[0] + fx(0x1021) * pos[2]; c[1] = fx(0x1022) * pos[1] + fx(0x1023) * pos[2];
                               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = -pos[2]; }
        else { c[0] = fx(0x1020) * pos[0] + fx(0x1021); c[1] = fx(0x1022) * pos[1] + fx(0x1023);
               c[2] = fx(0x1024) * pos[2] + fx(0x1025); c[3] = 1; }
        std::fprintf(lf, "%ld prim %02X n %u zm %X cm %X pix %X at %X ztex %X fog %X | vp %g %g %g %g %g %g | proj%u %g %g %g %g %g %g | "
                     "mtx %u obj %g %g %g eye %g %g %g ndc %g %g w %g | tev %u chans %u\n",
                     (long)cnt.draws, prim, n, bp[0x40], bp[0x41], bp[0x43], bp[0xF3], bp[0xF4], bp[0xF1],
                     fx(0x101A), fx(0x101B), fx(0x101C), fx(0x101D), fx(0x101E), fx(0x101F),
                     xf[0x1026], fx(0x1020), fx(0x1021), fx(0x1022), fx(0x1023), fx(0x1024), fx(0x1025),
                     v0.mtx[0], v0.pos[0], v0.pos[1], v0.pos[2], pos[0], pos[1], pos[2], c[0] / c[3], c[1] / c[3], c[3],
                     (bp[0x00] >> 10 & 15) + 1, xf[0x1009] & 3);
    }
    size_t bytes = (size_t)n * sizeof(GVtx);
    // a draw never straddles two quarters; offsets stay whole vertices
    size_t& q = vbo_quarter;
    if (vbo_off + bytes > (q + 1) * VBO_QUARTER) {
        vbo_fence[q] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        q = (q + 1) % 4;
        vbo_off = (q * VBO_QUARTER + sizeof(GVtx) - 1) / sizeof(GVtx) * sizeof(GVtx);
        if (vbo_fence[q]) {
            GLenum wait;
            do {
                wait = glClientWaitSync(vbo_fence[q], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            } while (wait == GL_TIMEOUT_EXPIRED);
            if (wait == GL_WAIT_FAILED) rt_die("video: vertex buffer fence failed");
            glDeleteSync(vbo_fence[q]);
            vbo_fence[q] = nullptr;
        }
    }
    GLint base = (GLint)(vbo_off / sizeof(GVtx));
    const int match = replaying ? display_scene.poses[pose_index].previous : -1;
    if (match >= 0) {
        if (!motion_vbo) {
            glGenBuffers(1, &motion_vbo);
            glBindBuffer(GL_ARRAY_BUFFER, motion_vbo);
            glBufferData(GL_ARRAY_BUFFER, (VBO_CAP / sizeof(GVtx) + 1) * sizeof(GxClip), nullptr, GL_STREAM_DRAW);
            glVertexAttribPointer(13, 4, GL_FLOAT, GL_FALSE, sizeof(GxClip), nullptr);
        } else glBindBuffer(GL_ARRAY_BUFFER, motion_vbo);
        glBufferSubData(GL_ARRAY_BUFFER, (size_t)base * sizeof(GxClip), (size_t)n * sizeof(GxClip),
                        previous_poses[match].vertices.data() + pose_offset);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glEnableVertexAttribArray(13);
        glProgramUniform1f(prog, uniforms.motion, previous_weight);
    }
    static std::vector<GLint> firsts;
    static std::vector<GLsizei> counts;
    static std::vector<const void*> offsets;
    firsts.clear();
    counts.clear();
#ifdef WIIKIT_GL41
    auto* dest = static_cast<uint8_t*>(glMapBufferRange(GL_ARRAY_BUFFER, vbo_off, bytes,
                         GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT));
    if (!dest) rt_die("video: cannot stream GX vertices");
#else
    uint8_t* dest = vbo_ptr + vbo_off;
#endif
    for (uint32_t i = 0, at = 0, k; i < npieces; ++i) {       // the pieces' vertices, one after another
        std::memcpy(&k, pieces, 4);
        std::memcpy(dest + (size_t)at * sizeof(GVtx), pieces + 4, (size_t)k * sizeof(GVtx));
        firsts.push_back(base + (GLint)at);
        counts.push_back((GLsizei)k);
        pieces += 4 + (size_t)k * sizeof(GVtx);
        at += k;
    }
#ifdef WIIKIT_GL41
    if (!glUnmapBuffer(GL_ARRAY_BUFFER)) rt_die("video: invalid vertex buffer");
#endif
    vbo_off += bytes;
    GLenum mode;
    switch (prim) {
    case 0x80: case 0x88:                                      // quads: a static index buffer of their triangles
        for (GLsizei& k : counts) k = k / 4 * 6;
        offsets.assign(npieces, nullptr);
        if (npieces == 1) glDrawElementsBaseVertex(GL_TRIANGLES, counts[0], GL_UNSIGNED_INT, nullptr, base);
        else glMultiDrawElementsBaseVertex(GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(),
                                           (GLsizei)npieces, firsts.data());
        mode = 0;
        break;
    case 0x90: mode = GL_TRIANGLES; break;
    case 0x98: mode = GL_TRIANGLE_STRIP; break;
    case 0xA0: mode = GL_TRIANGLE_FAN; break;
    case 0xA8: mode = GL_LINES; break;
    case 0xB0: mode = GL_LINE_STRIP; break;
    default: mode = GL_POINTS; break;
    }
    if (mode && npieces == 1) glDrawArrays(mode, base, counts[0]);
    else if (mode) glMultiDrawArrays(mode, firsts.data(), counts.data(), (GLsizei)npieces);
    if (has_highlights) glDisable(GL_STENCIL_TEST);
    if (match >= 0) {
        glDisableVertexAttribArray(13);
        glProgramUniform1f(prog, uniforms.motion, 0.0f);
    }
    if (efb_dump_every && efb_dumping()) {
        static long k = 0;
        if (++k % efb_dump_every == 0) {
            char tag[32];
            std::snprintf(tag, sizeof tag, "draw%05ld", k);
            efb_dump(tag);
        }
    }
}

// ---- the record -----------------------------------------------------------------------------------
template <class T> T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }

// A native-size color and depth target that a scaled EFB is reduced into before the CPU reads it.
struct NativeReadTarget {
    GLuint fbo = 0, color = 0, depth = 0;
    bool highlights = false;
};
NativeReadTarget native_read;

// The EFB at its native size: the sample at the centre of each native pixel of
// the scaled EFB (rows from the top, as the EFB copies read it). A scaled EFB is
// reduced on the GPU first: the game waits for this read, and a whole 4K EFB with
// its depth is about 55 MB to read back where the native one is 3 MB.
void efb_readback() {
    resolve_efb();
    const int W = scaled_x(EFB_W), H = scaled_y(EFB_H);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved_fbo);
    if (W != EFB_W || H != EFB_H) {
        if (native_read.fbo && native_read.highlights != has_highlights) {
            glDeleteFramebuffers(1, &native_read.fbo);
            glDeleteRenderbuffers(1, &native_read.color);
            glDeleteRenderbuffers(1, &native_read.depth);
            native_read = {};
        }
        if (!native_read.fbo) {
            GLint renderbuffer = 0, draw = 0;
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
            // The depth format matches the EFB's: a depth blit copies between equal formats only.
            native_read.highlights = has_highlights;
            glGenRenderbuffers(1, &native_read.color);
            glBindRenderbuffer(GL_RENDERBUFFER, native_read.color);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_RGBA8, EFB_W, EFB_H);
            glGenRenderbuffers(1, &native_read.depth);
            glBindRenderbuffer(GL_RENDERBUFFER, native_read.depth);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, 0, has_highlights ? GL_DEPTH32F_STENCIL8 : GL_DEPTH_COMPONENT32F,
                                             EFB_W, EFB_H);
            glGenFramebuffers(1, &native_read.fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, native_read.fbo);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, native_read.color);
            glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, has_highlights ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                                      GL_RENDERBUFFER, native_read.depth);
            if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                rt_log("video: the native read-back target is incomplete");
            glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)renderbuffer);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
        }
        GLint draw = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, native_read.fbo);
        glBlitFramebuffer(0, 0, W, H, 0, 0, EFB_W, EFB_H, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, native_read.fbo);
    }
    std::vector<uint8_t> px((size_t)EFB_W * EFB_H * 4);
    std::vector<float> dz((size_t)EFB_W * EFB_H);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, EFB_W, EFB_H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glReadPixels(0, 0, EFB_W, EFB_H, GL_DEPTH_COMPONENT, GL_FLOAT, dz.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved_fbo);
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_argb->resize((size_t)EFB_W * EFB_H);
    rb_z->resize((size_t)EFB_W * EFB_H);
    for (size_t d = 0; d < (size_t)EFB_W * EFB_H; ++d) {
        const uint8_t* c = &px[d * 4];
        (*rb_argb)[d] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
        (*rb_z)[d] = (uint32_t)(std::clamp(dz[d], 0.0f, 1.0f) * 16777215.0f);
    }
    rb_ready = true;
    rb_cv.notify_all();
}

// An EFB copy to texture at its native size: the top-left sample of each
// native pixel of the scaled copy (rows from the top, as it was copied).
void copy_readback(uint32_t addr) {
    std::lock_guard<std::mutex> lk(rb_mx);
    rb_rgba->assign((size_t)rb_w * rb_h * 4, 0);
    auto it = efb_copies.find(addr);
    if (it != efb_copies.end() && it->second.name) {
        const Tex& t = it->second;
        std::vector<uint8_t> px((size_t)t.w * t.h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        bind_texture(8, t.name);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < rb_h; ++y) {
            const int sy = std::lround(y * t.scale.y);
            if (sy >= t.h) break;
            for (int x = 0; x < rb_w; ++x) {
                const int sx = std::lround(x * t.scale.x);
                if (sx >= t.w) break;
                std::memcpy(&(*rb_rgba)[((size_t)y * rb_w + x) * 4], &px[((size_t)sy * t.w + sx) * 4], 4);
            }
        }
    }
    rb_ready = true;
    rb_cv.notify_all();
}

void update_graphics();
bool target_for(EfbTarget& target, PixelScale scale, int samples) {
    if (target.flat && target.scale == scale && target.samples == samples && target.highlights == want_highlights) return true;
    target.release();
    target.exchange();
    bool ok = replace_efb(scale, samples, false);
    target.exchange();
    return ok;
}

void reset_scenes() {
    scene_moves = recording_valid = false;
    previous_poses.clear();
    for (SceneFrame* frame : {&display_scene, &recording_scene}) {
        frame->seed.release();
        *frame = {};
    }
    display_copies.clear();
    previous_output = {}; current_output = {};
    intermediate = {};
    display_efb.release();
}

// Under GPU pressure, keep the guest running at its native field rate. An
// undisplayed frame still draws at full GameCube resolution and produces its
// color/depth copies and CPU readbacks. Every displayed frame retains the
// player's selected resolution and sample count.
void use_native_target(bool native) {
    if (native == native_only_frame) return;
    if (native && !target_for(alternate_efb, 1, 0)) return;
    std::array<EfbRegion, 4> retained{};
    if (xfb_clear) {
        const auto [x, y, w, h] = *xfb_clear;
        // Carry only the pixels outside the GameCube's just-cleared rectangle.
        // The usual 640-wide screen has one narrow band below it.
        retained = {{{0, 0, EFB_W, y}, {0, y+h, EFB_W, EFB_H-y-h}, {0, y, x, h}, {x+w, y, EFB_W-x-w, h}}};
        for (auto [rx, ry, rw, rh] : retained) {
            if (!rw || !rh) continue;
            // Include the neighbouring source texel when the two scales round an edge differently.
            const int x0 = std::max(0, scaled_x(rx)-1), y0 = std::max(0, scaled_y(ry)-1);
            const int x1 = std::min(scaled_x(EFB_W), scaled_x(rx+rw)+1), y1 = std::min(scaled_y(EFB_H), scaled_y(ry+rh)+1);
            resolve_region(x0, y0, x1-x0, y1-y0, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        }
    } else resolve_efb();
    alternate_efb.exchange();
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    if (xfb_clear) {
        for (const auto& rect : retained)
            if (rect.w && rect.h) transfer_efb(alternate_efb.color, alternate_efb.depth, scaled_x(EFB_W), scaled_y(EFB_H), &rect);
        const auto [x, y, w, h] = *xfb_clear;
        efb_clear(x, y, w, h);
    } else transfer_efb(alternate_efb.color, alternate_efb.depth, scaled_x(EFB_W), scaled_y(EFB_H));
    needs_resolve = true;
    native_only_frame = native;
}

// The frame-rate target, or 0 when the game's own fields already meet it: its
// 60 Hz mode with a 60 fps target presents as Original does.
int extra_rate() {
    const int rate = graphics.active.rate;
    if (rate == 0 || rate == -2) return rate;
    return (rate == -1 ? display_refresh : rate) <= video_field_rate() + .5 ? 0 : rate;
}

void choose_real_frame() {
    if (!paint_overlay) return;
    const bool expensive = native_only_frame ? alternate_efb.scale.above(1) || alternate_efb.samples : efb_scale.above(1) || ms_samples;
    if (!expensive && !extra_rate()) return;
    const auto now = Clock::now();
    // q_frames includes the frame whose final command is being executed here.
    bool behind;
    {
        std::lock_guard lock(qmx);
        behind = q_frames > 1;
    }
    if (resumed_frames > 0) { --resumed_frames; behind = false; }
    // A frame found late once is a hiccup, such as a swap that returned late, and the queue drains
    // by itself: reducing the picture for it shows as a stutter of its own. Only lateness that lasts
    // 100 ms is a renderer that cannot keep up.
    constexpr auto lasting = std::chrono::milliseconds(100);
    if (!behind) behind_since = {};
    else if (behind_since == Clock::time_point{}) behind_since = now;
    if (behind && now - behind_since >= lasting) {
        if (now >= catch_up_until) catch_up_since = now;
        catch_up_until = now + std::chrono::milliseconds(expensive ? 500 : 100);
    }
    const bool catching_up = now < catch_up_until;
    if (catching_up && (recording_valid || display_scene.complete)) reset_scenes();
    if (!expensive) return;
    // The pictures made in between go first. Undisplayed frames drop to the native size only when the
    // renderer stays behind for another 100 ms without them, or makes none.
    if (catching_up && behind && (!extra_rate() || now - std::max(behind_since, catch_up_since) >= lasting))
        reduce_until = catch_up_until;
    use_native_target(now < reduce_until && (!native_only_frame || (behind && consecutive_native_frames < 2)));
    consecutive_native_frames = native_only_frame ? consecutive_native_frames + 1 : 0;
    reduced_frames += native_only_frame;
}

void finish_scene() {
    record_frame_time(FrameEvent::Game, cnt.frames, graphics.active.show_frame_times);
    if (!extra_rate() || native_only_frame || Clock::now() < catch_up_until) return;
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double>(now - scene_time).count();
    const bool continuity = display_scene.complete && !display_scene.cut;
    previous_poses.clear();
    previous_poses.swap(display_scene.poses);
    std::swap(display_scene, recording_scene);
    std::erase_if(display_copies, [](const auto& item) { return !replay_writes.contains(item.first); });
    previous_output = std::move(current_output);
    current_output = {};
    if (display_scene.posed && !display_scene.cut) {
        if (auto it = xfbs.find(last_xfb); it != xfbs.end()) {
            current_output = it->second;
            // The current XFB stays in xfbs until the next real frame. Only
            // a diagnostic capture needs to retain both endpoints past that.
            static const bool capture = std::getenv("WIIKIT_INTERPOLATION_CAPTURE") != nullptr;
            if (!capture) current_output.storage.reset();
        }
    }
    display_scene.complete &= recording_valid;
    scene_moves = continuity && display_scene.complete && !display_scene.cut && display_scene.seed.flat &&
                  elapsed < .100 && gx_match_poses(previous_poses, display_scene.poses);
    moving_scenes += scene_moves;
    scene_time = now;
    const double field = field_ns.load(std::memory_order_relaxed) / 1e9;
    source_interval = std::clamp(std::round(elapsed / field), 1.0, 4.0) * field;
    recording_scene.poses.clear(); recording_scene.textures.clear();
    recording_scene.retained.clear(); recording_scene.commands.clear();
    recording_scene.posed = recording_scene.cut = false;
    recording_scene.start.save();
    recording_valid = true;
    // Snapshot the post-copy EFB, including retained color and depth from
    // partial clears. A transition from a movie warms up on real scene frames.
    recording_scene.complete = display_scene.posed && !display_scene.cut && target_for(recording_scene.seed, efb_scale, 0);
    if (recording_scene.complete) {
        resolve_efb(); glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, recording_scene.seed.flat);
        glBlitFramebuffer(0, 0, scaled_x(EFB_W), scaled_y(EFB_H), 0, 0, scaled_x(EFB_W), scaled_y(EFB_H),
                          GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
}

void capture_draw(uint8_t prim, uint8_t flags, const uint8_t* data, uint32_t count) {
    auto& frame = recording_scene;
    const uint32_t used = used_maps();
    std::array<GLuint, 8> textures{};
    uint64_t material = bp[0x00];
    for (int m = 0; m < 8; ++m) {
        if (!(used & (1u << m))) continue;
        const uint64_t source = map_src[m];
        material = material * 1099511628211ull ^ source;
        const auto& pool = (source >> 32) ? efb_copies : texs;
        if (auto it = pool.find(static_cast<uint32_t>(source)); it != pool.end()) {
            textures[m] = it->second.name;
            frame.retained.try_emplace(it->second.name, it->second.storage);
        }
    }
    frame.textures.push_back(textures);
    frame.poses.push_back(gx_capture_pose(xf, prim, flags, material, data, count));
    frame.posed |= !frame.poses.back().vertices.empty();
}

// Executes a record from an offset. Asked to stop at a frame's end, it returns the offset after
// that frame and sets frame_reached; otherwise the record's size.
size_t exec(const std::vector<uint8_t>& data, size_t from = 0, bool stop_at_frame = false) {
    const uint8_t* p = data.data() + from;
    const uint8_t* end = data.data() + data.size();
    while (p < end) {
        const uint8_t* start = p;
        uint8_t command = *p++;
        switch (command) {
        case VC_BP: bp_set(rd<uint32_t>(p)); break;
        case VC_XF: {
            uint16_t a = rd<uint16_t>(p), n = rd<uint16_t>(p);
            if (std::memcmp(&xf[a], p, 4u * n)) {
                std::memcpy(&xf[a], p, 4u * n);
                xf_lo = std::min<uint32_t>(xf_lo, a);
                xf_hi = std::max<uint32_t>(xf_hi, a + n);
            }
            p += 4u * n;
            break;
        }
        case VC_DRAW: {
            uint8_t prim = rd<uint8_t>(p), fl = rd<uint8_t>(p);
            uint32_t pieces = rd<uint32_t>(p);
            if (recording_valid && !replaying) capture_draw(prim, fl, p, pieces);
            draw(prim, fl, p, pieces);
            if (replaying) ++pose_index;
            for (uint32_t i = 0; i < pieces; ++i) {
                uint32_t n = rd<uint32_t>(p);
                p += (size_t)n * sizeof(GVtx);
            }
            break;
        }
        case VC_TEXUP: {
            uint8_t m = rd<uint8_t>(p);
            uint32_t id = rd<uint32_t>(p);
            int w = rd<uint16_t>(p), h = rd<uint16_t>(p), levels = rd<uint8_t>(p);
            const uint64_t content = rd<uint64_t>(p);
            const int format=rd<uint8_t>(p);
            const uint64_t palette=rd<uint64_t>(p);
            Tex& t = texs[id];
            const DiscTexture disc{w,h,format,levels,content,palette};
            auto replacement=texture_packs.active() ? texture_packs.find(disc,p) : std::vector<ReplacementLevel>{};
            const int tw=replacement.empty() ? w : replacement.front().width;
            const int th=replacement.empty() ? h : replacement.front().height;
            const int count=replacement.empty() ? levels : int(std::bit_width(unsigned(std::max(tw,th))));
            ensure_tex(t, tw, th, count);
            generated_mips.erase(t.name);
            t.white = std::all_of(p, p + size_t(w) * h * 4, [](uint8_t value) { return value == 255; });
            bind_texture(8, t.name);
            for (int l = 0; l < levels; ++l) {
                int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
                if (replacement.empty()) glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, lw, lh, GL_RGBA, GL_UNSIGNED_BYTE, p);
                p += (size_t)lw * lh * 4;
            }
            for (size_t i=0;i<replacement.size();++i) {
                const auto& level=replacement[i];
                glTexSubImage2D(GL_TEXTURE_2D,int(i),0,0,level.width,level.height,GL_RGBA,GL_UNSIGNED_BYTE,level.rgba.data());
            }
            if (!replacement.empty()) {
                if (replacement.size()<size_t(count)) {
                    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,int(replacement.size()-1));
                    glGenerateMipmap(GL_TEXTURE_2D);
                    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0);
                }
                generated_mips.insert(t.name);
            }
            if (!replacement.empty() && std::getenv("WIIKIT_GRAPHICS_TRACE"))
                rt_log("texture packs: replaced %s at %d x %d, %zu authored levels",disc.identifier().c_str(),tw,th,replacement.size());
            t.prompt_scale=tw/w;
            t.prompts = lookup_prompts ? lookup_prompts(content, w, h) : std::span<const controls::PromptRect>{};
            t.unpainted.reset();
            if (!t.prompts.empty()) {
                t.unpainted = std::make_shared<std::vector<uint8_t>>(size_t(tw) * th * 4);
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, t.unpainted->data());
            }
            paint_prompt_texture(t);
            map_src[m] = id;
            if (recording_valid) {
                // The pose holds the exact GPU texture version used by each draw.
                auto& commands = recording_scene.commands;
                commands.push_back(VC_TEXBIND); commands.push_back(m);
                commands.insert(commands.end(), start + 2, start + 6);
            }
            break;
        }
        case VC_TEXBIND: { uint8_t m = rd<uint8_t>(p); map_src[m] = rd<uint32_t>(p); break; }
        case VC_TEXEFB: { uint8_t m = rd<uint8_t>(p); map_src[m] = 1ull << 32 | rd<uint32_t>(p); break; }
        case VC_FRAME:
            if (paint_overlay) { update_graphics(); choose_real_frame(); finish_scene(); }
            if (stop_at_frame) { frame_reached = true; return static_cast<size_t>(p - data.data()); }
            break;
        case VC_DRAWDONE: if (!replaying) gx_draw_done_reached(); break;
        case VC_SCENE_CUT: if (!replaying) recording_scene.cut = true; break;
        default: rt_die("video: bad record byte %02X", p[-1]);
        }
        if (recording_valid && !replaying && command != VC_FRAME && command != VC_DRAWDONE && command != VC_TEXUP) {
            auto& bytes = recording_scene.commands;
            if (bytes.size() + (p - start) <= 48u * 1024 * 1024) bytes.insert(bytes.end(), start, p);
            else { recording_valid = false; recording_scene.complete = false; }
        }
    }
    return data.size();
}

bool render_intermediate(float alpha) {
    if (!scene_moves || !target_for(display_efb, efb_scale, ms_samples)) return false;
    RegisterState live;
    live.save();
    display_efb.exchange();
    display_scene.start.restore();
    glBindFramebuffer(GL_FRAMEBUFFER, efb_fbo);
    transfer_efb(display_scene.seed.color, display_scene.seed.depth, scaled_x(EFB_W), scaled_y(EFB_H));
    needs_resolve = true;
    replay_writes.clear();
    pose_index = 0;
    previous_weight = 1 - alpha;
    replaying = true;
    exec(display_scene.commands);
    replaying = false;
    display_efb.exchange();
    live.restore();
    return intermediate.name != 0;
}

// ---- presenting -----------------------------------------------------------------------------------
uint32_t crc_table[256];
uint32_t crc32(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu) {
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t k = i;
            for (int j = 0; j < 8; ++j) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            crc_table[i] = k;
        }
    for (size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return c;
}

}  // namespace

// a PNG with stored (uncompressed) deflate blocks
void write_png(const std::string& path, int w, int h, const uint8_t* rgba) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + (size_t)y * w * 4, rgba + (size_t)(y + 1) * w * 4);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw.size() || off == 0;) {
        size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);
        z.push_back((uint8_t)n); z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)~n); z.push_back((uint8_t)(~n >> 8));
        z.insert(z.end(), raw.begin() + (ptrdiff_t)off, raw.begin() + (ptrdiff_t)(off + n));
        off += n;
        if (off == raw.size()) break;
    }
    uint32_t ad = b << 16 | a;
    for (int i = 3; i >= 0; --i) z.push_back((uint8_t)(ad >> (8 * i)));
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    auto be = [&](uint32_t v) { uint8_t t[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
                                std::fwrite(t, 1, 4, f); };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        be((uint32_t)d.size());
        std::vector<uint8_t> td(type, type + 4);
        td.insert(td.end(), d.begin(), d.end());
        std::fwrite(td.data(), 1, td.size(), f);
        be(crc32(td.data(), td.size()) ^ 0xFFFFFFFFu);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ihdr = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                                 (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                                 8, 6, 0, 0, 0};
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    std::fclose(f);
}

namespace {

// Where the picture sits in a window of w x h (pixels or window units): the
// TV's screen, 4:3 or 16:9 as SYSCONF says, as large as the window allows and
// centred; of its 480 lines (NTSC) VI scans the XFB out over its active ones,
// centred too (360 for a game letterboxing 16:9 on a 4:3 screen). A field of
// 448 lines or more is a whole picture kept inside a TV's overscan: it fills
// the screen, so a PAL game's 60 Hz mode is framed as its 50 Hz mode is.
struct Rect { float x, y, w, h; };
Rect last_menu_rect{};           // where the quick menu was last drawn, in pixels, for the pointer
Rect picture_rect(float w, float h, float aspect) {
    float sw = w, sh = w / aspect;
    if (sh > h) { sh = h; sw = h * aspect; }
    const uint32_t lines = vi_lines.load();
    float ph = sh * (lines >= 448 ? 480.f : (float)lines) / 480;
    return {(w - sw) / 2, (h - ph) / 2, sw, ph};
}

PixelScale render_scale(const GraphicsSettings& settings) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win, &w, &h);
    if (settings.supersampling && w > 0 && h > 0) {
        const auto r = picture_rect(float(w), float(h), screen_aspect(settings, float(w), float(h)));
        const auto dimension = [&](float pixels, int source) {
            const int output = std::max(1L, std::lround(pixels));
            return float(std::max(1L, std::lround(output * settings.supersampling / 100.))) / source;
        };
        return {dimension(r.w, scanout_w), dimension(r.h, scanout_h)};
    }
    // Wider than 16:9, the frame gains columns so its detail matches the 16:9 picture's.
    const float aspect = screen_aspect(settings, float(w), float(h)), wider = std::max(1.f, aspect / wide_aspect);
    if (settings.height) { const float s = std::max(1.0f, settings.height / 480.0f); return {s * wider, s}; }
    float wanted = std::min<float>(h, w / aspect);
    const float s = std::clamp(wanted / 480.0f, 1.0f, 4.5f);
    return {s * wider, s};
}

bool save_graphics(const GraphicsSettings& s) {
    if (opt.graphics_file.empty()) return false;
    std::filesystem::path path(opt.graphics_file), tmp(path);
    tmp += ".tmp." + std::to_string(SDL_GetPerformanceCounter()) + "." + std::to_string(SDL_GetCurrentThreadID());
    std::ofstream out(tmp, std::ios::trunc);
    out << graphics_settings_text(s);
    out.close();
    std::error_code error;
    if (out) std::filesystem::rename(tmp, path, error);
    if (out && !error) return true;
    std::filesystem::remove(tmp, error);
    return false;
}

bool set_vsync(bool wanted, bool previous) {
    if (SDL_GL_SetSwapInterval(wanted ? 1 : 0)) previous = wanted;
    else rt_log("video: cannot set VSync %s: %s", wanted ? "on" : "off", SDL_GetError());
    int interval = 0;
    return SDL_GL_GetSwapInterval(&interval) ? interval != 0 : previous;
}

void update_graphics() {
    std::lock_guard lock(graphics_mutex);
    static uint32_t last_lines = 0;
    const auto lines = vi_lines.load();
    if (lines != last_lines && graphics.active.supersampling) drawable_changed = true;
    last_lines = lines;
    const bool hdr = requested_graphics.value_or(graphics.active).hdr && hdr_display_active(win);
    if (want_highlights != hdr) {
        want_highlights = hdr;
        drawable_changed = true;
        if (!hdr) hdr_close();
    }
    if (!requested_graphics && !drawable_changed) return;
    use_native_target(false);
    auto wanted = requested_graphics.value_or(graphics.active);
    const int requested_samples = wanted.samples;
    const PixelScale scale = render_scale(wanted);
    drawable_changed = false;
    if (wanted.anisotropy > graphics.max_anisotropy || !select_efb(scale, wanted.samples)) {
        graphics.result = GraphicsResult::Unsupported;
        rt_log("video: graphics mode unavailable, retaining previous targets");
    } else {
        const auto old = graphics.active;
        if (wanted.hdr != old.hdr || wanted.height != old.height || wanted.supersampling != old.supersampling || wanted.samples != old.samples || wanted.rate != old.rate ||
            wanted.widescreen != old.widescreen || wanted.ultrawide != old.ultrawide || screen_aspect(wanted) != picture_aspect ||
            (old.rate && !requested_graphics)) {
            reset_scenes();
            alternate_efb.release();
            catch_up_until = behind_since = reduce_until = {};
        }
        graphics.active = wanted;
        if (wanted.fullscreen != old.fullscreen) SDL_SetWindowFullscreen(win, wanted.fullscreen);   // Window mode
        picture_aspect = screen_aspect(wanted);
        if (wanted.vsync != old.vsync) graphics.active.vsync = set_vsync(wanted.vsync, old.vsync);
        if ((wanted.widescreen != old.widescreen || wanted.ultrawide != old.ultrawide) && !opt.window_w &&
            !(SDL_GetWindowFlags(win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
            // A window the picture filled takes the new shape: Ultrawide opens at 21:9 and follows the window after.
            int w, h;
            SDL_GetWindowSize(win, &w, &h);
            const auto shape = [](const GraphicsSettings& s) {
                return !s.widescreen ? original_aspect : s.ultrawide ? ultrawide_window : wide_aspect; };
            const float was = old.ultrawide && old.widescreen ? std::clamp(float(w) / h, wide_aspect, widest_aspect) : shape(old);
            if (std::abs(w - std::lround(h * was)) <= 1) SDL_SetWindowSize(win, std::lround(h * shape(wanted)), h);
        }
        async_draw_done.store(wanted.rate || wanted.samples || graphics.active.vsync || scale.above(2), std::memory_order_relaxed);
        if (requested_graphics || requested_samples != wanted.samples) {
            redraw_window = true;
            const bool saved = save_graphics(graphics.active);
            if (!saved && !opt.graphics_file.empty()) video_show_message({MessageKind::SaveFailed, 0, {}, true});
            graphics.result = !saved ? GraphicsResult::SaveFailed : requested_samples != wanted.samples ? GraphicsResult::LowerSamples :
                graphics.active.vsync == wanted.vsync ? GraphicsResult::Applied : GraphicsResult::Unsupported;
            rt_log("video: applied graphics height=%d samples=%d rate=%d, preferences %s, widescreen=%d ultrawide=%d VSync=%d show FPS=%d",
                   wanted.height, wanted.samples, wanted.rate, saved ? "saved" : "unavailable",
                   wanted.widescreen, wanted.ultrawide, graphics.active.vsync, wanted.show_fps);
        }
    }
    requested_graphics.reset();
}

// The Wii Remote on the mouse and the keyboard. The mouse over the picture
// is the pointer; the buttons come from a key file (--keys, keys.txt next to
// the extracted disc by default), written with the defaults when there is
// none. Home has no key: Esc and F1 open the port's quick menu (video_run) instead
// of the Wii's; F11 and Alt+Enter switch fullscreen. The file's
// [Classic Controller] section does the same for the Classic Controller
// (video_classic); a file without one takes the defaults' for it.
// a key or a mouse button (mask); drag: only while the mouse moves fast with the button held;
// classic: bits are the Classic's (KPAD's bits, and the sticks' directions from kStick)
struct Binding { SDL_Scancode key; uint32_t mouse; uint32_t bits; bool shake; bool drag; bool classic; };
// not Remote buttons: the Remote raised, pointing up (PadState::tilt)
constexpr uint32_t kRaisePlus = 1u << 24, kRaiseMinus = 1u << 25;
constexpr uint32_t kWalk = 1u << 26;                // the Nunchuk's stick at half its travel
std::vector<Binding> bindings;
controls::PadMap pad_bindings;
int keys_input = INPUT_MODE_AUTO;                        // the key file's Input
bool face_by_label = false;                         // the key file's Face Buttons = Label
float dead_zone = 0.15f;                            // the key file's Dead Zone: of the sticks' travel, radial

std::string trim(const std::string& t) {
    size_t a = t.find_first_not_of(" \t\r"), b = t.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

// The bindings of a key file's text: the Remote's lines (before any section,
// or under [Wii Remote]) if remote, the [Classic Controller] section's if
// classic. True if the text has a Classic section.
bool parse_keys(const std::string& text, const std::string& path, bool remote, bool classic) {
    struct Btn { const char* name; uint32_t bits; };
    static const Btn buttons[] = {{"A", 0x0800}, {"B", 0x0400}, {"Up", 0x0008}, {"Down", 0x0004},
                                  {"Left", 0x0001}, {"Right", 0x0002}, {"Plus", 0x0010}, {"Minus", 0x1000},
                                  {"1", 0x0200}, {"2", 0x0100}, {"Shake", 0},
                                  {"Raise", kRaisePlus}, {"Raise Alt", kRaiseMinus},
                                  {"C", 0x4000}, {"Z", 0x2000},                  // the Nunchuk's
                                  {"Stick Up", kStick << 0}, {"Stick Down", kStick << 1},
                                  {"Stick Left", kStick << 2}, {"Stick Right", kStick << 3}, {"Walk", kWalk}};
    static const Btn cl_buttons[] = {{"A", CL_A}, {"B", CL_B}, {"X", CL_X}, {"Y", CL_Y}, {"L", CL_L}, {"R", CL_R},
                                     {"ZL", CL_ZL}, {"ZR", CL_ZR}, {"Plus", CL_PLUS}, {"Minus", CL_MINUS},
                                     {"Home", CL_HOME}, {"Up", CL_UP}, {"Down", CL_DOWN}, {"Left", CL_LEFT},
                                     {"Right", CL_RIGHT},
                                     {"Left Stick Up", kStick << 0}, {"Left Stick Down", kStick << 1},
                                     {"Left Stick Left", kStick << 2}, {"Left Stick Right", kStick << 3},
                                     {"Right Stick Up", kStick << 4}, {"Right Stick Down", kStick << 5},
                                     {"Right Stick Left", kStick << 6}, {"Right Stick Right", kStick << 7}};
    static const Btn mice[] = {{"Mouse Left", SDL_BUTTON_LMASK}, {"Mouse Right", SDL_BUTTON_RMASK},
                               {"Mouse Middle", SDL_BUTTON_MMASK}, {"Mouse X1", SDL_BUTTON_X1MASK},
                               {"Mouse X2", SDL_BUTTON_X2MASK}};
    bool in_classic = false, has_classic = false, in_gamepad = false;
    size_t start = 0;
    for (int line = 1; start < text.size(); ++line) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string l = trim(text.substr(start, end - start));
        start = end + 1;
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') {
            std::string sec = trim(l.substr(1, l.find(']') - 1));
            in_classic = SDL_strcasecmp(sec.c_str(), "Classic Controller") == 0 || SDL_strcasecmp(sec.c_str(), "Classic") == 0;
            in_gamepad = SDL_strcasecmp(sec.c_str(), "GameCube Gamepad") == 0;
            has_classic |= in_classic;
            if (!in_classic && !in_gamepad && SDL_strcasecmp(sec.c_str(), "Wii Remote") != 0 && SDL_strcasecmp(sec.c_str(), "Remote") != 0)
                rt_log("video: %s:%d: no section [%s] ([Wii Remote], [Classic Controller])", path.c_str(), line, sec.c_str());
            continue;
        }
        if (in_gamepad || (in_classic ? !classic : !remote)) continue;
        size_t eq = l.find('=');
        std::string lhs = eq == std::string::npos ? l : trim(l.substr(0, eq));
        std::string rest = eq == std::string::npos ? std::string() : trim(l.substr(eq + 1));
        if (in_classic && eq != std::string::npos) {                   // the section's settings
            if (SDL_strcasecmp(lhs.c_str(), "Input") == 0) {
                static const char* names[] = {"Auto", "Pad", "Keyboard"};
                int v = -1;
                for (int i = 0; i < 3; ++i)
                    if (SDL_strcasecmp(rest.c_str(), names[i]) == 0) v = i;
                if (v < 0) rt_log("video: %s:%d: Input is Auto, Pad or Keyboard", path.c_str(), line);
                else keys_input = v;
                continue;
            }
            if (SDL_strcasecmp(lhs.c_str(), "Face Buttons") == 0) {
                if (SDL_strcasecmp(rest.c_str(), "Label") == 0) face_by_label = true;
                else if (SDL_strcasecmp(rest.c_str(), "Position") == 0) face_by_label = false;
                else rt_log("video: %s:%d: Face Buttons is Position or Label", path.c_str(), line);
                continue;
            }
            if (!SDL_strcasecmp(lhs.c_str(), "Button prompts") || !SDL_strcasecmp(lhs.c_str(), "Invert camera")) continue;
            if (SDL_strcasecmp(lhs.c_str(), "Dead Zone") == 0) {
                dead_zone = std::clamp((float)std::atof(rest.c_str()), 0.0f, 0.9f);
                continue;
            }
        }
        const Btn* b = nullptr;
        if (eq != std::string::npos) {
            if (in_classic) {
                for (const Btn& c : cl_buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            } else {
                for (const Btn& c : buttons)
                    if (SDL_strcasecmp(lhs.c_str(), c.name) == 0) b = &c;
            }
        }
        if (!b) {
            if (in_classic) rt_log("video: %s:%d: not a Classic Controller button (A B X Y L R ZL ZR Plus Minus Home Up Down Left Right, "
                                   "Left Stick Up..., Right Stick Up...) or setting (Input, Face Buttons, Dead Zone)", path.c_str(), line);
            else rt_log("video: %s:%d: not a Remote button (A B Up Down Left Right Plus Minus 1 2 Shake Raise; the Nunchuk's "
                        "C Z Stick Up/Down/Left/Right Walk)", path.c_str(), line);
            continue;
        }
        for (size_t p = 0; p <= rest.size();) {
            size_t q = rest.find(',', p);
            if (q == std::string::npos) q = rest.size();
            std::string name = trim(rest.substr(p, q - p));
            p = q + 1;
            if (name.empty()) continue;
            Binding k{SDL_SCANCODE_UNKNOWN, 0, b->bits, !in_classic && b->bits == 0, false, in_classic};
            for (const Btn& m : mice)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) k.mouse = m.bits;
            static const Btn drags[] = {{"Drag Left", SDL_BUTTON_LMASK}, {"Drag Right", SDL_BUTTON_RMASK},
                                        {"Drag Middle", SDL_BUTTON_MMASK}};
            for (const Btn& m : drags)
                if (SDL_strcasecmp(name.c_str(), m.name) == 0) { k.mouse = m.bits; k.drag = true; }
            if (!k.mouse) k.key = controls::scancode(name);
            if (!k.mouse && k.key == SDL_SCANCODE_UNKNOWN) { rt_log("video: %s:%d: no key named \"%s\"", path.c_str(), line, name.c_str()); continue; }
            bindings.push_back(k);
        }
    }
    return has_classic;
}

SDL_Gamepad* chan_pad[4] = {};
void load_keys(const std::string& path) {
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
        std::fclose(f);
    } else {
        text = DEFAULT_KEYS;
        if (FILE* out = std::fopen(path.c_str(), "wbx")) {
            std::fputs(DEFAULT_KEYS, out);
            std::fclose(out);
            rt_log("video: wrote the default keys to %s", path.c_str());
        }
    }
    bindings.clear();
    pad_bindings = controls::read_pad_map(text);
    keys_input = INPUT_MODE_AUTO;
    face_by_label = false;
    dead_zone = .15f;
    if (!parse_keys(text, path, true, true)) parse_keys(DEFAULT_KEYS, "(the default keys)", false, true);
    prompt_bindings.text = std::move(text);
    camera_inverted.store(prompt_bindings.camera_inverted(), std::memory_order_relaxed);
    prompt_profile.load(prompt_bindings, chan_pad[0]);
    refresh_prompt_labels();
}

// ---- gamepads, as Classic Controllers ----------------------------------------------------------
// A pad keeps its channel while it stays plugged in; a new one takes the
// lowest free channel (from channel 2 with Input = Keyboard, channel 1 being
// the keyboard's alone).
std::atomic<bool> rumble_want[4];
int input_mode() { return opt.input >= 0 ? opt.input : keys_input; }

void pad_added(SDL_JoystickID id) {
    for (SDL_Gamepad* g : chan_pad)
        if (g && SDL_GetGamepadID(g) == id) return;
    int first = input_mode() == INPUT_MODE_KEYBOARD ? 1 : 0, chan = -1;
    for (int i = first; i < 4 && chan < 0; ++i)
        if (!chan_pad[i]) chan = i;
    if (chan < 0) { rt_log("video: a fifth pad (%s): no channel for it", SDL_GetGamepadNameForID(id)); return; }
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) { rt_log("video: pad %s: %s", SDL_GetGamepadNameForID(id), SDL_GetError()); return; }
    chan_pad[chan] = g;
    if (chan == 0) {
        prompt_profile.load(prompt_bindings, g);
        refresh_prompt_labels();
    }
    rt_log("video: pad \"%s\" (%s) on channel %d%s", SDL_GetGamepadName(g),
           SDL_GetGamepadStringForType(SDL_GetGamepadType(g)), chan + 1,
           chan == 0 && input_mode() == INPUT_MODE_AUTO ? ", with the keyboard and the mouse" : "");
}

void pad_removed(SDL_JoystickID id) {
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && SDL_GetGamepadID(chan_pad[i]) == id) {
            rt_log("video: pad \"%s\" off channel %d", SDL_GetGamepadName(chan_pad[i]), i + 1);
            SDL_CloseGamepad(chan_pad[i]);
            chan_pad[i] = nullptr;
            if (i == 0) {
                prompt_profile.last = controls::Style::Keyboard;
                prompt_profile.load(prompt_bindings, nullptr);
                refresh_prompt_labels();
            }
        }
}

void gamepad_event(const SDL_Event& event) {
    if (event.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(event.gdevice.which);
    if (event.type == SDL_EVENT_GAMEPAD_REMOVED) pad_removed(event.gdevice.which);
    if (input_mode() != INPUT_MODE_PAD) {
        std::string key;
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) key = controls::key_name(event.key.scancode);
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            static constexpr const char* mouse[] = {"", "Mouse Left", "Mouse Middle", "Mouse Right", "Mouse X1", "Mouse X2"};
            if (event.button.button < std::size(mouse)) key = mouse[event.button.button];
        }
        if (!key.empty() && prompt_profile.input(controls::Style::Keyboard, key)) refresh_prompt_labels();
    }
    if (!chan_pad[0] || input_mode() == INPUT_MODE_KEYBOARD) return;
    const auto id = SDL_GetGamepadID(chan_pad[0]);
    const bool button = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.which == id;
    const bool axis = event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == id &&
                      std::abs(int(event.gaxis.value)) > std::max(.36f, dead_zone) * 32767;
    if (!button && !axis) return;
    for (const auto& input : controls::pad_inputs) {
        if ((button && input.button == event.gbutton.button) ||
            (axis && input.axis == event.gaxis.axis && input.sign * int(event.gaxis.value) > 0)) {
            if (prompt_profile.input(controls::gamepad_style(chan_pad[0]), input.name)) refresh_prompt_labels();
            break;
        }
    }
}

float axis(SDL_Gamepad* g, SDL_GamepadAxis a) { return std::clamp(SDL_GetGamepadAxis(g, a) / 32767.0f, -1.0f, 1.0f); }

// a stick through the dead zone (radial, the rest of the travel rescaled to
// 0..1), y up
void stick(SDL_Gamepad* g, SDL_GamepadAxis ax, SDL_GamepadAxis ay, float& x, float& y) {
    x = axis(g, ax);
    y = -axis(g, ay);
    float m = std::hypot(x, y);
    float k = m <= dead_zone ? 0.0f : std::min(1.0f, (m - dead_zone) / (1 - dead_zone)) / m;
    x *= k;
    y *= k;
}

ClassicState classic_from_pad(SDL_Gamepad* g) {
    ClassicState s;
    s.connected = true;
    static const struct { SDL_GamepadButton b; uint32_t bit; } fixed[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, CL_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, CL_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, CL_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, CL_RIGHT},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, CL_L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CL_R},
        {SDL_GAMEPAD_BUTTON_START, CL_PLUS}, {SDL_GAMEPAD_BUTTON_BACK, CL_MINUS}};
    for (auto& f : fixed)
        if (SDL_GetGamepadButton(g, f.b)) s.buttons |= f.bit;
    // Guide opens the quick menu, and so does Back + Start: Start held with Back is not the game's.
    if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK)) s.buttons &= ~CL_PLUS;
    // the face buttons: by position, the Classic's own layout (A right, B
    // bottom, X top, Y left), or by the pad's labels
    for (auto button : {SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST})
        if (SDL_GetGamepadButton(g, button)) s.buttons |= controls::actions[controls::default_face(g, button, face_by_label)].bits;
    // the triggers are ZL and ZR (the Classic Controller Pro's place for
    // them); L and R, digital on the Pro, report their analog value full
    if (axis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.5f) s.buttons |= CL_ZL;
    if (axis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.5f) s.buttons |= CL_ZR;
    s.lt = s.buttons & CL_L ? 1.0f : 0.0f;
    s.rt = s.buttons & CL_R ? 1.0f : 0.0f;
    stick(g, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, s.lx, s.ly);
    stick(g, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, s.rx, s.ry);
    controls::apply_pad_map(pad_bindings, g, s);
    return s;
}

// channel 1's two sources as one: buttons OR'd, each stick the one deflected
// more (never summed: WASD and the stick together are no faster)
void merge(ClassicState& a, const ClassicState& b) {
    a.connected |= b.connected;
    a.buttons |= b.buttons;
    if (std::hypot(b.lx, b.ly) > std::hypot(a.lx, a.ly)) { a.lx = b.lx; a.ly = b.ly; }
    if (std::hypot(b.rx, b.ry) > std::hypot(a.rx, a.ry)) { a.rx = b.rx; a.ry = b.ry; }
    a.lt = std::max(a.lt, b.lt);
    a.rt = std::max(a.rt, b.rt);
}

// the Remote's motor on the channel's pad: on and off as the game asks,
// renewed while it stays on (SDL's rumble lasts as long as it is told)
void update_rumble() {
    static bool on[4];
    static Clock::time_point renewed[4];
    auto now = Clock::now();
    for (int i = 0; i < 4; ++i) {
        bool want = rumble_want[i].load() && chan_pad[i];
        if (want && (!on[i] || now - renewed[i] > std::chrono::milliseconds(500))) {
            SDL_RumbleGamepad(chan_pad[i], 0x6000, 0xA000, 1000);
            renewed[i] = now;
        } else if (!want && on[i] && chan_pad[i]) {
            SDL_RumbleGamepad(chan_pad[i], 0, 0, 0);
        }
        on[i] = want;
    }
}

void publish_pad(const PadState& remote, ClassicState (&channels)[4]) {
    for (int i = 0; i < 4; ++i)
        if (chan_pad[i] && !(i == 0 && input_mode() == INPUT_MODE_KEYBOARD))
            merge(channels[i], classic_from_pad(chan_pad[i]));
    update_rumble();
    host_classic = channels[0];
    if (pad_withheld) {
        const auto& s = host_classic;
        const bool idle = !s.buttons && std::hypot(s.lx, s.ly) < .5f && std::hypot(s.rx, s.ry) < .5f && s.lt < .5f && s.rt < .5f;
        if (settings_state == Settings::Closed && idle) pad_withheld = false;
        else for (auto& channel : channels) channel = ClassicState{channel.connected};
    }
    std::lock_guard<std::mutex> lk(pad_mx);
    pad = pad_withheld ? PadState{} : remote;
    std::copy_n(channels, 4, classic);
}

void update_pad() {
    const bool* ks = SDL_GetKeyboardState(nullptr);
    PadState p;
    bool alt = SDL_GetModState() & SDL_KMOD_ALT;           // Alt+Enter is fullscreen, nothing else
    float mx = 0, my = 0;
    SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
#ifndef _WIN32
    // SDL's key and button state is global. Another window of the game's own (the
    // Treasure Radar on Linux) keeps the keys and clicks meant for it.
    if (SDL_Window* focus = SDL_GetKeyboardFocus(); focus && focus != win) {
        static const bool no_keys[SDL_SCANCODE_COUNT] = {};
        ks = no_keys;
    }
    if (SDL_Window* focus = SDL_GetMouseFocus(); focus && focus != win) mb = 0;
#endif
    // the mouse's speed, in window heights a second over the last 40 ms or so;
    // a drag counts from kDragSpeed, and lasts kDragHold after it slows
    // down, so that a quick flick still gives the game a few samples
    constexpr float kDragSpeed = 1.5f;
    constexpr double kDragHold = 0.12;
    static float lx = mx, ly = my, speed = 0;
    static Clock::time_point lt = Clock::now(), drag_until{};
    {
        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - lt).count();
        int ww0 = 0, wh0 = 0;
        SDL_GetWindowSize(win, &ww0, &wh0);
        if (dt > 0.002 && wh0 > 0) {
            float v = std::hypot(mx - lx, my - ly) / (float)wh0 / (float)dt;
            float a = (float)std::min(1.0, dt / 0.04);
            speed += (v - speed) * a;
            lx = mx; ly = my; lt = now;
            if (speed > kDragSpeed)
                drag_until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kDragHold));
        }
    }
    bool dragging = Clock::now() < drag_until;
    uint32_t cl = 0;                                          // the Classic's buttons and stick directions from keys
    for (const Binding& k : bindings) {
        bool down = k.mouse ? (mb & k.mouse) != 0 && (!k.drag || dragging)
                            : ks[k.key] && !(alt && (k.key == SDL_SCANCODE_RETURN || k.key == SDL_SCANCODE_KP_ENTER));
        if (!down) continue;
        if (k.classic) { cl |= k.bits; continue; }
        p.buttons |= k.bits;
        if (k.shake) p.shake = true;
        if (k.bits & kRaisePlus) p.tilt = 1;
        if (k.bits & kRaiseMinus) p.tilt = -1;
    }
    // the Nunchuk's stick from keys (kStick << 0..3 are free among the Remote's bits)
    {
        auto dir = [&](int i) { return p.buttons & (kStick << i) ? 1.0f : 0.0f; };
        p.sx = dir(3) - dir(2);
        p.sy = dir(0) - dir(1);
        if (p.sx && p.sy) { p.sx *= 0.7071f; p.sy *= 0.7071f; }
        if (p.buttons & kWalk) { p.sx *= 0.5f; p.sy *= 0.5f; }
    }
    p.buttons &= ~(kRaisePlus | kRaiseMinus | kWalk | (kStick * 0xF));
    int ww = 0, wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);                        // mouse coordinates are in window units
    if (ww > 0 && wh > 0 && (SDL_GetWindowFlags(win) & SDL_WINDOW_MOUSE_FOCUS)) {
        // -1..1 spans the picture as present() shows it, so that the game's
        // cursor lands under the mouse
        Rect r = picture_rect((float)ww, (float)wh, picture_aspect);
        p.x = (mx - r.x) / r.w * 2 - 1;
        p.y = (my - r.y) / r.h * 2 - 1;
        p.pointer = p.x >= -1 && p.x <= 1 && p.y >= -1 && p.y <= 1;
    }
    // over the picture the game draws its own cursor, as on the Wii
    static bool hidden = false;
    if ((p.pointer && settings_state == Settings::Closed) != hidden) {
        hidden = p.pointer && settings_state == Settings::Closed;   // the quick menu shows the mouse pointer
        if (hidden) SDL_HideCursor(); else SDL_ShowCursor();
    }
    // WIIKIT_PAD="45:A 50.5:@0.2,-0.1 51:A": at each time (seconds from
    // start) press buttons for 150 ms (A B 1 2 + - H U D L R, X = shake), or
    // move the pointer, which stays: reproducible runs for debugging
    static const char* script = std::getenv("WIIKIT_PAD");
    uint32_t scripted = 0;
    static const Clock::time_point t0 = Clock::now();
    static float sx = 0, sy = 0;
    static bool spointer = false;
    if (script) {
        double t = std::chrono::duration<double>(Clock::now() - t0).count();
        for (const char* q = script; *q;) {
            char* e;
            double at = std::strtod(q, &e);
            if (e == q || *e != ':') break;
            q = e + 1;
            if (*q == '@') {
                float x = std::strtof(q + 1, &e), y = std::strtof(e + 1, &e);
                if (t >= at) { sx = x; sy = y; spointer = true; }
                q = e;
            } else {
                for (; *q && *q != ' '; ++q) {
                    static const char names[] = "AB12+-HUDLR";
                    static const uint32_t bits[] = {0x0800, 0x0400, 0x0200, 0x0100, 0x0010, 0x1000,
                                                    0x8000, 0x0008, 0x0004, 0x0001, 0x0002};
                    const char* n = std::strchr(names, *q);
                    if (n && t >= at && t < at + 0.15) scripted |= bits[n - names];
                    if (*q == 'X' && t >= at && t < at + 0.15) p.shake = true;
                }
            }
            while (*q == ' ') ++q;
        }
        if (spointer && !p.pointer) { p.x = sx; p.y = sy; p.pointer = true; }
    }
    p.buttons |= scripted;
    // the Classic Controllers: channel 1 the keys, the mouse's buttons and
    // the script (its Remote buttons as the Classic's: 1 is X, 2 is Y),
    // merged with its pad unless Input says one of them; the others their pads
    ClassicState c[4];
    int mode = input_mode();
    if (mode != INPUT_MODE_PAD) {
        static const uint32_t from_remote[][2] = {{0x0800, CL_A}, {0x0400, CL_B}, {0x0200, CL_X}, {0x0100, CL_Y},
                                                  {0x0010, CL_PLUS}, {0x1000, CL_MINUS}, {0x8000, CL_HOME},
                                                  {0x0008, CL_UP}, {0x0004, CL_DOWN}, {0x0001, CL_LEFT}, {0x0002, CL_RIGHT}};
        for (auto& m : from_remote)
            if (scripted & m[0]) cl |= m[1];
        ClassicState& k = c[0];
        k.connected = true;
        k.buttons = cl & 0xFFFF;
        auto dir = [&](int i) { return cl & (kStick << i) ? 1.0f : 0.0f; };
        k.lx = dir(3) - dir(2);
        k.ly = dir(0) - dir(1);
        k.rx = dir(7) - dir(6);
        k.ry = dir(4) - dir(5);
        if (k.lx && k.ly) { k.lx *= 0.7071f; k.ly *= 0.7071f; }
        if (k.rx && k.ry) { k.rx *= 0.7071f; k.ry *= 0.7071f; }
        k.lt = k.buttons & CL_L ? 1.0f : 0.0f;
        k.rt = k.buttons & CL_R ? 1.0f : 0.0f;
    }
    publish_pad(p, c);
}

// The window system retains the last front buffer. Swapping it again for the
// same XFB stalls the Mac GL driver while the game is preparing the next frame.
Tex overlay_tex, fps_tex, frame_graph_tex, dim_tex;
std::vector<uint8_t> overlay_pixels;
void draw_overlay(Rect r, GLuint texture) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(std::lround(r.x), std::lround(r.y), std::lround(r.w), std::lround(r.h));
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_COLOR_LOGIC_OP);
    glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND); glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(overlay_prog);
    bind_texture(0, texture); glBindSampler(0, 0);
    glBindVertexArray(empty_vao); glDrawArrays(GL_TRIANGLES, 0, 3); glBindVertexArray(vao);
}

int measured_fps = -1;
uint64_t counter_only_swaps = 0;
bool update_fps_text() {
    static int last = -2;
    if (last == measured_fps) return false;
    last = measured_fps;
    constexpr int glyph = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    static SDL_Surface* surface = SDL_CreateSurface(8 * glyph + 8, glyph + 6, SDL_PIXELFORMAT_RGBA32);
    static SDL_Renderer* text = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    if (!text) return false;
    char value[16] = "-- FPS";
    if (measured_fps >= 0) std::snprintf(value, sizeof value, "%d FPS", std::min(measured_fps, 9999));
    SDL_SetRenderDrawColor(text, 0, 0, 0, 176);
    SDL_RenderClear(text);
    SDL_SetRenderDrawColor(text, 255, 255, 255, 255);
    if (!SDL_RenderDebugText(text, 4, 3, value) || !SDL_FlushRenderer(text)) return false;
    ensure_tex(fps_tex, int(std::strlen(value)) * glyph + 8, surface->h, 1);
    bind_texture(8, fps_tex.name);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, surface->pitch / 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fps_tex.w, fps_tex.h, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    return true;
}
void capture_interpolation(float alpha) {
    static const char* directory = std::getenv("WIIKIT_INTERPOLATION_CAPTURE");
    if (!directory || alpha < .25f || alpha > .75f || !previous_output.name) return;
    std::filesystem::path folder(directory);
    std::error_code err;
    if (!std::filesystem::remove(folder / "request", err)) return;
    auto save = [&](const char* name, const Tex& t) {
        std::vector<uint8_t> pixels((size_t)t.w*t.h*4);
        bind_texture(8, t.name);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        write_png((folder / name).string(), t.w, t.h, pixels.data());
    };
    save("previous.png", previous_output); save("intermediate.png", intermediate); save("current.png", current_output);
    std::ofstream(folder / "timing.txt") << "game_frame " << cnt.frames << "\nalpha " << alpha << '\n';
}

const char* HDR_FS = R"(#version 410 core
uniform sampler2D sdr, highlight_mask;
uniform ivec4 picture, overlays[4], calibration;
out vec4 color;
vec3 linear709(vec3 c) {
    return mix(c/12.92, pow((c+0.055)/1.055,vec3(2.4)), greaterThan(c,vec3(0.04045)));
}
bool inside(ivec2 p, ivec4 r) {
    return all(greaterThanEqual(p,r.xy)) && all(lessThan(p,r.xy+r.zw));
}
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    p.y=textureSize(sdr,0).y-1-p.y;
    vec3 base=linear709(texelFetch(sdr,p,0).rgb);
    float tag=0;
    if (calibration.z != 0 && inside(p,picture) && !inside(p,overlays[0]) && !inside(p,overlays[1]) && !inside(p,overlays[2]) && !inside(p,overlays[3])) {
        vec2 uv=(vec2(p-picture.xy)+0.5)/vec2(picture.zw);
        tag=texture(highlight_mask,vec2(uv.x,1.0-uv.y)).r;
    }
    float light=max(base.r,max(base.g,base.b));
    float white=float(calibration.x), peak=float(calibration.y);
    float brightness=mix(white, peak, tag*smoothstep(0.12,0.96,light));
    color=vec4(base*(brightness/80.0),1);
}
)";
bool present_hdr(int w, int h, Rect picture, const Tex* image, const std::array<Rect,4>& overlays) {
    if (!want_highlights) return false;
    static Tex sdr;
    ensure_tex(sdr,w,h,1);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,copy_fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,sdr.name,0);
    glBlitFramebuffer(0,0,w,h,0,0,w,h,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    if (!hdr_begin(win,w,h)) { glBindFramebuffer(GL_FRAMEBUFFER,0); return false; }
    if (!hdr_prog) {
        hdr_prog=link({SCREEN_VS,HDR_FS,{}});
        if (!hdr_prog) rt_die("video: cannot link HDR presentation shader");
        glProgramUniform1i(hdr_prog,glGetUniformLocation(hdr_prog,"highlight_mask"),1);
    }
    static const GLint region=glGetUniformLocation(hdr_prog,"picture"), levels=glGetUniformLocation(hdr_prog,"calibration"),
                       overlay=glGetUniformLocation(hdr_prog,"overlays[0]");
    auto rect=[&](GLint location, Rect r) { glProgramUniform4i(hdr_prog,location,std::lround(r.x),std::lround(r.y),std::lround(r.w),std::lround(r.h)); };
    rect(region,picture);
    for (int i=0;i<4;++i) rect(overlay+i,overlays[i]);
    const GLuint mask=image && image->highlights ? image->highlights->name : 0;
    const int white=graphics.active.paper_white;
    const int ceiling=graphics.active.peak_nits ? graphics.active.peak_nits : std::lround(hdr_display_peak());
    glProgramUniform4i(hdr_prog,levels,white,std::max(white,ceiling),mask!=0,0);
    glViewport(0,0,w,h);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_COLOR_LOGIC_OP);
    glColorMask(1,1,1,1);
    bind_texture(0,sdr.name); bind_texture(1,mask); glBindSampler(0,0); glBindSampler(1,0);
    glUseProgram(hdr_prog); glBindVertexArray(empty_vao); glDrawArrays(GL_TRIANGLES,0,3); glBindVertexArray(vao);
    return hdr_present(graphics.active.vsync);
}

void present(bool native_tick, bool paced, bool repeat = false) {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    const bool held = settings_state == Settings::Open;
    const float aspect = held ? settings_aspect : picture_aspect;
    Rect r = picture_rect((float)ww, (float)wh, aspect);
    Rect menu_rect = r;
    if (aspect > original_aspect) {
        menu_rect.w = r.w * original_aspect / aspect;
        menu_rect.x += (r.w - menu_rect.w) / 2;
    }
    // Enough pixels for Retina text. The same small texture is reused between edits.
    const int ow = std::clamp<int>(std::lround(menu_rect.w), 480, 1920);
    const int oh = std::lround(ow * 0.75);
    if (paint_overlay && paint_overlay(ow, oh, overlay_pixels)) {
        if (!overlay_pixels.empty()) {
            ensure_tex(overlay_tex, ow, oh, 1);
            bind_texture(8, overlay_tex.name);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ow, oh, GL_RGBA, GL_UNSIGNED_BYTE, overlay_pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
        redraw_window = true;
    }
    // Behind the quick menu the newest finished frame stays up, whatever the waiting game latches.
    const bool catching_up = native_only_frame || held || Clock::now() < catch_up_until;
    auto it = xfbs.find(catching_up ? last_xfb : xfb_addr.load());
    if (it == xfbs.end()) it = xfbs.find(last_xfb);
    struct Scanout {
        uint64_t frame;
        int width, height;
        uint32_t lines;
        bool operator==(const Scanout&) const = default;
    };
    static Scanout previous{};
    const Scanout current{it == xfbs.end() ? 0 : it->second.frame, ww, wh, vi_lines.load()};
    const bool dump = native_tick && opt.dump_dir && cnt.scanouts % (uint64_t)opt.dump_every == 0;
    float alpha = std::chrono::duration<float>(Clock::now() - scene_time).count() / source_interval;
    const bool active_motion = paced && scene_moves && current_output.name;
    bool between = active_motion && alpha < .985f && render_intermediate(std::max(0.f, alpha));
    const Tex* image = it == xfbs.end() ? nullptr : &it->second;
    if (active_motion) image = between ? static_cast<const Tex*>(&intermediate) : &current_output;
    static bool previous_between = false;
    const bool counter_changed = graphics.active.show_fps && update_fps_text();
    if (!between && !previous_between && current == previous && !redraw_window && !dump && !repeat) {
        if (!counter_changed) return;
        ++counter_only_swaps;
    }
    previous_between = between;
    previous = current;
    redraw_window = false;
    ++cnt.presents;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (image) {
        const Tex& t = *image;
        int dx = (int)std::lround(r.x), dy = (int)std::lround(r.y);
        int dw = (int)std::lround(r.w), dh = (int)std::lround(r.h);
        displayed_picture = {t.w, t.h, dw, dh};
        if (graphics.active.supersampling > 100 && !graphics.active.linear_downsample && t.w >= dw && t.h >= dh && dw > 0 && dh > 0) {
            glViewport(dx, dy, dw, dh);
            glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_COLOR_LOGIC_OP);
            glUseProgram(downsample_prog);
            glProgramUniform4i(downsample_prog, downsample_output, dw, dh, 0, 0);
            bind_texture(0, t.name); glBindSampler(0, 0);
            glBindVertexArray(empty_vao); glDrawArrays(GL_TRIANGLES, 0, 3); glBindVertexArray(vao);
        } else {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, copy_fbo);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.name, 0);
            glBlitFramebuffer(0, 0, t.w, t.h, dx, dy + dh, dx + dw, dy, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
        if (graphics.active.supersampling && std::getenv("WIIKIT_GRAPHICS_TRACE")) {
            static PictureSize previous_size{};
            const PictureSize actual{t.w, t.h, dw, dh};
            if (actual != previous_size) {
                rt_log("video: picture %d x %d -> %d x %d (%d%%, %s)", t.w,t.h,dw,dh,graphics.active.supersampling,
                       graphics.active.linear_downsample ? "linear" : "area");
                previous_size = actual;
            }
        }
    }
    if (between) { ++extra_presents; capture_interpolation(alpha); }
    std::array<Rect,4> overlays{};
    if (held) {
        // The game behind the quick menu, dimmed to about a third
        if (!dim_tex.name) {
            ensure_tex(dim_tex, 1, 1, 1);
            bind_texture(8, dim_tex.name);
            const uint8_t shade[4] = {0, 0, 0, 170};
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, shade);
        }
        overlays[3] = {0, 0, float(ww), float(wh)};
        draw_overlay(overlays[3], dim_tex.name);
    }
    last_menu_rect = menu_rect;
    if (!overlay_pixels.empty()) { overlays[0]=menu_rect; draw_overlay(menu_rect, overlay_tex.name); }
    if (graphics.active.show_fps && fps_tex.name) {
        const float pixel = std::min({std::clamp(std::round(wh / 360.f), 1.f, 6.f),
                                      float(ww) / (fps_tex.w + 8), float(wh) / (fps_tex.h + 8)});
        overlays[1]={ww - (fps_tex.w + 4) * pixel, wh - (fps_tex.h + 4) * pixel, fps_tex.w * pixel, fps_tex.h * pixel};
        draw_overlay(overlays[1], fps_tex.name);
    }
    if (graphics.active.show_frame_times) {
        if (auto* surface = frame_time_graph()) {
            ensure_tex(frame_graph_tex, surface->w, surface->h, 1);
            bind_texture(8, frame_graph_tex.name);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, surface->pitch / 4);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, surface->w, surface->h, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        }
        if (frame_graph_tex.name) {
            const float pixel = std::min({std::clamp(std::round(wh/480.f),1.f,5.f),
                                          float(ww)/(frame_graph_tex.w+8),float(wh)/(frame_graph_tex.h+8)});
            overlays[2]={4*pixel,wh-(frame_graph_tex.h+4)*pixel,frame_graph_tex.w*pixel,frame_graph_tex.h*pixel};
            draw_overlay(overlays[2], frame_graph_tex.name);
        }
    }
    if (dump) {
        std::vector<uint8_t> px((size_t)ww * wh * 4), flip(px.size());   // the window, as shown
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (int y = 0; y < wh; ++y)
            std::memcpy(&flip[(size_t)y * ww * 4], &px[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        char name[64];
        std::snprintf(name, sizeof name, "/frame_%06llu.png", (unsigned long long)cnt.scanouts);
        write_png(std::string(opt.dump_dir) + name, ww, wh, flip.data());
    }
    if (!present_hdr(ww,wh,r,image,overlays)) SDL_GL_SwapWindow(win);
    last_swap = Clock::now();
    record_frame_time(between ? FrameEvent::Interpolated : repeat ? FrameEvent::Repeat : FrameEvent::Present, cnt.frames,
                      graphics.active.show_frame_times);
}

void setup() {
    glDisable(GL_DITHER);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glGenFramebuffers(1, &copy_fbo);
    glGenVertexArrays(1, &vao);
    glGenVertexArrays(1, &empty_vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
#ifdef WIIKIT_GL41
    glBufferData(GL_ARRAY_BUFFER, VBO_CAP, nullptr, GL_STREAM_DRAW);
#else
    const GLbitfield map = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glBufferStorage(GL_ARRAY_BUFFER, VBO_CAP, nullptr, map);
    vbo_ptr = static_cast<uint8_t*>(glMapBufferRange(GL_ARRAY_BUFFER, 0, VBO_CAP, map));
    if (!vbo_ptr) rt_die("video: the vertex buffer cannot be mapped");
#endif
    std::vector<uint32_t> qi;
    for (uint32_t k = 0; k < 0x10000 / 4; ++k)
        for (uint32_t d : {0u, 1u, 2u, 0u, 2u, 3u}) qi.push_back(4 * k + d);
    glGenBuffers(1, &quad_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, qi.size() * sizeof(uint32_t), qi.data(), GL_STATIC_DRAW);
    struct A { GLuint loc; int n; GLenum type; bool norm, integer; size_t off; };
    const A attrs[] = {{0, 3, GL_FLOAT, false, false, offsetof(GVtx, pos)},
                       {1, 3, GL_FLOAT, false, false, offsetof(GVtx, nrm)},
                       {2, 3, GL_FLOAT, false, false, offsetof(GVtx, bin)},
                       {3, 3, GL_FLOAT, false, false, offsetof(GVtx, tan)},
                       {4, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col)},
                       {5, 4, GL_UNSIGNED_BYTE, true, false, offsetof(GVtx, col) + 4},
                       {6, 4, GL_FLOAT, false, false, offsetof(GVtx, tc)},
                       {7, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 16},
                       {8, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 32},
                       {9, 4, GL_FLOAT, false, false, offsetof(GVtx, tc) + 48},
                       {10, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx)},
                       {11, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 4},
                       {12, 4, GL_UNSIGNED_BYTE, false, true, offsetof(GVtx, mtx) + 8}};
    for (const A& a : attrs) {
        glEnableVertexAttribArray(a.loc);
        const void* offset = reinterpret_cast<const void*>(a.off);
        if (a.integer) glVertexAttribIPointer(a.loc, a.n, a.type, sizeof(GVtx), offset);
        else glVertexAttribPointer(a.loc, a.n, a.type, a.norm, sizeof(GVtx), offset);
    }

    glGenBuffers(1, &xf_ubo);
    glGenBuffers(1, &ps_ubo);
#ifdef WIIKIT_GL41
    GLint alignment = 1;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
    xf_ring.alignment = ps_ring.alignment = (size_t)std::max(1, alignment);
#else
    glBindBuffer(GL_UNIFORM_BUFFER, xf_ubo);
    glBufferData(GL_UNIFORM_BUFFER, sizeof xf, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, xf_ubo);
    glBindBuffer(GL_UNIFORM_BUFFER, ps_ubo);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(PSUniforms), nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, ps_ubo);
#endif
    glGenSamplers(8, samplers);

    transfer_prog = link({SCREEN_VS, TRANSFER_FS, {}});
    overlay_prog = link({SCREEN_VS, OVERLAY_FS, {}});
    downsample_prog = link({SCREEN_VS, DOWNSAMPLE_FS, {}});
    if (!transfer_prog || !overlay_prog || !downsample_prog) rt_die("video: display programs did not link");
    downsample_output = glGetUniformLocation(downsample_prog, "output_dims");
    glProgramUniform1i(transfer_prog, glGetUniformLocation(transfer_prog, "depth_image"), 1);
    copy_prog = link({FULLSCREEN_VS, COPY_FS, {}});
    if (!copy_prog) rt_die("video: the EFB copy program does not build");
    glProgramUniform1i(copy_prog, glGetUniformLocation(copy_prog, "efb_color"), 0);
    glProgramUniform1i(copy_prog, glGetUniformLocation(copy_prog, "efb_depth"), 1);
    copy_rect_loc = glGetUniformLocation(copy_prog, "u_rect");
    copy_mode_loc = glGetUniformLocation(copy_prog, "u_mode");
}

}  // namespace

// ---- the game's side ------------------------------------------------------------------------------
bool video_enabled() { return opt.enabled; }
bool video_async_draw_done() { return async_draw_done.load(std::memory_order_relaxed); }
void video_configure(const VideoOptions& o) {
    opt = o;
    efb_scale = std::max(1, o.scale);
    if (const char* pad = std::getenv("RECOMPLAUNCHER_PAD")) {
        if (std::string_view(pad) == "playstation") prompt_profile.last = controls::Style::PlayStation;
        else if (std::string_view(pad) == "xbox") prompt_profile.last = controls::Style::Xbox;
    }
}

const controls::Labels& controls::prompt_labels() { return active_labels; }
uint64_t controls::prompt_revision() { return label_revision; }
bool controls::invert_camera() { return camera_inverted.load(std::memory_order_relaxed); }
void video_install_graphics(const char* app_name, GraphicsOverlay overlay, controls::AtlasLookup prompts) {
    paint_overlay = overlay;
    lookup_prompts = prompts;
    if (opt.graphics_file.empty()) {
        if (char* prefs = SDL_GetPrefPath(nullptr, app_name)) {
            opt.graphics_file = (std::filesystem::path(prefs) / "graphics.cfg").string();
            SDL_free(prefs);
        }
    }
    std::ifstream in(opt.graphics_file);
    graphics.active = read_graphics_settings(in);
    texture_packs.open(std::filesystem::path(opt.graphics_file).parent_path()/"Texture Packs");
    if (opt.scale > 0) graphics.active.height = opt.scale * 480;
}
void video_install_settings_page(SettingsPage page) { settings_page = page; }
PictureSize video_picture_size(const GraphicsSettings& draft) {
    if (draft == graphics.active && displayed_picture.internal_w) return displayed_picture;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win, &w, &h);
    const auto r = picture_rect(float(w), float(h), screen_aspect(draft, float(w), float(h)));
    const auto scale = render_scale(draft);
    return {int(std::lround(scanout_w * scale.x)), int(std::lround(scanout_h * scale.y)),
            int(std::lround(r.w)), int(std::lround(r.h))};
}
GraphicsStatus video_graphics_status() {
    std::lock_guard lock(graphics_mutex);
    return graphics;
}
bool video_hdr_active() { return want_highlights; }
int video_install_difficulty(const char* app_name) {
    std::filesystem::path prefs(opt.graphics_file);
    if (prefs.empty()) {
        char* dir=SDL_GetPrefPath(nullptr,app_name);
        if (dir) { prefs=std::filesystem::path(dir)/"graphics.cfg";SDL_free(dir); }
    }
    std::ifstream input(prefs);
    return read_graphics_settings(input).difficulty;
}
void video_difficulty_notice(const char* event,int mode) {
    if (mode<0 || mode>2) return;
    video_show_message({MessageKind::Difficulty, mode});
    rt_log("difficulty: %s - %s",event,mode_names[mode]);
}
void video_show_message(const VideoMessage& message) {
    std::lock_guard lock(message_mutex);
    current_message = message;
    message_until = SDL_GetTicks() + (message.failed ? 5000 : 2000);
}
VideoMessage video_message() {
    std::lock_guard lock(message_mutex);
    return SDL_GetTicks() < message_until ? current_message : VideoMessage{};
}
void video_open_quick_menu() { quick_menu_requested = true; }
void video_quit() { quit_requested = true; }
int video_controller_style() {
    using controls::Style;
    const auto chosen = prompt_profile.override_style;
    if (chosen == Style::PlayStation || chosen == Style::Xbox || chosen == Style::Switch) return int(chosen);
    for (SDL_Gamepad* g : chan_pad)
        if (g) {
            const auto style = controls::gamepad_style(g);
            if (style == Style::PlayStation || style == Style::Switch) return int(style);
            break;
        }
    return int(Style::Xbox);
}
void video_preview_samples(const GraphicsSettings& draft) {
    // Called by the graphics menu painter on the thread that owns the GL context.
    static int last_w = 0, last_h = 0;
    const auto scale = render_scale(draft);
    const int w = std::lround(EFB_W * scale.x), h = std::lround(EFB_H * scale.y);
    if (w == last_w && h == last_h) return;
    last_w = w; last_h = h;
    unsigned mask = multisample_targets().probe(w, h, max_samples);
    if (scale == efb_scale) mask |= 1u << ms_samples;
    std::lock_guard lock(graphics_mutex);
    graphics.sample_mask = mask;
}
void video_apply_graphics(GraphicsSettings settings) {
    std::lock_guard lock(graphics_mutex);
    if (valid_settings(settings)) {
        requested_graphics = settings;
        graphics.result = GraphicsResult::Applying;
    }
}

VideoPerf g_vperf;
bool g_vperf_on = std::getenv("WIIKIT_PERF") != nullptr;

bool video_submit(std::vector<uint8_t>& rec, int frames, int wait_ms) {
    auto t0 = Clock::now();
    std::unique_lock<std::mutex> lk(qmx);
    // Under GPU pressure the renderer reduces work when two real frames are
    // queued. One reserve slot lets the game sample the next field's input
    // while those commands drain. An explicit queue limit takes precedence.
    const int limit = opt.frames_ahead ? opt.frames_ahead : (video_async_draw_done() ? 3 : 2);
    auto room = [limit] { return q_frames < limit && q.size() < 256; };
    bool ok = true;
    if (wait_ms < 0) q_space.wait(lk, room);
    else ok = q_space.wait_for(lk, std::chrono::milliseconds(wait_ms), room);
    if (g_vperf_on) g_vperf.wait += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
    if (!ok) return false;
    q.push_back(Chunk{std::move(rec), frames});
    q_frames += frames;
    // a buffer the renderer is done with, capacity and pages kept: fresh
    // allocations of megabytes a frame cost page faults and copies as they grow
    if (!spare.empty()) {
        rec = std::move(spare.back());
        spare.pop_back();
    } else {
        rec = std::vector<uint8_t>();
        rec.reserve(2u << 20);
    }
    lk.unlock();
    if (wake) SDL_SignalSemaphore(wake);
    return true;
}

bool video_efb_read(std::vector<uint32_t>& argb, std::vector<uint32_t>& z) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_argb = &argb;
    rb_z = &z;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        q.push_back(Chunk{{}, 0, true});
    }
    if (wake) SDL_SignalSemaphore(wake);
    // the console's CPU takes its interrupts while it waits: so does this wait
    while (!rb_ready) {
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

bool video_copy_read(uint32_t addr, int w, int h, std::vector<uint8_t>& rgba) {
    if (!opt.enabled) return false;
    std::unique_lock<std::mutex> lk(rb_mx);
    rb_rgba = &rgba;
    rb_w = w;
    rb_h = h;
    rb_ready = false;
    {
        std::lock_guard<std::mutex> ql(qmx);
        q.push_back(Chunk{{}, 0, true, addr});
    }
    if (wake) SDL_SignalSemaphore(wake);
    while (!rb_ready) {                              // taking interrupts meanwhile, as video_efb_read
        rb_cv.wait_for(lk, std::chrono::milliseconds(1));
        if (!rb_ready && t_ppc && g_ppc_pending.load(std::memory_order_relaxed)) {
            lk.unlock();
            ppc_poll(*t_ppc);
            lk.lock();
        }
    }
    return true;
}

// The game latches each finished frame from its retrace handler, often just
// after the renderer has looked at that retrace. Wake the renderer so the
// frame reaches the window in the same field.
static std::atomic<bool> scanout_dirty{false};
void video_set_xfb(uint32_t a) {
    if (xfb_addr.exchange(a) == a) return;
    scanout_dirty.store(true);
    if (wake) SDL_SignalSemaphore(wake);
}
void video_set_lines(uint32_t n) { vi_lines.store(n); }
std::atomic<bool> want_relative{false};
std::mutex motion_mx;
float motion_x = 0, motion_y = 0;
void video_set_relative_mouse(bool on) { want_relative = on; }
void video_take_mouse_motion(float& dx, float& dy) {
    std::lock_guard<std::mutex> lk(motion_mx);
    dx = motion_x; dy = motion_y;
    motion_x = motion_y = 0;
}

PadState video_pad() {
    std::lock_guard<std::mutex> lk(pad_mx);
    return pad;
}
ClassicState video_classic(int chan) {
    std::lock_guard<std::mutex> lk(pad_mx);
    return chan >= 0 && chan < 4 ? classic[chan] : ClassicState{};
}
void video_set_rumble(int chan, bool on) {
    if (chan >= 0 && chan < 4) rumble_want[chan] = on;
}
double video_field_rate() { return 1e9 / field_ns.load(std::memory_order_relaxed); }
void video_retrace(int64_t period_ns) {
    field_ns.store(period_ns, std::memory_order_relaxed);
    retraces.fetch_add(1);
    if (wake) SDL_SignalSemaphore(wake);
}

void video_run_headless_pad() {
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) rt_die("input: SDL_InitSubSystem: %s", SDL_GetError());
    load_keys(opt.keys);
    const auto start = Clock::now();
    while (opt.quit_after <= 0 || std::chrono::duration<double>(Clock::now() - start).count() < opt.quit_after) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) return;
            gamepad_event(event);
        }
        ClassicState channels[4]{};
        publish_pad({}, channels);
        SDL_Delay(5);
    }
}

// ---- the window --------------------------------------------------------------------------------
Clock::time_point settings_asked{};
bool settings_fresh = false;
void open_settings() {
    if (settings_state != Settings::Closed || !settings_page.open || !settings_page.open()) return;
    settings_state = Settings::Opening;
    settings_asked = Clock::now();
    settings_fresh = true;
    menu_events = {};
    pad_withheld = true;
}
// The key file, written through a temporary file and a rename, then read again.
static bool write_keys(const controls::Document& document) {
    const std::string path = opt.keys.empty() ? "keys.txt" : opt.keys;
    std::filesystem::path target(path), tmp(target);
    tmp += ".tmp." + std::to_string(SDL_GetPerformanceCounter());
    std::error_code error;
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out.write(document.text.data(), static_cast<std::streamsize>(document.text.size()));
    out.close();
    if (out) std::filesystem::rename(tmp, target, error);
    if (!out || error) {
        std::filesystem::remove(tmp, error);
        rt_log("video: cannot save the keys to %s", path.c_str());
        return false;
    }
    load_keys(path);
    return true;
}
// A control's inputs as the keys file names them; a controller's default stands for its own inputs.
static std::string inputs_of(const controls::Document& document, bool controller, int action) {
    const auto device = controller ? controls::Device::Gamepad : controls::Device::Keyboard;
    controls::Names names;
    for (const auto& name : document.get(device, controls::Action(action))) {
        if (controller && !SDL_strcasecmp(name.c_str(), "Default")) {
            const std::string defaults = controls::actions[action].pad_default;
            for (size_t at = 0; at < defaults.size();) {
                const size_t comma = defaults.find(", ", at);
                names.push_back(defaults.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
                at = comma == std::string::npos ? defaults.size() : comma + 2;
            }
        } else if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    return controls::join(names);
}
std::array<std::string, controls::Count> video_bindings(bool controller) {
    std::array<std::string, controls::Count> rows;
    for (int i = 0; i < controls::Count; ++i) rows[i] = inputs_of(prompt_bindings, controller, i);
    return rows;
}
std::string video_default_bindings(bool controller, int action) {
    if (action < 0 || action >= controls::Count) return {};
    controls::Document fresh{prompt_bindings.text};
    fresh.defaults(controller ? controls::Device::Gamepad : controls::Device::Keyboard);
    return inputs_of(fresh, controller, action);
}
bool video_bind(bool controller, int action, const std::string& input) {
    if (action < 0 || action >= controls::Count || input.empty()) return false;
    controls::Document document = prompt_bindings;
    document.set(controller ? controls::Device::Gamepad : controls::Device::Keyboard, controls::Action(action), {input});
    return write_keys(document);
}
bool video_default_binding(bool controller, int action) {
    if (action < 0 || action >= controls::Count) return false;
    controls::Document document = prompt_bindings;
    controls::Document fresh{prompt_bindings.text};
    fresh.defaults(controller ? controls::Device::Gamepad : controls::Device::Keyboard);
    const auto device = controller ? controls::Device::Gamepad : controls::Device::Keyboard;
    document.set(device, controls::Action(action), fresh.get(device, controls::Action(action)));
    return write_keys(document);
}
KeyPreferences video_key_preferences() {
    return {static_cast<int>(prompt_bindings.prompt_style()), prompt_bindings.dead_zone_percent(), prompt_bindings.camera_inverted()};
}
// The key file's button prompts, inverted camera and stick dead zone, the others as they are; -1 keeps one.
static void save_key_preferences(int style, int camera, int zone) {
    controls::Document document = prompt_bindings;
    const auto wanted_style = style >= 0 && style < static_cast<int>(std::size(controls::style_names)) ? controls::Style(style)
                                                                                                         : document.prompt_style();
    const bool wanted_camera = camera >= 0 ? camera != 0 : document.camera_inverted();
    const int wanted_zone = zone >= 0 ? std::min(zone, 90) : document.dead_zone_percent();
    if (wanted_style == document.prompt_style() && wanted_camera == document.camera_inverted() &&
        wanted_zone == document.dead_zone_percent()) return;
    document.set_preferences(wanted_style, wanted_camera, wanted_zone);
    if (!write_keys(document)) video_show_message({MessageKind::KeysFailed, 0, {}, true});
}
void video_set_key_preferences(const KeyPreferences& p) { save_key_preferences(p.style, p.invert, p.dead_zone); }
void close_settings() {
    settings_state = Settings::Closed;
    // The frames the game queued before it stopped are drawn in full. The pad stays withheld
    // until the button that closed the page is released.
    resumed_frames = 4;
    redraw_window = true;
}

void video_run(const char* title) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) rt_die("video: SDL_Init: %s", SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
#ifdef WIIKIT_GL41
    constexpr int minor = 1;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#else
    constexpr int minor = 5;
    bool debug = std::getenv("WIIKIT_GLDEBUG") != nullptr;
    if (debug) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
#endif
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // 720 lines at the screen's shape unless --window says otherwise;
    // fullscreen is SDL's borderless one at the desktop's mode: the other
    // windows stay, and the picture keeps its shape with bars at the sides
    int w0 = opt.window_w ? opt.window_w : std::lround(720 * (!graphics.active.widescreen && !opt.widescreen ? original_aspect
                                                             : graphics.active.ultrawide ? ultrawide_window : wide_aspect));
    int h0 = opt.window_h ? opt.window_h : 720;
    SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    if (paint_overlay) wflags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    // Window mode, unless --fullscreen or --windowed chose for this run
    const bool fullscreen = opt.fullscreen || (graphics.active.fullscreen && !opt.windowed);
    if (fullscreen) wflags |= SDL_WINDOW_FULLSCREEN;
    win = SDL_CreateWindow(title, w0, h0, wflags);
    if (!win) rt_die("video: SDL_CreateWindow: %s", SDL_GetError());
    if (paint_overlay && opt.window_w && !fullscreen) {
        float density = SDL_GetWindowPixelDensity(win);
        if (density > 1) {
            SDL_SetWindowSize(win, std::lround(w0 / density), std::lround(h0 / density));
            SDL_SyncWindow(win);
        }
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) rt_die("video: no OpenGL 4.%d context: %s", minor, SDL_GetError());
    SDL_GL_MakeCurrent(win, ctx);
    {
        std::lock_guard lock(graphics_mutex);
        graphics.active.vsync = set_vsync(graphics.active.vsync, false);
    }
    if (paint_overlay) rt_log("video: aspect %s, VSync %s, FPS display %s",
        graphics.active.widescreen ? "16:9" : "4:3", graphics.active.vsync ? "on" : "off",
        graphics.active.show_fps ? "on" : "off");
    if (!gl_load()) rt_die("video: OpenGL functions missing");
    rt_log("video: %s, %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
#ifndef WIIKIT_GL41
    if (debug) {
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(gl_debug, nullptr);
    }
#endif
    wake = SDL_CreateSemaphore(0);
    load_keys(opt.keys.empty() ? std::string("keys.txt") : opt.keys);
    if (opt.prompt_style >= 0 || opt.invert_camera >= 0 || opt.dead_zone >= 0)
        save_key_preferences(opt.prompt_style, opt.invert_camera, opt.dead_zone);
    picture_aspect = screen_aspect(graphics.active);
    if (paint_overlay) {
        efb_scale = render_scale(graphics.active);
    } else if (opt.scale <= 0) {
        // enough EFB lines for the screen's height at the window's first
        // size: 3 for 1080 or 1440 lines, 2 for 720
        int ww = 0, wh = 0;
        SDL_GetWindowSizeInPixels(win, &ww, &wh);
        float aspect = original_aspect;
        float sh = std::min((float)wh, (float)ww / aspect);
        efb_scale = std::clamp((int)std::ceil(sh / 480 - 0.01f), 1, 4);
    }
    setup();
    {
        std::lock_guard lock(graphics_mutex);
        glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
        if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic") ||
            SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic")) {
            GLint limit = 1;
            glGetIntegerv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &limit);
            graphics.max_anisotropy = supported_anisotropy(limit);
        }
        graphics.active.anisotropy = std::min(graphics.active.anisotropy, graphics.max_anisotropy);
        rt_log("video: world texture anisotropy %dx (device maximum %dx)", graphics.active.anisotropy, graphics.max_anisotropy);
        graphics.sample_mask = device_sample_mask = multisample_targets().probe(8, 8, max_samples);
        const auto requested = graphics.active;
        want_highlights = requested.hdr && hdr_display_active(win);
        if (!select_efb(efb_scale, graphics.active.samples)) {
            if (!replace_efb(1, 0)) rt_die("video: cannot allocate the GameCube framebuffer");
            graphics.active.height = 480;
            graphics.active.supersampling = 0;
            graphics.active.samples = 0;
        }
        if (graphics.active != requested) save_graphics(graphics.active);
        async_draw_done.store(paint_overlay && (graphics.active.rate || graphics.active.samples || graphics.active.vsync || efb_scale.above(2)));
    }
    warm_start();

    auto t0 = Clock::now(), t_title = t0;
    auto next_present = t0;
    auto last_extra = t0;
    double extra_seconds = .002;
    float& refresh = display_refresh;
    auto update_display_rate = [&] {
        if (const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win)); mode && mode->refresh_rate > 0)
            refresh = mode->refresh_rate;
    };
    update_display_rate();
    uint64_t frames_then = 0;
    uint64_t presents_then = 0, extras_then = 0, counter_swaps_then = 0;
    uint32_t seen = retraces.load();
    std::string base_title = title;
    for (;;) {
        SDL_Event e;
        bool quit = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || e.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED)
                update_display_rate();
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) drawable_changed = true;
            if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_RESTORED) redraw_window = true;
            if (e.type == SDL_EVENT_QUIT) quit = true;
            gamepad_event(e);
            // F11 or Alt+Enter: fullscreen and back
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.scancode == SDL_SCANCODE_F11 ||
                 ((e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) &&
                  (e.key.mod & SDL_KMOD_ALT)))) {
                const bool full = !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN);
                SDL_SetWindowFullscreen(win, full);
                // Window mode follows, and is saved for the next start
                std::lock_guard lock(graphics_mutex);
                if (graphics.active.fullscreen != full) {
                    graphics.active.fullscreen = full;
                    if (!save_graphics(graphics.active) && !opt.graphics_file.empty())
                        video_show_message({MessageKind::SaveFailed, 0, {}, true});
                }
                video_show_message({MessageKind::WindowMode, full});
            }
            // Shift+F12, for developers with WIIKIT_GXTRACE_KEY set: the next frame's GX commands to a file. F12 itself is
            // kept for a screenshot (IN_GAME_MENU.md).
            static const bool trace_key = std::getenv("WIIKIT_GXTRACE_KEY") != nullptr;
            if (trace_key && e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F12 && !e.key.repeat &&
                (e.key.mod & SDL_KMOD_SHIFT))
                gx_trace_next_frame();
            if (!settings_page.input) continue;
            // The quick menu: F1 and Esc open and close it, and so do a controller's Guide and Back + Start.
            bool toggle = e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                          (e.key.scancode == SDL_SCANCODE_F1 || e.key.scancode == SDL_SCANCODE_ESCAPE);
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                SDL_Gamepad* g = SDL_GetGamepadFromID(e.gbutton.which);
                const auto button = SDL_GamepadButton(e.gbutton.button);
                toggle |= button == SDL_GAMEPAD_BUTTON_GUIDE ||
                          (g && ((button == SDL_GAMEPAD_BUTTON_START && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK)) ||
                                 (button == SDL_GAMEPAD_BUTTON_BACK && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START))));
            }
            if (settings_state == Settings::Closed) {
                if (toggle) open_settings();
                continue;
            }
            // While it is open: the keys that are not held, what a keys page may bind, and the pointer
            if (toggle) menu_events.pressed |= SETTINGS_CLOSE;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                const bool alt_enter = (e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) &&
                                       (e.key.mod & SDL_KMOD_ALT);
                if (menu_events.key.empty() && !alt_enter) menu_events.key = controls::key_name(e.key.scancode);
                switch (e.key.key) {      // by the key's label, so Q and E are where the keyboard shows them
                case SDLK_RETURN: case SDLK_KP_ENTER:
                    if (!(e.key.mod & SDL_KMOD_ALT)) menu_events.pressed |= SETTINGS_ACCEPT;    // Alt+Enter is fullscreen
                    break;
                case SDLK_SPACE: menu_events.pressed |= SETTINGS_ACCEPT; break;
                case SDLK_BACKSPACE: menu_events.pressed |= SETTINGS_BACK; break;
                case SDLK_Q: menu_events.pressed |= SETTINGS_PREVIOUS; break;
                case SDLK_E: menu_events.pressed |= SETTINGS_NEXT; break;
                case SDLK_DELETE: menu_events.pressed |= SETTINGS_DEFAULT; break;
                default: break;
                }
            }
            const auto page_point = [&](float wx, float wy) {
                int w = 0, h = 0, pw = 0, ph = 0;
                SDL_GetWindowSize(win, &w, &h);
                SDL_GetWindowSizeInPixels(win, &pw, &ph);
                if (w <= 0 || h <= 0 || last_menu_rect.w <= 0 || last_menu_rect.h <= 0) return;
                menu_events.x = std::max(0.f, (wx * pw / w - last_menu_rect.x) / last_menu_rect.w * 480);
                menu_events.y = std::max(0.f, (wy * ph / h - last_menu_rect.y) / last_menu_rect.h * 360);
            };
            // The pointer moving selects; not the move that ending relative mouse mode makes as the menu opens
            if (e.type == SDL_EVENT_MOUSE_MOTION && SDL_GetWindowFromID(e.motion.windowID) == win &&
                Clock::now() - settings_asked > std::chrono::milliseconds(300))
                page_point(e.motion.x, e.motion.y);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && SDL_GetWindowFromID(e.button.windowID) == win) {
                static constexpr const char* mouse[] = {"", "Mouse Left", "Mouse Middle", "Mouse Right", "Mouse X1", "Mouse X2"};
                if (menu_events.key.empty() && e.button.button < std::size(mouse)) menu_events.key = mouse[e.button.button];
                page_point(e.button.x, e.button.y);
                if (e.button.button == SDL_BUTTON_LEFT) menu_events.click = true;
                if (e.button.button == SDL_BUTTON_RIGHT) menu_events.right_click = true;
            }
            if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y) menu_events.wheel += e.wheel.y > 0 ? -1 : 1;
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && menu_events.pad.empty())
                for (const auto& input : controls::pad_inputs)
                    if (input.button == e.gbutton.button) { menu_events.pad = input.name; break; }
            if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis < SDL_GAMEPAD_AXIS_COUNT) {
                // A stick pushed or a trigger pulled past halfway counts once, until it comes back.
                static int8_t pushed[SDL_GAMEPAD_AXIS_COUNT] = {};
                const int way = e.gaxis.value > 16000 ? 1 : e.gaxis.value < -16000 ? -1 : 0;
                int8_t& was = pushed[e.gaxis.axis];
                if (way && way != was && menu_events.pad.empty())
                    for (const auto& input : controls::pad_inputs)
                        if (input.axis == e.gaxis.axis && input.sign == way) { menu_events.pad = input.name; break; }
                if (std::abs(int(e.gaxis.value)) < 8000) was = 0;
                else if (way) was = int8_t(way);
            }
        }
        if (quit_requested) quit = true;
        if (quick_menu_requested.exchange(false) && settings_page.input) open_settings();
        auto now = Clock::now();
        if (opt.quit_after > 0 && std::chrono::duration<double>(now - t0).count() > opt.quit_after) quit = true;
        if (quit) {
            if (paint_overlay)
                rt_log("video: %llu moving frame pairs, %llu interpolated presentations", (unsigned long long)moving_scenes,
                       (unsigned long long)extra_presents);
            if (repeated_presents) rt_log("video: %llu still pictures shown again", (unsigned long long)repeated_presents);
            if (reduced_frames) rt_log("video: %llu native frames processed between full-resolution presentations",
                                      (unsigned long long)reduced_frames);
            rt_log("video: %llu frames, %llu presents, %llu draws, %llu programs (%llu linked, %llu from the shader cache)",
                   (unsigned long long)cnt.frames, (unsigned long long)cnt.presents,
                   (unsigned long long)cnt.draws, (unsigned long long)cnt.programs,
                   (unsigned long long)cnt.linked, (unsigned long long)cnt.cached);
            gx_report();
            std::fflush(stdout);
            std::_Exit(0);
        }
        update_pad();
        {
            bool rel = want_relative && settings_state == Settings::Closed && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS);
            if (rel != SDL_GetWindowRelativeMouseMode(win)) SDL_SetWindowRelativeMouseMode(win, rel);
            float dx = 0, dy = 0;
            SDL_GetRelativeMouseState(&dx, &dy);
            if (rel) {
                std::lock_guard<std::mutex> lk(motion_mx);
                motion_x += dx; motion_y += dy;
            }
        }
        if (settings_state != Settings::Closed) {
            // Behind the quick menu the counters keep their last reading, and start afresh after it.
            t_title = now;
            frames_then = cnt.frames;
            presents_then = cnt.presents; extras_then = extra_presents; counter_swaps_then = counter_only_swaps;
        } else if (now - t_title >= std::chrono::seconds(1)) {
            double s = std::chrono::duration<double>(now - t_title).count();
            const double fps = double((cnt.presents - presents_then) - (counter_only_swaps - counter_swaps_then)) / s;
            measured_fps = std::lround(fps);
            counter_swaps_then = counter_only_swaps;
            char buf[256];
            std::snprintf(buf, sizeof buf, "%s  |  %.1f fps", base_title.c_str(), fps);
            SDL_SetWindowTitle(win, buf);
            if (g_vperf_on && cnt.frames > frames_then) {
                double f = (double)(cnt.frames - frames_then);
                auto ms = [&](std::atomic<uint64_t>& a) { return (double)a.exchange(0) / 1e6 / f; };
                double vtx = ms(g_vperf.vtx), tex = ms(g_vperf.tex), wait = ms(g_vperf.wait), draw = ms(g_vperf.draw),
                       pres = ms(g_vperf.present);
                rt_log("perf: %.1f fps; frame %.1f ms; game thread: vertices %.1f, textures %.1f, waiting for the renderer %.1f; "
                       "renderer %.1f, presenting %.1f ms", f / s, 1000.0 * s / f, vtx, tex, wait, draw, pres);
            }
            frames_then = cnt.frames;
            if (g_vperf_on && graphics.active.rate)
                rt_log("display: %.1f presents/s, %llu intermediate, target %d, display %.2f Hz",
                       (cnt.presents - presents_then) / s, (unsigned long long)(extra_presents - extras_then),
                       graphics.active.rate, refresh);
            extras_then = extra_presents; presents_then = cnt.presents;
            t_title = now;
        }
        warm_poll();
        // The page opens between two frames, so that a change it applies meets no half-drawn picture.
        // A game that draws nothing just now (loading) does not keep it waiting.
        static Chunk held;
        static size_t held_from = 0;
        static bool holding = false;
        if (settings_state == Settings::Opening && now - settings_asked > std::chrono::milliseconds(250)) frame_reached = true;
        bool busy = false;
        for (int k = 0; k < 16 && settings_state != Settings::Open && !frame_reached; ++k) {
            Chunk c;
            size_t from = 0;
            if (holding) {
                c = std::move(held);
                from = held_from;
                holding = false;
            } else {
                std::lock_guard<std::mutex> lk(qmx);
                if (q.empty()) break;
                c = std::move(q.front());
                q.pop_front();
            }
            if (c.readback) { if (c.copy) copy_readback(c.copy); else efb_readback(); busy = true; continue; }
            auto te = Clock::now();
            const size_t stopped = exec(c.data, from, settings_state == Settings::Opening);
            if (g_vperf_on) g_vperf.draw += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - te).count();
            busy = true;
            if (stopped < c.data.size()) {
                // The rest of this record belongs to the next frame. It waits with the game.
                held = std::move(c);
                held_from = stopped;
                holding = true;
                break;
            }
            {
                std::lock_guard<std::mutex> lk(qmx);
                q_frames -= c.frames;
                c.data.clear();
                if (spare.size() < 16) spare.push_back(std::move(c.data));
            }
            q_space.notify_all();
            if (retraces.load() != seen) break;
        }
        if (settings_state == Settings::Opening && frame_reached) {
            settings_state = Settings::Open;
            settings_aspect = picture_aspect;
            redraw_window = true;
        }
        frame_reached = false;
        if (settings_state == Settings::Open) {
            update_graphics();                       // what the page applies, and a resized window
            // The menu's held keys and buttons: a press counts once it follows a release, and a held direction repeats
            // after 0.3 s, then about 12 times a second.
            static uint16_t down = 0xffff;
            static Clock::time_point repeat_at{};
            if (settings_fresh) { down = 0xffff; settings_fresh = false; }
            uint16_t bits = 0;
            const bool* keys = SDL_GetKeyboardState(nullptr);
            if (keys[SDL_SCANCODE_UP]) bits |= SETTINGS_UP;
            if (keys[SDL_SCANCODE_DOWN]) bits |= SETTINGS_DOWN;
            if (keys[SDL_SCANCODE_LEFT]) bits |= SETTINGS_LEFT;
            if (keys[SDL_SCANCODE_RIGHT]) bits |= SETTINGS_RIGHT;
            for (SDL_Gamepad* g : chan_pad) {
                if (!g) continue;
                const auto held = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
                const float x = axis(g, SDL_GAMEPAD_AXIS_LEFTX), y = axis(g, SDL_GAMEPAD_AXIS_LEFTY);
                if (held(SDL_GAMEPAD_BUTTON_DPAD_UP) || y < -.5f) bits |= SETTINGS_UP;
                if (held(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || y > .5f) bits |= SETTINGS_DOWN;
                if (held(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || x < -.5f) bits |= SETTINGS_LEFT;
                if (held(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || x > .5f) bits |= SETTINGS_RIGHT;
                // Face buttons by place: the bottom one is OK on every layout
                if (held(SDL_GAMEPAD_BUTTON_SOUTH)) bits |= SETTINGS_ACCEPT;
                if (held(SDL_GAMEPAD_BUTTON_EAST)) bits |= SETTINGS_BACK;
                if (held(SDL_GAMEPAD_BUTTON_WEST)) bits |= SETTINGS_DEFAULT;
                if (held(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) bits |= SETTINGS_PREVIOUS;
                if (held(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) bits |= SETTINGS_NEXT;
            }
            constexpr uint16_t directions = SETTINGS_UP | SETTINGS_DOWN | SETTINGS_LEFT | SETTINGS_RIGHT;
            const uint16_t pressed = (bits & ~down) | menu_events.pressed;
            uint16_t repeating = pressed;
            if (bits & ~down & directions) repeat_at = now + std::chrono::milliseconds(300);
            else if ((bits & directions) && now >= repeat_at) {
                repeating |= bits & directions;
                repeat_at = now + std::chrono::milliseconds(83);
            }
            down = bits;
            menu_events.pressed = pressed;
            menu_events.repeating = repeating;
            const bool open = settings_page.input(menu_events);
            menu_events = {};
            if (!open) close_settings();
            const uint32_t field = retraces.load();
            const bool tick = field != seen;
            if (tick) { cnt.scanouts++; seen = field; }
            present(tick, false);
            SDL_WaitSemaphoreTimeout(wake, 5);
            continue;
        }
        uint32_t r = retraces.load();
        const bool native_tick = r != seen;
        if (native_tick) { cnt.scanouts++; seen = r; }
        // A new scanout address is worth a swap only when it names a finished
        // copy. Any other address shows the newest copy, paced by retraces.
        const bool scanout_changed = scanout_dirty.exchange(false) && xfbs.contains(xfb_addr.load());
        const int rate = extra_rate();
        // A scene recorded for a target the game has since met has no use.
        if (!rate && (recording_valid || display_scene.complete)) reset_scenes();
        const auto display_now = Clock::now();
        bool moving = rate && scene_moves && !(SDL_GetWindowFlags(win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
        // Reserve the upcoming real frame's slot. Measure the cost of a complete
        // intermediate render and swap on this GPU. Unlocked uses every remaining
        // slot whose work fits. After a scene change, gradually retry cheaper draws.
        const double remaining = source_interval - std::chrono::duration<double>(display_now - scene_time).count();
        const double age = std::chrono::duration<double>(display_now - last_extra).count();
        const double estimated = std::max(.00025, extra_seconds - .025 * age);
        const bool within_budget = remaining > estimated + .002;
        const bool can_generate = moving && within_budget;
        const bool due = display_now >= next_present;
        const bool fixed_rate = rate > 0 || rate == -1;
        const bool dump_due = native_tick && opt.dump_dir && cnt.scanouts % opt.dump_every == 0;
        // A still picture keeps a fixed target's cadence: the newest frame is shown again at the
        // target's interval, while a whole interval remains before the next real frame. A target
        // that is no multiple of the game's rate stays below itself: 144 shows 120 pictures.
        static Clock::time_point real_shown{};
        static int repeats = 0;
        const double target_period = fixed_rate ? 1.0 / (rate == -1 ? refresh : (float)rate) : 0;
        const auto next_repeat = [&] {
            return real_shown + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(target_period * (repeats + 1)));
        };
        const auto repeat_fits = [&] {
            return fixed_rate && !moving && real_shown != Clock::time_point{} && display_now >= catch_up_until &&
                   (repeats + 2) * target_period <= 1.02 * field_ns.load(std::memory_order_relaxed) / 1e9 &&
                   !(SDL_GetWindowFlags(win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
        };
        const bool repeat = !native_tick && !scanout_changed && repeat_fits() && display_now >= next_repeat();
        // On an overloaded GPU, a window swap can stall the host for an
        // entire PAL field. Service queued real frames ahead of extra swaps.
        // Keep presenting at least every other field while catching up.
        if (!dump_due && video_async_draw_done() &&
            display_now - last_swap < std::chrono::nanoseconds(2 * field_ns.load(std::memory_order_relaxed))) {
            // A fast game thread queues the next frame before the renderer
            // gets here. A retrace still shows its own frame then, unless
            // the renderer is catching up or its previous swap returned late.
            const bool settled = native_tick && display_now >= catch_up_until &&
                display_now - last_swap >= std::chrono::nanoseconds(field_ns.load(std::memory_order_relaxed) / 2);
            std::lock_guard lock(qmx);
            if (q_frames > (settled ? 1 : 0)) continue;
        }
        const bool wants_present = (can_generate ? due : native_tick || scanout_changed) || (moving && due && remaining <= 0);
        if ((wants_present && (!fixed_rate || due)) || dump_due || repeat) {
            auto tp = Clock::now();
            const auto swaps_before = cnt.presents;
            const auto before = extra_presents;
            const bool again = repeat && !wants_present && !dump_due;
            present(native_tick, can_generate || (moving && remaining <= 0), again);
            if (again) { ++repeats; ++repeated_presents; }
            else if (swaps_before != cnt.presents && before == extra_presents) { real_shown = tp; repeats = 0; }
            if (before != extra_presents) {
                last_extra = Clock::now();
                const double elapsed = std::chrono::duration<double>(last_extra - tp).count();
                extra_seconds = std::clamp(std::max(elapsed, .8 * estimated + .2 * elapsed), .00025, .060);
            }
            if (fixed_rate && !again && (moving || swaps_before != cnt.presents)) {
                // A real frame shown between moving scenes counts toward the same target.
                const double seconds = 1.0 / (rate == -1 ? refresh : (float)rate);
                const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
                next_present = std::max(next_present + period, tp);
                if (next_present <= tp) next_present = tp + period;
            } else if (!fixed_rate) next_present = tp;
            if (g_vperf_on) g_vperf.present += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - tp).count();
            busy |= native_tick;
        }
        if (!busy) {
            const auto now = Clock::now();
            if (can_generate && rate == -2) continue;
            int timeout = can_generate ? (int)std::ceil(std::chrono::duration<double, std::milli>(next_present - now).count())
                        : repeat_fits() ? (int)std::ceil(std::chrono::duration<double, std::milli>(next_repeat() - now).count()) : 5;
            SDL_WaitSemaphoreTimeout(wake, std::clamp(timeout, 0, 5));
        }
    }
}
