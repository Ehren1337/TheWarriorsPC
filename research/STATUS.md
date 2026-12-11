# The Warriors bring-up

## Bundled SDK 639b0ca rebuild (2026-11-28)

Build.bat rebuilt the current executable 84978fca1cc5 with the bundled temp-recomp SDK 639b0ca. See build/retail/build-receipt.json.

- Boot. The matching retail disc opened and the Story menu rendered.
- Menus. The Story menu accepted the isolated test profile.
- Loading. The opening scene for New Blood completed.
- Beginning gameplay. The movement tutorial rendered with the playable character and yellow objective marker.

The earlier entry below describes a previous build.

## Bundled SDK rebuild (2026-11-28)

Build.bat rebuilt the current executable 392baac1d985 with the bundled temp-recomp SDK 0ef1e81. See build/retail/build-receipt.json.

- Boot. The retail disc opened and the autosave warning rendered.
- Menus. The Story menu accepted the isolated diagnostic profile.
- Loading. Coney Island's first mission, New Blood, loaded.
- Beginning gameplay. The first movement tutorial rendered with the playable character and yellow objective marker.

The earlier entry below describes a previous build.

Raw reports, captures, fixtures and archives referenced below are local research
evidence and are excluded from Git. This repository tracks the summary notes;
it does not distribute the original game or a native executable.

Current build `cd106459` uses the current shared SDK and renderer. A protected
185-second peer check reaches title/profile menus, Story, the first mission,
movement/following camera and manual camera. It returns to the world after
pause/resume inputs, exits 0 without guest faults and preserves all 13 protected
files, including normal saves/cache and the existing diagnostic profile.

The clean 125..150-second world interval measures **60.01 completed renderer
presents/sec** with the existing 60 cap. At 152 seconds, private commit is
658,628,608 bytes and working set is 310,661,120 bytes. These are mean renderer
throughput and process-memory observations, not a speedup, frame-pacing or
memory-saving comparison. Current receipt: `shared-renderer-current.json`.

Pause/resume screenshots hit fade transitions; the static pause menu was not
visually qualified in this peer run. The earlier `7893690d` build accepted the
initial markers and light attacks; that evidence is historical. Extended
combat/campaign testing remains deferred, as requested. Representative beginning
gameplay is sufficient for this bring-up.

## Exact input and current build

- North American retail, title ID `5454009B`, certificate version3, XDK5849.
  Certificate version is not an independently verified disc revision.
- XBE SHA256 `559537117b6a05074c89b4ae519d2b3b5ea6aa2bad88adb3f2e9883afc2109db`.
  Only default.xbe was extracted by the tools; the runtime reads the original ISO
  directly and the game maintains its normal utility cache.
- Current executable `build/retail/Release/warriors_retail.exe`, SHA256
  `cd106459af7b94c6fbe4ac2ef67a172f7481faf18d34aebb261cf2b524d411e8`. The incremental build receipt guards609 maintained
  and generated input hashes before/after build; no clean-build claim.
- Automatic scan:202/263 function entries,26/28 data;128 generated partitions.
  No manual runtime bindings or generated C++ edits.
- Stable launcher `Play The Warriors.bat`; manual instance/hdd8, owned diagnostics
  instance/hdd7. One current game build. Existing original inputs/saves preserved.

## Observed milestones

The table and detailed performance/combat notes below retain the earlier
`7893690d` qualification. The current shared-renderer peer result above is
authoritative for `cd106459`.

| Milestone | Evidence and limits |
| --- | --- |
| Controller-free boot | Earlier20-second ordinary-input build sampled all four XInput ports disconnected. Input code is unchanged; physical hot-plug and keyboard gameplay have not been separately exercised. |
| Intro | Earlier80-second ordinary-input run passes the former audio failure and displays opening cinematic/train-credit frames. Current build advances through startup with explicit owned controller replay. |
| Main menu | Story, Extras and Quick Rumble visually inspected. A150-second interactive run exits0 without a guest fault or forced stop. Its binary and replay are retained in checkpoints.zip. |
| Profile | Previous build created nameA/default initial calibration and subtitles; actual profile.dat and SaveMeta.xbx were written in diagnostic hdd7. Current build loads A. No manual save-file edits. |
| Story / level identification | Story's opening and level introduction display. Previous pause UI identified1A Coney / New Blood. |
| World / movement | Current world and movement tutorial visually inspected at156.95,187.11 and214.85seconds. Left-stick input moves Rembrandt across the yard; camera follows. |
| Tutorial / combat | Next run triggers movement/camera markers, the next scene and Basic Attacks. X light attacks advance the tutorial to A heavy attacks. Heavy attacks and subsequent objectives are unverified. |

`gameplay-probe.json` pins the current binary and observations. The165..235-second
world/movement window completed4196 renderer presents in69.954seconds: **59.98/sec**
with the existing60 cap. This is mean renderer throughput, not per-frame timing,
1% lows, unique-game-frame cadence or a measured before/after improvement.
At214.85seconds, process private commit was697,438,208bytes and working set
315,506,688bytes; these are not GPU-memory or leak measurements.

`beginning-gameplay.json` records the second run and visually checked tutorial
transitions. Its short light-attack interval completed 1,253 presents in
20.903 seconds: **59.94/sec**. Both results are consistent with the existing cap;
neither establishes frame pacing or a minimum FPS. The additional read-only
screenshots match the exact owned process image, PID and creation time.

