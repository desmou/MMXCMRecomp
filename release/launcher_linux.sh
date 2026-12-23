#!/usr/bin/env bash
# Command Mission Recomp for Linux: builds Mega Man X: Command Mission from your own European
# GameCube disc and starts it. The release archive holds this file as "command-mission-recomp",
# beside the Source folder; it also runs from a source checkout as release/launcher_linux.sh.
if [ -z "${BASH_VERSION:-}" ] || [ "${BASH_VERSINFO:-0}" -lt 4 ]; then
  echo "command-mission-recomp needs bash 4 or newer" >&2; exit 1
fi
set -euo pipefail

app="Command Mission Recomp"
id=command-mission-recomp
serial=GXRP08
self="$(realpath "$0")"
dir="$(dirname "$self")"
if [ -f "$dir/Source/scripts/prepare_linux.sh" ]; then
  source_dir="$dir/Source"
elif [ -f "$dir/../scripts/prepare_linux.sh" ]; then
  source_dir="$(dirname "$dir")"
else
  echo "The launcher files are incomplete: Source/scripts/prepare_linux.sh is missing. Unpack the release archive again." >&2
  exit 1
fi

# Player data: Data beside the launcher for a portable copy, otherwise the XDG data folder. MMXCM_DATA wins over both,
# and RecompLauncher's own data folder (RECOMPLAUNCHER_DATA, its {data}; recompdata beside the launcher when it gives
# none, as for the Windows launcher) over everything.
if [ -n "${RECOMPLAUNCHER_DATA:-}" ]; then
  case "$RECOMPLAUNCHER_DATA" in /*) data="$RECOMPLAUNCHER_DATA" ;; *) echo "RecompLauncher must supply an absolute data folder." >&2; exit 1 ;; esac
elif [ "${RECOMPLAUNCHER:-}" = 1 ]; then data="$dir/recompdata"
elif [ -n "${MMXCM_DATA:-}" ]; then data="$MMXCM_DATA"
elif [ -d "$dir/Data" ]; then data="$dir/Data"
else data="${XDG_DATA_HOME:-$HOME/.local/share}/$id"
fi

usage() {
  cat << EOF
$app for Linux (experimental)

  $(basename "$0") setup <disc> [--portable] [--no-shortcut]
                       check your European Mega Man X: Command Mission disc ($serial, revision 0: .rvz, .iso, .gcm or
                       .gcz) and build the game from it
  $(basename "$0") [play] [--fullscreen|--windowed] [--language=en|fr|de] [--aspect=4:3|16:9|ultrawide] [...]
                       start the game (the default); a setting given here is kept for later starts
  $(basename "$0") rebuild     build the game again from the files the installation kept
  $(basename "$0") verify      run the game for 15 seconds without a window, as setup does at the end
  $(basename "$0") check       check that the build's tools and libraries are installed
  $(basename "$0") keys        open keys.txt (keys, mouse buttons and the gamepad)
  $(basename "$0") folders     show where the game, saves and logs are
  $(basename "$0") shortcut    add the game to the applications menu ($(basename "$0") shortcut --remove takes it away)

--portable keeps the game and saves in a Data folder beside this launcher. In play, F1 opens the settings page
(Gameplay, Controls, Display, Graphics and Interface), Esc the pause box, F11 switches fullscreen, and Ctrl+Shift+R
shows the Treasure Radar after the game has started it.
EOF
}

# The installation is named after the build's source, so a new launcher version builds the game again. The name is the
# one recomplauncher.json gives RecompLauncher in prepare.done (release/package.py writes it there), so this launcher,
# the Windows launcher and RecompLauncher look in the same folder; without that file, a digest of the source.
runtime_id() {
  local manifest name
  for manifest in "$dir/recomplauncher.json" "$source_dir/recomplauncher.json"; do
    [ -f "$manifest" ] || continue
    name="$(grep -oE '\{data\}/Installations/[0-9a-f]{16}/' "$manifest" | head -n 1 | cut -d/ -f3)"
    [ -n "$name" ] && { printf '%s\n' "$name"; return 0; }
  done
  (cd "$source_dir" && find src scripts -type f ! -path '*/__pycache__/*' -print0 \
     | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -c1-16)
}
installations="$data/Installations"
region="$installations/$(runtime_id)/$serial"
runner="native/wiiboot"

ready() { [ -f "$1/ready" ] && [ -x "$1/$runner" ] && [ -f "$1/extract/sys/main.dol" ]; }

# The newest finished installation an earlier launcher version built, whose game files a new build can reuse.
previous_installation() {
  local candidate found=
  for candidate in "$installations"/*/"$serial"; do
    [ "$candidate" != "$region" ] && [ -f "$candidate/ready" ] && [ -f "$candidate/extract/sys/main.dol" ] || continue
    if [ -z "$found" ] || [ "$candidate/ready" -nt "$found/ready" ]; then found="$candidate"; fi
  done
  [ -n "$found" ] && printf '%s\n' "$found"
}

