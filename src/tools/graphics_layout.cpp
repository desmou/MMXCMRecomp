#include "graphics_menu.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace {
// The names and choice words are those of the shared settings standard (recomp-launcher's docs/SETTINGS.md),
// the same in the launcher and in RecompLauncher's settings; French and German are this page's own.
struct Labels {
    const char *title, *resolution, *aa, *rate, *display, *original, *off, *unlocked;
    const char *open, *apply, *back, *applied, *applying, *unsupported, *save_failed;
    const char *aspect, *vsync, *fps, *on, *anisotropy;
    const char *scale, *window, *filter, *area, *linear, *internal, *output, *frame_times;
    const char *from_display, *anisotropic;
    const char* aspects[3];      // Original (4:3), Widescreen (16:9), Ultrawide
};

struct DifficultyLabels {
    const char* title;
    const char* modes[3];
    const char* description[3][2];
    const char* start;
};
constexpr DifficultyLabels difficulty_labels[] = {
    {"Choose difficulty", {"Original", "Hard", "Nightmare"},
     {{"Original enemy damage and Speed.", "Standard Weapon Energy gain."},
      {"Enemy attacks deal 18% more damage.", "Enemies act sooner. You gain less Weapon Energy."},
      {"Enemy attacks deal 35% more damage.", "Enemies get even faster at half health."}}, "Start game"},
    {"Choisir la difficulté", {"Originale", "Difficile", "Cauchemar"},
     {{"Dégâts et vitesse des ennemis d’origine.", "Gain d’énergie d’arme normal."},
      {"Les ennemis infligent 18 % de dégâts en plus.", "Ils agissent plus vite. Le gain d’énergie d’arme diminue."},
      {"Les ennemis infligent 35 % de dégâts en plus.", "À mi-vie, ils accélèrent encore."}}, "Commencer"},
    {"Schwierigkeit wählen", {"Original", "Schwer", "Albtraum"},
     {{"Gegner haben ihre ursprünglichen Kampfwerte.", "Du erhältst die normale Waffenenergie."},
      {"Gegner verursachen 18 % mehr Schaden.", "Sie handeln früher. Du erhältst weniger Waffenenergie."},
      {"Gegner verursachen 35 % mehr Schaden.", "Ab halber Lebensenergie werden sie noch schneller."}}, "Spiel starten"}
};
const Labels strings[] = {
    {"Graphics", "Internal resolution", "Anti-aliasing", "Frame rate", "Match display", "Original", "Off", "Unlocked",
     "Open graphics settings", "Apply", "Back", "Settings saved", "Applying…", "Mode unavailable", "Applied for this session",
     "Aspect ratio", "VSync", "FPS counter", "On", "Texture filtering",
     "Render scale", "Match window", "Downsampling", "Area average", "Bilinear", "Internal", "Output", "Frame-time graph",
     "From display", "anisotropic", {"Original (4:3)", "Widescreen (16:9)", "Ultrawide (fills the window)"}},
    {"Graphismes", "Résolution interne", "Anticrénelage", "Images par seconde", "Selon l’écran", "D’origine", "Désactivé", "Illimité",
     "Ouvrir les réglages graphiques", "Appliquer", "Retour", "Réglages enregistrés", "Application…", "Mode indisponible", "Appliqué pour cette session",
     "Format d’image", "Synchro verticale", "Compteur d’IPS", "Activé", "Filtrage des textures",
     "Échelle de rendu", "Selon la fenêtre", "Réduction", "Moyenne", "Bilinéaire", "Interne", "Sortie", "Durée des images",
     "Selon l’écran", "anisotrope", {"D’origine (4:3)", "Large (16:9)", "Ultra-large (remplit la fenêtre)"}},
    {"Grafik", "Interne Auflösung", "Kantenglättung", "Bildrate", "Wie Bildschirm", "Original", "Aus", "Unbegrenzt",
     "Grafikeinstellungen öffnen", "Anwenden", "Zurück", "Einstellungen gespeichert", "Wird angewendet…", "Modus nicht verfügbar", "Für diese Sitzung übernommen",
     "Bildformat", "VSync", "FPS-Anzeige", "Ein", "Texturfilterung",
     "Renderskalierung", "Wie Fenster", "Verkleinerung", "Flächenmittel", "Bilinear", "Intern", "Ausgabe", "Framezeit-Diagramm",
     "Vom Bildschirm", "anisotrop", {"Original (4:3)", "Breitbild (16:9)", "Ultrabreit (füllt das Fenster)"}}
};
// The page's tabs, in the standard's order: Gameplay, Controls, Display, Graphics, Interface.
constexpr const char* tab_names[][5] = {
    {"Gameplay", "Controls", "Display", "Graphics", "Interface"},
    {"Jeu", "Commandes", "Affichage", "Graphismes", "Interface"},
    {"Spiel", "Steuerung", "Anzeige", "Grafik", "Oberfläche"}
};
struct GameLabels {
    const char *difficulty, *edit, *open, *note, *camera, *prompts;
    const char *dead_zone, *game_own, *zone_note, *invert, *cheats, *cheats_note;
    const char *window, *windowed, *fullscreen, *language, *language_note;
};
constexpr GameLabels game_labels[] = {
    {"Difficulty", "Edit keys…", "Open", "Every save plays at this difficulty.", "Camera speed", "Button prompts",
     "Stick dead zone", "The game's own", "How much of a stick's travel round its centre is ignored.", "Invert horizontal camera",
     "Cheats", "Battle rewards above the game's own. Each is Original by default.",
     "Window mode", "Windowed", "Fullscreen", "Language", "Used when the game next starts."},
    {"Difficulté", "Modifier les touches…", "Ouvrir", "Toutes les sauvegardes se jouent dans cette difficulté.", "Vitesse de la caméra",
     "Icônes des touches",
     "Zone morte du stick", "Celle du jeu", "La part de la course du stick ignorée autour du centre.", "Inverser la caméra horizontale",
     "Triches", "Plus de récompenses de combat. Chacune est d’origine par défaut.",
     "Mode de fenêtre", "Fenêtré", "Plein écran", "Langue", "Utilisée au prochain démarrage du jeu."},
    {"Schwierigkeit", "Tasten ändern…", "Öffnen", "Alle Spielstände nutzen diese Schwierigkeit.", "Kamerageschwindigkeit", "Tastensymbole",
     "Stick-Totzone", "Die des Spiels", "Wie viel vom Weg des Sticks um die Mitte ignoriert wird.", "Horizontale Kamera umkehren",
     "Cheats", "Mehr Kampfbelohnungen. Jede steht zuerst auf Original.",
     "Fenstermodus", "Fenster", "Vollbild", "Sprache", "Wird beim nächsten Spielstart verwendet."}
};
// Language's choices, each in its own words
constexpr const char* language_names[] = {"English", "Français", "Deutsch"};
// Button prompts' choices, by controls::Style's number: Auto, Keyboard, PlayStation, Xbox, Original, Switch.
constexpr const char* prompt_names[][6] = {
    {"Automatic (as your controller)", "Keyboard", "PlayStation", "Xbox", "The game's own", "Nintendo Switch"},
    {"Automatique (selon la manette)", "Clavier", "PlayStation", "Xbox", "Celles du jeu", "Nintendo Switch"},
    {"Automatisch (wie dein Controller)", "Tastatur", "PlayStation", "Xbox", "Die des Spiels", "Nintendo Switch"}
};
// The battle rewards: what each defeated enemy gives, times the chosen rate, within the game's own limits.
struct RewardLabels { const char *exp, *zenny, *fme, *drops, *note, *drop_note; };
constexpr RewardLabels reward_labels[] = {
    {"EXP", "Zenny", "Force Metal Energy", "Enemy drops", "Each defeated enemy gives more, up to the game's limits.",
     "Each drop's chance is multiplied, up to 100%."},
    {"Expérience", "Zenny", "Énergie Force Metal", "Butin des ennemis", "Chaque ennemi vaincu rapporte plus, dans les limites du jeu.",
     "La chance de chaque butin est multipliée, jusqu’à 100 %."},
    {"Erfahrung", "Zenny", "Force-Metal-Energie", "Gegnerbeute", "Besiegte Gegner geben mehr, bis zu den Grenzen des Spiels.",
     "Die Chance jeder Beute wird vervielfacht, bis zu 100 %."}
};
using enum GraphicsRow;
// Each tab's rows, in the launcher's order. HDR and the keys editor exist on Windows.
constexpr GraphicsRow gameplay_rows[] = {Difficulty, Cheats};
constexpr GraphicsRow cheats_rows[] = {ExpRate, ZennyRate, FmeRate, DropRate};   // the Cheats page, opened from Gameplay
#ifdef _WIN32
constexpr GraphicsRow controls_rows[] = {CameraSpeed, DeadZone, InvertCamera, Controls};
constexpr GraphicsRow display_rows[] = {WindowMode, Rate, Aspect, VSync, Hdr, PaperWhite, Peak};
#else
constexpr GraphicsRow controls_rows[] = {CameraSpeed, DeadZone, InvertCamera};
constexpr GraphicsRow display_rows[] = {WindowMode, Rate, Aspect, VSync};
#endif
constexpr GraphicsRow graphics_rows[] = {Resolution, Scale, Filter, Msaa, Anisotropy};
constexpr GraphicsRow interface_rows[] = {ShowFps, Prompts, FrameTimes, Language};
constexpr std::span<const GraphicsRow> tab_rows[] = {gameplay_rows, controls_rows, display_rows, graphics_rows, interface_rows};
// Rows only over the paused game (F1), where a change needs no trip through the game's own menus.
bool host_only(GraphicsRow r) {
    return r == Difficulty || r == Cheats || r == CameraSpeed || r == DeadZone || r == InvertCamera || r == Prompts ||
           r == Controls || r == ExpRate || r == ZennyRate || r == FmeRate || r == DropRate;
}
struct Tab { int name; std::vector<GraphicsRow> rows; };
// The tabs this page shows: a tab with none of its rows here is left out.
std::vector<Tab> tabs_of(const GraphicsMenu& menu) {
    std::vector<Tab> tabs;
    for (int i = 0; i < static_cast<int>(std::size(tab_rows)); ++i) {
        Tab tab{i, {}};
        for (GraphicsRow r : tab_rows[i])
            if (menu.host || !host_only(r)) tab.rows.push_back(r);
        if (!tab.rows.empty()) tabs.push_back(std::move(tab));
    }
    return tabs;
}
}

