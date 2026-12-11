# XDK 5344 library recognition

This set was derived from one retail executable whose XAPILIB, D3D8, DSOUND,
XACTENG and CRT are all 5344 (Burnout 2: Point of Impact). The scanner selects
it from that library record and does not alias other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. The rows were signed from the
5344 bodies after each address was paired with a 5455 or 5233 body (Medal of
Honor: Rising Sun, Brute Force), or named from its own code where the stub
wrappers are too alike to pair (see below). Data locations come from
instructions in the reviewed bodies.

The D3D8 code is the 5455 code with a record 0x10 shorter. As with the 5455
set, the library keeps that record and writes its own command stream; the
runtime reads the record and walks the commands, so only the entries that
touch hardware, time or the host are replaced. `layout.toml` lists the moved
offsets and where each was read.

DSOUND: the executable has no DSOUND export ids, and many of the
IDirectSoundBuffer wrappers are the same bytes calling different methods. Each
was named from the method it reaches: the record field it writes, the voice
register it reads, or its place among the wrappers of the same object.
`TEMP_DSoundVoiceProperties` is the voice method `GetVoiceProperties` reaches
(XACT calls it on buffers and streams); `TEMP_DSoundVoicePitch` the one
`SetPitch` reaches. `SetMixBins` is the wrapper that falls back to the default
bins, `SetMixBinVolumes` the one that only stores volumes.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, the controller and file APIs, every DSOUND entry
the title's code and its XACT engine call, and the sound stream class (its
constructor stores both vtables; the methods are its vtable entries). Burnout 2
links no `D3DDevice_PersistDisplay` or `D3DResource_IsBusy`; those rows are
empty.

`TEMP_D3DHdtvClock` is the display driver routine that sets the GPU pixel
clock when a swap applies a 480p, 720p or 1080i mode (its three clock words
are part of the row). Burnout 2 takes 480p, which the runtime reports as
available, and reaches it on its first swap. The 4928, 5233, 5455 and 5849
libraries have the same routine; their tables do not name it yet.

One title was checked with this set. That does not establish other 5344 titles.
This directory has no game code, assets or title-specific hooks.
