// The quick menu's picture and words, its rows' choices, and what the pointer is over (recomp-launcher's
// docs/IN_GAME_MENU.md). The menu is laid out on a 480 x 360 page, scaled to the game's 4:3 picture.
#include "graphics_menu.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace {
// The names and choice words are those of the shared settings standard (recomp-launcher's docs/SETTINGS.md),
// the same in the launcher and in RecompLauncher's settings; French and German are this menu's own.
struct Labels {
    const char *resolution, *aa, *rate, *display, *original, *off, *unlocked;
    const char *unsupported, *lower_samples;
    const char *aspect, *vsync, *fps, *on, *anisotropy;
    const char *scale, *window, *filter, *area, *linear, *internal, *output, *frame_times;
    const char *from_display, *anisotropic;
    const char* aspects[3];      // Original (4:3), Widescreen (16:9), Ultrawide
    const char *render_scale_on; // Internal resolution's value while Render scale is chosen
};

struct DifficultyLabels {
    const char* title;
    const char* modes[3];
    const char* description[3][2];
    const char *start, *back;
};
constexpr DifficultyLabels difficulty_labels[] = {
    {"Choose difficulty", {"Original", "Hard", "Nightmare"},
     {{"Original enemy damage and Speed.", "Standard Weapon Energy gain."},
      {"Enemy attacks deal 18% more damage.", "Enemies act sooner. You gain less Weapon Energy."},
      {"Enemy attacks deal 35% more damage.", "Enemies get even faster at half health."}}, "Start game", "Back"},
    {"Choisir la difficulté", {"Originale", "Difficile", "Cauchemar"},
     {{"Dégâts et vitesse des ennemis d’origine.", "Gain d’énergie d’arme normal."},
      {"Les ennemis infligent 18 % de dégâts en plus.", "Ils agissent plus vite. Le gain d’énergie d’arme diminue."},
      {"Les ennemis infligent 35 % de dégâts en plus.", "À mi-vie, ils accélèrent encore."}}, "Commencer", "Retour"},
    {"Schwierigkeit wählen", {"Original", "Schwer", "Albtraum"},
     {{"Gegner haben ihre ursprünglichen Kampfwerte.", "Du erhältst die normale Waffenenergie."},
      {"Gegner verursachen 18 % mehr Schaden.", "Sie handeln früher. Du erhältst weniger Waffenenergie."},
      {"Gegner verursachen 35 % mehr Schaden.", "Ab halber Lebensenergie werden sie noch schneller."}}, "Spiel starten", "Zurück"}
};
const Labels strings[] = {
    {"Internal resolution", "Anti-aliasing", "Frame rate", "Match display", "Original", "Off", "Unlocked",
     "Mode unavailable", "Applied with lower MSAA",
     "Aspect ratio", "VSync", "FPS counter", "On", "Texture filtering",
     "Render scale", "Match window", "Downsampling", "Area average", "Bilinear", "Internal", "Output", "Frame-time graph",
     "From display", "anisotropic", {"Original (4:3)", "Widescreen (16:9)", "Ultrawide (fills the window)"}, "Render scale"},
    {"Résolution interne", "Anticrénelage", "Images par seconde", "Selon l’écran", "D’origine", "Désactivé", "Illimité",
     "Mode indisponible", "Appliqué avec un MSAA réduit",
     "Format d’image", "Synchro verticale", "Compteur d’IPS", "Activé", "Filtrage des textures",
     "Échelle de rendu", "Selon la fenêtre", "Réduction", "Moyenne", "Bilinéaire", "Interne", "Sortie", "Durée des images",
     "Selon l’écran", "anisotrope", {"D’origine (4:3)", "Large (16:9)", "Ultra-large (remplit la fenêtre)"}, "Échelle de rendu"},
    {"Interne Auflösung", "Kantenglättung", "Bildrate", "Wie Bildschirm", "Original", "Aus", "Unbegrenzt",
     "Modus nicht verfügbar", "Mit niedrigerem MSAA übernommen",
     "Bildformat", "VSync", "FPS-Anzeige", "Ein", "Texturfilterung",
     "Renderskalierung", "Wie Fenster", "Verkleinerung", "Flächenmittel", "Bilinear", "Intern", "Ausgabe", "Framezeit-Diagramm",
     "Vom Bildschirm", "anisotrop", {"Original (4:3)", "Breitbild (16:9)", "Ultrabreit (füllt das Fenster)"}, "Renderskalierung"}
};
// The menu's tabs, in the standard's order: Gameplay, Controls, Display, Graphics, Interface.
constexpr const char* tab_names[][5] = {
    {"Gameplay", "Controls", "Display", "Graphics", "Interface"},
    {"Jeu", "Commandes", "Affichage", "Graphismes", "Interface"},
    {"Spiel", "Steuerung", "Anzeige", "Grafik", "Oberfläche"}
};
struct GameLabels {
    const char *difficulty, *camera, *prompts;
    const char *dead_zone, *game_own, *invert, *cheats;
    const char *window, *windowed, *fullscreen, *language;
};
constexpr GameLabels game_labels[] = {
    {"Difficulty", "Camera speed", "Button prompts", "Stick dead zone", "The game's own", "Invert horizontal camera", "Cheats",
     "Window mode", "Windowed", "Fullscreen", "Language"},
    {"Difficulté", "Vitesse de la caméra", "Icônes des touches", "Zone morte du stick", "Celle du jeu",
     "Inverser la caméra horizontale", "Triches", "Mode de fenêtre", "Fenêtré", "Plein écran", "Langue"},
    {"Schwierigkeit", "Kamerageschwindigkeit", "Tastensymbole", "Stick-Totzone", "Die des Spiels", "Horizontale Kamera umkehren",
     "Cheats", "Fenstermodus", "Fenster", "Vollbild", "Sprache"}
};
// The quick menu's own words.
struct QuickLabels {
    const char *resume, *quit, *quit_again, *reset, *reset_again, *keyboard_keys, *controller_buttons;
    const char *resume_note, *quit_note, *again_note, *reset_note, *opens_note;
    const char *default_is, *listen_key, *listen_pad, *bind_note_key, *bind_note_pad;
    const char *kept_menu, *kept_fullscreen, *kept_program;
    const char *save_failed, *keys_failed, *next_start;
    const char *hdr_reason, *filter_reason;
    const char *keyboard_footer, *controller_footer;   // %1 OK, %2 back, %3 previous tab, %4 next tab, %5 default, %6 close
    const char *quick_menu, *open_quick_menu;
};
constexpr QuickLabels quick_labels[] = {
    {"Resume", "Quit game", "Quit game? Press again", "Reset all options", "Reset all options? Press again", "Keyboard keys",
     "Controller buttons",
     "Back to the game.", "Closes the game. Save at a terminal first.", "Press OK again to do it. Moving away cancels.",
     "Every option back to its default, the cheats off. Keys and buttons stay.", "Opens the page.",
     "Default: ", "Press a key or mouse button for %s. Esc cancels.", "Press a button for %s. Esc cancels.",
     "OK, then the key or mouse button to use. Delete restores the default.",
     "OK, then the button to use. The default button restores the default.",
     "%s is kept for the quick menu", "%s is kept for fullscreen", "%s is kept for the program",
     "Could not save the settings", "Could not save the keys", ", used when the game next starts",
     "Used when HDR is on and the display shows HDR.", "Used when Render scale is above 100%.",
     "Keyboard: arrows move · Enter OK · Backspace back · Q/E tabs · Delete default · Esc close",
     "Controller: D-pad move · %1 OK · %2 back · %3/%4 tabs · %5 default · %6 close",
     "Quick menu", "Open the quick menu (F1)"},
    {"Reprendre", "Quitter le jeu", "Quitter ? Appuyez encore", "Tout réinitialiser", "Tout réinitialiser ? Appuyez encore",
     "Touches du clavier", "Boutons de la manette",
     "Retour au jeu.", "Ferme le jeu. Sauvegardez d’abord à un terminal.", "Appuyez encore sur OK. Bouger annule.",
     "Toutes les options par défaut, triches désactivées. Touches et boutons restent.", "Ouvre la page.",
     "Par défaut : ", "Appuyez sur une touche ou un bouton de souris pour %s. Échap annule.",
     "Appuyez sur un bouton pour %s. Échap annule.",
     "OK, puis la touche ou le bouton de souris voulu. Suppr rétablit le défaut.",
     "OK, puis le bouton voulu. Le bouton Défaut rétablit le défaut.",
     "%s est réservée au menu rapide", "%s est réservée au plein écran", "%s est réservée au programme",
     "Impossible d’enregistrer les réglages", "Impossible d’enregistrer les touches", ", utilisée au prochain démarrage du jeu",
     "Utilisé quand le HDR est activé et que l’écran affiche du HDR.", "Utilisé quand l’échelle de rendu dépasse 100 %.",
     "Clavier : flèches · Entrée OK · Retour arrière retour · Q/E onglets · Suppr défaut · Échap fermer",
     "Manette : croix · %1 OK · %2 retour · %3/%4 onglets · %5 défaut · %6 fermer",
     "Menu rapide", "Ouvrir le menu rapide (F1)"},
    {"Fortsetzen", "Spiel beenden", "Beenden? Noch einmal drücken", "Alle Optionen zurücksetzen",
     "Zurücksetzen? Noch einmal drücken", "Tastaturtasten", "Controller-Tasten",
     "Zurück zum Spiel.", "Schließt das Spiel. Vorher an einem Terminal speichern.",
     "Noch einmal OK drücken. Bewegen bricht ab.",
     "Alle Optionen auf Standard, Cheats aus. Tasten und Knöpfe bleiben.", "Öffnet die Seite.",
     "Standard: ", "Drücke eine Taste oder Maustaste für %s. Esc bricht ab.", "Drücke eine Taste für %s. Esc bricht ab.",
     "OK, dann die gewünschte Taste oder Maustaste. Entf stellt den Standard her.",
     "OK, dann die gewünschte Taste. Die Standard-Taste stellt den Standard her.",
     "%s ist für das Schnellmenü reserviert", "%s ist für den Vollbildmodus reserviert", "%s ist für das Programm reserviert",
     "Die Einstellungen konnten nicht gespeichert werden", "Die Tasten konnten nicht gespeichert werden",
     ", wird beim nächsten Spielstart verwendet",
     "Wirkt, wenn HDR an ist und der Bildschirm HDR zeigt.", "Wirkt, wenn die Renderskalierung über 100 % liegt.",
     "Tastatur: Pfeile · Enter OK · Rücktaste zurück · Q/E Reiter · Entf Standard · Esc schließen",
     "Controller: Steuerkreuz · %1 OK · %2 zurück · %3/%4 Reiter · %5 Standard · %6 schließen",
     "Schnellmenü", "Schnellmenü öffnen (F1)"}
};
// What each row does, in the description area.
using enum GraphicsRow;
struct Description { GraphicsRow row; const char* text[3]; };
constexpr Description descriptions[] = {
    {Difficulty, {"Every save plays at this difficulty. Hard and Nightmare make enemies hit harder.",
                  "Toutes les sauvegardes se jouent ainsi. Difficile et Cauchemar renforcent les ennemis.",
                  "Alle Spielstände nutzen diese Schwierigkeit. Schwer und Albtraum stärken die Gegner."}},
    {Cheats, {"Battle rewards above the game's own. Each is Original by default.",
              "Plus de récompenses de combat. Chacune est d’origine par défaut.",
              "Mehr Kampfbelohnungen. Jede steht zuerst auf Original."}},
    {CameraSpeed, {"How fast the camera stick turns the view while exploring.",
                   "La vitesse à laquelle le stick C tourne la vue en exploration.",
                   "Wie schnell der C-Stick die Ansicht beim Erkunden dreht."}},
    {DeadZone, {"How much of a stick's travel round its centre is ignored.",
                "La part de la course du stick ignorée autour du centre.",
                "Wie viel vom Weg des Sticks um die Mitte ignoriert wird."}},
    {InvertCamera, {"Turns the camera the other way.", "Tourne la caméra dans l’autre sens.",
                    "Dreht die Kamera in die andere Richtung."}},
    {KeyboardKeys, {"The keys and mouse buttons for each GameCube control.",
                    "Les touches et boutons de souris de chaque commande GameCube.",
                    "Die Tasten und Maustasten für jede GameCube-Taste."}},
    {ControllerButtons, {"The controller's buttons and sticks for each GameCube control.",
                         "Les boutons et sticks de la manette pour chaque commande GameCube.",
                         "Die Tasten und Sticks des Controllers für jede GameCube-Taste."}},
    {WindowMode, {"Windowed or fullscreen. F11 and Alt+Enter switch it too.",
                  "Fenêtré ou plein écran. F11 et Alt+Entrée basculent aussi.",
                  "Fenster oder Vollbild. F11 und Alt+Enter schalten auch um."}},
    {Rate, {"Interpolated frames up to this rate. Original keeps the game's own.",
            "Des images interpolées jusqu’à ce rythme. D’origine garde celui du jeu.",
            "Zwischenbilder bis zu dieser Rate. Original behält die des Spiels."}},
    {Aspect, {"Widescreen expands the view to 16:9. Ultrawide fills the window.",
              "Large étend la vue en 16:9. Ultra-large remplit la fenêtre.",
              "Breitbild erweitert die Sicht auf 16:9. Ultrabreit füllt das Fenster."}},
    {VSync, {"Shows each picture in step with the display.", "Affiche chaque image au rythme de l’écran.",
             "Zeigt jedes Bild im Takt des Bildschirms."}},
    {Hdr, {"Auto uses HDR when Windows HDR is on for the display.", "Auto utilise le HDR quand le HDR de Windows est activé.",
           "Auto nutzt HDR, wenn Windows-HDR für den Bildschirm an ist."}},
    {PaperWhite, {"The brightness of ordinary surfaces and text in HDR.", "La luminosité des surfaces et du texte en HDR.",
                  "Die Helligkeit gewöhnlicher Flächen und Texte in HDR."}},
    {Peak, {"The ceiling for bright effects in HDR.", "Le plafond des effets lumineux en HDR.",
            "Die Obergrenze für helle Effekte in HDR."}},
    {Resolution, {"The height the game is drawn at. Choosing one turns Render scale off.",
                  "La hauteur à laquelle le jeu est dessiné. En choisir une coupe l’échelle de rendu.",
                  "Die Höhe, in der das Spiel gezeichnet wird. Eine Wahl schaltet die Renderskalierung aus."}},
    {Scale, {"Draws the game above the window's size and brings the picture down.",
             "Dessine le jeu au-delà de la taille de la fenêtre puis réduit l’image.",
             "Zeichnet das Spiel größer als das Fenster und verkleinert das Bild."}},
    {Filter, {"How a render scale above 100% is brought down to the window.",
              "Comment une échelle de rendu au-delà de 100 % est réduite.",
              "Wie eine Renderskalierung über 100 % verkleinert wird."}},
    {Msaa, {"Smooths jagged edges, up to what the graphics card supports.",
            "Adoucit les bords crénelés, selon ce que la carte graphique permet.",
            "Glättet gezackte Kanten, so weit die Grafikkarte es kann."}},
    {Anisotropy, {"Sharper textures at a slant, up to what the graphics card supports.",
                  "Des textures plus nettes en biais, selon ce que la carte graphique permet.",
                  "Schärfere Texturen in der Schräge, so weit die Grafikkarte es kann."}},
    {ShowFps, {"Counts every picture shown, interpolated and repeated ones included.",
               "Compte chaque image affichée, y compris les images interpolées.",
               "Zählt jedes gezeigte Bild, Zwischenbilder eingeschlossen."}},
    {Prompts, {"The buttons the game's pictures show. Automatic follows the last device used.",
               "Les boutons que montrent les images du jeu. Automatique suit le dernier appareil.",
               "Die Tasten in den Bildern des Spiels. Automatisch folgt dem letzten Gerät."}},
    {FrameTimes, {"Game frames in green, interpolated pictures in amber.",
                  "Les images du jeu en vert, les images interpolées en ambre.",
                  "Spielbilder in Grün, Zwischenbilder in Bernstein."}},
    {Language, {"Used when the game next starts. A new memory card uses it; saves keep their own.",
                "Utilisée au prochain démarrage. Une carte mémoire neuve la prend ; les sauvegardes gardent la leur.",
                "Wird beim nächsten Start verwendet. Neue Memory Cards nutzen sie; Spielstände behalten ihre."}},
    {ExpRate, {"Each defeated enemy gives more, up to the game's limits.",
               "Chaque ennemi vaincu rapporte plus, dans les limites du jeu.",
               "Besiegte Gegner geben mehr, bis zu den Grenzen des Spiels."}},
    {ZennyRate, {"Each defeated enemy gives more, up to the game's limits.",
                 "Chaque ennemi vaincu rapporte plus, dans les limites du jeu.",
                 "Besiegte Gegner geben mehr, bis zu den Grenzen des Spiels."}},
    {FmeRate, {"Each defeated enemy gives more, up to the game's limits.",
               "Chaque ennemi vaincu rapporte plus, dans les limites du jeu.",
               "Besiegte Gegner geben mehr, bis zu den Grenzen des Spiels."}},
    {DropRate, {"Each drop's chance is multiplied, up to 100%.", "La chance de chaque butin est multipliée, jusqu’à 100 %.",
                "Die Chance jeder Beute wird vervielfacht, bis zu 100 %."}},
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
struct RewardLabels { const char *exp, *zenny, *fme, *drops; };
constexpr RewardLabels reward_labels[] = {
    {"EXP", "Zenny", "Force Metal Energy", "Enemy drops"},
    {"Expérience", "Zenny", "Énergie Force Metal", "Butin des ennemis"},
    {"Erfahrung", "Zenny", "Force-Metal-Energie", "Gegnerbeute"}
};
constexpr const char* hdr_names[][3] = {{"HDR", "HDR paper white", "HDR highlights"},
                                        {"HDR", "Blanc de référence HDR", "Hautes lumières HDR"},
                                        {"HDR", "HDR-Referenzweiß", "HDR-Spitzlichter"}};
// The GameCube controls on the keys pages, in controls::Action's order.
std::string control_name(int language, int action) {
    static constexpr const char* plain[] = {"A", "B", "X", "Y", "L", "R", "Z", "Start"};
    if (action < 8) return plain[action];
    static constexpr const char* groups[][3] = {{"D-pad", "Main stick", "C-stick"},
                                                {"Croix", "Stick principal", "Stick C"},
                                                {"Steuerkreuz", "Hauptstick", "C-Stick"}};
    static constexpr const char* ways[][4] = {{"up", "down", "left", "right"}, {"haut", "bas", "gauche", "droite"},
                                              {"oben", "unten", "links", "rechts"}};
    const int k = action - 8;
    return std::string(groups[language][k / 4]) + " " + ways[language][k % 4];
}
// A controller input's key-file name in the words Button prompts uses: positions for the face buttons.
std::string pad_word(const std::string& name, int style, int language) {
    const int s = style == int(controls::Style::PlayStation) ? 1 : style == int(controls::Style::Switch) ? 2 : 0;
    static constexpr struct { const char* source; const char* words[3]; } buttons[] = {
        {"South", {"A", "Cross", "B"}}, {"East", {"B", "Circle", "A"}}, {"West", {"X", "Square", "Y"}},
        {"North", {"Y", "Triangle", "X"}}, {"Left shoulder", {"LB", "L1", "L"}}, {"Right shoulder", {"RB", "R1", "R"}},
        {"Left trigger", {"LT", "L2", "ZL"}}, {"Right trigger", {"RT", "R2", "ZR"}}, {"Start", {"Menu", "Options", "+"}},
        {"Back", {"View", "Share", "-"}}, {"Guide", {"Xbox", "PS", "Home"}},
        {"Left stick click", {"LS", "L3", "LS"}}, {"Right stick click", {"RS", "R3", "RS"}}};
    static constexpr const char* shapes[][4] = {{"Cross", "Circle", "Square", "Triangle"}, {"Croix", "Rond", "Carré", "Triangle"},
                                                {"Kreuz", "Kreis", "Quadrat", "Dreieck"}};
    for (const auto& b : buttons)
        if (name == b.source) {
            const std::string word = b.words[s];
            if (s == 1)
                for (int i = 0; i < 4; ++i)
                    if (word == shapes[0][i]) return shapes[language][i];
            return word;
        }
    static constexpr const char* sticks[][3] = {{"D-pad", "Left stick", "Right stick"},
                                                {"Croix", "Stick gauche", "Stick droit"},
                                                {"Steuerkreuz", "Linker Stick", "Rechter Stick"}};
    static constexpr const char* ways[][4] = {{"up", "down", "left", "right"}, {"haut", "bas", "gauche", "droite"},
                                              {"oben", "unten", "links", "rechts"}};
    static constexpr const char* english[] = {"D-pad ", "Left stick ", "Right stick "};
    static constexpr const char* english_ways[] = {"up", "down", "left", "right"};
    for (int g = 0; g < 3; ++g)
        if (name.starts_with(english[g]))
            for (int w = 0; w < 4; ++w)
                if (name.substr(std::char_traits<char>::length(english[g])) == english_ways[w])
                    return std::string(sticks[language][g]) + " " + ways[language][w];
    return name;
}
// A list of key-file names, as the keys page shows it: keys as named, controller inputs in Button prompts' words.
std::string inputs_text(const std::string& joined, bool controller, int style, int language) {
    if (!controller) return joined.empty() ? "—" : joined;
    std::string out;
    for (size_t at = 0; at < joined.size();) {
        size_t comma = joined.find(", ", at);
        const std::string name = joined.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        out += (out.empty() ? "" : ", ") + pad_word(name, style, language);
        at = comma == std::string::npos ? joined.size() : comma + 2;
    }
    return out.empty() ? "—" : out;
}
std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
    return text;
}

