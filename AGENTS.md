# The Warriors native bring-up

Read ../temp-recomp/AGENTS.md, README.md and research/ARCHITECTURE.md.
Follow the user's bring-up instructions. Do not spawn agents. Commit or push
only when the user explicitly requests it.
Use the existing modified SDK in ../temp-recomp/vendor/xbox-xbe-recomp.
Keep shared fixes there, and game configuration, research, assets and saves here.
Never edit generated C++ or add manual game hooks. Regenerate normally.
Preserve the ISO and exact retail executable. The ISO is read-only at runtime;
only default.xbe is extracted. Original disc remains at its supplied path.
Use one current build at build/retail with stable launcher Play The Warriors.bat.
Manual play uses instance 8; owned diagnostics use instance 7 and never close
another process. No controller is required. Keep default shared policies unless
this game provides evidence for a change. Boot, menus, loading and gameplay must
be recorded separately in research/STATUS.md; compilation proves none of them.