`beginning-gameplay.json` and its archive retain the accepted light-attack run
with 1,490 counter observations. The first world run's 1,486 observations are
archived separately. Helper source pins stayed unchanged during those runs.
The latest raw follow-up contains 2,118 observations and ended normally at the
user's request after 426 seconds. Its timed navigation missed a movement marker,
so it adds no combat milestone. `followup-close.json` records that distinction.
`first-mission-probe.json` is historical evidence for the prior routing refusal;
that run and the current world run are archived separately in checkpoints.zip.
Early large-pool allocation retries remain in logs. ISO checks use size/mtime and
read-only access, not a full-disc hash.

## Shared fixes and verification

The original calculated-data constructor distinguishes ownership from spatial
processing. Multipass flags take precedence over spatial flags. Native voices
now own selected copies, consume original Q6 attenuation/pitch behavior and expose
the full non-spatial properties record, including the original query quirk.
Actual spatial FIR remains unsupported; those submissions reject before mutation.

SetPlayRegion and StopEx have complete wrapper/deep-callee identities with constant
fallback disabled and export ids retained. Default zero-rate envelope release is
retired by the production mixer, including waveform restart. Scheduled stops and
custom envelopes remain unsupported. The previous custom stream-envelope success
stub now refuses so it cannot silently retain default settings. Release timing is
a software model, not console-cycle qualification. See calculated-audio.md.

Focused checks pass against exact lifted SDK routines:3072 accepted calculated
cases and1024 implicit-filter refusals before mutation,
8 constructor/class cases,256 absent-record cases,512 play regions,64 immediate
stops and20 default release/waveform mixer cases, plus previous flag/pitch/query,
factory/format, mode/cursor, CPU-state and ownership guards. Real routing now
consumes mono mix inputs in dependency order with strong target references and
proper reset/teardown.192002 frequency conversions,4 factory defaults,1024 route
cases and10240 custom/default bin selections match original CPU routines. Actual
production PCM/stream tests verify mixing, gains, isolation, progress and callbacks.
See audio-routing.md for controlled boundaries and unsupported operations.
The full122 scanner/compiler checks pass. Eight independent wrapper/callee
mutations across the two added API identities refuse recognition. Original fixture
bodies are unchanged across regeneration; earlier partition hashes are retained.

Earlier shared ABI identity-MOV, gamma convention, XPP lookup, real XAudio2 sample
clock, stream factory/reference identity, PCM/ADPCM format and signed-pitch fixes
remain. Source/payload addresses live only in game-owned research fixtures.
No audio-fidelity, filter/reverb, console pixel-parity or gameplay FPS claim.
Voice storage is1432bytes versus1392 previously, plus optional68-byte calculated
storage and allocation bookkeeping; no measured memory-saving claim.

The Crime Life scan preserves nonzero bindings and its config. Its existing
bundled build also passes startup, Outlaw Crib beginning world/movement/camera
and pause/resume; normal saves/cache stay unchanged. It was not rebuilt with the
newer shared audio changes, so this is not a peer integration qualification.
Black, Urbz and Riddick input folders are currently absent; their earlier scans
remain historical evidence. The bring-up used no agents or Git commits/pushes;
repository publication is a separate, explicitly requested step.

## Next required behavior

The requested boot/menu/level/representative beginning-gameplay bring-up is
verified through light attacks. The user clarified that extended gameplay is
not required; further Warriors gameplay tests are deferred. Full level completion,
later levels, physical-controller hot-plug and direct keyboard gameplay remain
unverified. Preserve the profile and current output; no further build is needed.

The derived static PE and closed Ghidra analysis are under
build/retail/checks/audio-analysis. checkpoints.zip retains earlier non-dump
evidence and one latest archived owned failure dump; crash-archive.json records
verified cleanup. The pre-existing00.52.14 dump was left untouched. The prior
routing-failure dump was archived/verified and its raw duplicate removed; current
run produced no dump.

## 2026-11-30 Native movie frame wait for the intro

The intro movie kept one game thread fully busy. It runs a tight retry loop
(`mov ecx,[edi+0x4C]; push ecx; call; test eax,eax; jnz`) around the movie
player's frame check, a later revision of the player PGR and Surf use. Each
pass reads the rdtsc-based millisecond clock, pumps sound, may service reads
under a zero-timeout try-lock, and returns 1 until the next frame is due.

The SDK now recognizes this revision structurally (frame check, clock, lock
wrappers and the 13-byte caller shape). The original check still runs on
every pass. Only when that pass measured the next frame at least 2 ms away
and returned 1 does the host sleep one 250 us quantum, never past the due time.

| Intro, XDK 5849 build | Before | After |
| --- | ---: | ---: |
| Average logical CPUs busy, 112-127 s | 1.00-1.05 | 0.063 |
| System CPU utilization (24 logical) | 4.2% | 0.26% |
| Working set, average | 175.7 MiB | 175.5 MiB |
| Tracy frames, 100-110 s | 301, 30.0 FPS | 301, 30.0 FPS |
| Frame interval p50 / p99 / max | 33.02 / 34.53 / 34.66 ms | 33.02 / 34.65 / 34.71 ms |
| DirectSound cursor reads | 231/s | 232/s |

Screenshots at 30, 60, 90, 105, 115 and 122 s show the same intro frames as
before. Audio was not checked by ear.
