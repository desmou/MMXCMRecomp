// Battle rewards: the cheats, on the page opened from Gameplay in the settings page, the launcher and
// RecompLauncher's settings, chooses exp_rate, zenny_rate, fme_rate and
// drop_rate in graphics.cfg, percentages that
// multiply what each defeated enemy gives. They are read as each enemy is
// defeated, so a change applies from the next one; at 100 nothing changes.
#include "rt.h"
#include "video.h"
#include <algorithm>
#include <cstring>

void install_rewards();

namespace {
// b_enemy_bonus(BTL_FIGHTER*) runs once for each defeated enemy. It adds the
// enemy's Zenny, EXP and Force Metal Energy to the battle's totals, each
// capped at 999,999, which the results screen pays out; the Force Metal
// Generator spends the energy. Then it rolls the enemy's two drop slots: a
// percent chance against rand() % 101 for an item, weapon, Force Metal or
// sub-weapon the party holds fewer than nine of. A raised chance leaves the
// number of rand() calls as it was.
constexpr uint32_t battle_zenny = 0x804A3834, battle_exp = 0x804A3838, battle_fme = 0x804A383C;
constexpr uint32_t drop_chances = 0xA810;  // two words in the enemy's BTL_FIGHTER
constexpr int64_t battle_cap = 999999;
PPCFunc enemy_bonus;

void scale_gain(uint32_t total, uint32_t before, int rate) {
    const int64_t gained = int64_t(int32_t(ld32(total))) - int32_t(before);
    if (gained > 0 && rate != 100)
        st32(total, uint32_t(std::min(int32_t(before) + gained * rate / 100, battle_cap)));
}

void bonus(PPCContext& c) {
    const GraphicsSettings rates = video_graphics_status().active;
    const int exp_rate = rates.exp_rate, zenny_rate = rates.zenny_rate, fme_rate = rates.fme_rate, drop_rate = rates.drop_rate;
    static int logged[4] = {100, 100, 100, 100};
    if (const int now[4] = {exp_rate, zenny_rate, fme_rate, drop_rate}; !std::equal(now, now + 4, logged)) {
        rt_log("rewards: EXP %d%%, Zenny %d%%, Force Metal Energy %d%%, enemy drops %d%%", exp_rate, zenny_rate, fme_rate, drop_rate);
        std::copy(now, now + 4, logged);
    }
    const uint32_t enemy = c.r[3];
    const uint32_t zenny = ld32(battle_zenny), exp = ld32(battle_exp), fme = ld32(battle_fme);
    const bool drops = drop_rate != 100 && enemy >= 0x80000000 && enemy < 0x81800000 - drop_chances - 8;
    uint32_t chance[2] = {};
    for (int slot = 0; drops && slot < 2; ++slot) {
        const uint32_t at = enemy + drop_chances + 4 * slot;
        chance[slot] = ld32(at);
        const int32_t own = int32_t(chance[slot]);   // 0 is no drop; a roll of 100 needs 100
        if (own > 0) st32(at, uint32_t(std::max<int64_t>(own, std::min<int64_t>((int64_t(own) * drop_rate + 50) / 100, 100))));
    }
    enemy_bonus(c);
    for (int slot = 0; drops && slot < 2; ++slot) st32(enemy + drop_chances + 4 * slot, chance[slot]);
    scale_gain(battle_zenny, zenny, zenny_rate);
    scale_gain(battle_exp, exp, exp_rate);
    scale_gain(battle_fme, fme, fme_rate);
}
}

void install_rewards() {
    if (std::memcmp(host(0x80000000), "GXRP08", 6)) return;
    enemy_bonus = ppc_hook("b_enemy_bonus__FP11BTL_FIGHTER", bonus);
    if (!enemy_bonus) rt_log("rewards: this build has no b_enemy_bonus hook; battle rewards stay at 100%%");
}
