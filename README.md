# Command Mission Recomp

[![GitHub stars](https://img.shields.io/github/stars/desmou/MMXCMRecomp?style=flat)](https://github.com/desmou/MMXCMRecomp)
[![Windows preview 0.1.8](https://img.shields.io/badge/Windows_preview-v0.1.8-blue)](https://github.com/desmou/MMXCMRecomp/releases/tag/v0.1.8)
[![GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue)](LICENSE)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

**Mega Man X: Command Mission** for GameCube runs natively on PC using a copy you build from your own disc. Windows x64 is the supported platform for this preview; an experimental [Linux version](#linux) builds the game with your distribution’s own compiler. [Download the Windows launcher](https://github.com/desmou/MMXCMRecomp/releases/download/v0.1.8/Command-Mission-Recomp-Windows-x64.exe) · [Linux archive](https://github.com/desmou/MMXCMRecomp/releases/download/v0.1.8/Command-Mission-Recomp-v0.1.8-Linux-x64.tar.gz) · [0.1.8 release notes](release/notes-0.1.8.md)

> **European GameCube disc required.** Use revision zero, disc ID `GXRP08`, in RVZ, ISO, raw GCM or GCZ format. The disc includes English, French and German. The launcher opens RVZ directly.

## What you need

An Intel or AMD x64 Windows PC with an OpenGL 4.1 driver, a writable install folder and about 5 GB free beyond your disc image. First setup needs internet. The launcher supplies its own Python and build tools.

## Set it up

### 1. Install the game

1. Open **Command-Mission-Recomp-Windows-x64.exe** and click **Choose RVZ…** when you’re ready to select your disc image.
2. Choose **Standard** for a Start menu shortcut and account-based saves, or **Portable** to keep the game and saves together. Select a writable folder and click **Install**.
3. Let the launcher verify the disc and build the game. **Build & updates → Open Log** shows progress.

**Using RecompLauncher.** Extract the Windows x64 ZIP to a library folder, keeping the EXE and `recomplauncher.json` together. In RecompLauncher, enable **Settings → Developers → Developer tools**, then choose **Add a build** and select that folder. In Easy Setup, choose your European disc and start the build. Play opens the game directly, including offline after setup. The game page offers language and display options. Leave a display option on **In-game setting** to use your saved preference.

Managed saves, bindings and graphics preferences live under `recompdata` in that library folder. For a catalog install, RecompLauncher manages updates and can back up the memory card and preferences. For a local **Add a build** entry, copy `recompdata/Memory Cards/GXRP08.raw`, `recompdata/keys.txt` and `recompdata/graphics.cfg` to back them up. The original ISO/GCM has 1,459,978,240 bytes and CRC32 `d2c90d02`. Compressed images can differ in size and checksum; setup also verifies the executable and extracted files.

### 2. Add texture packs (optional)

Open **Game settings → Texture packs…** and select a pack ZIP or its `pack.ini`. Enable the pack and place it above any pack it should override. Changes take effect the next time you launch the game. Disable all packs to restore the artwork from your disc. [Creating a texture pack](#creating-a-texture-pack)

### 3. Check the installation

The Home button changes to **Play** when the game is ready. After playing and saving, a Portable installation contains these files.

```text
Command Mission Recomp.exe
Data/
  Installations/           Built game
  Memory Cards/GXRP08.raw  Terminal saves
  keys.txt                 Control bindings
  graphics.cfg             Graphics preferences
```

### 4. Play

Choose your language and press **Play**. The installed game can run offline. Save at a terminal and load the card from the title screen. After the game sends the Treasure Radar, **Ctrl+Shift+R** reopens the handheld display.

### If something goes wrong

- If the disc is rejected, check its ID and revision and select your image again.
- If the build stops, open **Build & updates → Open Log**. In an installed copy, **Update Game** retries the build. If first setup never finished, use **Choose RVZ…** and select the same folder.
- If setup says a folder’s path is too long, or that it could not find part of a path, move the game folder nearer the drive root, such as `C:\Games`, and set it up again.
- If a save is missing, check the installation mode and memory-card location below.
- If 3D scenes run at about 30 frames per second, the graphics card is falling behind. Press **F1** and choose a lower resolution or antialiasing level.
- If a scene misbehaves, the disc’s original 50 Hz mode may get you past it. Close the game and open `graphics.cfg` with Notepad. It is in your [player data folder](#saves-and-removal), or in `recompdata` for RecompLauncher. Add the line `sixty_hz 0` at the end and save. If the file is missing, apply a change in **Options → Graphics…** first. Delete the line to return to 60 Hz, and please report the scene.

### Linux

The Linux version is experimental. It has no window of its own: you set it up and start it from a terminal or the applications menu. It needs an Intel or AMD x64 PC with an OpenGL 4.1 driver, about 5 GB free beyond your disc image, internet for the first setup, and these packages:

| Distribution | Install command |
| --- | --- |
| Ubuntu 24.04, Debian 13 | `sudo apt install clang cmake ninja-build pkg-config curl libfreetype-dev libfontconfig-dev libx11-dev libxext-dev libxcursor-dev libxi-dev libxfixes-dev libxrandr-dev libxss-dev libwayland-dev libxkbcommon-dev libdecor-0-dev libpulse-dev libasound2-dev libudev-dev libdbus-1-dev` |
| Fedora | `sudo dnf install clang cmake ninja-build pkgconf curl freetype-devel fontconfig-devel libX11-devel libXext-devel libXcursor-devel libXi-devel libXfixes-devel libXrandr-devel libXScrnSaver-devel wayland-devel libxkbcommon-devel libdecor-devel pulseaudio-libs-devel alsa-lib-devel systemd-devel dbus-devel` |
| Arch | `sudo pacman -S --needed clang cmake ninja pkgconf curl freetype2 fontconfig libx11 libxext libxcursor libxi libxfixes libxrandr libxss wayland libxkbcommon libdecor libpulse alsa-lib systemd-libs dbus` |

The compiler must be clang 18 or newer, or GCC 13 or newer; Ubuntu 22.04 and Debian 12 need clang-18 from apt.llvm.org. Setup downloads its own Python 3.14 and the SDL3 source, checks both against pinned SHA-256 values and keeps them in `~/.cache/command-mission-recomp`. SDL3 then uses the X11 or Wayland, audio and controller support whose packages are installed. Unpack **Command-Mission-Recomp-vX.Y.Z-Linux-x64.tar.gz** and run, in the unpacked folder:

```sh
./command-mission-recomp setup ~/Games/Mega-Man-X-Command-Mission-Europe.rvz
./command-mission-recomp
```

Setup checks the disc as on Windows, lists any missing package with the command that installs it, builds the game, runs it for 15 seconds without a window to check it, and adds **Command Mission Recomp** to the applications menu. `--portable` keeps the game and saves in a `Data` folder beside the launcher instead of `~/.local/share/command-mission-recomp`. `./command-mission-recomp help` lists the other commands. Play takes the same display options as RecompLauncher, such as `--fullscreen`, `--language=fr` or `--aspect=16:9`. After an update, Play builds the game again from the files the previous installation kept, without asking for the disc.

On Linux, HDR output, the bindings editor and the texture pack manager are not available yet. Edit `keys.txt` to change the controls (`./command-mission-recomp keys` opens it). The Treasure Radar opens in a window of its own; with it focused, **A**, **B**, **L** and **R** on the keyboard press its buttons.

### Updating

From version 0.1.4 the standalone launcher updates itself. It checks once a day, or when you click **Build & updates → Check for Updates…**, shows the release notes, and downloads and installs the new launcher after verifying it against the project’s update key. Then click **Update Game**. Your verified disc files, saves, bindings and graphics preferences are kept. Clear **Check automatically** to turn the daily check off.

From 0.1.3 or older, update by hand once: close the game and old launcher, open the new EXE, click **Use existing installation…** and select the folder containing the installed launcher. Under RecompLauncher or Quiver, that launcher brings the updates.

## Saves and removal

| Mode | Player data folder |
| --- | --- |
| Standard | `%APPDATA%\Mega Man X Command Mission\` |
| Portable | `Data\` inside the chosen installation folder |
| Linux | `~/.local/share/command-mission-recomp/`, or `Data/` beside a portable launcher |

With the game and launcher closed, back up `Memory Cards\GXRP08.raw`, `keys.txt`, `graphics.cfg` and any custom texture packs. To move a Portable installation, move the whole folder and reopen **Command Mission Recomp.exe**. To uninstall it, back up `Data` outside that folder first. For Standard, remove the dedicated install folder and its Start menu shortcut. Your account retains the player data. If you used a shared folder, remove only the project’s files.

## Graphics

Press **F1** during play to open the settings over the paused game, or choose **Esc → Graphics**. The page has the tabs **Display**, **Quality**, **Frame rate**, **HDR** and **Game**; your GameCube **L** and **R** bindings (the controller's shoulder buttons) move between them. Press your **A** binding to apply and **B** to go back. The **Game** tab changes the current campaign's difficulty, sets the **Camera speed** (how fast the camera stick turns the view while exploring: Original, 1.5× or 2×), chooses the **Button prompts** and opens the bindings editor. The graphics tabs are also under **Options → Graphics…** at the title screen and in Camp.

The game runs in the European disc’s own 60 Hz mode. It draws 60 frames per second and plays at the same speed as in the disc’s 50 Hz mode.

- **Aspect ratio** offers 4:3, 16:9 and **Ultrawide**, which widens the view to the window’s own shape, up to 32:9. The HUD, menus and 2D screens stay centred.
- **Frame rate** adds interpolated frames up to the chosen rate, in 3D scenes and on menus, the map and other 2D screens. When nothing on screen moves, the finished picture is shown again to keep the pace steady. Movies play at their encoded rate.
- **Render scale** offers 100%, 150% and 200% per dimension. The menu shows internal and output dimensions and lets you choose area averaging or bilinear downsampling.
- **Antialiasing** offers up to 8× MSAA at supported resolutions. If the GPU cannot allocate the selected targets, the game uses a lower sample count. Anisotropic filtering reaches 16× on supported hardware.
- **Frame-time graph** shows game-frame intervals in green and interpolated presentation intervals in amber. The FPS counter counts every picture shown, including interpolated and repeated ones.
- **HDR output** (Windows only) uses the display’s HDR mode. Enable HDR in Windows, choose **Auto** in the game and use **Paper white** for ordinary surfaces and text. **Peak brightness** sets the ceiling for luminous effects.

## Controls

| Action | Default keyboard | Controller |
| --- | --- | --- |
| Move | W, A, S, D | Left stick |
| Directional input | Arrow keys | D-pad |
| GameCube A / confirm | Enter | East face button by default |
| GameCube B / back | Backspace | South face button by default |
| Start | Tab | Start or Options |

During play, **Esc** pauses the game and offers Resume, Quit, Controls, Graphics and Difficulty. **F1** opens the settings, and **F11** or **Alt+Enter** switches fullscreen.

Choose **Controls → Edit bindings…** in the launcher after setup, or **Esc → Controls** or the settings page's **Game** tab during play. Select **Keyboard and mouse** or **Controller**, choose a GameCube control, click **Bind** and press the input you want. For a stick direction, move the stick that way. **Add** keeps an alternate binding, **Clear** removes the row’s bindings, and **Save** applies your changes.

In **Auto**, battle and menu prompts follow the last device used: Xbox pictures for most controllers, PlayStation shapes for PlayStation controllers and Nintendo letters for Switch controllers. You can also select Keyboard, Xbox, PlayStation or Switch prompts, or **Original** to keep the game’s own GameCube button pictures. With **Switch**, A is the right-hand face button and B the bottom one, as on a Switch controller. The same choice is **Button prompts** on the settings page’s **Game** tab. The editor also adjusts the radial stick dead zone and inverts the horizontal camera.

## Difficulty

Choose a mode after **New Game**. Press **A** to start or **B** to return. **Esc → Difficulty** or the settings page's **Game** tab changes the current campaign, and terminal saves remember the choice. Older saves load at Original.

| Mode | Enemy damage | Enemy speed | Weapon Energy gain |
| --- | --- | --- | --- |
| Original | Disc values | Disc values | Disc values |
| Hard | 18% higher | 10% higher | 90% |
| Nightmare | 35% higher | 18% higher above half LE, 45% higher at or below half LE | 80% |

The original enemy speed cap and European Action Trigger input timing apply in every mode.

### Battle rewards

If you have played the game before and want less grinding, four lines in `graphics.cfg` multiply what defeated enemies give. Close the game and open `graphics.cfg` with Notepad. It is in your [player data folder](#saves-and-removal), or in `recompdata` for RecompLauncher. Add any of these lines at the end and save:

```text
exp_rate 200
zenny_rate 300
fme_rate 200
drop_rate 500
```

Each value is a percentage from 100 to 1000: `200` doubles the reward and `1000` gives ten times as much. `exp_rate` multiplies the EXP, `zenny_rate` the Zenny and `fme_rate` the Force Metal Energy (FME) that each enemy gives, which is spent to make new Force Metals. `drop_rate` multiplies each enemy's chance to drop an item, weapon or Force Metal, up to a certain drop. The game's own limits still apply, such as 999,999 of each reward per battle and nine of each item. Treasure chests and shops are unchanged, and saves stay ordinary memory-card saves. Delete a line to return to the disc's values. If the file is missing, apply a change in **Options → Graphics…** first.

## Creating a texture pack

1. Enable **Export original textures for pack creation**, play the scene and open `Texture Packs/Originals` beside your graphics preferences. Keep disc exports private.
2. Give each replacement PNG the original filename and aspect ratio. Use the original dimensions or an integer multiple and preserve transparency.
3. Put the PNGs beside a UTF-8 `pack.ini`. For custom mipmaps, add `.mip1.png`, `.mip2.png` and so on, halving each dimension at every level. The game generates the remaining levels.
4. Check the result in the original scene, including transparent edges and distant surfaces. Share only artwork you have permission to distribute.

```ini
MMXCM-texture-pack-v1
id=example-icons
name=Example Icons
```

## Known limitations

Physical Windows testing covered setup, upgrades, the first battle and X’s Charge Shot. A complete Windows campaign playthrough, hands-on controller testing, moving between physical HDR and SDR monitors, and optional postgame completion remain open. The 60 Hz video mode has been checked from the title screen through the opening and the first battle; longer play in it remains open. Interpolated frames on 2D screens have been checked on the title screen, dialogue, the Camp menu, the map, the first battle and its results screen; other screens remain open. Interpolated 3D frames during camera moves have been checked in the opening cutscene and the first field; other areas remain open. Ultrawide has been checked at 21:9 and 32:9 from the opening through dialogue and the first battle; other scenes and physical ultrawide monitors remain open. If a scene misbehaves, the disc’s [original 50 Hz mode](#if-something-goes-wrong) remains available.

The Linux version has been tested on Ubuntu 24.04 under WSL only: setup from an RVZ, the 15-second check, and the opening films and title screen in a window with Mesa’s software OpenGL. Physical Linux PCs, graphics cards and their drivers, other distributions, Wayland sessions, controllers, sound, playing past the opening, the Treasure Radar window and the settings page in the game remain open.

## Building from source

From a tagged source archive or a clean checkout, run the following in the folder containing `release/` with Python 3.11 or newer on Windows.

```powershell
python release/package.py --fetch-windows-tools
```

The packager verifies the pinned tool downloads and writes the launcher and `SHA256SUMS` under `dist/`. That launcher opens GitHub Releases for updates. Releases from 0.1.4 are built with the project’s public update key, which enables the in-launcher updater; to reproduce a release EXE byte for byte, add `--public-key VONTJVE/3V0my0qmgxLHhEyWobezfomb6TEiucjE53c=`. Use the official Windows x64 CPython 3.14.8 distribution for reproducible release builds and the tests. Open the resulting EXE and supply your own European disc image to build the game.

On Linux, `python3 release/package.py --linux-only` writes just the Linux archive and needs no compiler. To build the game straight from a checkout, install the [Linux packages](#linux) and run `release/launcher_linux.sh setup <disc>`, or `bash scripts/prepare_linux.sh <disc> --build-root <folder>` for the bare build.

The default launcher uses the project's crystal artwork. To build a launcher with your own artwork, install Pillow 12.0.0 on the build machine and pass `--launcher-art <folder>` to the packager. Supply a square `icon.png` (256 px or larger), a 16:9 `backdrop.jpg`, and a transparent `title-logo.png`. The packager embeds them in the EXE.

## Contributing

Report the launcher version, install mode, Windows version, GPU and driver, disc language, chapter or menu, and steps to reproduce the issue. For a rights concern, identify the affected path or release. Keep retail files, generated game code, disc exports, saves, captures and keys private. Remove personal paths and game dialogue from error excerpts.

Submit original or appropriately licensed source with its notices and use synthetic test fixtures. Update the corresponding SHA-256 entries in `release/public-files.sha256` in the same commit. The packager verifies the committed tree or the files in a source archive. A full checkout can also verify the release history.

```powershell
python -m unittest discover -s tests -p "test_*.py"
python release/check_history.py
python release/package.py --check
```

## License

Copyright © 2026 Command Mission Recomp contributors. The project’s original code and documentation are licensed under the GNU General Public License, version 3 only (`GPL-3.0-only`). Third-party components retain their own licenses. [Project license](LICENSE) · [Upstream authors and component licenses](THIRD_PARTY.md)

The game and its trademarks belong to their respective owners. This is an independent project unaffiliated with Capcom or Nintendo.
