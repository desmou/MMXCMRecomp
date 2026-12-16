#!/usr/bin/env python3
"""Build and boot the player's European disc on x64 Linux, with the system's compiler, CMake and Ninja."""
import argparse
from contextlib import contextmanager
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

from disc_build import PORT, add_game_input, cached_mgba, extract, generate, inspect_disc, installed_disc, install_support, run, smoke_test

# SDL3 from its source release, the version the Windows build uses. It is built once
# per set of features and kept in the tool cache. The window, sound and input systems
# are loaded as the game starts, so one build runs under X11 and Wayland.
SDL_VERSION = "3.4.20"
SDL_SOURCE = (f"https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/SDL3-{SDL_VERSION}.tar.gz",
              "f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f")
# SDL's optional parts, each built when the system has the pkg-config modules it needs.
SDL_FEATURES = {
    "SDL_X11": ("x11",),
    "SDL_X11_XCURSOR": ("x11", "xcursor"),
    "SDL_X11_XDBE": ("x11", "xext"),
    "SDL_X11_XFIXES": ("x11", "xfixes"),
    "SDL_X11_XINPUT": ("x11", "xi"),
    "SDL_X11_XRANDR": ("x11", "xrandr"),
    "SDL_X11_XSCRNSAVER": ("x11", "xscrnsaver"),
    "SDL_X11_XSHAPE": ("x11", "xext"),
    "SDL_X11_XSYNC": ("x11", "xext"),
    "SDL_X11_XTEST": ("x11", "xtst"),
    "SDL_WAYLAND": ("wayland-client", "wayland-egl", "wayland-cursor", "xkbcommon"),
    "SDL_WAYLAND_LIBDECOR": ("wayland-client", "wayland-egl", "wayland-cursor", "xkbcommon", "libdecor-0"),
    "SDL_PIPEWIRE": ("libpipewire-0.3",),
    "SDL_PULSEAUDIO": ("libpulse",),
    "SDL_ALSA": ("alsa",),
    "SDL_LIBUDEV": ("libudev",),
    "SDL_DBUS": ("dbus-1",),
}
# Parts the game does not use: left out, so their development files are not needed.
SDL_WITHOUT = ("SDL_FRIBIDI", "SDL_HIDAPI_LIBUSB", "SDL_IBUS", "SDL_JACK", "SDL_KMSDRM", "SDL_LIBTHAI", "SDL_LIBURING",
               "SDL_SHARED", "SDL_SNDIO", "SDL_EXAMPLES", "SDL_TESTS", "SDL_TEST_LIBRARY")
# The oldest compilers the build was tried with.
CLANG_MINIMUM, GCC_MINIMUM = 18, 13


@contextmanager
def exclusive(path):
    with path.open("a+b") as lock:
        try:
            fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            raise ValueError("Another setup is using this installation. Wait for it to finish.") from exc
        try:
            yield
        finally:
            fcntl.flock(lock.fileno(), fcntl.LOCK_UN)


def acquire(cache, url, checksum, offline):
    """The pinned archive, downloaded once (or copied from the offline folder) and checked against its SHA-256."""
    name = url.rsplit("/", 1)[1]
    downloads = cache / "downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    target = downloads / name
    def good(path):
        with path.open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest() == checksum
    if target.is_file() and good(target):
        return target
    with tempfile.TemporaryDirectory(dir=downloads, prefix="download-") as tmp:
        staged = Path(tmp) / name
        if offline:
            shutil.copyfile(offline / name, staged)
        else:
            print(f"Downloading {name} from the publisher", flush=True)
            try:
                with urllib.request.urlopen(url, timeout=90) as response, staged.open("wb") as out:
                    shutil.copyfileobj(response, out)
            except OSError as error:
                raise OSError(f"Could not download {name}. Check the internet connection and retry setup: {error}") from error
        if not good(staged):
            raise ValueError(f"SHA-256 mismatch for {name}. Retry setup to download it again.")
        staged.replace(target)
    return target


def version_of(tool):
    try:
        text = subprocess.run([tool, "--version"], capture_output=True, text=True, timeout=30).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    match = re.search(r"version (\d+)\.\d+", text) or re.search(r"\) (\d+)\.\d+", text)
    return int(match[1]) if match else None


