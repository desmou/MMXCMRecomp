"""Verify, extract and recompile the player-owned GameCube disc."""
from contextlib import closing
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request

PORT = Path(__file__).resolve().parents[1] / "src"
sys.path.insert(0, str(PORT))
from wiikit import gcdisc as disc
from tools.regions import identify


def inspect_disc(image):
    with closing(disc.open_disc(image)) as source:
        header = disc.header(source)
        game_id = header["game_id"]
        if game_id != "GXRP08":
            raise ValueError("Select your European GameCube disc (GXRP08), revision 0")
        if not header["gc"] or header["version"] != 0 or header["disc_no"] != 0:
            raise ValueError(f"Unsupported disc {game_id!r} revision {header['version']}. "
                             "A supported revision-zero GameCube disc is required.")
        volume = disc.GcVolume(source)
        offset = volume.boot()["dol"]
        size = volume.dol_size(offset)
        if size > 24 * 1024 * 1024:  # the GameCube's main memory
            raise ValueError("Invalid GameCube executable size")
        return identify(volume.read(offset, size), game_id)


# Hash the names and contents of extracted files in order. RVZ compression and
# padding between files can differ across good copies of the same retail disc.
PAL_FILES_SHA256 = "c3002dd339fcdf2401e4139dc0a0759dea54995abf08d7becc9b5a264c00fefb"


def verify_files(directory):
    digest = hashlib.sha256()
    for path in sorted((p for p in directory.rglob("*") if p.is_file()),
                       key=lambda p: p.relative_to(directory).parts):
        digest.update(path.relative_to(directory).as_posix().encode("utf-8") + b"\0")
        with path.open("rb") as stream:
            digest.update(hashlib.file_digest(stream, "sha256").digest())
    if digest.hexdigest() != PAL_FILES_SHA256:
        raise ValueError("The extracted files differ from the European retail disc. "
                         "Use a complete, unmodified image made from your own disc.")


def add_game_input(parser):
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("image", type=Path, nargs="?")
    inputs.add_argument("--reuse-install", type=Path, metavar="GXRP08_DIR",
                        help="build an update from an existing local European installation")


def installed_disc(previous, target, repair=False):
    if not repair and previous.resolve() == target.resolve():
        raise ValueError("Build the update in a separate installation directory.")
    if not repair and (previous / "ready").read_bytes().strip() != b"GXRP08":
        raise ValueError("The previous European installation has not finished setup.")
    tree = previous / "extract"
    with (tree / "sys/boot.bin").open("rb") as stream:
        info = disc.header(stream)
    if not info["gc"] or info["game_id"] != "GXRP08" or info["version"] or info["disc_no"]:
        raise ValueError("The installed files must come from the European revision-zero disc.")
    return identify((tree / "sys/main.dol").read_bytes(), "GXRP08")


def link_or_copy(source, destination):
    try:
        os.link(source, destination)
    except OSError:
        shutil.copy2(source, destination)


# Dolphin 2609b. Match the four files used by the validated PAL build.
SUPPORT_REVISION = "3a5b3743b18da3e8f04cbc44f20dc50fbd3a9ef3"
SUPPORT_URL = f"https://raw.githubusercontent.com/dolphin-emu/dolphin/{SUPPORT_REVISION}/Data/Sys/"
SUPPORT_FILES = {
    "totaldb.dsy": (1434668, "09fb4a167946dbdfee5890c0f027e40b3eacbb6cc5ee9184adeb9d1a81c2c0aa"),
    "GC/font_western.bin": (6478, "4ad991be2b0aa305f09b90a79fc50f57833b30b008890b5ef1336cc3d9d0bae0"),
    "GC/font_japanese.bin": (259626, "38f9f59d505bc4e2d86b0196706195f33ad72b7fe9d029cf263072cde19d044f"),
    "GC/dsp_coef.bin": (4096, "d7741279c2e8ec5c5fb318f8fbdd6de6bf583520d288e836a5383233a4238179"),
}


def install_support(region, previous, cache, sys_dir=None, *, offline=False):
    target = region / "fonts"
    cache = cache / SUPPORT_REVISION
    cache.mkdir(parents=True, exist_ok=True)
    target.mkdir(exist_ok=True)
    for relative, (size, digest) in SUPPORT_FILES.items():
        name = Path(relative).name
        sources = [cache / name, target / name]
        if previous:
            sources.append(previous / "fonts" / name)
        if sys_dir:
            sources.append(sys_dir / relative)
        for source in sources:
            if source.is_file() and source.stat().st_size == size:
                data = source.read_bytes()
                if hashlib.sha256(data).hexdigest() == digest:
                    break
        else:
            if offline:
                raise ValueError(f"Missing or incorrect {relative}. Supply the verified Dolphin 2609b Sys files for offline setup.")
            print(f"Downloading {name} from the Dolphin project", flush=True)
            try:
                with urllib.request.urlopen(SUPPORT_URL + relative, timeout=90) as response:
                    data = response.read(size + 1)
            except OSError as error:
                raise OSError(f"Could not download {name}. Check the internet connection and retry setup: {error}") from error
            if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
                raise ValueError(f"SHA-256 mismatch for {name}. Retry setup to download it again.")
            source = None
        for destination in (cache / name, target / name):
            if destination != source:
                with tempfile.TemporaryDirectory(dir=destination.parent) as stage:
                    staged = Path(stage) / name
                    staged.write_bytes(data)
                    staged.replace(destination)
    return target


