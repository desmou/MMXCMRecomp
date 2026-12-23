"""Every setting in the same tab, with the same name and choices, in all three places: the in-game quick menu, the
Windows launcher and RecompLauncher's settings (recomp-launcher's docs/RULES.md, SETTINGS.md and IN_GAME_MENU.md).

The quick menu's rows and choice values are read from its source; the words it draws for numbers are made by code, so
those are checked against the values."""
import json
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
# The shared standard's tabs, in their order.
TABS = ["Gameplay", "Controls", "Display", "Graphics", "Audio", "Interface", "Accessibility"]
# Pages opened from a tab, and the tab they belong to: SETTINGS.md puts the cheats on a page opened from Gameplay.
PAGES = {"Cheats": "Gameplay"}
# The quick menu's rows (GraphicsRow), by the setting's name.
ROWS = {"Difficulty": "Difficulty", "ExpRate": "EXP", "ZennyRate": "Zenny", "FmeRate": "Force Metal Energy",
        "DropRate": "Enemy drops", "CameraSpeed": "Camera speed", "DeadZone": "Stick dead zone",
        "InvertCamera": "Invert horizontal camera", "WindowMode": "Window mode", "Rate": "Frame rate",
        "Aspect": "Aspect ratio", "VSync": "VSync", "Hdr": "HDR", "PaperWhite": "HDR paper white", "Peak": "HDR highlights",
        "Resolution": "Internal resolution", "Scale": "Render scale", "Filter": "Downsampling", "Msaa": "Anti-aliasing",
        "Anisotropy": "Texture filtering", "ShowFps": "FPS counter", "Prompts": "Button prompts",
        "FrameTimes": "Frame-time graph", "Language": "Language"}
# Rows that open a page or act, not settings
ACTIONS = {"Cheats", "KeyboardKeys", "ControllerButtons", "ResetAll"}
# The characters the quick menu may draw: ASCII, Latin-1 and a few marks, all in Segoe UI (Windows) and DejaVu Sans
# (the sans-serif font Fontconfig gives on most Linux systems).
DRAWABLE = set(chr(c) for c in range(0x20, 0x7f)) | set(chr(c) for c in range(0xa0, 0x100)) | set("‹›…’•▲▼—")


def source(name):
    return (ROOT / name).read_text(encoding="utf-8")


def english_tabs():
    # The first row of the page's tab_names table.
    table = re.search(r"tab_names\[\]\[\d+\] = \{\s*\{([^}]*)\}", source("src/tools/graphics_layout.cpp"))
    return re.findall(r'"([^"]*)"', table.group(1))


