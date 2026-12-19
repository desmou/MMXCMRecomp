// Mega Man X: Command Mission — the port's own layer over the wiikit runtime.
//
// Linked into wiiboot by mmxcm.cmake. What belongs here is what only this
// game needs.
#include "mem.h"
#include "rt.h"
#include "video.h"
#include <cstdlib>
#include <cstring>

#include "graphics_menu.h"
#include "difficulty.h"
#include <algorithm>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif
void install_radar();
void install_rewards();

namespace {

// SoundInit gives the sound driver (CpInitSoundDriver, through
// CpCall_SndDriver) a pointer to a local it never writes (its r1 + 8), and
// the driver takes its heap from there. On the console that slot holds what
// the last call at that depth left: the r30 VIWaitForRetrace saved while
// ARAMInit waited for its transfer, 0 since __init_registers, so the driver
// allocates from heap 0. Here the transfer can end before that wait starts
// (the host's thread can be held up longer than the whole transfer), and an
// interrupt frame's back chain lands in the slot instead: a heap of
// 0x805Cxxxx, and a crash in OSAllocFromHeap. The slot is given the
// console's 0 before the call.
PPCFunc orig_sound_init = nullptr;
void sound_init(PPCContext& c) {
    st32(c.r[1] - 0x20 + 8, 0);                  // its frame is 0x20 bytes
    orig_sound_init(c);
}

uint64_t audio_thread_ns() {
#ifdef _WIN32
    FILETIME start, end, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &start, &end, &kernel, &user)) return 0;
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return (ticks(kernel) + ticks(user)) * 100;
#else
    timespec cpu;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu)) return 0;
    return uint64_t(cpu.tv_sec) * 1000000000u + uint64_t(cpu.tv_nsec);
#endif
}

PPCFunc original_audio_dma, original_dsp_resume, original_start_delay;
thread_local uint64_t audio_callback_cpu_ns = 0;

void run_audio_callback(PPCContext& c, PPCFunc original) {
    const uint64_t previous = audio_callback_cpu_ns;
    if (!previous) audio_callback_cpu_ns = audio_thread_ns();
    original(c);
    audio_callback_cpu_ns = previous;
}

void audio_start_delay(PPCContext& c) {
    original_start_delay(c);
    if (!audio_callback_cpu_ns) return;
    // MusyX budgets the DSP using the time since the AI callback. The native
    // DSP runs synchronously and waits for that callback to submit its list.
    // Time the host left this thread asleep cannot have consumed its frame.
    // Keep the game's measured delay up to the time actually spent on CPU.
    const uint64_t now = audio_thread_ns();
    if (now >= audio_callback_cpu_ns)
        c.r[3] = static_cast<uint32_t>(std::min<uint64_t>(c.r[3], (now - audio_callback_cpu_ns) / 1000));
}

// The C stick turns the camera the way games of 2004 did: pushed right, the
// view swings left. Games since turn it the other way, and this one has no
// option for it: the port turns the C stick's X around. MMXCM_CAMERA=console
// in the environment keeps the console's way.
const char* camera_override = nullptr;
void camera_filter(int, ClassicState& s) {
    bool modern = camera_override ? std::strcmp(camera_override, "console") != 0 : !controls::invert_camera();
    if (modern) s.rx = -s.rx;
}

void install() {
    orig_sound_init = ppc_hook("SoundInit", sound_init);
    original_audio_dma = ppc_hook("salCallback", [](PPCContext& c) { run_audio_callback(c, original_audio_dma); });
    original_dsp_resume = ppc_hook("dspResumeCallback", [](PPCContext& c) { run_audio_callback(c, original_dsp_resume); });
    original_start_delay = ppc_hook("salGetStartDelay", audio_start_delay);
    install_radar();
    install_graphics_menu();
    install_difficulty();
    install_rewards();   // after install_graphics_menu, which reads graphics.cfg
    camera_override = std::getenv("MMXCM_CAMERA");
    wpad_set_classic_filter(camera_filter);
}

RtGameLayer layer("Mega Man X: Command Mission", install);

}  // namespace
