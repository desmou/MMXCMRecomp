# Command Mission Recomp v0.1.8 — Experimental Linux version

This release adds an experimental Linux version. The Windows game is unchanged, apart from being built again from the updated source.

- **Linux (experimental):** unpack **Command-Mission-Recomp-v0.1.8-Linux-x64.tar.gz** and run `./command-mission-recomp setup` with your European disc image. Setup checks the disc as on Windows, builds the game with your distribution's own compiler, and adds it to the applications menu. It needs an x64 PC with an OpenGL 4.1 driver and the packages the [player guide](https://github.com/desmou/MMXCMRecomp/blob/v0.1.8/README.md#linux) lists. RecompLauncher on Linux runs the same launcher from the archive.
- On Linux, HDR output, the bindings editor and the texture pack manager are not available yet; edit `keys.txt` to change the controls. The Linux version has been tested only on Ubuntu 24.04 under WSL, up to the title screen. Please report what works and what does not on your PC.

**Updating.** In RecompLauncher or Quiver, update the game from its page in the launcher. The standalone launcher 0.1.4 or newer offers this update itself: install it, then click **Update Game**. From 0.1.3 or older, close the game and the old launcher, open the new [Windows launcher](https://github.com/desmou/MMXCMRecomp/releases/download/v0.1.8/Command-Mission-Recomp-Windows-x64.exe), click **Use existing installation…** and select your installed launcher’s folder. Your saves, bindings and graphics preferences are kept.

The unsigned preview requires an OpenGL 4.1 driver. [Player guide and known limitations](https://github.com/desmou/MMXCMRecomp/blob/v0.1.8/README.md#known-limitations)
