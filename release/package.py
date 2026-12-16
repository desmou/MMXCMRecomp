#!/usr/bin/env python3
"""Build the standalone Windows launcher and the Linux archive from reviewed source."""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
import launcher_icon
import update_tools

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = "release/public-files.sha256"
WINDOWS_TOP = "Command Mission Recomp"
WINDOWS_EXE = "Command-Mission-Recomp-Windows-x64.exe"
LINUX_DIR = "Command-Mission-Recomp"
LINUX_LAUNCHER = "command-mission-recomp"
# The Linux setup worker, which only the Linux archive carries: the installation's folder
# name (runtime_revision) does not change with it.
LINUX_SCRIPTS = ("scripts/prepare_linux.sh", "scripts/build_linux.py")
MODES = {"100644": 0o644, "100755": 0o755}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def manifest_entries(data):
    entries = {}
    allowed = {".md", ".py", ".cpp", ".h", ".cmake", ".tsv", ".txt"}
    private = {"build", "dist", "extract", "generated", "native", "captures", "private",
               "disc.py", "aes.py", "AGENTS.md", "VALIDATION.md", "PROGRESS.md", "DEVELOPMENT.md"}
    for row in data.decode("ascii").splitlines():
        match = re.fullmatch(r"([0-9a-f]{64})  ([a-zA-Z0-9._/-]+)", row)
        if not match:
            raise ValueError("Invalid line in release manifest")
        digest, name = match.groups()
        path = PurePosixPath(name)
        if (path.is_absolute() or str(path) != name or ".." in path.parts or not path.parts
                or any(p.startswith(".") and p not in {".github", ".gitignore", ".gitattributes"} for p in path.parts)
                or private.intersection(path.parts) or name in entries or name == MANIFEST
                or (path.suffix not in allowed and path.name not in {"LICENSE", ".gitignore", ".gitattributes"}
                    and name not in {"recomplauncher.json", ".github/workflows/community.yml",
                                     "scripts/prepare_windows.ps1", "scripts/texture_packs.ps1", "release/install_windows.ps1", "tests/windows_install.ps1",
                                     "scripts/prepare_linux.sh", "release/launcher_linux.sh",
                                     "src/tools/windows.rc",
                                     "src/tools/windows.manifest"})):
            raise ValueError(f"Disallowed release path: {name}")
        entries[name] = digest
    if not entries:
        raise ValueError("Empty release manifest")
    return entries


def approved_source(root):
    # A maintainer checkout exports immutable Git blobs. A source ZIP can
    # rebuild itself using the same list of reviewed paths and digests.
    if (root / ".git").exists():
        def git(*args):
            return subprocess.check_output(["git", "-C", root, *args])
        rev = git("rev-parse", "--verify", "HEAD^{commit}").decode().strip()
        tree = {}
        for record in git("ls-tree", "-rz", "--full-tree", rev).split(b"\0"):
            if record:
                meta, raw_name = record.split(b"\t", 1)
                mode, kind, oid = meta.decode().split()
                tree[os.fsdecode(raw_name)] = (mode, kind, oid)

        def read(name):
            if name not in tree:
                raise ValueError(f"Missing committed release file: {name}")
            mode, kind, oid = tree[name]
            if mode not in MODES or kind != "blob":
                raise ValueError(f"Expected a regular committed file: {name}")
            return git("cat-file", "blob", oid)
    else:
        def read(name):
            path = root / name
            if path.resolve() != path or not path.is_file():
                raise ValueError(f"Expected a regular source file: {name}")
            return path.read_bytes()

    listing = read(MANIFEST)
    source = {}
    for name, expected in manifest_entries(listing).items():
        data = read(name)
        if sha(data) != expected:
            raise ValueError(f"Review the contents and update the release digest for {name}")
        data.decode("utf-8")
        if b"\x00" in data:
            raise ValueError(f"Binary data in public source: {name}")
        source[name] = data
    source[MANIFEST] = listing
    return source


def runtime_input(name):
    return name.startswith("src/") or name in {
        "scripts/prepare_windows.ps1", "scripts/texture_packs.ps1",
        "scripts/disc_build.py", "scripts/build_windows.py",
    }