// Each tab's rows, in the launcher's order. HDR exists on Windows.
constexpr GraphicsRow gameplay_rows[] = {Difficulty, Cheats, ResetAll};
constexpr GraphicsRow cheats_rows[] = {ExpRate, ZennyRate, FmeRate, DropRate};   // the Cheats page, opened from Gameplay
constexpr GraphicsRow controls_rows[] = {CameraSpeed, DeadZone, InvertCamera, KeyboardKeys, ControllerButtons};
#ifdef _WIN32
constexpr GraphicsRow display_rows[] = {WindowMode, Rate, Aspect, VSync, Hdr, PaperWhite, Peak};
#else
constexpr GraphicsRow display_rows[] = {WindowMode, Rate, Aspect, VSync};
#endif
constexpr GraphicsRow graphics_rows[] = {Resolution, Scale, Filter, Msaa, Anisotropy};
constexpr GraphicsRow interface_rows[] = {ShowFps, Prompts, FrameTimes, Language};
constexpr std::span<const GraphicsRow> tab_rows[] = {gameplay_rows, controls_rows, display_rows, graphics_rows, interface_rows};

std::string row_name(const GraphicsMenu& menu, GraphicsRow r) {
    const auto& t = strings[menu.language];
    const auto& game = game_labels[menu.language];
    const auto& rewards = reward_labels[menu.language];
    const auto& q = quick_labels[menu.language];
    const auto& hdr = hdr_names[menu.language];
    switch (r) {
    case Resolution: return t.resolution;
    case Scale: return t.scale;
    case Filter: return t.filter;
    case Aspect: return t.aspect;
    case VSync: return t.vsync;
    case Msaa: return t.aa;
    case Anisotropy: return t.anisotropy;
    case Rate: return t.rate;
    case ShowFps: return t.fps;
    case FrameTimes: return t.frame_times;
    case Hdr: return hdr[0];
    case PaperWhite: return hdr[1];
    case Peak: return hdr[2];
    case Difficulty: return game.difficulty;
    case CameraSpeed: return game.camera;
    case Prompts: return game.prompts;
    case ExpRate: return rewards.exp;
    case ZennyRate: return rewards.zenny;
    case FmeRate: return rewards.fme;
    case DropRate: return rewards.drops;
    case Cheats: return game.cheats;
    case WindowMode: return game.window;
    case Language: return game.language;
    case DeadZone: return game.dead_zone;
    case InvertCamera: return game.invert;
    case KeyboardKeys: return q.keyboard_keys;
    case ControllerButtons: return q.controller_buttons;
    case ResetAll: return menu.asked == 100 + menu.row && menu.command < 0 ? q.reset_again : q.reset;
    }
    return {};
}
// A value row's words for one of its choices. current: the value on screen now, which may say more.
std::string value_text(const GraphicsMenu& menu, GraphicsRow r, int v, bool current) {
    const auto& t = strings[menu.language];
    const auto& game = game_labels[menu.language];
    const auto rate = [&](int percent) -> std::string {
        return percent == 100 ? t.original : std::to_string(percent / 100) + "×";
    };
    switch (r) {
    case Resolution:
        if (current && menu.draft.supersampling) return t.render_scale_on;
        return v == 0 ? t.window : v == 480 ? t.original : v == 2160 ? "2160p (4K)" : std::to_string(v) + "p";
    case Scale: return v ? std::to_string(v) + "%" : t.off;
    case Filter: return v ? t.linear : t.area;
    case Aspect: return t.aspects[std::clamp(v, 0, 2)];
    case VSync: case ShowFps: case FrameTimes: case InvertCamera: return v ? t.on : t.off;
    case Msaa: return v ? std::to_string(v) + "× MSAA" : t.off;
    case Anisotropy: return v > 1 ? std::to_string(v) + "× " + t.anisotropic : t.original;
    case Rate: return v == 0 ? t.original : v == -1 ? t.display : v == -2 ? t.unlocked : std::to_string(v) + " fps";
    case Hdr: return !v ? t.off : current ? (video_hdr_active() ? "Auto (HDR)" : "Auto (SDR)") : "Auto";
    case PaperWhite: return std::to_string(v) + " cd/m²";
    case Peak: return v ? std::to_string(v) + " cd/m²" : t.from_display;
    case Difficulty: return difficulty_labels[menu.language].modes[std::clamp(v, 0, 2)];
    case CameraSpeed: return v == 100 ? t.original : v == 150 ? "1.5×" : "2×";
    case Prompts: return prompt_names[menu.language][v >= 0 && v < 6 ? v : 0];
    case DeadZone: return v ? std::to_string(v) + "%" : game.game_own;
    case WindowMode: return v ? game.fullscreen : game.windowed;
    case Language: return language_names[std::clamp(v, 0, 2)];
    case ExpRate: case ZennyRate: case FmeRate: case DropRate: return rate(v);
    case Cheats: case KeyboardKeys: case ControllerButtons: case ResetAll: return {};
    }
    return {};
}
std::string message_text(const GraphicsMenu& menu, const VideoMessage& m) {
    const auto& q = quick_labels[menu.language];
    const auto& game = game_labels[menu.language];
    const auto with = [](const char* pattern, const std::string& name) { return replace_all(pattern, "%s", name); };
    const std::string name = m.detail == "Escape" ? "Esc" :
                             m.detail == "Guide" ? pad_word("Guide", menu.pad_style, menu.language) : m.detail;
    switch (m.kind) {
    case MessageKind::None: return {};
    case MessageKind::Difficulty: return std::string(game.difficulty) + ": " + value_text(menu, Difficulty, m.value, false);
    case MessageKind::WindowMode: return std::string(game.window) + ": " + value_text(menu, WindowMode, m.value, false);
    case MessageKind::Language: return std::string(game.language) + ": " + language_names[std::clamp(m.value, 0, 2)] + q.next_start;
    case MessageKind::SaveFailed: return q.save_failed;
    case MessageKind::KeysFailed: return q.keys_failed;
    case MessageKind::KeyKept: return with(m.value == 1 ? q.kept_fullscreen : m.value == 2 ? q.kept_program : q.kept_menu, name);
    case MessageKind::Bound: {
        const bool controller = m.value >= 100;
        return control_name(menu.language, m.value % 100) + ": " + inputs_text(m.detail, controller, menu.pad_style, menu.language);
    }
    }
    return {};
}