def compilers():
    """The C and C++ compilers: CC and CXX if set, else the newest clang, else GCC."""
    if os.environ.get("CXX"):
        cxx = shutil.which(os.environ["CXX"])
        cc = shutil.which(os.environ.get("CC") or "cc")
        if not cxx or not cc:
            raise ValueError("The compilers named by CC and CXX are not installed.")
        return cc, cxx
    found = []
    for folder in os.environ.get("PATH", "").split(os.pathsep):
        for path in Path(folder or ".").glob("clang++*"):
            if re.fullmatch(r"clang\+\+(-\d+)?", path.name) and os.access(path, os.X_OK):
                cc = path.with_name(path.name.replace("clang++", "clang"))
                major = version_of(str(path))
                if major and cc.is_file():
                    found.append((major, str(cc), str(path)))
    found.sort(reverse=True)
    if found and found[0][0] >= CLANG_MINIMUM:
        return found[0][1], found[0][2]
    gxx, gcc = shutil.which("g++"), shutil.which("gcc")
    if gxx and gcc and (version_of(gxx) or 0) >= GCC_MINIMUM:
        return gcc, gxx
    raise ValueError(f"Install clang {CLANG_MINIMUM} or newer (or GCC {GCC_MINIMUM} or newer) to build the game.")


def pkg_config(*modules):
    return subprocess.run(["pkg-config", "--exists", *modules], stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL).returncode == 0


def sdl_options():
    options = {name: pkg_config(*modules) for name, modules in SDL_FEATURES.items()}
    if not (options["SDL_X11"] or options["SDL_WAYLAND"]):
        raise ValueError("SDL needs the X11 or Wayland development files to open the game's window. "
                         "Run the launcher's check command to see which packages to install.")
    if not (options["SDL_PIPEWIRE"] or options["SDL_PULSEAUDIO"] or options["SDL_ALSA"]):
        raise ValueError("SDL needs the PipeWire, PulseAudio or ALSA development files for the game's sound. "
                         "Run the launcher's check command to see which packages to install.")
    options.update(dict.fromkeys(SDL_WITHOUT, False))
    options["SDL_STATIC"] = True
    return options