def runtime_revision(source):
    digest = hashlib.sha256()
    for name in sorted(n for n in source if runtime_input(n)):
        digest.update(name.encode() + b"\0" + hashlib.sha256(source[name]).digest())
    return digest.hexdigest()


def player_documents(version):
    return {"README.md", "THIRD_PARTY.md", "LICENSE", f"release/notes-{version}.md"}


def check_windows_launcher(binary):
    if binary[:2] != b"MZ" or len(binary) < 64:
        raise ValueError("Expected a Windows executable")
    pe = struct.unpack_from("<I", binary, 60)[0]
    if (len(binary) < pe + 94 or binary[pe:pe+4] != b"PE\0\0"
            or struct.unpack_from("<H", binary, pe + 4)[0] != 0x8664
            or struct.unpack_from("<H", binary, pe + 24)[0] != 0x20b
            or struct.unpack_from("<H", binary, pe + 92)[0] != 2):
        raise ValueError("Expected a 64-bit x86 Windows GUI launcher")


def windows_resources(binary, resource_type=10):
    """Read a numbered resource type directly from the x64 PE (10 selects RCDATA)."""
    check_windows_launcher(binary)
    pe = struct.unpack_from("<I", binary, 60)[0]
    sections = struct.unpack_from("<H", binary, pe + 6)[0]
    optional_size = struct.unpack_from("<H", binary, pe + 20)[0]
    table_rva, table_size = struct.unpack_from("<II", binary, pe + 24 + 128)
    def file_offset(rva, size):
        for i in range(sections):
            header = pe + 24 + optional_size + 40 * i
            address, raw_size, offset = struct.unpack_from("<III", binary, header + 12)
            delta = rva - address
            if 0 <= delta <= raw_size - size and offset + delta + size <= len(binary):
                return offset + delta
        raise ValueError("Invalid PE resource address")
    base = file_offset(table_rva, table_size)
    def children(offset):
        if not 0 <= offset <= table_size - 16:
            raise ValueError("Invalid PE resource directory")
        named, ids = struct.unpack_from("<HH", binary, base + offset + 12)
        first = offset + 16
        if first + 8 * (named + ids) > table_size:
            raise ValueError("Invalid PE resource count")
        return dict(struct.iter_unpack("<II", binary[base + first:base + first + 8 * (named + ids)]))
    subtree = 1 << 31
    root = children(0).get(resource_type, 0)
    if not root & subtree:
        raise ValueError("Missing launcher resource directory")
    result = {}
    for key, entry in children(root ^ subtree).items():
        if not entry & subtree:
            raise ValueError("Invalid launcher resource")
        leaves = list(children(entry ^ subtree).values())
        if len(leaves) != 1 or leaves[0] > table_size - 16:
            raise ValueError("Invalid launcher resource variant")
        rva, size = struct.unpack_from("<II", binary, base + leaves[0])
        start = file_offset(rva, size)
        result[key] = binary[start:start + size]
    return result


def launcher_art(directory):
    if directory is None:
        return launcher_icon.windows_icon(), {}
    try:
        from PIL import Image
    except ImportError as exc:
        raise ValueError("--launcher-art requires Pillow 12.0.0 on the packaging machine") from exc

    def read(name, fmt):
        data = (directory / name).read_bytes()
        with Image.open(io.BytesIO(data)) as image:
            if image.format != fmt or image.width * image.height > 16_777_216 or getattr(image, "is_animated", False):
                raise ValueError(f"Expected a single {fmt} image of at most 16 megapixels for {name}")
            image.load()
            return data, image.copy()

    _, portrait = read("icon.png", "PNG")
    backdrop_data, backdrop = read("backdrop.jpg", "JPEG")
    logo_data, logo = read("title-logo.png", "PNG")
    if portrait.width != portrait.height or portrait.width < 256:
        raise ValueError("icon.png must be square and at least 256 pixels wide")
    if backdrop.width * 9 != backdrop.height * 16:
        raise ValueError("backdrop.jpg must have a 16:9 aspect ratio")
    if logo.convert("RGBA").getchannel("A").getextrema() != (0, 255):
        raise ValueError("title-logo.png must have both transparent and opaque pixels")
    portrait = portrait.convert("RGBA")
    icon = launcher_icon.windows_icon(
        lambda size: portrait.resize((size, size), Image.Resampling.LANCZOS).tobytes())
    return icon, {204: ("backdrop.jpg", backdrop_data), 205: ("title-logo.png", logo_data)}