// The page's layout: the command row, the tabs (or a page's heading), the rows, the description area and the footer.
constexpr int command_top = 8, command_height = 24, tabs_top = 38, tabs_height = 26;
constexpr int row_top = 70, row_pitch = 27, row_height = 24, description_top = 262, footer_top = 308;
constexpr uint32_t text_white = 0xffffff, text_dim = 0x8796a8, text_warning = 0xffa58a, accent = 0xcbff98;
// Where the commands and the tabs were drawn, for the pointer.
std::vector<std::pair<int, int>> command_spans, tab_spans;

// A label at the largest size from `size` down to `smallest` that fits its width.
void fitted(GraphicsCanvas& canvas, const std::string& text, int x, int top, int w, int size, int smallest, bool right = false,
            uint32_t rgb = text_white, int line = 0) {
    int s = size;
    while (s > smallest && canvas.text_width(text, s) > w) --s;
    canvas.label(text, x, top + (line ? (line - s * 3 / 2) / 2 : 0), w, s, right, rgb);
}
void box(GraphicsCanvas& canvas, int x, int y, int w, int h, bool selected) {
    canvas.fill(x, y, w, h, selected ? 0xa4ef83 : 0x4aab50);
    canvas.fill(x + 2, y + 2, w - 4, h - 4, selected ? 0x344e40 : 0x192c30);
    if (selected) canvas.fill(x + 2, y + 2, 4, h - 4, accent);
}
void draw_band(const GraphicsMenu& menu, GraphicsCanvas& canvas) {
    const std::string text = message_text(menu, menu.message);
    if (text.empty()) return;
    int size = 14;
    while (size > 10 && canvas.text_width(text, size) > 440) --size;
    const int w = canvas.text_width(text, size) + 28;
    canvas.fill((480 - w) / 2, 6, w, 26, 0x0f1a24);
    canvas.label(text, (480 - w) / 2 + 14, 6 + (26 - size * 3 / 2) / 2, w - 28, size, false,
                 menu.message.failed ? text_warning : text_white);
}

