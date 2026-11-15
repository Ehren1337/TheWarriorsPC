# The Warriors PC

Native bring-up of the supplied North American retail Xbox disc, certificate
version 3, title ID `5454009B`, XDK 5849. Native boot, intro rendering, the main
menu, profiles, first-mission world, movement/camera objectives and initial light
attacks work. Later tutorial/combat and full-game compatibility remain unverified;
this is a bring-up build.
See [current status](research/STATUS.md) for verified milestones and blockers.

The original `Warriors, The (USA).iso` remains at the project root. The runtime
reads it directly, read-only. Only `assets/retail/default.xbe` is extracted for
scanning and recompilation. Its SHA256 is
`559537117b6a05074c89b4ae519d2b3b5ea6aa2bad88adb3f2e9883afc2109db`.
Certificate version is an executable field; no external disc-revision database
match has been claimed. Local disc/executable reports remain in `research/`;
only the public status and analysis notes are tracked.

This project uses the existing modified runtime at
`../temp-recomp/vendor/xbox-xbe-recomp`, through
`../temp-recomp/cmake/NativeXboxRuntime.cmake`. Keep shared fixes there.
Do not install another SDK or edit generated C++.

This repository contains the game integration, configuration and public status
notes. It requires your own matching original ISO/XBE and the modified sibling
`temp-recomp` development checkout. The verified build uses local shared SDK
compatibility fixes; those changes are maintained separately and are not bundled
in this repository. A fresh upstream SDK is not a substitute for that checkout.
Game assets, saves, generated code, native binaries, dumps and raw research
evidence are excluded from Git. The original local files stay in place.

Generation, from this folder (use the installed Python interpreter if `py` is
unavailable):

```powershell
py -3 ../temp-recomp/scripts/temp_recomp.py xbox-recompile assets/retail/default.xbe --config config/retail/game.toml --output build/retail/generated
.\tools\build_native.bat
```

The stable launcher is `Play The Warriors.bat`; the executable is
`build/retail/Release/warriors_retail.exe`. Launcher runs instance 8, with saves
and utility cache in `build/retail/Release/hdd8`.
Owned diagnostics use instance 7
and `hdd7`. The launcher never rebuilds or changes original game files.

Keyboard bindings are in `config/keyboard.ini`, copied next to the executable
when configuring the build. Enter = Start, Tab = Back, arrows = D-pad,
WASD = left stick, IJKL = right stick, Space/E/F/R = A/B/X/Y,
Q/C = Black/White, Z/X = triggers, left/right Shift = stick clicks.
Input is accepted only from the focused game window. Physical controllers
retain the shared runtime's hot-plug behavior. These are Xbox button mappings;
in-game action assignments still need gameplay verification.

`tools/probe_runtime.py` launches only this game's diagnostic child, takes
bounded window observations, and closes only that child. Results reuse
`build/retail/runtime-probe`. It accepts an optional development pad replay;
ordinary launching has no replay or profiling flags.

The audio/gamma check scripts are development checks that also require the local
research fixtures and development Python environment. These private fixture
paths and diagnostic outputs are not part of this repository.