def windows_launcher(source, work, compiler, cache, build, version, feed, key, artwork=None):
    cc = compiler or shutil.which("x86_64-w64-mingw32-clang++")
    if not cc:
        raise ValueError("Supply --windows-cxx with the x64 LLVM-MinGW compiler")
    filename = "Command Mission Recomp.exe"
    (work / "LauncherWin.cpp").write_bytes(source["release/LauncherWin.cpp"])
    for header in ("graphics_settings.h", "gl_msaa.h"):
        (work / header).write_bytes(source["src/wiikit/runtime/" + header])
    for name in ("LauncherView.cpp", "LauncherView.h", "WindowsUpdates.cpp", "WindowsUpdates.h", "WindowsBundle.cpp", "WindowsBundle.h"):
        (work / name).write_bytes(source["release/" + name])
    vendor = update_tools.windows_files(cache, work)
    docs = player_documents(version)
    payload = {"Source/" + n: data for n, data in source.items()
               if runtime_input(n) or n in docs}
    payload.update({"Notices/" + Path(n).name: data for n, data in source.items()
                    if n.startswith("release/notices/")})
    payload.update(vendor)
    support = work / "support.zip"
    write_archive(support, WINDOWS_TOP, payload)
    support_hash = sha(support.read_bytes())
    (work / "location.ps1").write_bytes(source["release/install_windows.ps1"])
    channel = dict(build=build, version=version, feed=feed, public_key=key)
    (work / "update.json").write_bytes(json.dumps(channel, sort_keys=True).encode("ascii"))
    (icon_file, icon_images), images = artwork if artwork is not None else launcher_art(None)
    (work / "launcher.ico").write_bytes(icon_file)
    for name, data in images.values():
        (work / name).write_bytes(data)
    (work / "bundle.rc").write_text('1 ICON "launcher.ico"\n201 RCDATA "support.zip"\n'
                                    '202 RCDATA "location.ps1"\n203 RCDATA "update.json"\n' +
                                    ''.join(f'{rid} RCDATA "{name}"\n' for rid, (name, _) in images.items()),
                                    encoding="ascii")
    cc = Path(cc)
    windres = cc.with_name(cc.name.replace("clang++", "windres"))
    if windres == cc or not windres.is_file():
        raise ValueError("Use the LLVM-MinGW clang++ compiler with its matching windres resource compiler")
    subprocess.run([windres, "-i", "bundle.rc", "-o", "bundle.o"], cwd=work, check=True)
    (work / "channel.h").write_text(
        f'#define MMXCM_FEED {json.dumps(feed)}\n#define MMXCM_KEY {json.dumps(key)}\n'
        f'#define MMXCM_SUPPORT_SHA L"{support_hash}"\n'
        f'#define MMXCM_VERSION_W L"{version}"\n#define MMXCM_BUILD_NUMBER {build}\n#define MMXCM_BUILD_W L"{build}"\n',
        encoding="ascii")
    revision = runtime_revision(source)[:16]
    subprocess.run([cc, "-std=c++20", "-Os", "-static", "-s", "-municode", "-mwindows",
                    "-Wl,--no-insert-timestamp", "-Wl,--build-id=none", f'-DMMXCM_RUNTIME_ID=L"{revision}"',
                    "-I.", "LauncherWin.cpp", "LauncherView.cpp", "WindowsUpdates.cpp", "WindowsBundle.cpp", "bundle.o",
                    "-Wl,--delayload=WinSparkle.dll", "WinSparkle.lib", "-ldelayimp", "-o", filename,
                    "-lcomdlg32", "-lshell32", "-lgdi32", "-lgdiplus", "-lcomctl32", "-ldwmapi", "-luxtheme",
                    "-lopengl32", "-luser32", "-ladvapi32", "-lole32", "-lshlwapi"],
                   cwd=work, check=True)
    binary = (work / filename).read_bytes()
    if sorted(windows_resources(binary, 3).values()) != sorted(icon_images.values()):
        raise ValueError("Linked Windows icon differs from the supplied artwork")
    if windows_resources(binary) != {201: support.read_bytes(), 202: source["release/install_windows.ps1"],
                                     203: (work / "update.json").read_bytes(),
                                     **{rid: data for rid, (_, data) in images.items()}}:
        raise ValueError("Linked Windows resources differ from the reviewed inputs")
    return binary


