#!/usr/bin/env bash
# Setup worker of the Linux launcher. It checks the build's tools and libraries, fetches
# the private Python 3.14 the disc tools need (a python-build-standalone release, checked
# against its SHA-256 and kept in the tool cache), and runs build_linux.py with it. The
# Windows worker, prepare_windows.ps1, does the same with python.org's embeddable Python;
# Linux builds with the compiler, CMake and Ninja the system's packages install.
#
#   prepare_linux.sh <build_linux.py's arguments>   ("prepare_linux.sh --help" lists them)
#   prepare_linux.sh --check-tools                  only check the tools and libraries
#
# MMXCM_TOOL_CACHE moves the tool cache (~/.cache/command-mission-recomp). MMXCM_TOOL_ARCHIVES
# names a folder of the pinned downloads, for a PC without internet.
if [ -z "${BASH_VERSION:-}" ] || [ "${BASH_VERSINFO:-0}" -lt 4 ]; then
  echo "Linux setup: this script needs bash 4 or newer" >&2; exit 1
fi
set -euo pipefail

python_version=3.14.8
python_name="cpython-3.14.8+20261020-x86_64-unknown-linux-gnu-install_only.tar.gz"
python_url="https://github.com/astral-sh/python-build-standalone/releases/download/20261020/cpython-3.14.8%2B20261020-x86_64-unknown-linux-gnu-install_only.tar.gz"
python_sha256=1a7081142f62b54d55b7f307e85b86bf7e5a2e4dca8d6424cc5dd928d9cdc34f

here="$(cd "$(dirname "$0")" && pwd)"
cache="${MMXCM_TOOL_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/command-mission-recomp}"

say() { printf '%s\n' "$*"; }
fail() { say "Linux setup: $*"; exit 1; }

# The commands that install what is missing, for the package manager this system has.
install_hint() {
  if command -v apt-get > /dev/null; then
    say "  sudo apt install clang cmake ninja-build pkg-config curl libfreetype-dev libfontconfig-dev \\"
    say "    libx11-dev libxext-dev libxcursor-dev libxi-dev libxfixes-dev libxrandr-dev libxss-dev \\"
    say "    libwayland-dev libxkbcommon-dev libdecor-0-dev libpulse-dev libasound2-dev libudev-dev libdbus-1-dev"
    say "  (Ubuntu 22.04 and Debian 12 ship an older clang: add clang-18 from apt.llvm.org, or use GCC 13)"
  elif command -v dnf > /dev/null; then
    say "  sudo dnf install clang cmake ninja-build pkgconf curl freetype-devel fontconfig-devel \\"
    say "    libX11-devel libXext-devel libXcursor-devel libXi-devel libXfixes-devel libXrandr-devel libXScrnSaver-devel \\"
    say "    wayland-devel libxkbcommon-devel libdecor-devel pulseaudio-libs-devel alsa-lib-devel systemd-devel dbus-devel"
  elif command -v pacman > /dev/null; then
    say "  sudo pacman -S --needed clang cmake ninja pkgconf curl freetype2 fontconfig \\"
    say "    libx11 libxext libxcursor libxi libxfixes libxrandr libxss wayland libxkbcommon libdecor libpulse alsa-lib systemd-libs dbus"
  elif command -v zypper > /dev/null; then
    say "  sudo zypper install clang cmake ninja pkg-config curl freetype2-devel fontconfig-devel \\"
    say "    libX11-devel libXext-devel libXcursor-devel libXi-devel libXfixes-devel libXrandr-devel libXss-devel \\"
    say "    wayland-devel libxkbcommon-devel libdecor-devel libpulse-devel alsa-devel systemd-devel dbus-1-devel"
  else
    say "  clang 18 or newer (or GCC 13), CMake 3.20 or newer, Ninja, pkg-config, curl, and the development files"
    say "  of FreeType, Fontconfig, X11 or Wayland, and PipeWire, PulseAudio or ALSA"
  fi
}

# The major version a compiler reports, or nothing.
major_version() { "$1" --version 2> /dev/null | head -n 1 | grep -oE '[0-9]+\.[0-9]+(\.[0-9]+)?' | head -n 1 | cut -d. -f1; }

