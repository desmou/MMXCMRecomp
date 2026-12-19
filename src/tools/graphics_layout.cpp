#include "graphics_menu.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace {
struct Labels {
    const char *title, *resolution, *aa, *rate, *display, *original, *off, *unlocked;
    const char *open, *apply, *back, *applied, *applying, *unsupported, *save_failed;
    const char *aspect, *vsync, *fps, *on, *anisotropy;
    const char *scale, *preset, *filter, *area, *linear, *internal, *output, *frame_times;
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
    {"Graphics", "Render resolution", "Anti-aliasing", "Frame rate", "Match display", "Original", "Off", "Unlocked",
     "Open graphics settings", "Apply", "Back", "Settings saved", "Applying…", "Mode unavailable", "Applied for this session",
     "Aspect ratio", "VSync", "Show FPS", "On", "Anisotropic filtering",
     "Render scale", "Resolution preset", "Downsampling", "Area average", "Bilinear", "Internal", "Output", "Frame-time graph"},
    {"Graphismes", "Résolution de rendu", "Anticrénelage", "Images par seconde", "Selon l’écran", "D’origine", "Désactivé", "Illimité",
     "Ouvrir les réglages graphiques", "Appliquer", "Retour", "Réglages enregistrés", "Application…", "Mode indisponible", "Appliqué pour cette session",
     "Format d’image", "Synchro verticale", "Compteur d’IPS", "Activé", "Filtrage anisotrope",
     "Échelle de rendu", "Résolution choisie", "Réduction", "Moyenne", "Bilinéaire", "Interne", "Sortie", "Durée des images"},
    {"Grafik", "Renderauflösung", "Kantenglättung", "Bildrate", "Wie Bildschirm", "Original", "Aus", "Unbegrenzt",
     "Grafikeinstellungen öffnen", "Anwenden", "Zurück", "Einstellungen gespeichert", "Wird angewendet…", "Modus nicht verfügbar", "Für diese Sitzung übernommen",
     "Bildformat", "VSync", "FPS-Anzeige", "Ein", "Anisotrope Filterung",
     "Renderskalierung", "Auflösungsvorgabe", "Verkleinerung", "Flächenmittel", "Bilinear", "Intern", "Ausgabe", "Framezeit-Diagramm"}
};
// The page's tabs. HDR output and the bindings editor exist on Windows; the Game and Rewards tabs only
// over the paused game, where a change needs no trip through the game's own menus.
constexpr const char* tab_names[][6] = {
    {"Display", "Quality", "Frame rate", "HDR", "Game", "Rewards"},
    {"Affichage", "Qualité", "Cadence", "HDR", "Jeu", "Gains"},
    {"Anzeige", "Qualität", "Bildrate", "HDR", "Spiel", "Beute"}
};
struct GameLabels { const char *difficulty, *controls, *edit, *open, *note, *camera, *prompts, *keyboard; };
constexpr GameLabels game_labels[] = {
    {"Difficulty", "Controls", "Edit bindings…", "Open", "The next terminal save will store your choice.", "Camera speed", "Button prompts", "Keyboard"},
    {"Difficulté", "Commandes", "Modifier les touches…", "Ouvrir", "La prochaine sauvegarde au terminal conservera ce choix.", "Vitesse de la caméra", "Icônes des touches", "Clavier"},
    {"Schwierigkeit", "Steuerung", "Belegung ändern…", "Öffnen", "Der nächste Terminal-Speicherstand übernimmt die Auswahl.", "Kamerageschwindigkeit", "Tastensymbole", "Tastatur"}
};
// The Rewards tab: what each defeated enemy gives, times the chosen rate, within the game's own limits.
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
constexpr GraphicsRow display_rows[] = {Resolution, Scale, Filter, Aspect, VSync};
constexpr GraphicsRow quality_rows[] = {Msaa, Anisotropy};
constexpr GraphicsRow rate_rows[] = {Rate, ShowFps, FrameTimes};
#ifdef _WIN32
constexpr GraphicsRow hdr_rows[] = {Hdr, PaperWhite, Peak};
constexpr GraphicsRow game_rows[] = {Difficulty, CameraSpeed, Prompts, Controls};
#else
constexpr GraphicsRow game_rows[] = {Difficulty, CameraSpeed, Prompts};
#endif
constexpr GraphicsRow reward_rows[] = {ExpRate, ZennyRate, FmeRate, DropRate};
struct Tab { int name; std::span<const GraphicsRow> rows; };
std::vector<Tab> tabs_of(const GraphicsMenu& menu) {
    std::vector<Tab> tabs = {{0, display_rows}, {1, quality_rows}, {2, rate_rows}};
#ifdef _WIN32
    tabs.push_back({3, hdr_rows});
#endif
    if (menu.host) {
        tabs.push_back({4, game_rows});
        tabs.push_back({5, reward_rows});
    }
    return tabs;
}
}

