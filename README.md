# The Warriors PC

An experimental native Windows port of The Warriors, built with the shared
temp-recomp SDK from your own USA retail Xbox disc image. This project contains
no game files.

## Status

Test runs reach the first movement tutorial in New Blood at 60 FPS. See the
[bring-up status](research/STATUS.md) for what was checked and what was not.

## Build and play

1. Put your USA retail `.iso` directly in `ISO/`. Any filename works.
2. Run **Build.bat**. It checks for 64-bit Python 3.11 or newer, the Visual
   Studio C++ tools with the Windows SDK, LLVM/Clang, CMake and Ninja, and
   offers to install missing ones with WinGet. The first build takes a while.
3. Run **Play The Warriors.bat**.

Build.bat uses the SDK bundled in `vendor/temp-recomp`; set `TEMP_RECOMP_SDK`
to use another one. `Build.bat -CheckOnly -NoInstall` only checks the
requirements.

The build reads only the disc's programs from the image and converts them.
During play the game reads the ISO directly; it is never extracted or changed.
Saves, settings and the Xbox cache data are kept in `build/retail/Release`.

## Controls

A controller is optional and can be plugged in at any time. On the keyboard,
WASD is the left stick, IJKL the right stick, the arrows the D-pad, Space, E, F
and R are A, B, X and Y, Q and C are Black and White, Z and X the triggers,
Enter is Start and Tab is Back. Change them in `config/keyboard.ini`, then run
Build.bat again.

- **Pause:** Esc, or hold White + Black and press Start (LB + RB, or L1 + R1,
  on newer controllers). Esc or Start resumes. The pause menu sets the render
  scale, the Xbox blur filter and how long the pause buttons are shown at
  start.
- **Restart**, like the console's reset button: hold White + Black + Back +
  Start for a second (LB + RB + View + Menu, or L1 + R1 + Share/Create +
  Options).

## Reporting a graphics glitch

1. For a quick glitch, pause the game first.
2. Save the frame: paused, press **Insert** or **Y**, move the crosshair, then
   click or press **A**. Not paused, point the mouse at the glitch and press
   **Insert**. `Frame saved | 143950` (the frame's name) shows for five
   seconds.
3. Send that name and a few words about what looked wrong. The frame is in the
   `captures` folder here, about 40 MB; delete it once it has been checked.

## License

The [No-Sale License](LICENSE) allows you to use, fork, modify, and share
covered project code for free. Selling it or charging for access is prohibited.
The SDK and third-party components keep their own licenses.

See the [contribution policy](CONTRIBUTING.md) for outside pull requests.