def write_archive(target, prefix, files):
    expected = {(prefix + "/" if prefix else "") + name: data for name, data in files.items()}
    with zipfile.ZipFile(target, "x") as archive:
        for name, data in sorted(expected.items()):
            item = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
            item.create_system = 3
            item.external_attr = (stat.S_IFREG | 0o644) << 16
            item.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(item, data)
    with zipfile.ZipFile(target) as archive:
        if sorted(archive.namelist()) != sorted(expected):
            raise ValueError("Archive contents differ from the approved file list")
        for name, data in expected.items():
            if archive.read(name) != data:
                raise ValueError(f"Archive verification failed: {name}")


def linux_files(source, version):
    """The Linux archive's files below its top folder, with their modes: the launcher, its icon for the
    applications menu, recomplauncher.json for RecompLauncher (as in the Windows ZIP), and under Source the
    build's source, the Linux worker and the player's documents."""
    files = {LINUX_LAUNCHER: (source["release/launcher_linux.sh"], 0o755),
             "icon.png": (launcher_icon.png(256), 0o644),
             "recomplauncher.json": (source["recomplauncher.json"], 0o644)}
    docs = player_documents(version)
    for name, data in source.items():
        if runtime_input(name) or name in docs or name in LINUX_SCRIPTS:
            files["Source/" + name] = (data, 0o755 if name.endswith(".sh") else 0o644)
    return files


def package_names(display):
    return {"windows-x64": f"Command-Mission-Recomp-v{display}-Windows-x64.zip",
            "linux-x64": f"Command-Mission-Recomp-v{display}-Linux-x64.tar.gz"}


def write_tarball(target, prefix, files):
    """A gzip tar of `files` (name -> (data, mode)) below `prefix`, the same bytes for the same files."""
    with open(target, "xb") as raw:
        with (gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as packed,
              tarfile.open(fileobj=packed, mode="w", format=tarfile.PAX_FORMAT) as archive):
            folders = sorted({prefix} | {prefix + "/" + str(parent) for name in files
                                         for parent in PurePosixPath(name).parents if str(parent) != "."})
            for folder in folders:
                item = tarfile.TarInfo(folder)
                item.type, item.mode, item.mtime = tarfile.DIRTYPE, 0o755, 946684800
                archive.addfile(item)
            for name, (data, mode) in sorted(files.items()):
                item = tarfile.TarInfo(prefix + "/" + name)
                item.size, item.mode, item.mtime = len(data), mode, 946684800
                archive.addfile(item, io.BytesIO(data))
    with tarfile.open(target) as archive:
        members = {m.name: m for m in archive.getmembers() if m.isfile()}
        if sorted(members) != sorted(prefix + "/" + name for name in files):
            raise ValueError("Archive contents differ from the approved file list")
        for name, (data, mode) in files.items():
            member = members[prefix + "/" + name]
            if archive.extractfile(member).read() != data or member.mode != mode:
                raise ValueError(f"Archive verification failed: {name}")


def release_version(source):
    version = source["release/version.txt"].decode().strip()
    match = re.fullmatch(r"([1-9][0-9]{0,8}) ([0-9]+\.[0-9]+\.[0-9]+)", version)
    if not match:
        raise ValueError("Expected an increasing build number and a three-part display version.")
    return int(match[1]), match[2]