void draw_quick_menu(const GraphicsMenu& menu, GraphicsCanvas& canvas) {
    const auto& q = quick_labels[menu.language];
    const int language = menu.language;
    // The command row
    command_spans.clear();
    for (int i = 0, x = 18; i < CommandCount; ++i) {
        const bool asked = menu.asked == i;
        const std::string name = i == Resume ? q.resume : asked ? q.quit_again : q.quit;
        const std::string key = i == Resume ? "Esc" : "";
        const int w = canvas.text_width(name, 14) + 30 + (key.empty() ? 0 : canvas.text_width(key, 11) + 10);
        box(canvas, x, command_top, w, command_height, menu.command == i);
        canvas.label(name, x + 14, command_top + 2, w - 20, 14, false, i == QuitGame ? text_warning : text_white);
        if (!key.empty()) canvas.label(key, x, command_top + 5, w - 10, 11, true, text_dim);
        command_spans.emplace_back(x, x + w);
        x += w + 8;
    }
    // The tabs, or a page's heading: Gameplay > Cheats, Controls > Keyboard keys
    canvas.fill(10, tabs_top, 460, tabs_height, 0x202c40);
    tab_spans.clear();
    if (menu.sub != MenuPage::Tabs) {
        const int tab = menu.sub == MenuPage::Cheats ? 0 : 1;
        const std::string page = menu.sub == MenuPage::Cheats ? game_labels[language].cheats :
                                 menu.sub == MenuPage::Keyboard ? q.keyboard_keys : q.controller_buttons;
        fitted(canvas, std::string(tab_names[language][tab]) + " > " + page, 22, tabs_top, 436, 15, 11, false, text_white, tabs_height);
    } else {
        // Each tab is as wide as its name, and the strip's 360 units left over are shared equally. Names that
        // do not fit at size 13 are drawn smaller.
        const int count = static_cast<int>(std::size(tab_rows));
        std::vector<int> widths(count);
        int name_size = 13, spare = 0;
        for (;; --name_size) {
            spare = 360;
            for (int i = 0; i < count; ++i) spare -= widths[i] = canvas.text_width(tab_names[language][i], name_size) + 12;
            if (spare >= 0 || name_size == 9) break;
        }
        canvas.label("Q", 16, tabs_top + 6, 30, 11, false, text_dim);
        canvas.label("E", 434, tabs_top + 6, 30, 11, true, text_dim);
        for (int i = 0, x = 60; i < count; x += widths[i++]) {
            widths[i] += spare * (i + 1) / count - spare * i / count;
            if (i == menu.tab) {
                canvas.fill(x, tabs_top + 2, widths[i] - 4, tabs_height - 4, 0x344e40);
                canvas.fill(x, tabs_top + tabs_height - 5, widths[i] - 4, 3, accent);
            }
            canvas.label(tab_names[language][i], x + 6, tabs_top + (tabs_height - name_size * 3 / 2) / 2, widths[i] - 12, name_size,
                         false, i == menu.tab ? text_white : 0xc6d2dc);
            tab_spans.emplace_back(x, x + widths[i] - 4);
        }
    }
    // The rows
    const bool keys_page = menu.sub == MenuPage::Keyboard || menu.sub == MenuPage::Controller;
    const bool controller = menu.sub == MenuPage::Controller;
    const auto rows = graphics_tab_rows(menu);
    const int count = graphics_page_rows(menu);
    const auto status = video_graphics_status();
    for (int i = menu.scroll; i < std::min(count, menu.scroll + menu_visible_rows); ++i) {
        const int y = row_top + (i - menu.scroll) * row_pitch;
        const bool selected = menu.command < 0 && i == menu.row;
        box(canvas, 18, y, 444, row_height, selected);
        std::string name, value;
        bool changed = false, dimmed = false, warning = false;
        if (keys_page) {
            name = control_name(language, i);
            value = selected && menu.listening ? "…" : inputs_text(menu.bindings[i], controller, menu.pad_style, language);
            changed = menu.bindings[i] != menu.defaults[i];
        } else {
            const GraphicsRow r = rows[i];
            name = row_name(menu, r);
            dimmed = graphics_row_dimmed(menu, r);
            warning = r == ResetAll && menu.asked == 100 + i && selected;
            if (graphics_row_opens(r)) value = "›";
            else if (r != ResetAll) {
                const int v = graphics_row_value(menu, r);
                const auto choices = graphics_row_choices(r, status);
                const auto at = std::find(choices.begin(), choices.end(), v);
                const int index = at == choices.end() ? -1 : int(at - choices.begin());
                value = value_text(menu, r, v, true);
                if (selected) value = std::string(index > 0 ? "‹   " : "") + value + (index + 1 < int(choices.size()) ? "   ›" : "");
                changed = v != graphics_row_default(r);
            }
        }
        // The name at size 14, or smaller until it fits its 230 units; a dot after it marks a changed value.
        int name_size = 14;
        while (name_size > 11 && canvas.text_width(name, name_size) > 230) --name_size;
        const uint32_t colour = dimmed ? text_dim : warning ? text_warning : text_white;
        canvas.label(name, 30, y + (row_height - name_size * 3 / 2) / 2, 230, name_size, false, colour);
        const int name_w = std::min(canvas.text_width(name, name_size), 230);
        if (changed) canvas.label("•", 30 + name_w + 5, y + 2, 14, 14, false, accent);
        // The value takes the room the name leaves, at size 14 or smaller until it fits.
        if (!value.empty()) {
            const int room = 404 - name_w - (changed ? 18 : 0);
            int size = 14;
            while (size > 9 && canvas.text_width(value, size) > room) --size;
            canvas.label(value, 452 - room, y + (row_height - size * 3 / 2) / 2, room, size, true, dimmed ? text_dim : text_white);
        }
    }
    // A list longer than the panel shows marks for the rows above and below.
    if (menu.scroll > 0) canvas.label("▲", 463, row_top + 5, 16, 10, false, accent);
    if (menu.scroll + menu_visible_rows < count)
        canvas.label("▼", 463, row_top + (menu_visible_rows - 1) * row_pitch + 5, 16, 10, false, accent);
    // The description area: a message, or what the selected command or row does and its default.
    canvas.fill(10, description_top, 460, 42, 0x202c40);
    std::string line1, line2;
    uint32_t line1_colour = text_white;
    if (menu.message.kind != MessageKind::None) {
        line1 = message_text(menu, menu.message);
        if (menu.message.failed) line1_colour = text_warning;
    }
    if (menu.command >= 0) {
        if (line1.empty()) line1 = menu.asked == menu.command ? q.again_note : menu.command == Resume ? q.resume_note : q.quit_note;
    } else if (keys_page) {
        if (line1.empty() && menu.listening) line1 = replace_all(controller ? q.listen_pad : q.listen_key, "%s", control_name(language, menu.row));
        if (line1.empty()) line1 = controller ? q.bind_note_pad : q.bind_note_key;
        line2 = q.default_is + inputs_text(menu.defaults[menu.row], controller, menu.pad_style, language);
    } else if (menu.row < static_cast<int>(rows.size())) {
        const GraphicsRow r = rows[menu.row];
        if (line1.empty()) {
            if (r == ResetAll) line1 = menu.asked == 100 + menu.row ? q.again_note : q.reset_note;
            for (const auto& d : descriptions)
                if (d.row == r) line1 = d.text[language];
        }
        if (graphics_row_dimmed(menu, r)) line2 = r == Filter ? q.filter_reason : q.hdr_reason;
        else if (menu.result == GraphicsResult::Unsupported && r == VSync) line2 = strings[language].unsupported;
        else if (menu.result == GraphicsResult::LowerSamples && r == Msaa) line2 = strings[language].lower_samples;
        else if (!graphics_row_opens(r) && r != ResetAll) line2 = q.default_is + value_text(menu, r, graphics_row_default(r), false);
        if (r == Resolution || r == Scale) {
            const auto dims = video_picture_size(menu.draft);
            auto size = [](int w, int h) { return std::to_string(w) + "×" + std::to_string(h); };
            line2 += "   ·   " + std::string(strings[language].internal) + " " + size(dims.internal_w, dims.internal_h) + ", " +
                     strings[language].output + " " + size(dims.output_w, dims.output_h);
        }
    }
    fitted(canvas, line1, 22, description_top + 2, 436, 13, 9, false, line1_colour);
    if (!line2.empty()) fitted(canvas, line2, 22, description_top + 22, 436, 12, 9, false, text_dim);
    // The footer: the keys for moving, changing, tabs, Back and closing, on the keyboard and on the controller.
    canvas.fill(10, footer_top, 460, 46, 0x202c40);
    std::string pad = q.controller_footer;
    const char* inputs[] = {"South", "East", "Left shoulder", "Right shoulder", "West", "Guide"};
    for (int i = 0; i < 6; ++i)
        pad = replace_all(pad, "%" + std::to_string(i + 1), pad_word(inputs[i], menu.pad_style, language));
    fitted(canvas, q.keyboard_footer, 22, footer_top + 4, 436, 11, 8, false, 0xc6d2dc);
    fitted(canvas, pad, 22, footer_top + 24, 436, 11, 8, false, 0xc6d2dc);
}
}