int graphics_tab_count(const GraphicsMenu& menu) { return static_cast<int>(tabs_of(menu).size()); }
std::span<const GraphicsRow> graphics_tab_rows(const GraphicsMenu& menu) { return tabs_of(menu)[menu.tab].rows; }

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
        canvas.label(prompts[controls::L], 6, 13, 60, 11);
        canvas.label(prompts[controls::R], 414, 13, 60, 11, true);
        for (int i = 0, x = 70; i < count; x += widths[i++]) {
            widths[i] += spare * (i + 1) / count - spare * i / count;
            if (i == menu.tab) {
                canvas.fill(x, 7, widths[i] - 4, 30, 0x344e40);
                canvas.fill(x, 34, widths[i] - 4, 3, 0xcbff98);
            }
            canvas.label(tab_names[menu.language][tabs[i].name], x + 6, 12 + (18 - name_size * 3 / 2) / 2, widths[i] - 12, name_size);
        }
        static constexpr const char* hdr_names[][3] = {{"HDR output","Paper white","Peak brightness"},{"Sortie HDR","Blanc de référence","Luminosité maximale"},{"HDR-Ausgabe","Referenzweiß","Spitzenhelligkeit"}};
        const auto& hdr=hdr_names[menu.language];
        const auto& game = game_labels[menu.language];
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
            case GraphicsRow::Controls: return game.controls;
            case GraphicsRow::ExpRate: return rewards.exp;
            case GraphicsRow::ZennyRate: return rewards.zenny;
            case GraphicsRow::FmeRate: return rewards.fme;
            case GraphicsRow::DropRate: return rewards.drops;
            }
            return {};
        };
        const auto value = [&](GraphicsRow r) -> std::string {
            switch (r) {
            case GraphicsRow::Resolution:
                return s.supersampling ? t.scale : s.height == 0 ? t.display : s.height == 480 ? t.original :
                       s.height == 2160 ? "2160p (4K)" : std::to_string(s.height) + "p";
            case GraphicsRow::Scale: return s.supersampling ? std::to_string(s.supersampling) + "%" : t.preset;
            case GraphicsRow::Filter: return s.linear_downsample ? t.linear : t.area;
            case GraphicsRow::Aspect: {
                constexpr const char* ultrawide[] = {"Ultrawide", "Ultra-large", "Ultrabreit"};
                return !s.widescreen ? "4:3" : s.ultrawide ? ultrawide[menu.language] : "16:9";
            }
            case GraphicsRow::VSync: return s.vsync ? t.on : t.off;
            case GraphicsRow::Msaa: return s.samples ? std::to_string(s.samples) + "× MSAA" : t.off;
            case GraphicsRow::Anisotropy: return s.anisotropy > 1 ? std::to_string(s.anisotropy) + "×" : t.off;
            case GraphicsRow::Rate:
                return s.rate == 0 ? t.original : s.rate == -1 ? t.display : s.rate == -2 ? t.unlocked :
                       std::to_string(s.rate) + " fps";
            case GraphicsRow::ShowFps: return s.show_fps ? t.on : t.off;
            case GraphicsRow::FrameTimes: return s.show_frame_times ? t.on : t.off;
            case GraphicsRow::Hdr: return s.hdr ? (video_hdr_active() ? "Auto (HDR)" : "Auto (SDR)") : t.off;
            case GraphicsRow::PaperWhite: return std::to_string(s.paper_white) + " cd/m²";
            case GraphicsRow::Peak: return s.peak_nits ? std::to_string(s.peak_nits) + " cd/m²" : t.display;
            case GraphicsRow::Difficulty: return difficulty_labels[menu.language].modes[menu.difficulty];
            case GraphicsRow::CameraSpeed: return s.camera_speed == 100 ? t.original : s.camera_speed == 150 ? "1.5×" : "2×";
            case GraphicsRow::Prompts:
                return menu.prompts == 1 ? game.keyboard : menu.prompts == 2 ? "PlayStation" : menu.prompts == 3 ? "Xbox" :
                       menu.prompts == 4 ? t.original : menu.prompts == 5 ? "Switch" : "Auto";
            case GraphicsRow::Controls: return game.edit;
            case GraphicsRow::ExpRate: return rate(s.exp_rate);
            case GraphicsRow::ZennyRate: return rate(s.zenny_rate);
            case GraphicsRow::FmeRate: return rate(s.fme_rate);
            case GraphicsRow::DropRate: return rate(s.drop_rate);
            }
            return {};
        };
        const auto rows = tabs[menu.tab].rows;
        const GraphicsRow current = rows[menu.row];
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const int y = 47 + 31 * i;
            const bool selected = i == menu.row;
            row(y, selected);
            canvas.label(name(rows[i]), 32, y + 1, 222, 16);
            canvas.label(rows[i] == GraphicsRow::Controls ? value(rows[i]) + "   ›" :
                         selected ? "‹   " + value(rows[i]) + "   ›" : value(rows[i]), 250, y + 1, 190, 16, true);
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
        if (tabs[menu.tab].name == 4) {
            if (current == GraphicsRow::Difficulty) note(game.note);
        } else if (tabs[menu.tab].name == 5) {
            note(current == GraphicsRow::DropRate ? rewards.drop_note : rewards.note);
        } else {
            const auto dims = video_picture_size(s);
            auto size = [](int w, int h) { return std::to_string(w) + "×" + std::to_string(h); };
            canvas.label(std::string(t.internal) + " " + size(dims.internal_w, dims.internal_h) + "     " +
                         t.output + " " + size(dims.output_w, dims.output_h), 24, 269, 436, 14);
        }
        if (result) canvas.label(result, 25, 295, 415, 14);
        canvas.label(prompts[controls::A] + "  " + (current == GraphicsRow::Controls ? game.open : t.apply) + "     " +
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
