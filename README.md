# Concrete Genie (PS4) for PC — CGPS4Recomp

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A PC port of **Concrete Genie** (PlayStation 4, 2019, CUSA11834) for Windows 10 and 11.

The CPU side is native: the game's original x86-64 executable runs directly on the PC's processor
and a runtime written for these ports replaces the PS4 system libraries, so there is no CPU
emulator. The graphics run on the [shadPS4](https://github.com/shadps4-emu/shadPS4) video core,
which recompiles the game's shaders and translates its GPU commands to Vulkan.

> **NVIDIA DLSS included for NVIDIA RTX graphics cards.** On an RTX card the game can render
> below the output resolution and rebuild the image with DLSS (Quality, Balanced, Performance or
> DLAA): sharper and faster. NVIDIA's DLSS library is downloaded from NVIDIA once you accept
> NVIDIA's license. Other graphics cards play without DLSS.

> [!IMPORTANT]
> **The VR version is not available yet.** This port plays the main game on a regular screen.
> The PlayStation VR modes (VR Experience and Free Paint) are not supported for now.

> **No game files are included.** You need your own copy of Concrete Genie (CUSA11834) as PS4
> packages (.pkg): the game, and optionally its 01.07 update and add-ons. This project is not
> affiliated with Sony Interactive Entertainment or Pixelopus. Concrete Genie is a trademark of
> Sony Interactive Entertainment.

## Features

- **Launcher** in the style of the PS4 home screen: the game's own icon and background, install
  packages (game, update, add-ons) straight from their .pkg files, video / sound / controller
  settings with hardware detection, port updates with their release notes. Keyboard, mouse and
  controller. Menus in English, 简体中文, हिन्दी, Español, Français and Português.
- **Game versions**: 01.00 (the base game) and 01.07 (its update). With the update installed the
  game can still start as 01.00 (launcher: Settings > Game > Game version).
- **Frame rate**: 60 FPS by default (the PS4 runs the game at 30), or 30 / 40 / 50.
- **Resolution**: 720p to 4K output; **NVIDIA DLSS** on RTX cards (Quality, Balanced,
  Performance or DLAA).
- **Ultrawide**: choose an ultrawide resolution (Settings > Video > Resolution) and full screen. The
  game shows more of the scene at the sides; menus and films keep their 16:9.
- **HDR**: on by default, used when HDR is on in the Windows display settings. The port makes it
  from the game's normal picture: same colors, brighter lights.
- **Painting**: the game aims the brush with the DualShock 4's motion sensor. The port reads the
  sensor of controllers that have one (DualShock 4, DualSense, Switch Pro...); on others the right
  stick stands in for it, or the **mouse** (Settings > Controller), which then also turns the
  camera. With the mouse the port sets the game's Painting Controls by itself; otherwise Options >
  Game > Painting Controls must be Motion Control.
- **Display modes**: window, borderless full screen or exclusive full screen; VSync; FPS counter.
- **Achievements in RecompLauncher**: started from [RecompLauncher](https://recomplauncher.com),
  the game's trophy unlocks are passed on to
  [Recomp Achievements](https://github.com/elripalda/RecompAchievements). Without the launcher
  nothing changes.
- **Not yet**: the PlayStation VR modes (VR Experience and Free Paint).

## Requirements

- Windows 10 or 11, 64-bit.
- A graphics card with Vulkan (NVIDIA, AMD or Intel). DLSS needs an NVIDIA RTX card;
  the launcher downloads NVIDIA's DLSS library from NVIDIA once you accept NVIDIA's license.

## Playing

1. Download `CGPS4Recomp-v<version>-Windows-x64.zip` from
   [Releases](https://github.com/mpolizel/CGPS4Recomp/releases) and extract it anywhere (it
   brings everything it needs, Python included).
2. Open **`Concrete Genie.exe`** and pick the menu language.
3. **Install package (PKG)**: choose the game's .pkg, then (optionally) the update's. The launcher
   recognises each package's type itself.
4. **Start**.

The settings live in the game's config file (`cgps4.ini` by default; `launcher_ps4.ini` beside
the launcher can point it, the games folder and the data folder elsewhere).

## Building from source

With [MSYS2](https://www.msys2.org/) (CLANG64 environment):

```sh
git clone --recursive https://github.com/mpolizel/CGPS4Recomp
cd CGPS4Recomp
bash build.sh               # the runtime: out/cgps4-runtime.exe
sh launcher_ps4/build.sh    # the launcher: Concrete Genie.exe
bash packaging/windows/package.sh   # the release zip in dist/ (needs a Windows Python 3)
```

From source, the launcher uses the Python 3 in PATH.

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