int graphics_tab_count(const GraphicsMenu&) { return static_cast<int>(std::size(tab_rows)); }
std::vector<GraphicsRow> graphics_tab_rows(const GraphicsMenu& menu) {
    if (menu.sub == MenuPage::Cheats) return {std::begin(cheats_rows), std::end(cheats_rows)};
    if (menu.sub != MenuPage::Tabs) return {};
    const auto& rows = tab_rows[std::clamp(menu.tab, 0, static_cast<int>(std::size(tab_rows)) - 1)];
    return {rows.begin(), rows.end()};
}
int graphics_page_rows(const GraphicsMenu& menu) {
    return menu.sub == MenuPage::Keyboard || menu.sub == MenuPage::Controller ? controls::Count
                                                                             : static_cast<int>(graphics_tab_rows(menu).size());
}
bool graphics_row_opens(GraphicsRow row) { return row == Cheats || row == KeyboardKeys || row == ControllerButtons; }

std::vector<int> graphics_row_choices(GraphicsRow row, const GraphicsStatus& status) {
    const auto list = [](const auto& values) { return std::vector<int>(values.begin(), values.end()); };
    switch (row) {
    case Resolution: return {0, 480, 720, 1080, 1440, 2160};
    case Scale: return list(render_percentages);
    case Msaa: {
        std::vector<int> levels;
        for (int n : msaa_levels)
            if (!n || (status.sample_mask & (1u << n))) levels.push_back(n);
        return levels;
    }
    case Anisotropy: {
        std::vector<int> levels;
        for (int n : anisotropy_levels)
            if (n <= std::max(1, status.max_anisotropy)) levels.push_back(n);
        return levels;
    }
    case Rate: return {0, -1, 60, 120, 144, -2};
    case Aspect: case Difficulty: case Language: return {0, 1, 2};
    case PaperWhite: return list(paper_white_levels);
    case Peak: return list(peak_levels);
    case CameraSpeed: return list(camera_speeds);
    case Prompts: return {0, 4, 2, 3, 5, 1};       // Automatic, the game's own, PlayStation, Xbox, Nintendo Switch, Keyboard
    case DeadZone: return list(dead_zone_levels);
    case ExpRate: case ZennyRate: case FmeRate: case DropRate: return list(reward_rates);
    case Filter: case VSync: case ShowFps: case FrameTimes: case Hdr: case WindowMode: case InvertCamera: return {0, 1};
    case Cheats: case KeyboardKeys: case ControllerButtons: case ResetAll: return {};
    }
    return {};
}
int graphics_row_value(const GraphicsMenu& menu, GraphicsRow row) {
    const auto& s = menu.draft;
    switch (row) {
    case Resolution: return s.height;
    case Scale: return s.supersampling;
    case Filter: return s.linear_downsample;
    case Aspect: return !s.widescreen ? 0 : s.ultrawide ? 2 : 1;
    case VSync: return s.vsync;
    case Msaa: return s.samples;
    case Anisotropy: return s.anisotropy;
    case Rate: return s.rate;
    case ShowFps: return s.show_fps;
    case FrameTimes: return s.show_frame_times;
    case Hdr: return s.hdr;
    case PaperWhite: return s.paper_white;
    case Peak: return s.peak_nits;
    case Difficulty: return s.difficulty;
    case CameraSpeed: return s.camera_speed;
    case Prompts: return menu.keys.style;
    case DeadZone: return menu.keys.dead_zone;
    case InvertCamera: return menu.keys.invert;
    case WindowMode: return s.fullscreen;
    case Language: return s.language;
    case ExpRate: return s.exp_rate;
    case ZennyRate: return s.zenny_rate;
    case FmeRate: return s.fme_rate;
    case DropRate: return s.drop_rate;
    case Cheats: case KeyboardKeys: case ControllerButtons: case ResetAll: return 0;
    }
    return 0;
}
void graphics_set_row_value(GraphicsMenu& menu, GraphicsRow row, int v) {
    auto& s = menu.draft;
    switch (row) {
    case Resolution: s.height = v; s.supersampling = 0; break;   // as in the launcher: a resolution turns Render scale off
    case Scale: s.supersampling = v; break;
    case Filter: s.linear_downsample = v; break;
    case Aspect: s.widescreen = v > 0; s.ultrawide = v == 2; break;
    case VSync: s.vsync = v; break;
    case Msaa: s.samples = v; break;
    case Anisotropy: s.anisotropy = v; break;
    case Rate: s.rate = v; break;
    case ShowFps: s.show_fps = v; break;
    case FrameTimes: s.show_frame_times = v; break;
    case Hdr: s.hdr = v; break;
    case PaperWhite: s.paper_white = v; break;
    case Peak: s.peak_nits = v; break;
    case Difficulty: s.difficulty = v; break;
    case CameraSpeed: s.camera_speed = v; break;
    case Prompts: menu.keys.style = v; break;
    case DeadZone: menu.keys.dead_zone = v; break;
    case InvertCamera: menu.keys.invert = v; break;
    case WindowMode: s.fullscreen = v; break;
    case Language: s.language = v; break;
    case ExpRate: s.exp_rate = v; break;
    case ZennyRate: s.zenny_rate = v; break;
    case FmeRate: s.fme_rate = v; break;
    case DropRate: s.drop_rate = v; break;
    case Cheats: case KeyboardKeys: case ControllerButtons: case ResetAll: break;
    }
}
int graphics_row_default(GraphicsRow row) {
    GraphicsMenu defaults;
    defaults.draft = GraphicsSettings{};
    defaults.keys = KeyPreferences{};
    return graphics_row_value(defaults, row);
}
bool graphics_row_dimmed(const GraphicsMenu& menu, GraphicsRow row) {
    if (row == PaperWhite || row == Peak) return !menu.draft.hdr || !video_hdr_active();
    if (row == Filter) return menu.draft.supersampling <= 100;
    return false;
}

