#!/usr/bin/env python3
"""Write src/wiikit/runtime/prompt_icons.h from Kenney's Input Prompts pack (CC0, www.kenney.nl).

    python scripts/prompt_icons.py "<folder of the unpacked pack>"

Each vector file in the pack is a 64 x 64 drawing made only of filled paths with absolute M, L and Q
commands. The header keeps every path's text unchanged; the game draws the paths itself at the size
each prompt needs. The labels are the ones controls::PromptProfile::labels() produces."""
import argparse
from pathlib import Path
import re

STICKS = [("up", "up"), ("down", "down"), ("left", "left"), ("right", "right")]
ARROWS = [("↑", "up"), ("↓", "down"), ("←", "left"), ("→", "right")]

def directions(prefix, d_pad):
    rows = [(arrow, f"{d_pad}_{name}") for arrow, name in ARROWS]
    for side, letter in (("LS", "l"), ("RS", "r")):
        rows += [(f"{side} {label}", f"{prefix}_stick_{letter}_{name}") for label, name in STICKS]
    return rows

SETS = [
    ("Xbox", "Xbox Series", [
        ("A", "xbox_button_color_a"), ("B", "xbox_button_color_b"), ("X", "xbox_button_color_x"),
        ("Y", "xbox_button_color_y"), ("LB", "xbox_lb"), ("RB", "xbox_rb"), ("LT", "xbox_lt"), ("RT", "xbox_rt"),
        ("LS", "xbox_stick_l_press"), ("RS", "xbox_stick_r_press"), ("Menu", "xbox_button_menu"),
        ("View", "xbox_button_view")] + directions("xbox", "xbox_dpad")),
    ("PlayStation", "PlayStation Series", [
        ("×", "playstation_button_color_cross"), ("○", "playstation_button_color_circle"),
        ("□", "playstation_button_color_square"), ("△", "playstation_button_color_triangle"),
        ("L1", "playstation_trigger_l1"), ("R1", "playstation_trigger_r1"), ("L2", "playstation_trigger_l2"),
        ("R2", "playstation_trigger_r2"), ("L3", "playstation_stick_l_press"), ("R3", "playstation_stick_r_press"),
        ("Options", "playstation4_button_options"), ("Share", "playstation4_button_share")]
        + directions("playstation", "playstation_dpad")),
    ("Switch", "Nintendo Switch", [
        ("A", "switch_button_a"), ("B", "switch_button_b"), ("X", "switch_button_x"), ("Y", "switch_button_y"),
        ("L", "switch_button_l"), ("R", "switch_button_r"), ("ZL", "switch_button_zl"), ("ZR", "switch_button_zr"),
        ("LS", "switch_stick_l_press"), ("RS", "switch_stick_r_press"), ("+", "switch_button_plus"),
        ("-", "switch_button_minus")] + directions("switch", "switch_dpad")),
]

def shapes(svg):
    """The (colour, path) pairs of one vector file, after checking that it is as simple as expected."""
    if not re.search(r'<svg width="64" height="64" ', svg):
        raise ValueError("expected a 64 x 64 canvas")
    paths = re.findall(r"<path ([^>]*)/>", svg)
    if not paths or len(paths) != svg.count("<path") or re.search(r"<(?!/?(svg|defs|g|path)\b)[a-zA-Z]", svg):
        raise ValueError("expected only filled paths")
    result = []
    for attributes in paths:
        match = re.fullmatch(r'stroke="none" fill="#([0-9A-F]{6})" d="([MLQ0-9. -]+)"', attributes)
        if not match:
            raise ValueError("unexpected path attributes")
        result.append((int(match.group(1), 16), match.group(2)))
    return result

def header(pack):
    lines = ["// Written by scripts/prompt_icons.py from Kenney's Input Prompts 1.5 (CC0, www.kenney.nl). Edit that script.",
             "#pragma once", '#include "control_prompts.h"', "", "namespace controls {",
             "// One filled path of a 64 x 64 drawing: absolute M, L and Q commands, even-odd holes.",
             "struct IconShape { unsigned rgb; const char* path; };",
             "struct PromptIcon { Style style; const char* label; int first, count; };",
             "inline constexpr IconShape icon_shapes[] = {"]
    icons = []
    count = 0
    for style, folder, rows in SETS:
        for label, name in rows:
            try:
                found = shapes((pack / folder / "Vector" / (name + ".svg")).read_text(encoding="utf-8"))
            except ValueError as error:
                raise ValueError(f"{name}: {error}") from None
            icons.append(f'    {{Style::{style}, "{label}", {count}, {len(found)}}},')
            lines.append(f"    // {name}")
            lines += [f'    {{0x{rgb:06X}, "{path}"}},' for rgb, path in found]
            count += len(found)
    return "\n".join(lines + ["};", "inline constexpr PromptIcon prompt_icons[] = {"] + icons + ["};", "}", ""])

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("pack", type=Path, help="folder holding the unpacked Input Prompts pack")
    parser.add_argument("--output", type=Path,
                        default=Path(__file__).resolve().parents[1] / "src/wiikit/runtime/prompt_icons.h")
    args = parser.parse_args()
    try:
        text = header(args.pack)
    except (OSError, ValueError) as error:
        parser.exit(1, f"prompt icons: {error}\n")
    args.output.write_text(text, encoding="utf-8", newline="\n")