int graphics_tab_count(const GraphicsMenu& menu) { return static_cast<int>(tabs_of(menu).size()); }
std::vector<GraphicsRow> graphics_tab_rows(const GraphicsMenu& menu) {
    if (menu.cheats) return {std::begin(cheats_rows), std::end(cheats_rows)};
    return tabs_of(menu)[menu.tab].rows;
}

void draw_graphics_menu(const GraphicsMenu& menu, GraphicsCanvas& canvas) {
    auto row = [&](int y, bool selected) {
        canvas.fill(18, y, 443, 26, selected ? 0xa4ef83 : 0x4aab50);
        canvas.fill(20, y + 2, 439, 22, selected ? 0x344e40 : 0x192c30);
        if (selected) canvas.fill(20, y + 2, 4, 22, 0xcbff98);
    };
    const auto& t = strings[menu.language];
    if (menu.page == GraphicsPage::NewGameDifficulty) {
        const auto& d = difficulty_labels[menu.language];
        canvas.fill(0, 0, 480, 360, 0x121c32);
        canvas.fill(0, 0, 480, 46, 0x202c40);
        canvas.label(d.title, 21, 9, 438, 21);
        for (int i = 0; i < 3; ++i) {
            const int y = 72 + 42 * i;
            row(y, i == menu.row);
            canvas.label(d.modes[i], 34, y + 1, 411, 16);
        }
        canvas.label(d.description[menu.row][0], 25, 216, 430, 16);
        canvas.label(d.description[menu.row][1], 25, 241, 430, 16);
        const auto& prompts = controls::prompt_labels();
        canvas.label(prompts[controls::A] + "  " + d.start + "     " + prompts[controls::B] + "  " + t.back,
                     20, 324, 438, 15, true);
    } else if (menu.page == GraphicsPage::Graphics) {
        canvas.fill(0, 0, 480, 360, 0x121c32);
        canvas.fill(0, 0, 480, 42, 0x202c40);
        const auto& prompts = controls::prompt_labels();
        const auto tabs = tabs_of(menu);
        // Each tab is as wide as its name, and the strip's 340 units left over are shared equally. Names that
        // do not fit at size 12 are drawn smaller.
        const int count = static_cast<int>(tabs.size());
        std::vector<int> widths(count);
        int name_size = 12, spare = 0;
        for (;; --name_size) {
            spare = 340;
            for (int i = 0; i < count; ++i) spare -= widths[i] = canvas.text_width(tab_names[menu.language][tabs[i].name], name_size) + 12;
            if (spare >= 0 || name_size == 9) break;
        }
        const auto& game = game_labels[menu.language];
        if (menu.cheats)    // a page shows where it is: Gameplay > Cheats
            canvas.label(std::string(tab_names[menu.language][0]) + " > " + game.cheats, 21, 11, 438, 16);
        else canvas.label(prompts[controls::L], 6, 13, 60, 11);
        if (!menu.cheats) canvas.label(prompts[controls::R], 414, 13, 60, 11, true);
        for (int i = 0, x = 70; i < count && !menu.cheats; x += widths[i++]) {
            widths[i] += spare * (i + 1) / count - spare * i / count;
            if (i == menu.tab) {
                canvas.fill(x, 7, widths[i] - 4, 30, 0x344e40);
                canvas.fill(x, 34, widths[i] - 4, 3, 0xcbff98);
            }
            canvas.label(tab_names[menu.language][tabs[i].name], x + 6, 12 + (18 - name_size * 3 / 2) / 2, widths[i] - 12, name_size);
        }
        static constexpr const char* hdr_names[][3] = {{"HDR", "HDR paper white", "HDR highlights"},
                                                       {"HDR", "Blanc de référence HDR", "Hautes lumières HDR"},
                                                       {"HDR", "HDR-Referenzweiß", "HDR-Spitzlichter"}};
        const auto& hdr=hdr_names[menu.language];
        const auto& rewards = reward_labels[menu.language];
        const auto s = menu.draft;
        const auto rate = [&](int percent) -> std::string {
            return percent == 100 ? t.original : std::to_string(percent / 100) + "×";
        };
        const auto name = [&](GraphicsRow r) -> std::string {
            switch (r) {
            case GraphicsRow::Resolution: return t.resolution;
            case GraphicsRow::Scale: return t.scale;
            case GraphicsRow::Filter: return t.filter;
            case GraphicsRow::Aspect: return t.aspect;
            case GraphicsRow::VSync: return t.vsync;
            case GraphicsRow::Msaa: return t.aa;
            case GraphicsRow::Anisotropy: return t.anisotropy;
            case GraphicsRow::Rate: return t.rate;
            case GraphicsRow::ShowFps: return t.fps;
            case GraphicsRow::FrameTimes: return t.frame_times;
            case GraphicsRow::Hdr: return hdr[0];
            case GraphicsRow::PaperWhite: return hdr[1];
            case GraphicsRow::Peak: return hdr[2];
            case GraphicsRow::Difficulty: return game.difficulty;
            case GraphicsRow::CameraSpeed: return game.camera;
            case GraphicsRow::Prompts: return game.prompts;
            case GraphicsRow::Controls: return game.edit;
            case GraphicsRow::ExpRate: return rewards.exp;
            case GraphicsRow::ZennyRate: return rewards.zenny;
            case GraphicsRow::FmeRate: return rewards.fme;
            case GraphicsRow::DropRate: return rewards.drops;
            case GraphicsRow::Cheats: return game.cheats;
            case GraphicsRow::WindowMode: return game.window;
            case GraphicsRow::Language: return game.language;
            case GraphicsRow::DeadZone: return game.dead_zone;
            case GraphicsRow::InvertCamera: return game.invert;
            }
            return {};
        };
        const auto value = [&](GraphicsRow r) -> std::string {
            switch (r) {
            case GraphicsRow::Resolution:
                return s.supersampling ? t.scale : s.height == 0 ? t.window : s.height == 480 ? t.original :
                       s.height == 2160 ? "2160p (4K)" : std::to_string(s.height) + "p";
            case GraphicsRow::Scale: return s.supersampling ? std::to_string(s.supersampling) + "%" : t.off;
            case GraphicsRow::Filter: return s.linear_downsample ? t.linear : t.area;
            case GraphicsRow::Aspect: return t.aspects[!s.widescreen ? 0 : s.ultrawide ? 2 : 1];
            case GraphicsRow::VSync: return s.vsync ? t.on : t.off;
            case GraphicsRow::Msaa: return s.samples ? std::to_string(s.samples) + "× MSAA" : t.off;
            case GraphicsRow::Anisotropy:
                return s.anisotropy > 1 ? std::to_string(s.anisotropy) + "× " + t.anisotropic : t.original;
            case GraphicsRow::Rate:
                return s.rate == 0 ? t.original : s.rate == -1 ? t.display : s.rate == -2 ? t.unlocked :
                       std::to_string(s.rate) + " fps";
            case GraphicsRow::ShowFps: return s.show_fps ? t.on : t.off;
            case GraphicsRow::FrameTimes: return s.show_frame_times ? t.on : t.off;
            case GraphicsRow::Hdr: return s.hdr ? (video_hdr_active() ? "Auto (HDR)" : "Auto (SDR)") : t.off;
            case GraphicsRow::PaperWhite: return std::to_string(s.paper_white) + " cd/m²";
            case GraphicsRow::Peak: return s.peak_nits ? std::to_string(s.peak_nits) + " cd/m²" : t.from_display;
            case GraphicsRow::Difficulty: return difficulty_labels[menu.language].modes[std::clamp(s.difficulty, 0, 2)];
            case GraphicsRow::CameraSpeed: return s.camera_speed == 100 ? t.original : s.camera_speed == 150 ? "1.5×" : "2×";
            case GraphicsRow::Prompts: return prompt_names[menu.language][menu.keys.style >= 0 && menu.keys.style < 6 ? menu.keys.style : 0];
            case GraphicsRow::Controls: case GraphicsRow::Cheats: return {};
            case GraphicsRow::DeadZone: return menu.keys.dead_zone ? std::to_string(menu.keys.dead_zone) + "%" : game.game_own;
            case GraphicsRow::InvertCamera: return menu.keys.invert ? t.on : t.off;
            case GraphicsRow::WindowMode: return s.fullscreen ? game.fullscreen : game.windowed;
            case GraphicsRow::Language: return language_names[std::clamp(s.language, 0, 2)];
            case GraphicsRow::ExpRate: return rate(s.exp_rate);
            case GraphicsRow::ZennyRate: return rate(s.zenny_rate);
            case GraphicsRow::FmeRate: return rate(s.fme_rate);
            case GraphicsRow::DropRate: return rate(s.drop_rate);
            }
            return {};
        };
        const auto rows = graphics_tab_rows(menu);
        const GraphicsRow current = rows[menu.row];
        const auto opens = [](GraphicsRow r) { return r == GraphicsRow::Controls || r == GraphicsRow::Cheats; };
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const int y = 47 + 31 * i;
            const bool selected = i == menu.row;
            row(y, selected);
            // The name at size 16, or smaller until it fits its 222 units
            const std::string label = name(rows[i]);
            int name_size = 16;
            while (name_size > 12 && canvas.text_width(label, name_size) > 222) --name_size;
            canvas.label(label, 32, y + 1 + (16 - name_size) * 3 / 4, 222, name_size);
            // The value takes the room the name leaves, at size 16 or smaller until it fits.
            const std::string shown = opens(rows[i]) ? "›" :
                                      selected ? "‹   " + value(rows[i]) + "   ›" : value(rows[i]);
            const int room = 392 - std::min(canvas.text_width(label, name_size), 222);
            int size = 16;
            while (size > 11 && canvas.text_width(shown, size) > room) --size;
            canvas.label(shown, 440 - room, y + 1 + (16 - size) * 3 / 4, room, size, true);
        }
        const char* result = nullptr;
        switch (menu.result) {
        case GraphicsResult::Applying: result = t.applying; break;
        case GraphicsResult::Applied: result = t.applied; break;
        case GraphicsResult::Unsupported: result = t.unsupported; break;
        case GraphicsResult::LowerSamples: {
            static constexpr const char* messages[] = {"Applied with lower MSAA", "Appliqué avec un MSAA réduit", "Mit niedrigerem MSAA übernommen"};
            result = messages[menu.language];
            break;
        }
        case GraphicsResult::SaveFailed: result = t.save_failed; break;
        case GraphicsResult::Ready: break;
        }
        // A note under the rows, at size 14 or smaller until it fits on its line.
        const auto note = [&](const char* text) {
            int size = 14;
            while (size > 10 && canvas.text_width(text, size) > 436) --size;
            canvas.label(text, 24, 269 + (21 - size * 3 / 2) / 2, 436, size);
        };
        if (current == GraphicsRow::Difficulty) {
            note(game.note);
        } else if (current == GraphicsRow::Cheats) {
            note(game.cheats_note);
        } else if (current == GraphicsRow::Language) {
            note(game.language_note);
        } else if (current == GraphicsRow::DeadZone) {
            note(game.zone_note);
        } else if (current == GraphicsRow::ExpRate || current == GraphicsRow::ZennyRate || current == GraphicsRow::FmeRate ||
                   current == GraphicsRow::DropRate) {
            note(current == GraphicsRow::DropRate ? rewards.drop_note : rewards.note);
        } else if (!menu.cheats && (tabs[menu.tab].name == 2 || tabs[menu.tab].name == 3)) {   // Display and Graphics: the picture's sizes
            const auto dims = video_picture_size(s);
            auto size = [](int w, int h) { return std::to_string(w) + "×" + std::to_string(h); };
            canvas.label(std::string(t.internal) + " " + size(dims.internal_w, dims.internal_h) + "     " +
                         t.output + " " + size(dims.output_w, dims.output_h), 24, 269, 436, 14);
        }
        if (result) canvas.label(result, 25, 295, 415, 14);
        canvas.label(prompts[controls::A] + "  " + (opens(current) ? game.open : t.apply) + "     " +
                     prompts[controls::B] + "  " + t.back, 20, 324, 438, 15, true);
    } else {
        bool selected = menu.page == GraphicsPage::Selected;
        row(257, selected);
        canvas.label(std::string(t.title) + "…", 37, 258, 390, 16);
        canvas.label("›", 410, 256, 32, 19, true);
        if (selected) {
            canvas.fill(0, 0, 480, 40, 0x22252b);
            canvas.label(t.open, 18, 10, 442, 16);
        }
    }
}

bool paint_graphics_menu(int width, int height, std::vector<uint8_t>& pixels) {
    static std::optional<GraphicsMenu> previous;
    static int last_width = 0, last_height = 0;
    const auto menu = graphics_menu_snapshot();
    if (menu.page == GraphicsPage::Graphics) video_preview_samples(menu.draft);
    static uint64_t revision = 0;
    static PictureSize last_size{};
    static bool was_hdr = false;
    const bool hdr = video_hdr_active();
    const auto size = menu.page == GraphicsPage::Graphics ? video_picture_size(menu.draft) : PictureSize{};
    if (previous == menu && last_width == width && last_height == height && revision == controls::prompt_revision() &&
        size == last_size && was_hdr == hdr) return false;
    was_hdr = hdr;
    last_size = size;
    revision = controls::prompt_revision();
    pixels.clear();
    if (menu.page != GraphicsPage::Hidden && !rasterize_graphics_menu(menu, width, height, pixels)) {
        previous.reset();
        pixels.clear();
        return true;
    }
    previous = menu;
    last_width = width;
    last_height = height;
    return true;
}
