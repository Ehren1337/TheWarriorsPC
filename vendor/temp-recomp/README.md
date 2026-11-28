# Bundled temp-recomp build dependencies

This is the pinned build SDK shipped inside a game's `vendor/temp-recomp` folder.
Use **Build.bat in the game project folder**. No separate temp-recomp checkout or
SDK download is required. Keep these dependency files with the game project.

The launcher can also use a sibling shared temp-recomp checkout or an extracted
kit selected through the TEMP_RECOMP_SDK environment variable. An older bundle
with the historical runtime requires an explicit TEMP_RECOMP_SDK selection.

The CMD window checks Python 3.11+ x64, Visual Studio C++ tools with the Windows
SDK, LLVM/Clang, CMake 3.24+ and Ninja. It offers to install missing tools with
WinGet and displays requirement checks, installer progress and verbose compiler
output live. The window stays open so errors remain readable.

People must supply their own matching game files or ISO. If the retail XBE is
missing, Build.bat asks for the ISO and extracts only the matching default.xbe
after verifying its hash. Original ISO files and saves are preserved. Follow the
game project's instructions for supplying its ISO/assets when running the game.

The build uses `build/retail` and replaces its current Release output. The first
build compiles the included scanner/recompiler when prebuilt tools are absent.
No Git, separate SDK sources or Python development packages are needed to build.
A successful compile is not gameplay validation or permission to bypass an
existing game-specific validation requirement.

Use `Build.bat -CheckOnly -NoInstall` to check without installing or compiling.
For unattended checks, add `-NoPrompt` and set `TEMP_RECOMP_NO_PAUSE=1`.
If WinGet is missing, install Microsoft's App Installer through the Microsoft
Store. Restart Windows if an installer requests it, then rerun Build.bat.

The exact dependency files are pinned in `build-kit.json`. This is a generated
snapshot; reusable fixes belong in the main temp-recomp project. Maintainers
export a new kit there and review a new snapshot for each game. Do not make
untracked renderer/runtime changes inside a game's dependency copy.

Third-party code retains its own terms. Keep LICENSE and vendor notices with
this snapshot. The root license does not replace third-party licenses; previously
licensed portions retain their terms, including the MIT shader-cache adaptation.
No game assets, saves, captured frames or full development repository are included.