check_tools() {
  local missing=()
  [ "$(uname -s)" = Linux ] || fail "This setup is for Linux. On Windows use the Windows launcher."
  case "$(uname -m)" in x86_64|amd64) ;; *) fail "The build needs an x64 (Intel or AMD) PC; this one is $(uname -m)." ;; esac
  if command -v cmake > /dev/null; then
    local cmake_version
    cmake_version="$(cmake --version | head -n 1 | grep -oE '[0-9]+\.[0-9]+' | head -n 1)"
    [ "$(printf '%s\n3.20\n' "$cmake_version" | sort -V | head -n 1)" = 3.20 ] || missing+=("CMake 3.20 or newer (this one is $cmake_version)")
  else
    missing+=("CMake (cmake)")
  fi
  command -v ninja > /dev/null || command -v ninja-build > /dev/null || missing+=("Ninja (ninja)")
  # clang++ or clang++-NN 18 or newer, else g++ 13 or newer; CXX chooses one itself.
  if [ -z "${CXX:-}" ]; then
    local compiler best=0 version
    for compiler in $(compgen -c clang++ | grep -xE 'clang\+\+(-[0-9]+)?' | sort -u); do
      version="$(major_version "$compiler")"
      [ -n "$version" ] && [ "$version" -gt "$best" ] && best="$version"
    done
    if [ "$best" -lt 18 ]; then
      version="$(command -v g++ > /dev/null && major_version g++ || true)"
      [ -n "$version" ] && [ "$version" -ge 13 ] || missing+=("clang 18 or newer, or GCC 13 or newer (clang++)")
    fi
  fi
  command -v curl > /dev/null || missing+=("curl")
  if command -v pkg-config > /dev/null; then
    pkg-config --exists freetype2 || missing+=("the FreeType development files")
    pkg-config --exists fontconfig || missing+=("the Fontconfig development files")
    pkg-config --exists x11 || pkg-config --exists wayland-client wayland-egl wayland-cursor xkbcommon \
      || missing+=("the X11 or Wayland development files")
    pkg-config --exists libpipewire-0.3 || pkg-config --exists libpulse || pkg-config --exists alsa \
      || missing+=("the PipeWire, PulseAudio or ALSA development files")
  else
    missing+=("pkg-config")
  fi
  if [ ${#missing[@]} -gt 0 ]; then
    say "The build needs these, which are not installed:"
    local item
    for item in "${missing[@]}"; do say "  - $item"; done
    say "Install them with your package manager, for example:"
    install_hint
    fail "Install the missing tools, then run setup again."
  fi
  local libraries
  libraries="$(ldconfig -p 2> /dev/null || true)"
  if [[ "$libraries" != *libGL.so.1* && "$libraries" != *libOpenGL.so.0* ]] \
      && ! ls /usr/lib*/libGL.so.1 /usr/lib/*/libGL.so.1 > /dev/null 2>&1; then
    say "Note: no OpenGL library (libGL.so.1) was found. The game draws with OpenGL 4.1: install your graphics driver's OpenGL support."
  fi
}

sha_ok() { [ -f "$1" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$2" ]; }

# The private Python, unpacked once into the tool cache.
private_python() {
  local home="$cache/python-$python_version" archive="$cache/downloads/$python_name" stage
  python="$home/bin/python3"
  if [ -x "$python" ] && "$python" -c 'import compression.zstd' 2> /dev/null; then return 0; fi
  mkdir -p "$cache/downloads"
  if ! sha_ok "$archive" "$python_sha256"; then
    rm -f "$archive.part"
    if [ -n "${MMXCM_TOOL_ARCHIVES:-}" ]; then
      cp "$MMXCM_TOOL_ARCHIVES/$python_name" "$archive.part" || fail "$python_name is not in $MMXCM_TOOL_ARCHIVES."
    else
      say "Downloading the private Python $python_version runtime (python-build-standalone)"
      curl -fL --retry 3 --silent --show-error -o "$archive.part" "$python_url" \
        || fail "Could not download Python $python_version. Check the internet connection and retry setup."
    fi
    sha_ok "$archive.part" "$python_sha256" || { rm -f "$archive.part"; fail "SHA-256 mismatch for $python_name. Retry setup to download it again."; }
    mv -f "$archive.part" "$archive"
  fi
  stage="$(mktemp -d "$cache/python-XXXXXX")"
  tar -xzf "$archive" -C "$stage" || { rm -rf "$stage"; fail "Could not unpack $python_name."; }
  [ -x "$stage/python/bin/python3" ] || { rm -rf "$stage"; fail "$python_name has no python/bin/python3."; }
  rm -rf "$home"
  mv "$stage/python" "$home"
  rm -rf "$stage"
}

if [ "${1:-}" = --check-tools ]; then check_tools; say "The build's tools are installed."; exit 0; fi
check_tools
mkdir -p "$cache"
exec 9> "$cache/python.lock"
command -v flock > /dev/null && flock 9
private_python
exec 9>&-
exec "$python" -X utf8 -B -u "$here/build_linux.py" "$@"