def cached_mgba(previous):
    if previous:
        archive = previous / "native/mmxcm-mgba-prefix/src/archive.tar"
        if archive.is_file():
            return archive.resolve()
    return None


def extract(image, region_dir, release, verify_contents=False, previous=None, fresh_image=False):
    destination = region_dir / "extract"
    def verify(tree):
        identify((tree / "sys/main.dol").read_bytes(), release.game_id)
        if verify_contents:
            verify_files(tree)
    if destination.exists() and not fresh_image:
        try:
            verify(destination)
            return destination
        except (FileNotFoundError, ValueError):
            if not verify_contents:
                raise
    with tempfile.TemporaryDirectory(prefix="disc-", dir=region_dir) as tmp:
        staged = Path(tmp) / "extract"
        if previous:
            shutil.copytree(previous / "extract", staged, symlinks=True, copy_function=link_or_copy)
            if any(p.is_symlink() for p in staged.rglob("*")):
                raise ValueError("Choose the original disc to repair linked game data.")
        else:
            disc.extract(image, staged, log=lambda msg: None if msg.startswith("  ") else print(msg))
        verify(staged)
        saved = Path(tmp) / "replaced"
        if destination.exists():
            destination.rename(saved)
        try:
            staged.rename(destination)
        except OSError:
            if saved.exists():
                saved.rename(destination)
            raise
    return destination


def run(command, **kwargs):
    subprocess.run(command, check=True, cwd=kwargs.pop("cwd", PORT), **kwargs)


def generate(extracted, region_dir, resources, release):
    dol = extracted / "sys/main.dol"
    fst = extracted / "files/data/rkrpg_1.fst"
    generated = region_dir / "generated"
    # All intermediate symbol files must originate from this DOL, including the
    # discovery cache in fstmap. Never seed it with a previous region's names.
    with tempfile.TemporaryDirectory(prefix="names-", dir=region_dir) as tmp:
        work = Path(tmp)
        # Embedded Python ignores PYTHONUTF8 and PYTHONDONTWRITEBYTECODE.
        python = [sys.executable, "-X", "utf8", "-B", "-u"]
        run([*python, "tools/fstmap.py", dol, "--fst", fst, "--units", work / "units.tsv",
             "--names", work / "names.tsv", "--out", work / "fst_names.tsv"])
        run([*python, "tools/sigmatch.py", dol, "--dsy", resources / "totaldb.dsy",
             "--out", work / "sig_guess.tsv"])
        run([*python, "tools/names.py", dol, "--build-dir", work])
        run([*python, "-m", "wiikit.recomp", dol, "--symbols", work / "names.tsv",
             "--hooks", "tools/mmxcm-hooks.txt", "--no-comments", "--out", generated])
    hooks = (generated / "hooks.cpp").read_text()
    manual = (PORT / "tools" / release.manual_names).read_text().splitlines()[1:]
    addresses = {row.split("\t")[1]: row.split("\t")[0] for row in manual}
    for name in ("SoundInit", "OSLoadContext", "OSSaveContext", "OSCreateThread", "RealMode"):
        if f"// {name}\nvoid orig_{addresses[name]}(" not in hooks:
            raise ValueError(f"{release.game_id} did not generate the expected {name} hook")
    if "// GBAJoyBootAsync\nvoid orig_" not in hooks:
        raise ValueError(f"{release.game_id} did not generate the Treasure Radar upload hook")
    for name in ("salCallback", "dspResumeCallback", "salGetStartDelay", "config_option__FP7task_st",
                 "cockpit__FP7task_st", "subwin_config_menu__FP7task_st", "draw_movie__FP6cmd_st",
                 "set_camera__FP6MATRIXf", "b_camera_reset__Fv", "SIGetResponse", "title__FP7task_st",
                 "eurgb60_check__FP7task_st", "eye__FP7task_st", "b_enemy_bonus__FP11BTL_FIGHTER"):
        if f"// {name}\nvoid orig_" not in hooks:
            raise ValueError(f"{release.game_id} did not generate the {name} hook")
    if not re.search(r"switch tables\s+\d+ resolved, 0 unresolved", (generated / "report.txt").read_text()):
        raise ValueError(f"{release.game_id} has unresolved switch tables")
    return generated


def smoke_test(region_dir, release, executable="wiiboot"):
    log = region_dir / "headless.log"
    with log.open("w") as out:
        run([region_dir / "native" / executable, "extract", "--symbols",
             "generated/symbols.tsv", "--fonts", "fonts",
             "--no-video", "--no-audio", "--no-card", "--graphics-config",
             "smoke-graphics.cfg", "--quit-after", "15"], cwd=region_dir,
            stdout=out, stderr=subprocess.STDOUT, timeout=45)
    output = log.read_text(errors="replace")
    stats = re.search(r"gx: .*?, ([1-9]\d*) draws .*?\(([1-9]\d*) frames\)", output)
    if f"[{release.game_id}]" not in output or "Dolphin SDK - PAD" not in output or not stats:
        raise ValueError(f"Game failed to reach PAD startup and GX draws. See {log}")
    print(f"{release.game_id} headless boot passed with {stats[1]} draws and {stats[2]} frames. {log}")