class SettingsPlaces(unittest.TestCase):
    def setUp(self):
        self.settings = json.loads(source("recomplauncher.json"))["settings"]
        self.page = source("src/tools/graphics_layout.cpp")
        self.launcher = source("release/LauncherWin.cpp")
        self.prefs = source("src/wiikit/runtime/graphics_settings.h")

    def test_recomplauncher_groups_are_the_standard_tabs_in_order(self):
        groups = [s["group"] for s in self.settings]
        for group in groups:
            self.assertIn(group, TABS)
        order = [TABS.index(g) for g in groups]
        self.assertEqual(order, sorted(order), "RecompLauncher's settings are listed tab by tab, in the tabs' order")

    def test_the_page_and_the_launcher_have_the_same_tabs(self):
        used = [t for t in TABS if any(s["group"] == t for s in self.settings)]
        self.assertEqual(english_tabs(), used)
        sidebar = re.findall(r'\{L"([^"]+)", Page::(\w+)\}', self.launcher)
        self.assertEqual([title for title, _ in sidebar], ["Home", *used, "Build & updates"])
        for title, page in sidebar:
            self.assertEqual(title.split()[0], page)

    def test_every_setting_has_its_name_in_each_place(self):
        for setting in self.settings:
            label = setting["label"]
            with self.subTest(label):
                self.assertTrue(f'L"{label}"' in self.launcher, "the launcher's field")
                self.assertTrue(f'"{label}"' in self.page, "the in-game page's row")

    def test_every_setting_is_a_launcher_field(self):
        fields = {label for _, label in re.findall(r'view::field\(Page::(\w+), L"([^"]+)"', self.launcher)}
        missing = [s["label"] for s in self.settings if s["label"] not in fields]
        self.assertEqual(missing, [], "settings with no field in the launcher")

    def test_cheats_are_off_by_default_and_on_the_cheats_page(self):
        # SETTINGS.md: a cheat is off by default, on the page opened from Gameplay.
        pages = {label: page for page, label in re.findall(r'view::field\(Page::(\w+), L"([^"]+)"', self.launcher)}
        cheats = [s for s in self.settings if pages.get(s["label"]) == "Cheats"]
        self.assertTrue(cheats)
        for setting in cheats:
            with self.subTest(setting["label"]):
                self.assertEqual(setting["group"], "Gameplay")
                self.assertTrue(setting["help"].startswith("Cheat."))
                # RecompLauncher starts on the first choice, which leaves the game's own setting alone.
                self.assertEqual([c["label"] for c in setting["choices"][:2]], ["In-game setting", "Original"])
                self.assertEqual(setting["choices"][0]["args"], [])
            with self.subTest(setting["label"], place="game"):
                flag, value = setting["choices"][1]["args"][0].split("=")
                self.assertEqual(value, "100")
                self.assertTrue(re.search(r"\bint " + flag.lstrip("-").replace("-", "_") + r" = 100;", self.prefs))

    def test_launcher_fields_are_on_their_recomplauncher_tab(self):
        fields = {label: page for page, label in re.findall(r'view::field\(Page::(\w+), L"([^"]+)"', self.launcher)}
        for setting in self.settings:
            if setting["label"] in fields:
                with self.subTest(setting["label"]):
                    self.assertEqual(PAGES.get(fields[setting["label"]], fields[setting["label"]]), setting["group"])

    def menu_rows(self, name):
        # The first list of that name: Windows', where Display also has the HDR rows
        rows = re.search(r"constexpr GraphicsRow " + name + r"_rows\[\] = \{([^}]*)\}", self.page).group(1)
        return [row.strip() for row in rows.split(",")]

    def menu_choices(self):
        # graphics_row_choices: each row's values, from a list in the switch or a named array in graphics_settings.h
        body = self.page[self.page.index("std::vector<int> graphics_row_choices("):]
        body = body[:body.index("\n}\n")]
        arrays = {name: [int(v) for v in values.split(",")] for name, values in
                  re.findall(r"constexpr std::array (\w+)\{([^}]*)\}", self.prefs)}
        choices = {}
        for cases, result in re.findall(r"((?:case \w+: )+)(return [^;]*;|\{)", body):
            rows = re.findall(r"case (\w+):", cases)
            if result == "{":     # a list the graphics card narrows: all of it when the card takes every level
                start = body.index(cases)
                values = arrays[re.search(r"for \(int n : (\w+)\)", body[start:]).group(1)]
            elif "list(" in result:
                values = arrays[re.search(r"list\((\w+)\)", result).group(1)]
            else:
                values = [int(v) for v in re.findall(r"-?\d+", result)]
            for row in rows:
                choices[row] = values
        return choices

    def test_the_quick_menu_has_each_setting_on_its_tab_in_order(self):
        tabs = {"Gameplay": "gameplay", "Controls": "controls", "Display": "display", "Graphics": "graphics",
                "Interface": "interface"}
        for group, name in tabs.items():
            with self.subTest(group):
                shown = []
                for row in self.menu_rows(name):
                    shown += [ROWS[r] for r in self.menu_rows("cheats")] if row == "Cheats" else \
                             [] if row in ACTIONS else [ROWS[row]]
                self.assertEqual(shown, [s["label"] for s in self.settings if s["group"] == group])
        # SETTINGS.md and IN_GAME_MENU.md: Gameplay ends with Cheats, then Reset all options; the keys pages are on Controls.
        self.assertEqual(self.menu_rows("gameplay")[-2:], ["Cheats", "ResetAll"])
        self.assertEqual(self.menu_rows("controls")[-2:], ["KeyboardKeys", "ControllerButtons"])

    def test_the_quick_menu_has_the_same_choices(self):
        choices = self.menu_choices()
        for row, label in ROWS.items():
            setting = next(s for s in self.settings if s["label"] == label)
            words = [c["label"] for c in setting["choices"]]
            with self.subTest(label):
                # RecompLauncher's first choice leaves the game's own setting alone; the rest are the menu's, in order.
                self.assertEqual(words[0], "In-game setting")
                values = choices[row]
                self.assertEqual(len(values), len(words) - 1)
                for value, word in zip(values, words[1:]):
                    number = re.match(r"(\d+(?:\.\d+)?)(?:×|%| fps| cd/m²|p\b)", word)
                    if number:
                        n = float(number.group(1))
                        # a percentage rate shows as a multiple (150 is 1.5×)
                        self.assertIn(value, (n, n * 100), f"{word} is not the value {value}")
                    else:
                        self.assertIn(f'"{word}"', self.page, f"the menu has no {word}")

    def test_every_word_the_quick_menu_draws_is_in_its_font(self):
        for text in re.findall(r'"((?:[^"\\\n]|\\.)*)"', self.page):
            with self.subTest(text):
                self.assertEqual(set(text) - DRAWABLE, set())

    def test_no_old_names_are_left(self):
        old = ["Antialiasing", "Show FPS", "Render resolution", "Anisotropic filtering", "Peak brightness",
               "Paper white", "HDR output", "Resolution preset", "Console language", "Disc language", "Game settings",
               "Edit bindings…", "Battle rewards", "Dead zone", "Fullscreen mode"]
        for name in old:
            with self.subTest(name):
                for text in (self.page, self.launcher, source("recomplauncher.json"), source("README.md")):
                    self.assertFalse(f'"{name}"' in text or f"**{name}**" in text)


if __name__ == "__main__":
    unittest.main()
