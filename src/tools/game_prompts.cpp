#include "control_prompts.h"

// GXRP08 uses small rectangles inside shared texture sheets for both dialogue
// symbols and Action Triggers. Replace only those rectangles. The identifiers
// below are hashes of the original tiled data supplied by the player's disc.
std::span<const controls::PromptRect> game_prompt_atlas(uint64_t content, int width, int height) {
    using namespace controls;
    static constexpr PromptRect menu_icons[] = {
        {0,0,24,24,A},{24,0,24,24,B},{48,0,24,24,Y},{72,0,24,24,X},
        {96,0,24,24,L},{120,0,24,24,R},{144,0,24,24,Z}
    };
    static constexpr PromptRect menu_tabs[] = {{8,8,26,20,L},{264,8,26,20,R}};
    static constexpr PromptRect help[] = {{144,0,24,24,A},{168,0,24,24,B},{192,0,24,24,L},{216,0,24,24,R}};
    // The command bar's Y and X kidney shapes sit inside the bar, so their buttons are drawn over it.
    // The Action Trigger's grey Z shape and Rotation's grey L trigger sit inside blue boxes and are painted out first.
    static constexpr PromptRect battle[] = {{403,7,23,23,A},{57,50,18,18,B},{171,0,25,25,Y,true},{205,17,22,22,X,true},
                                            {88,48,36,17,Z,false,true},{363,93,31,17,L,false,true}};
    static constexpr PromptRect charge[] = {{440,88,72,48,A}};
    static constexpr PromptRect arts[] = {{448,0,24,24,A}};
    static constexpr PromptRect weapon[] = {{328,96,32,32,A},{360,96,32,32,Y},{392,96,32,32,X},{424,96,32,32,B}};
    static constexpr PromptRect dna[] = {
        {0,0,104,32,Start},
        {328,96,32,24,A},{360,96,32,24,B},{392,96,32,24,X},{424,96,32,24,Y},
        {328,120,32,24,A},{360,120,32,24,B},{392,120,32,24,X},{424,120,32,24,Y},
        {328,144,32,24,A},{360,144,32,24,B},{392,144,32,24,X},{424,144,32,24,Y}
    };
    static constexpr PromptRect combo[] = {{128,80,48,48,A},{176,80,48,56,X},{224,80,48,56,Y}};
    static constexpr PromptRect command[] = {{280,48,48,48,A},{328,48,48,56,X},{376,48,48,56,Y}};
    if (width == 512 && height == 24 && content == 0xf09192ff73ebe186ull) return menu_icons;
    if (width == 296 && height == 296 && content == 0x5595352528c281deull) return menu_tabs;
    if (width == 240 && height == 24 && content == 0xe7e03f8012aabef5ull) return help;
    if (width == 512 && height == 128) switch (content) {
        case 0x165e7f963246c966ull: case 0x81ed1142fcda1495ull: case 0x9476f911847dc410ull: return battle;
    }
    if (width == 512 && height == 512) switch (content) {
        case 0x83e88e1c5fad2119ull: case 0x9405d9262c685702ull: case 0xe2a1956731fbd4a0ull: return charge;
        case 0x2270b2d461e4868aull: case 0x5e0458e8259b6fcdull: case 0xa4182f24ff204e19ull: return arts;
        case 0x104de1ad6f245b50ull: case 0x4af515eac8a8650full: case 0x81770280b1fd364bull: return weapon;
        case 0x39b37eab34b0c3c6ull: case 0x670a2fafcd17d572ull: case 0xeb43b15b5390ff27ull: return dna;
        case 0x8efc72c4ca0ad1acull: case 0xa08955acbfc2e90dull: case 0xf8972d59224f7a70ull: return combo;
        case 0x0917923d8b43ea44ull: case 0xbc9518f620af0795ull: case 0xf4e46ba2c1b06694ull: return command;
    }
    return {};
}
