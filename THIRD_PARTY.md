# Credits and licenses

| Component | How this project uses it | Upstream |
| --- | --- | --- |
| pc-megamanxcm | The game-specific port derives from Samuele Voltan's MIT-licensed work at `e596f50`. The source includes the original notice. | [Source](https://github.com/vs-sr-dev/pc-megamanxcm/tree/e596f50) · [Included license](src/LICENSE) |
| wiikit | The recompiler and native runtime derive from Samuele Voltan's MIT-licensed work at `a60fb59`. The public toolset includes the key-free GameCube reader and the source required by the native build. | [Source](https://github.com/vs-sr-dev/wiikit/tree/a60fb59) · [Included license](src/wiikit/LICENSE) |
| Kenney Input Prompts 1.5 | The Xbox, PlayStation and Switch button pictures are Kenney’s CC0 drawings. `scripts/prompt_icons.py` copies their vector paths into `src/wiikit/runtime/prompt_icons.h`, and the game draws them. Credit is not required; thank you, Kenney. | [Input Prompts](https://kenney.nl/assets/input-prompts) · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) |
| SDL3 | The locally built game uses SDL3 for windowing, input and audio. SDL3 uses the zlib license. | [SDL licensing](https://www.libsdl.org/license.php) |
| Dolphin 2609b | Setup fetches the function signature database, two Droid Sans replacement fonts and DSP resampling table from the upstream source revision. It verifies the SHA-256 of each file and caches it locally. | [Pinned source and licensing](https://github.com/dolphin-emu/dolphin/tree/3a5b3743b18da3e8f04cbc44f20dc50fbd3a9ef3) · [Font notices](https://github.com/dolphin-emu/dolphin/blob/3a5b3743b18da3e8f04cbc44f20dc50fbd3a9ef3/Data/Sys/GC/font-licenses.txt) |
| CPython 3.14.8 (Windows x64) | Windows setup downloads the Python Software Foundation's embeddable ZIP, checks the publisher's SHA-256 and uses it privately for the local build. The archive contains its license and component notices. | [Publisher download and checksums](https://www.python.org/downloads/release/python-3148/) · [Python license](https://docs.python.org/3.14/license.html) |
| mGBA | First setup fetches the mGBA source at `26b7884bc25a5933960f3cdcd98bac1ae14d42e2`, checks the archive SHA-256 and builds the GBA core locally. The project uses its replacement BIOS. The handheld program comes from the player's GameCube disc through the game's own link transfer. mGBA uses MPL 2.0 and retains component-specific notices in its source tree. | [Pinned source](https://github.com/mgba-emu/mgba/tree/26b7884bc25a5933960f3cdcd98bac1ae14d42e2) · [License](https://github.com/mgba-emu/mgba/blob/26b7884bc25a5933960f3cdcd98bac1ae14d42e2/LICENSE) |

## Code included in the launcher downloads

| Component | Shipped code and corresponding notices |
| --- | --- |
| WinSparkle 0.9.4 | The standalone Windows launcher contains the publisher's x64 DLL, its MIT and Expat notices, and the notices for the libraries used to build it. These include wxWidgets with its binary distribution exception, Expat, Ed25519 and OpenSSL with the original SSLeay terms. This product includes software developed by the OpenSSL Project for use in the OpenSSL Toolkit, and cryptographic software written by Eric Young. The WebView2 SDK notices accompany the Windows update UI. [Publisher release](https://github.com/vslavik/winsparkle/releases/tag/v0.9.4) · [Pinned components](https://github.com/vslavik/winsparkle/tree/v0.9.4/3rdparty) · [WebView2 SDK 1.0.3967.48](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.3967.48) |
| LLVM-MinGW 20261117 | The launcher statically links Windows runtime code. The LLVM, MinGW-w64 runtime and winpthreads notices come from that exact x64 toolchain release. [Toolchain release](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261117) |

The installed Windows launcher has a `Notices` folder. The source release includes the corresponding maintainer-supplied notices in `release/notices`. The packager also retrieves the original WinSparkle notices directly from its pinned SDK archive. Each third-party component retains its own license.

## Tools supplied separately

On Windows, first setup downloads LLVM-MinGW, CMake, Ninja and SDL3 to the player's tool cache. Setup builds mGBA locally. The publishers supply notices with their downloads. [CMake](https://github.com/Kitware/CMake/releases/tag/v4.5.1) · [Ninja](https://github.com/ninja-build/ninja/releases/tag/v1.13.2) · [SDL3](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.20)
