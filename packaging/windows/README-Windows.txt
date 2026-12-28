Concrete Genie (PS4) for PC - CGPS4Recomp
=========================================

No game files are included. You need your own copy of Concrete Genie (PS4: CUSA11834,
America, or CUSA11875, Europe) as .pkg files: the game, and optionally its 01.07 update and add-ons.

You need
- Windows 10 or 11, 64-bit.
- A graphics card with Vulkan and a current driver.
- About 30 GB free for the game and its update.
Nothing else: Python and the other parts the port uses are inside this folder.

Start
1. Extract this folder anywhere, for example C:\Games\CGPS4Recomp (not inside the zip).
2. Open "Concrete Genie.exe". If Windows shows "Windows protected your PC", click More info,
   then Run anyway (the program is not signed).
3. Pick the language: it sets the menus and the game.
4. Install package (PKG): choose the game's .pkg, then the update's and the add-ons'. The
   launcher checks each package first and tells you when it is not the one this port expects
   (another game or region, a damaged or incomplete download, not enough space).
5. Start.

Where things are
- Games: games\ in this folder. Saves: user\. Settings: cgps4.ini. Game log: launcher-game.log.
- launcher_ps4.ini (created by the launcher) can point Games=, Data= and Config= elsewhere.
- Updates: the launcher's Updates page installs new versions of the port; games, saves and
  settings are kept.

NVIDIA DLSS (RTX graphics cards)
- On an RTX card the launcher offers to download NVIDIA's DLSS library from NVIDIA's own
  repository (github.com/NVIDIA/DLSS) the first time it opens; it is NVIDIA's software, used under
  NVIDIA's license (bin\NVIDIA-DLSS-LICENSE.txt). Later: Settings > Video > NVIDIA DLSS.

Ultrawide
- Settings > Video > Resolution has ultrawide sizes; use full screen. The game shows more of the
  scene at the sides. The films were made in 16:9 and keep black sides.

HDR
- Settings > Video > HDR is on by default and works when HDR is on in the Windows display settings
  (Win+Alt+B) before the game starts. Colors stay the same; lights get brighter.

Painting with a motion sensor or the mouse
- Settings > Controller > Aim the painting with: Automatic uses the controller's motion sensor when
  it has one (DualShock 4, DualSense...), else the right stick. Mouse: it also turns the camera;
  the left button is R2 (paints), the right one L2, and the game's Painting Controls are set by
  themselves. With the others, Options > Game > Painting Controls must be Motion Control.
- Steam Input and DS4Windows can show the controller to the game as an Xbox one, without its
  sensor: turn them off for this game.

If something goes wrong
- The game does not open: send launcher-game.log (in this folder) with your report
  (github.com/mpolizel/CGPS4Recomp/issues).

Online features (PSN) are not available.

This project is not affiliated with Sony Interactive Entertainment or Pixelopus. Concrete Genie
is a trademark of Sony Interactive Entertainment. License: GPL-2.0 (LICENSE); the Python
runtime in python\ is under the PSF license (python\LICENSE.txt).