def build_sdl(cache, cc, cmake, ninja, offline, jobs):
    """A static SDL3 with the parts this system can build, under the tool cache."""
    flags = [f"-D{name}={'ON' if on else 'OFF'}" for name, on in sorted(sdl_options().items())]
    key = hashlib.sha256(json.dumps([SDL_SOURCE[1], flags, cc, version_of(cc)]).encode()).hexdigest()[:16]
    prefix = cache / f"SDL3-{SDL_VERSION}-{key}"
    if (prefix / "lib/cmake/SDL3/SDL3Config.cmake").is_file():
        return prefix
    archive = acquire(cache, *SDL_SOURCE, offline)
    print(f"Building SDL {SDL_VERSION}", flush=True)
    with tempfile.TemporaryDirectory(prefix="sdl-", dir=cache) as tmp:
        work = Path(tmp)
        with tarfile.open(archive) as bundle:
            bundle.extractall(work / "source", filter="data")
        source, stage = work / "source" / f"SDL3-{SDL_VERSION}", work / "install"
        run([cmake, "-S", source, "-B", work / "build", "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}",
             f"-DCMAKE_C_COMPILER={cc}", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
             f"-DCMAKE_INSTALL_PREFIX={stage}", "-DCMAKE_INSTALL_LIBDIR=lib", *flags], cwd=work)
        run([cmake, "--build", work / "build", "--parallel", str(jobs)], cwd=work)
        run([cmake, "--install", work / "build"], cwd=work, stdout=subprocess.DEVNULL)
        if prefix.exists():
            shutil.rmtree(prefix)
        stage.rename(prefix)
    return prefix


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_game_input(parser)
    parser.add_argument("--build-root", type=Path, required=True)
    parser.add_argument("--dolphin-sys", type=Path, default=os.environ.get("MMXCM_DOLPHIN_SYS"),
                        help="optional local source of the pinned support files for offline setup")
    parser.add_argument("--tool-cache", type=Path, default=os.environ.get("MMXCM_TOOL_CACHE"))
    parser.add_argument("--tool-archives", type=Path, default=os.environ.get("MMXCM_TOOL_ARCHIVES"),
                        help="directory of pinned downloads for offline setup")
    parser.add_argument("--mgba-archive", type=Path, default=os.environ.get("MMXCM_MGBA_ARCHIVE"))
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 8))
    parser.add_argument("--managed", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--built", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    def progress(fraction, label):
        if args.managed:
            print(f"progress {fraction} {label}", flush=True)
    try:
        if not sys.platform.startswith("linux") or platform.machine().lower() not in {"amd64", "x86_64"}:
            raise ValueError("Use an x64 Linux PC")
        if sys.version_info < (3, 14):
            raise ValueError("Run setup with Python 3.14 or newer (the launcher supplies its own)")
        if args.jobs < 1:
            raise ValueError("--jobs must be positive")
        os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
        os.environ["PYTHONUTF8"] = "1"
        os.environ.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", str(args.jobs))
        image = args.image.resolve() if args.image else None
        previous = args.reuse_install
        progress(0.05, "Checking European disc")
        target = args.build_root / "GXRP08"
        repair = args.managed and previous is not None and previous.resolve() == target.resolve()
        release = installed_disc(previous, target, repair=repair) if previous else inspect_disc(image)
        print(f"Identified {release.game_id}, DOL SHA-256 {release.dol_sha256}", flush=True)
        region = args.build_root.resolve() / release.game_id
        region.mkdir(parents=True, exist_ok=True)
        cache_home = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
        cache = (args.tool_cache or cache_home / "command-mission-recomp").resolve()
        cmake, ninja = shutil.which("cmake"), shutil.which("ninja") or shutil.which("ninja-build")
        if not cmake or not ninja or not shutil.which("pkg-config"):
            raise ValueError("Install CMake, Ninja and pkg-config to build the game")
        with exclusive(region / "build.lock"):
            marker = region / "ready"
            stamp = region / "verified-input.json"
            identity = None
            if args.managed and image:
                stat = image.stat()
                identity = json.dumps([str(image), stat.st_size, stat.st_mtime_ns, stat.st_ino])
            same = identity is not None and stamp.is_file() and stamp.read_text(encoding="utf-8") == identity
            if args.managed and args.built and same and marker.is_file():
                progress(1, "Already built")
                return
            marker.unlink(missing_ok=True)
            progress(0.12, "Verifying and extracting game files")
            extracted = extract(image, region, release, verify_contents=True, previous=previous,
                                fresh_image=identity is not None and not same)
            progress(0.3, "Preparing the compiler and support files")
            cache.mkdir(parents=True, exist_ok=True)
            cc, cxx = compilers()
            print(f"Compiling with {cxx}", flush=True)
            with exclusive(cache / "tools.lock"):
                resources = install_support(region, previous, cache / "support", args.dolphin_sys,
                                            offline=args.tool_archives is not None)
                sdl = build_sdl(cache, cc, cmake, ninja, args.tool_archives, args.jobs)
            progress(0.48, "Recompiling game code")
            generated = generate(extracted, region, resources, release)
            native = region / "native"
            # A fresh configuration: the folder may have moved since the last build.
            for stale in (native / "CMakeCache.txt", native / "CMakeFiles"):
                if stale.is_dir():
                    shutil.rmtree(stale)
                else:
                    stale.unlink(missing_ok=True)
            config = [cmake, "-S", generated, "-B", native, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja}",
                      f"-DCMAKE_CXX_COMPILER={cxx}", f"-DCMAKE_C_COMPILER={cc}",
                      f"-DSDL3_DIR={sdl / 'lib/cmake/SDL3'}",
                      f"-DWIIKIT_EXTRA={PORT / 'tools/mmxcm.cmake'}",
                      "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG"]
            archive = args.mgba_archive or cached_mgba(previous)
            if archive:
                config.append(f"-DMMXCM_MGBA_ARCHIVE={archive.resolve()}")
            progress(0.65, "Building the Linux game")
            run(config)
            run([cmake, "--build", native, "--target", "wiiboot", "--parallel", str(args.jobs)])
            progress(0.96, "Testing the native build")
            smoke_test(region, release, "wiiboot")
            pending = region / "ready.tmp"
            pending.write_bytes(b"GXRP08\n")
            if identity is not None:
                stamp.write_text(identity, encoding="utf-8")
            pending.replace(marker)
            progress(1, "Ready to play")
            print(f"Ready to play: {native / 'wiiboot'}", flush=True)
    except (OSError, ValueError, IndexError, struct.error, subprocess.SubprocessError, tarfile.TarError) as error:
        parser.exit(1, f"Linux setup: {error}\n")


if __name__ == "__main__":
    main()