MenuHit graphics_menu_hit(const GraphicsMenu& menu, float x, float y) {
    if (menu.page != GraphicsPage::Graphics) return {};
    if (y >= command_top && y < command_top + command_height)
        for (int i = 0; i < static_cast<int>(command_spans.size()); ++i)
            if (x >= command_spans[i].first && x < command_spans[i].second) return {MenuHit::Command, i};
    if (y >= tabs_top && y < tabs_top + tabs_height && menu.sub == MenuPage::Tabs)
        for (int i = 0; i < static_cast<int>(tab_spans.size()); ++i)
            if (x >= tab_spans[i].first && x < tab_spans[i].second) return {MenuHit::Tab, i};
    if (x >= 18 && x < 462 && y >= row_top) {
        const int i = int(y - row_top) / row_pitch;
        if (int(y - row_top) % row_pitch < row_height && i < menu_visible_rows && menu.scroll + i < graphics_page_rows(menu))
            return {MenuHit::Row, menu.scroll + i};
    }
    return {};
}

void draw_graphics_menu(const GraphicsMenu& menu, GraphicsCanvas& canvas) {
    if (menu.page == GraphicsPage::NewGameDifficulty) {
        const auto& d = difficulty_labels[menu.language];
        canvas.fill(0, 0, 480, 360, 0x121c32);
        canvas.fill(0, 0, 480, 46, 0x202c40);
        canvas.label(d.title, 21, 9, 438, 21);
        for (int i = 0; i < 3; ++i) {
            const int y = 72 + 42 * i;
            box(canvas, 18, y, 444, 26, i == menu.row);
            canvas.label(d.modes[i], 34, y + 1, 411, 16);
        }
        canvas.label(d.description[menu.row][0], 25, 216, 430, 16);
        canvas.label(d.description[menu.row][1], 25, 241, 430, 16);
        const auto& prompts = controls::prompt_labels();
        canvas.label(prompts[controls::A] + "  " + d.start + "     " + prompts[controls::B] + "  " + d.back,
                     20, 324, 438, 15, true);
    } else if (menu.page == GraphicsPage::Graphics) {
        draw_quick_menu(menu, canvas);
        return;          // messages show in the description area
    } else if (menu.page == GraphicsPage::Options || menu.page == GraphicsPage::Selected) {
        // The game's own Options menu, with a row that opens the quick menu
        const auto& q = quick_labels[menu.language];
        const bool selected = menu.page == GraphicsPage::Selected;
        box(canvas, 18, 257, 444, 26, selected);
        canvas.label(std::string(q.quick_menu) + "…", 37, 258, 390, 16);
        canvas.label("›", 410, 256, 32, 19, true);
        if (selected) {
            canvas.fill(0, 0, 480, 40, 0x22252b);
            canvas.label(q.open_quick_menu, 18, 10, 442, 16);
        }
    }
    draw_band(menu, canvas);
}

bool paint_graphics_menu(int width, int height, std::vector<uint8_t>& pixels) {
    static std::optional<GraphicsMenu> previous;
    static int last_width = 0, last_height = 0;
    auto menu = graphics_menu_snapshot();
    menu.message = video_message();
    menu.pad_style = video_controller_style();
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
    const bool shown = menu.page != GraphicsPage::Hidden || menu.message.kind != MessageKind::None;
    if (shown && !rasterize_graphics_menu(menu, width, height, pixels)) {
        previous.reset();
        pixels.clear();
        return true;
    }
    previous = menu;
    last_width = width;
    last_height = height;
    return true;
}
