"""Every setting in the same tab, with the same name, in all three places: the in-game settings page, the Windows
launcher and RecompLauncher's settings (recomp-launcher's docs/RULES.md, SETTINGS.md and IN_GAME_MENU.md).

The choices are made by code in the page and the launcher, so this checks the tabs and the names; the choices are
checked in pictures of the page and the launcher."""
import json
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
# The shared standard's tabs, in their order.
TABS = ["Gameplay", "Controls", "Display", "Graphics", "Audio", "Interface", "Accessibility"]
# Pages opened from a tab, and the tab they belong to: SETTINGS.md puts the cheats on a page opened from Gameplay.
PAGES = {"Cheats": "Gameplay"}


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
