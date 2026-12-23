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
# Settings not in all three places yet, each waiting on the owner's decision, and where they are.
NOT_IN_GAME = {"Window mode", "Language"}
NOT_IN_LAUNCHER = {"Window mode"}
# In the bindings editor, which the page's Controls tab and the launcher's Controls page open.
IN_EDITOR = {"Invert horizontal camera"}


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
        editor = source("src/tools/windows.rc").replace("&", "")
        for setting in self.settings:
            label = setting["label"]
            with self.subTest(label):
                if label in IN_EDITOR:
                    self.assertTrue(f'"{label}"' in editor, "the bindings editor's control")
                    continue
                if label not in NOT_IN_LAUNCHER:
                    self.assertTrue(f'L"{label}"' in self.launcher, "the launcher's field")
                if label not in NOT_IN_GAME:
                    self.assertTrue(f'"{label}"' in self.page, "the in-game page's row")

    def test_launcher_fields_are_on_their_recomplauncher_tab(self):
        fields = {label: page for page, label in re.findall(r'view::field\(Page::(\w+), L"([^"]+)"', self.launcher)}
        for setting in self.settings:
            if setting["label"] in fields:
                with self.subTest(setting["label"]):
                    self.assertEqual(fields[setting["label"]], setting["group"])

    def test_no_old_names_are_left(self):
        old = ["Antialiasing", "Show FPS", "Render resolution", "Anisotropic filtering", "Peak brightness",
               "Paper white", "HDR output", "Resolution preset", "Console language", "Disc language", "Game settings"]
        for name in old:
            with self.subTest(name):
                for text in (self.page, self.launcher, source("recomplauncher.json"), source("README.md")):
                    self.assertFalse(f'"{name}"' in text or f"**{name}**" in text)


if __name__ == "__main__":
    unittest.main()