def fetch_windows_tools(cache, work):
    llvm = "llvm-mingw-20261117-ucrt-x86_64"
    compiler = (f"https://github.com/mstorsjo/llvm-mingw/releases/download/20261117/{llvm}.zip",
                "4d002e330a0f703625aa5ccbc37e96f8f824413e163bfc7336774aabd2c3a412")
    update_tools.sdk(cache, update_tools.WIN_SDK, download=True)
    with zipfile.ZipFile(update_tools.sdk(cache, compiler, download=True)) as archive:
        archive.extractall(work)
    return work / llvm / "bin/x86_64-w64-mingw32-clang++.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", choices=("windows",), default="windows", help=argparse.SUPPRESS)
    parser.add_argument("--windows-cxx", type=Path, help="x64 LLVM-MinGW C++ compiler for the Windows launcher")
    parser.add_argument("--fetch-windows-tools", action="store_true",
                        help="obtain the pinned Windows-hosted LLVM-MinGW and WinSparkle before packaging")
    parser.add_argument("--update-tools", type=Path, default=update_tools.cache_dir())
    parser.add_argument("--launcher-art", type=Path,
                        help="embed icon.png, backdrop.jpg and title-logo.png from this directory")
    parser.add_argument("--feed-url", help="override the GitHub Releases feed for a separate test channel")
    parser.add_argument("--public-key", default="", help="base64 Ed25519 public update key")
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    parser.add_argument("--check", action="store_true", help="verify reviewed source without building")
    parser.add_argument("--linux-only", action="store_true",
                        help="write only the Linux archive, which needs no compiler on the packaging machine")
    args = parser.parse_args()
    source = approved_source(ROOT)
    if (Path(__file__).read_bytes() != source["release/package.py"] or
            Path(launcher_icon.__file__).read_bytes() != source["release/launcher_icon.py"] or
            Path(update_tools.__file__).read_bytes() != source["release/update_tools.py"]):
        raise ValueError("Run the committed and reviewed packaging script")
    version = sha(source[MANIFEST])[:16]
    build, display = release_version(source)
    args.feed_url = update_tools.channel(args.feed_url, args.public_key)
    profile = json.loads(source["recomplauncher.json"])
    region = "{data}/Installations/" + runtime_revision(source)[:16] + "/GXRP08/"
    # RecompLauncher runs the first program made for the player's system: the EXE on Windows, the
    # script on Linux. Its one list of finished files names only what both launchers leave.
    programs = [WINDOWS_EXE, LINUX_LAUNCHER]
    if (profile["start"]["program"] != programs or profile["prepare"]["program"] != programs
            or region + "ready" not in profile["prepare"]["done"]
            or any(not path.startswith(region) or path.endswith((".exe", ".dll")) for path in profile["prepare"]["done"])):
        raise ValueError("Update the RecompLauncher program or preparation paths for this runtime.")
    artwork = launcher_art(args.launcher_art) if args.launcher_art else None
    if artwork:
        (ico, _), images = artwork
        version += "-art-" + sha(ico + b"".join(data for _, data in images.values()))[:12]
    if args.check:
        print(f"Verified {len(source)} public source files ({version})")
        return
    if args.fetch_windows_tools and (os.name != "nt" or args.windows_cxx):
        parser.error("--fetch-windows-tools takes the place of --windows-cxx on Windows")
    if args.linux_only and (args.fetch_windows_tools or args.windows_cxx or args.launcher_art):
        parser.error("--linux-only builds no Windows launcher")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    destination = out / version
    if destination.exists():
        raise ValueError(f"Output already exists: {destination}. Choose another --output for a rebuild.")
    with tempfile.TemporaryDirectory(prefix=".pack-", dir=out) as tmp:
        work = Path(tmp)
        if args.fetch_windows_tools:
            args.windows_cxx = fetch_windows_tools(args.update_tools, work / "toolchain")
        result = work / "artifacts"
        result.mkdir()
        written = []
        if not args.linux_only:
            # LLVM-MinGW selects the target from the invoked symlink name.
            compiler = args.windows_cxx.absolute() if args.windows_cxx else None
            binary = windows_launcher(source, work, compiler, args.update_tools, build, display, args.feed_url,
                                      args.public_key, artwork)
            (result / WINDOWS_EXE).write_bytes(binary)
            catalog_zip = package_names(display)["windows-x64"]
            write_archive(result / catalog_zip, "", {WINDOWS_EXE: binary, "recomplauncher.json": source["recomplauncher.json"]})
            written += [WINDOWS_EXE, catalog_zip]
        linux_tar = package_names(display)["linux-x64"]
        write_tarball(result / linux_tar, LINUX_DIR, linux_files(source, display))
        written.append(linux_tar)
        (result / "SHA256SUMS").write_bytes(
            "".join(f"{sha((result / name).read_bytes())}  {name}\n" for name in written).encode("ascii"))
        result.rename(destination)
    print(destination)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"package: {exc}")