worker() { bash "$source_dir/scripts/prepare_linux.sh" --managed --build-root "$(dirname "$region")" "$@"; }

run_setup() {
  mkdir -p "$data/logs"
  local log="$data/logs/setup.log"
  echo "Setting up $app in $(dirname "$region") (log: $log)"
  # The terminal shows the steps and the reasons; the log keeps the tools' whole output.
  if worker "$@" 2>&1 | tee "$log" | while IFS= read -r line; do
      case "$line" in
        "progress "*) line="${line#progress }"; printf '[%3d%%] %s\n' "$(awk -v f="${line%% *}" 'BEGIN { printf "%d", f * 100 }')" "${line#* }" ;;
        "Linux setup: "*|"The build needs"*|"  - "*|"  sudo "*|"    "*|"  ("*|"  clang "*|"  of "*|"Install "*|"Note: "*|"Identified "*|"Downloading "*|"Building SDL"*|"Compiling with "*|*"headless boot passed"*) printf '%s\n' "$line" ;;
      esac
    done && ready "$region"; then
    return 0
  fi
  echo "Setup did not finish. The whole output is in $log" >&2
  return 1
}

# Removes the installations earlier launcher versions built, once this version's own is ready. Saves, keys and graphics
# settings are outside them.
forget_previous() {
  local candidate
  for candidate in "$installations"/*/; do
    [ "${candidate%/}" != "$(dirname "$region")" ] || continue
    [ -d "$candidate$serial" ] && rm -rf "${candidate%/}"
  done
  return 0
}

# RecompLauncher's setup step (recomplauncher.json's prepare): it reads the worker's own progress lines, so they go to it
# unfiltered, with the whole output also in the log. Without --game it builds again from the files an installation kept.
managed_prepare() {
  local image= arg code=0 previous args=()
  for arg in "$@"; do
    case "$arg" in
      --game=*) image="${arg#--game=}" ;;
      *) echo "Linux setup: Use --prepare-content --game=PATH." >&2; return 2 ;;
    esac
  done
  if [ -z "$image" ] && ready "$region"; then echo "progress 1 Already built"; return 0; fi
  mkdir -p "$data/logs"
  if [ -n "$image" ]; then
    args=("$(realpath -m "$image")")
    ! ready "$region" || args+=(--built)
  elif [ -f "$region/extract/sys/main.dol" ]; then
    args=(--reuse-install "$region")
  elif previous="$(previous_installation)"; then
    args=(--reuse-install "$previous")
  else
    echo "Linux setup: Select your European GameCube disc (GXRP08) to build."
    return 1
  fi
  echo "progress 0.01 Preparing build tools"
  worker "${args[@]}" 2>&1 | tee "$data/logs/setup.log" || code=${PIPESTATUS[0]}
  [ "$code" = 0 ] || return "$code"
  ready "$region" || { echo "Linux setup: The build finished without a game. The whole output is in $data/logs/setup.log"; return 1; }
  forget_previous
}

# graphics.cfg, as the game and the Windows launcher read and write it (src/wiikit/runtime/graphics_settings.h), with the
# given changes as name=value (widescreen, samples, difficulty, language, …). It is written only when a value changes.
set_graphics() {
  local file="$data/graphics.cfg" input text
  mkdir -p "$data"
  # Without a file yet, the game's defaults (the reader's own when it finds none).
  input="$file"; [ -f "$input" ] || input=/dev/null
  text="$(awk -v changes="$*" '
    function flag(v) { return v == "0" || v == "1" }
    BEGIN {
      height = 0; samples = 0; rate = 0; v["widescreen"] = 0; v["vsync"] = 0; v["show_fps"] = 0
      split("anisotropy 1 supersampling 0 linear_downsample 0 frame_times 0 hdr 0 paper_white 200 peak_nits 0 " \
            "difficulty 0 fullscreen 0 language 0 sixty_hz 1 camera_speed 100 ultrawide 0 exp_rate 100 zenny_rate 100 " \
            "fme_rate 100 drop_rate 100", d, " ")
      for (i = 1; i in d; i += 2) v[d[i]] = d[i + 1]
    }
    NR == 1 { valid = $0 == "MMXCM-graphics-v1"; next }
    valid { for (i = 1; i <= NF; ++i) token[++n] = $i }
    END {
      if (valid && n >= 3 && token[1] ~ /^[0-9]+$/ && token[2] ~ /^[0-9]+$/ && token[3] ~ /^-?[0-9]+$/) {
        height = token[1]; samples = token[2]; rate = token[3]; at = 4
        if (flag(token[4]) && flag(token[5]) && flag(token[6])) {
          v["widescreen"] = token[4]; v["vsync"] = token[5]; v["show_fps"] = token[6]; at = 7
        }
        for (; at + 1 <= n; at += 2) {
          if (token[at] == "new_game_difficulty") token[at] = "difficulty"   # as older builds named it
          if (token[at] in v && token[at + 1] ~ /^-?[0-9]+$/) v[token[at]] = token[at + 1]
        }
      }
      count = split(changes, change, " ")
      for (i = 1; i <= count; ++i) {
        split(change[i], pair, "=")
        if (pair[1] == "samples") samples = pair[2]; else if (pair[1] == "height") height = pair[2]
        else if (pair[1] == "rate") rate = pair[2]; else v[pair[1]] = pair[2]
      }
      if (!v["widescreen"]) v["ultrawide"] = 0
      print "MMXCM-graphics-v1"
      print height " " samples " " rate
      if (v["widescreen"] || v["vsync"] || v["show_fps"] || v["anisotropy"] > 1 || v["supersampling"] || v["linear_downsample"] ||
          v["frame_times"] || v["hdr"] || v["paper_white"] != 200 || v["peak_nits"] || v["difficulty"] ||
          v["fullscreen"] || v["language"] || !v["sixty_hz"] || v["camera_speed"] != 100 || v["ultrawide"] || v["exp_rate"] != 100 || v["zenny_rate"] != 100 ||
          v["fme_rate"] != 100 || v["drop_rate"] != 100)
        print v["widescreen"] " " v["vsync"] " " v["show_fps"]
      if (v["anisotropy"] > 1) print "anisotropy " v["anisotropy"]
      if (v["supersampling"]) print "supersampling " v["supersampling"]
      if (v["linear_downsample"]) print "linear_downsample 1"
      if (v["frame_times"]) print "frame_times 1"
      if (v["hdr"]) print "hdr 1"
      if (v["paper_white"] != 200) print "paper_white " v["paper_white"]
      if (v["peak_nits"]) print "peak_nits " v["peak_nits"]
      if (v["difficulty"]) print "difficulty " v["difficulty"]
      if (v["fullscreen"]) print "fullscreen 1"
      if (v["language"]) print "language " v["language"]
      if (!v["sixty_hz"]) print "sixty_hz 0"
      if (v["camera_speed"] != 100) print "camera_speed " v["camera_speed"]
      if (v["widescreen"] && v["ultrawide"]) print "ultrawide 1"
      if (v["exp_rate"] != 100) print "exp_rate " v["exp_rate"]
      if (v["zenny_rate"] != 100) print "zenny_rate " v["zenny_rate"]
      if (v["fme_rate"] != 100) print "fme_rate " v["fme_rate"]
      if (v["drop_rate"] != 100) print "drop_rate " v["drop_rate"]
    }' "$input" || true)"
  [ -n "$text" ] || return 1
  if [ ! -f "$file" ] || [ "$text" != "$(cat "$file")" ]; then
    printf '%s\n' "$text" > "$file.tmp"
    mv -f "$file.tmp" "$file"
  fi
}

desktop_quote() { printf '"%s"' "$(printf '%s' "$1" | sed -e 's/\\/\\\\\\\\/g' -e 's/["`$]/\\\\&/g')"; }

shortcut() {
  local apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications" icons="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/256x256/apps"
  if [ "${1:-}" = --remove ]; then
    rm -f "$apps/$id.desktop" "$icons/$id.png"
    echo "Removed $app from the applications menu."
    return 0
  fi
  mkdir -p "$apps"
  local icon= exec
  if [ -f "$dir/icon.png" ]; then mkdir -p "$icons"; cp -f "$dir/icon.png" "$icons/$id.png"; icon="Icon=$id"; fi
  exec="$(desktop_quote "$self")"
  [ "$data" = "${XDG_DATA_HOME:-$HOME/.local/share}/$id" ] || exec="env MMXCM_DATA=$(desktop_quote "$data") $exec"
  cat > "$apps/$id.desktop.tmp" << EOF
[Desktop Entry]
Type=Application
Name=$app
Comment=Mega Man X: Command Mission, built from your own GameCube disc
Exec=$exec play
${icon}
Terminal=false
Categories=Game;RolePlaying;
StartupWMClass=wiiboot
EOF
  mv -f "$apps/$id.desktop.tmp" "$apps/$id.desktop"
  command -v update-desktop-database > /dev/null && update-desktop-database "$apps" 2> /dev/null || true
  echo "Added $app to the applications menu."
}

# The Windows launcher's and RecompLauncher's Play options (recomplauncher.json), as the Windows launcher takes them.
play() {
  if ! ready "$region"; then
    local previous
    if previous="$(previous_installation)"; then
      echo "The launcher was updated: building the game again from the files your installation kept."
      run_setup --reuse-install "$previous" || exit 1
      forget_previous
    else
      echo "The game is not set up yet. Run: $0 setup /path/to/your-disc.rvz" >&2
      exit 1
    fi
  fi
  mkdir -p "$data/Memory Cards" "$data/logs"
  local window=() window_choice=0 changes=() options=() resolution=0 scale=0 arg language
  for arg in "$@"; do
    case "$arg" in
      # Window mode and Language are kept in graphics.cfg, where the game's settings page keeps them
      --fullscreen) changes+=(fullscreen=1); window_choice=1 ;;
      --window|--windowed) changes+=(fullscreen=0); window_choice=1 ;;
      --language=en) changes+=(language=0) ;;
      --language=fr) changes+=(language=1) ;;
      --language=de) changes+=(language=2) ;;
      --difficulty=original) changes+=(difficulty=0) ;;
      --difficulty=hard) changes+=(difficulty=1) ;;
      --difficulty=nightmare) changes+=(difficulty=2) ;;
      --aspect=4:3) changes+=(widescreen=0 ultrawide=0) ;;
      --aspect=16:9) changes+=(widescreen=1 ultrawide=0) ;;
      --aspect=ultrawide) changes+=(widescreen=1 ultrawide=1) ;;
      --vsync=on|--vsync=off) changes+=(vsync=$([ "$arg" = --vsync=on ] && echo 1 || echo 0)) ;;
      --video-mode=50|--video-mode=60) changes+=(sixty_hz=$([ "$arg" = --video-mode=60 ] && echo 1 || echo 0)) ;;
      --msaa=0|--msaa=2|--msaa=4|--msaa=8) changes+=(samples="${arg#--msaa=}") ;;
      --render-scale=0|--render-scale=100|--render-scale=150|--render-scale=200)
        changes+=(supersampling="${arg#--render-scale=}"); scale=1 ;;
      --resolution=0|--resolution=480|--resolution=720|--resolution=1080|--resolution=1440|--resolution=2160)
        changes+=(height="${arg#--resolution=}"); resolution=1 ;;
      --frame-rate=original) changes+=(rate=0) ;;
      --frame-rate=display) changes+=(rate=-1) ;;
      --frame-rate=unlocked) changes+=(rate=-2) ;;
      --frame-rate=60|--frame-rate=120|--frame-rate=144) changes+=(rate="${arg#--frame-rate=}") ;;
      --anisotropy=1|--anisotropy=2|--anisotropy=4|--anisotropy=8|--anisotropy=16) changes+=(anisotropy="${arg#--anisotropy=}") ;;
      --downsampling=area|--downsampling=bilinear) changes+=(linear_downsample=$([ "$arg" = --downsampling=bilinear ] && echo 1 || echo 0)) ;;
      --show-fps=on|--show-fps=off) changes+=(show_fps=$([ "$arg" = --show-fps=on ] && echo 1 || echo 0)) ;;
      --frame-times=on|--frame-times=off) changes+=(frame_times=$([ "$arg" = --frame-times=on ] && echo 1 || echo 0)) ;;
      # HDR is Windows only; the choices are kept for a Windows copy of the same data.
      --hdr=off|--hdr=auto) changes+=(hdr=$([ "$arg" = --hdr=auto ] && echo 1 || echo 0)) ;;
      --paper-white=80|--paper-white=100|--paper-white=120|--paper-white=160|--paper-white=200|--paper-white=250|--paper-white=300|--paper-white=400)
        changes+=(paper_white="${arg#--paper-white=}") ;;
      --peak-brightness=0|--peak-brightness=400|--peak-brightness=600|--peak-brightness=800|--peak-brightness=1000|--peak-brightness=1200|--peak-brightness=1500|--peak-brightness=2000|--peak-brightness=4000)
        changes+=(peak_nits="${arg#--peak-brightness=}") ;;
      --camera-speed=100|--camera-speed=150|--camera-speed=200) changes+=(camera_speed="${arg#--camera-speed=}") ;;
      # The battle rewards (Gameplay), as percentages
      --exp-rate=100|--exp-rate=200|--exp-rate=300|--exp-rate=500|--exp-rate=1000) changes+=(exp_rate="${arg#--exp-rate=}") ;;
      --zenny-rate=100|--zenny-rate=200|--zenny-rate=300|--zenny-rate=500|--zenny-rate=1000) changes+=(zenny_rate="${arg#--zenny-rate=}") ;;
      --fme-rate=100|--fme-rate=200|--fme-rate=300|--fme-rate=500|--fme-rate=1000) changes+=(fme_rate="${arg#--fme-rate=}") ;;
      --drop-rate=100|--drop-rate=200|--drop-rate=300|--drop-rate=500|--drop-rate=1000) changes+=(drop_rate="${arg#--drop-rate=}") ;;
      # The key file's choices: the game saves them as it starts
      --button-prompts=auto|--button-prompts=keyboard|--button-prompts=playstation|--button-prompts=xbox|--button-prompts=original|--button-prompts=switch)
        options+=(--button-prompts "${arg#--button-prompts=}") ;;
      --invert-camera=on|--invert-camera=off) options+=(--invert-camera "${arg#--invert-camera=}") ;;
      --stick-dead-zone=0|--stick-dead-zone=5|--stick-dead-zone=10|--stick-dead-zone=15|--stick-dead-zone=20|--stick-dead-zone=25|--stick-dead-zone=30)
        options+=(--stick-dead-zone "${arg#--stick-dead-zone=}") ;;
      *) echo "Unsupported Play option $arg. Review your launch options (see recomplauncher.json for the choices)." >&2; exit 2 ;;
    esac
  done
  # An internal resolution turns the render scale off, as on the settings page.
  [ "$resolution" = 0 ] || [ "$scale" = 1 ] || changes+=(supersampling=0)
  [ ${#changes[@]} -eq 0 ] || set_graphics "${changes[@]}" || { echo "Could not save the settings to $data/graphics.cfg" >&2; exit 1; }
  # Big Picture opens fullscreen for this run, unless a Window mode was given
  [ "${RECOMPLAUNCHER_MODE:-}" != bigpicture ] || [ "$window_choice" = 1 ] || window=(--fullscreen)
  case "$(awk '$1 == "language" { print $2 }' "$data/graphics.cfg" 2> /dev/null)" in
    1) language=fr ;;
    2) language=de ;;
    *) language=en ;;
  esac
  # For tests: more wiiboot arguments, separated by spaces (--quit-after 30 ends the run by itself).
  local extra=()
  read -r -a extra <<< "${MMXCM_GAME_ARGS:-}"
  # Under RecompLauncher the compiled shaders stay in its data folder, as the Windows launcher keeps them.
  if [ -n "${RECOMPLAUNCHER_DATA:-}" ] || [ "${RECOMPLAUNCHER:-}" = 1 ]; then
    extra=(--shader-cache "$data/cache/shaders/$(basename "$(dirname "$region")")" "${extra[@]}")
  fi
  cd "$region"
  echo "Starting $app (log: $data/logs/play.log)"
  exec "./$runner" extract --symbols generated/symbols.tsv --fonts fonts --language "$language" \
    --card "$data/Memory Cards/GXRP08.raw" --graphics-config "$data/graphics.cfg" --keys "$data/keys.txt" \
    "${options[@]}" "${window[@]}" "${extra[@]}" > "$data/logs/play.log" 2>&1
}

command="${1:-play}"
[ $# -eq 0 ] || shift
case "$command" in
  setup)
    image= portable=0 make_shortcut=1
    for arg in "$@"; do
      case "$arg" in
        --portable) portable=1 ;;
        --no-shortcut) make_shortcut=0 ;;
        -*) echo "unknown option $arg" >&2; exit 2 ;;
        *) [ -z "$image" ] || { echo "Give one disc image." >&2; exit 2; }; image="$arg" ;;
      esac
    done
    [ -n "$image" ] || { usage >&2; exit 2; }
    [ -f "$image" ] || { echo "The disc image is not there: $image" >&2; exit 1; }
    image="$(realpath "$image")"
    if [ "$portable" = 1 ]; then
      mkdir -p "$dir/Data"
      data="$dir/Data"; installations="$data/Installations"; region="$installations/$(runtime_id)/$serial"
    fi
    run_setup "$image" || exit 1
    forget_previous
    [ "$make_shortcut" = 0 ] || shortcut
    echo "Ready. Start the game from the applications menu, or with: $self"
    ;;
  # RecompLauncher's commands (recomplauncher.json): the same as the Windows launcher's.
  --prepare-content) managed_prepare "$@" ;;
  --play) play "$@" ;;
  play|--*=*|--fullscreen|--window|--windowed)
    [ "$command" = play ] || set -- "$command" "$@"
    play "$@" ;;
  rebuild)
    if [ -f "$region/extract/sys/main.dol" ]; then target="$region"
    else target="$(previous_installation)" || { echo "There is no installation to rebuild. Run setup first." >&2; exit 1; }
    fi
    rm -f "$region/ready"
    run_setup --reuse-install "$target" || exit 1
    forget_previous ;;
  verify)
    ready "$region" || { echo "The game is not set up yet." >&2; exit 1; }
    mkdir -p "$data/logs"
    cd "$region"
    "./$runner" extract --symbols generated/symbols.tsv --fonts fonts --language en --no-video --no-audio --no-card \
      --graphics-config smoke-graphics.cfg --quit-after 15 > "$data/logs/verify.log" 2>&1 || true
    if grep -q "\[$serial\]" "$data/logs/verify.log" && grep -q 'Dolphin SDK - PAD' "$data/logs/verify.log" \
        && grep -qE 'gx: .*, [1-9][0-9]* draws .*\([1-9][0-9]* frames\)' "$data/logs/verify.log"; then
      echo "The game started and drew its first pictures."
    else
      tail -n 15 "$data/logs/verify.log"
      echo "The game did not reach its first pictures. The whole output is in $data/logs/verify.log" >&2
      exit 1
    fi ;;
  check) bash "$source_dir/scripts/prepare_linux.sh" --check-tools ;;
  keys)
    if [ ! -f "$data/keys.txt" ]; then echo "Start the game once: it writes $data/keys.txt with the default keys."; exit 0; fi
    if command -v xdg-open > /dev/null; then xdg-open "$data/keys.txt" > /dev/null 2>&1 & else echo "$data/keys.txt"; fi ;;
  folders)
    echo "Game:          $region"
    echo "Memory card:   $data/Memory Cards/GXRP08.raw"
    echo "Keys:          $data/keys.txt"
    echo "Graphics:      $data/graphics.cfg"
    echo "Logs:          $data/logs" ;;
  shortcut) shortcut "$@" ;;
  -h|--help|help) usage ;;
  *) echo "unknown command $command" >&2; usage >&2; exit 2 ;;
esac
