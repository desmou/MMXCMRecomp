#include "difficulty.h"
#include "rt.h"
#include "video.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace {
enum Mode { Original, Hard, Nightmare };
std::atomic<int> active{Original};
PPCFunc start_game, save_slot, load_slot, apply_damage, fighter_speed, weapon_energy;
// Builds before the one setting kept each campaign's difficulty in its save: CMDF and a header, in the reserved
// tail of one retail card block. A save made now clears them, so an older build does not apply them either.
constexpr uint32_t marker = 0x434d4446;
constexpr uint32_t slot_extension = 0x4000 + 0x1fe0;
constexpr uint32_t fighter_size = 0xab78, turn_actor = 0x96138;

void announce(const char* event, int mode) {
    active.store(mode,std::memory_order_relaxed);
    video_difficulty_notice(event,mode);
}
// The setting, saved in graphics.cfg, where the settings page and the launchers read it.
void save(int mode) {
    auto settings=video_graphics_status().active;
    if (settings.difficulty==mode) return;
    settings.difficulty=mode;
    video_apply_graphics(settings);
}
// Esc → Difficulty
void choose(int mode) {
    if (mode < Original || mode > Nightmare) return;
    save(mode);
    announce("Difficulty",mode);
}
uint32_t fighters(const PPCContext& c) {
    const uint32_t base=ld32(c.r[13]-0x75c8);
    return base>=0x80000000 && base<=0x81800000-turn_actor-4 ? base : 0;
}
int percent(uint32_t value,int multiplier,int ceiling) {
    return int(std::clamp<int64_t>((int64_t(value)*multiplier+50)/100,1,ceiling));
}
void damage(PPCContext& c) {
    const int mode=active.load(std::memory_order_relaxed);
    if (mode!=Original && c.r[3]<3 && int32_t(c.r[4])>0) {
        const auto base=fighters(c);
        const uint32_t actor=base ? ld32(base+turn_actor) : 0;
        if (actor>=3 && actor<7) c.r[4]=percent(c.r[4],mode==Hard ? 118 : 135,99999);
    }
    apply_damage(c);
}
void speed(PPCContext& c) {
    const auto fighter=c.r[3];
    const int mode=active.load(std::memory_order_relaxed);
    const auto base=mode==Original ? 0 : fighters(c);
    fighter_speed(c);
    if (!base || fighter<base+3*fighter_size || fighter>=base+7*fighter_size ||
        (fighter-base)%fighter_size || !c.r[3] || c.r[3]>200) return;
    const uint32_t life=ld32(fighter+0x150), maximum=ld32(fighter+0x158);
    const bool wounded=life && maximum && life<=maximum/2;
    const int multiplier=mode==Hard ? 110 : wounded ? 145 : 118;
    c.r[3]=percent(c.r[3],multiplier,200);
}
void energy(PPCContext& c) {
    weapon_energy(c);
    const int mode=active.load(std::memory_order_relaxed);
    if (mode!=Original && c.r[3] && c.r[3]<=100)
        c.r[3]=percent(c.r[3],mode==Hard ? 90 : 80,100);
}
}
void choose_new_game_difficulty(int mode) {
    if (mode < Original || mode > Nightmare) return;
    save(mode);
    active.store(mode, std::memory_order_relaxed);
}
int campaign_difficulty() { return active.load(std::memory_order_relaxed); }
void choose_campaign_difficulty(int mode) {
    if (mode >= Original && mode <= Nightmare) announce("Difficulty", mode);
}
void install_difficulty() {
    if (std::memcmp(host(0x80000000),"GXRP08",6)) return;
    const int pref=video_install_difficulty("Mega Man X Command Mission",[]{return active.load(std::memory_order_relaxed);},choose);
    active=pref;
    start_game=ppc_hook("battle_status_init__Fv",[](PPCContext& c) {
        // This title call starts a new campaign. Battle Retry has its own path.
        if (c.lr==0x8000d8cc) announce("New game",active.load(std::memory_order_relaxed));
        start_game(c);
    });
    save_slot=ppc_hook("set_save_data__FP9CARD_WORKP12MEMCARD_WORK",[](PPCContext& c) {
        const uint32_t at=c.r[3]+slot_extension;
        save_slot(c);
        if (ld32(at)==marker) { st32(at,0); st32(at+4,0); }
    });
    load_slot=ppc_hook("set_load_data__FP9CARD_WORK",[](PPCContext& c) {
        load_slot(c);
        announce("Loaded",active.load(std::memory_order_relaxed));   // the setting, whatever the save held
    });
    apply_damage=ppc_hook("btl_damage__Fiiii",damage);
    fighter_speed=ppc_hook("b_get_speed__FP11BTL_FIGHTER",speed);
    weapon_energy=ppc_hook("b_get_pl_we_add__Fiiiii",energy);
}
