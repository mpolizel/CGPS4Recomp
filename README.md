# Concrete Genie Recomp

A native PC port of **Concrete Genie** (PlayStation 4, CUSA11834 and CUSA11875) for Windows 10 and 11, with its
graphics on the [shadPS4](https://github.com/shadps4-emu/shadPS4) video core.

<a href="https://recomplauncher.com/game/cgps4recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Concrete Genie is an action-adventure video game developed by Pixelopus and published by Sony Interactive Entertainment for the PlayStation 4. It was released on October 8, 2019, and is the final game released by Pixelopus before their closure in June 2023.

_Description from [Wikipedia](https://en.wikipedia.org/wiki/Concrete_Genie), CC BY-SA 4.0._

> **You must legally own a copy of the game.** No game data is distributed with this project, in
> the repository or in any release. You need your own Concrete Genie (CUSA11834 American or CUSA11875
> European) as PS4 packages (.pkg): the game, and optionally its 01.07 update and add-ons.

> [!IMPORTANT]
> **The VR version is not available yet.** This port plays the main game on a regular screen.
> The PlayStation VR modes (VR Experience and Free Paint) are not supported for now.

## ☕ Keep the ports coming

<p align="center">
  <a href="https://buymeacoffee.com/mpolizel"><img src="https://img.shields.io/badge/Buy%20me%20a%20coffee-support%20more%20ports-FFDD00?style=for-the-badge&logo=buymeacoffee&logoColor=black" alt="Buy me a coffee"></a>
</p>

**This project is free and always will be.** Every port in this series, Concrete Genie included,
is built with many hours of AI-assisted reverse engineering, and that AI time is paid. If you
enjoy playing it, a coffee at **[buymeacoffee.com/mpolizel](https://buymeacoffee.com/mpolizel)**
keeps the AI running so **more games can be ported to PC**. Any amount helps, and thank you!

## Download (ready-to-run Windows build)

Get the latest `CGPS4Recomp-v<version>-Windows-x64.zip` from the
[Releases page](https://github.com/mpolizel/CGPS4Recomp/releases).

The zip brings everything the port needs, Python included, but no game data. On first run:

1. Unzip anywhere, start **`Concrete Genie.exe`** and pick the language (the menus' and the game's).
2. **Install package (PKG)**: choose your own game's .pkg, then (optionally) the update's and the
   add-ons'. The launcher recognises each package's type itself.
3. **Start**. Start the same program to play again.

The settings live in `cgps4.ini`; `launcher_ps4.ini`, beside the launcher, can point it, the games
folder and the data folder elsewhere.

### RecompLauncher

[RecompLauncher](https://recomplauncher.com/game/cgps4recomp) can install it too: the release
carries a `recomplauncher.json`, so the launcher asks for your packages (or the folder the game was
dumped to), prepares the game on its own setup screen, and Play goes straight into the game. The
video, sound and controller settings are on the game's page. Started from it, the game's trophy
unlocks are passed on to [Recomp Achievements](https://github.com/elripalda/RecompAchievements).
RecompLauncher keeps the port up to date itself, so the port's own update check steps aside when
the launcher starts it; started any other way, it checks as before.

### Updates

The launcher asks GitHub for a newer release when it opens, shows what changed and offers **Update
now**, **Later** and **Skip this version**. Your games, saves and settings are kept.

## Status

Release candidate. The game starts, loads its saves and plays in versions 01.00 and 01.07, from the
opening through the first areas; not every chapter has been verified. There is some stutter when
the scenery changes a lot or the first time a place is seen. Please report problems in
[Issues](https://github.com/mpolizel/CGPS4Recomp/issues), with `launcher-game.log` and, if you
can, a screenshot (F12).

## Features

- **Launcher** in the style of the PS4 home screen: the game's own icon and background, install
  packages (game, update, add-ons) straight from their .pkg files, video / sound / controller
  settings with hardware detection, port updates with their release notes. Keyboard, mouse and
  controller.
- **27 languages**, the game's own: one choice (launcher: Settings > Language) sets the menus and the
  game's text, and its voices where the game has them in that language. Every copy of the game takes all
  of them, the American and the European one alike.
- **Game versions**: 01.00 (the base game) and 01.07 (its update). With the update installed the
  game can still start as 01.00 (launcher: Settings > Game > Game version).
- **Frame rate**: 60 FPS by default (the PS4 runs the game at 30), or 30 / 40 / 50.
- **Resolution**: 720p to 4K output; **NVIDIA DLSS** on RTX cards (Quality, Balanced,
  Performance or DLAA).
- **Ultrawide**: choose an ultrawide resolution (Settings > Video > Resolution) and full screen. The
  game shows more of the scene at the sides; its films were made in 16:9 and keep black sides.
- **HDR**: on by default, used when HDR is on in the Windows display settings. The port makes it
  from the game's normal picture: same colors, brighter lights.
- **Painting**: the game aims the brush with the DualShock 4's motion sensor. The port reads the
  sensor of controllers that have one (DualShock 4, DualSense, Switch Pro...); on others the right
  stick stands in for it, or the **mouse** (Settings > Controller), which then also turns the
  camera. With the mouse the port sets the game's Painting Controls by itself; otherwise Options >
  Game > Painting Controls must be Motion Control.
- **Keyboard keys on screen**: the game's hints and menus can show keyboard keys and mouse buttons
  instead of the controller's (Settings > Controller > Button prompts).
- **Display modes**: window, borderless full screen or exclusive full screen; VSync; FPS counter.

> **NVIDIA DLSS included for NVIDIA RTX graphics cards.** On an RTX card the game can render
> below the output resolution and rebuild the image with DLSS (Quality, Balanced, Performance or
> DLAA): sharper and faster. NVIDIA's DLSS library is downloaded from NVIDIA once you accept
> NVIDIA's license. Other graphics cards play without DLSS.

## Requirements

- Windows 10 or 11, 64-bit.
- A graphics card with Vulkan (NVIDIA, AMD or Intel). DLSS needs an NVIDIA RTX card;
  the launcher downloads NVIDIA's DLSS library from NVIDIA once you accept NVIDIA's license.

## How it works

The CPU side is native: the game's original x86-64 executable runs directly on the PC's processor
and a runtime written for these ports replaces the PS4 system libraries, so there is no CPU
emulator. The graphics run on the shadPS4 video core, which recompiles the game's shaders and
translates its GPU commands to Vulkan.

## Build

With [MSYS2](https://www.msys2.org/) (CLANG64 environment):

```sh
git clone --recursive https://github.com/mpolizel/CGPS4Recomp
cd CGPS4Recomp
bash build.sh               # the runtime: out/cgps4-runtime.exe
sh launcher_ps4/build.sh    # the launcher: Concrete Genie.exe
bash packaging/windows/package.sh   # the release zip in dist/ (needs a Windows Python 3)
```

From source, the launcher uses the Python 3 in PATH.

## Layout

| Part | Where | What it does |
|---|---|---|
| Loader | `src/probe.c` | Loads the eboot, links the PRX modules, applies the patches |
| Runtime | `src/runtime_*.c` | PS4 system functions (`runtime_cg.c`: the ones this game added) |
| GPU | `gpu/` | shadPS4's video core and this port's changes to it |
| Game patches | `patches/ConcreteGenie.xml` | Code patches for 01.00 and 01.07 |
| Start script | `run.py` | Prepares the game image (update overlay, patches) and starts the runtime |
| Launcher | `launcher_ps4/` | The PS4-style menu (C++, Direct2D) |
| Packages | `scripts/pkg_extract.py`, `scripts/launcher_backend.py` | PKG reading and installing |

## Credits

- **bc160201983** and its contributors **BevelTipDrip** and **Porticus**: the Unreal Engine 4
  PS4 port this project started from.
- **FelipePrado0**: [gow3_pc](https://github.com/FelipePrado0/gow3_pc), the God of War III port
  that runtime is built on, and its credits: **Supermedo** and **deadinside28** (bloodborne_pc),
  **cuesta4** (shadPS4 GPU fixes), **spacepepperoni** (Linux and Steam Deck work).
- **shadPS4 team**: the video core, and the PKG format and fake-PKG keysets used by
  `scripts/pkg_extract.py` and the NID name list (`tools/aerolib.inl`).
- Also used: LibAtrac9, FFmpeg, SDL3, Dear ImGui, sirit, magic_enum, miniz, xbyak, Vulkan Memory
  Allocator, FSR-Vulkan, NVIDIA DLSS, Recomp Achievements (with rcheevos and cJSON), MSYS2 and
  LLVM.

## License

GPL-2.0 (see `LICENSE`), as the projects it is built on.

This project is not affiliated with Sony Interactive Entertainment or Pixelopus. Concrete Genie is a
trademark of Sony Interactive Entertainment. The license does not cover the game data, which is not
distributed here.

---

<p align="center">
  Enjoying Concrete Genie Recomp? <a href="https://buymeacoffee.com/mpolizel"><b>☕ Buy me a coffee</b></a> to help
  bring the next game to PC.
</p>
