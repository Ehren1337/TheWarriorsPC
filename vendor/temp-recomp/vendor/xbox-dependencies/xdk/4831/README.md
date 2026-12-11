# XDK 4831 library recognition

This set was derived from one retail program whose XAPILIB, D3D8, DSOUND and
CRT are all 4831: the MechAssault demo (`Mech\Mech.xbe`) on the Brute Force
disc. The scanner selects it from those library records and does not alias
other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. All rows were signed from the
4831 bodies. The names were located with the pairing tool against Dead or Alive
Xtreme Beach Volleyball (4928) and the other titles here, and each candidate
was checked: the same bytes as the 4928 function, or what its body does. Only
names that the 4928 table or the plain D3D8 5233/5344/5455 tables populate
were signed, so the Direct3D entry points the 4928 table leaves to the original
library stay unresolved here too.

The Direct3D code is the 4928 code. The device init, the render and texture
state setters, device creation, targets, presentation, vertex shaders, streams,
fences, tiles, scissors and the depth bounds writer have the same bytes,
structure offsets included, so `layout.toml` keeps the 4928 values and
`abi-variants.toml` the 4928 argument maps (each verified against the full 4831
body by the scanner). Only callees two levels down differ, for example a helper
that computes the same index with other instructions.

A callee written `[0x0, "0x0"]` is not compared. Three rows blank a helper whose
bytes belong to the title rather than the library: `XInputOpen` and
`D3DDevice_Swap` reach the thread-local last-error accessors, whose field offset
follows the title's TLS layout, and `XInitDevices` reaches the compiler's
vector-constructor loop.

Several sound wrappers have the same code and are named from what the method
below them does: the buffer's 3D field it writes (minimum distance 0x34,
maximum distance 0x38, mode 0x3C), the listener's Doppler factor (0x70), the
mix bin headroom byte, or which create routine it calls (`DirectSoundCreateStream`
calls the stream create routine, not the one `IDirectSound_CreateSoundBuffer` calls).
`SetMixBins` and `SetMixBinVolumes` have the same code down to their callees;
they are told apart by their link order, as in 4928. The program has no
`.XTLID` section; the gamepad type record is found through `XInputOpen`.

Not linked by this program and left empty: the fiber calls, the CRI middleware
lock, `D3DDevice_SetGammaRamp`, `D3DDevice_GetVisibilityTestResult`,
`XInputGetCapabilities`, `IDirectSoundStream_SetEG` and several sound methods
the 4928 title calls. The five-byte interface thunks all have the same bytes;
each one here is named from the stream method it jumps to (the one the pairing
first offered for `IDirectSoundStream_SetEG` was the `SetMixBins` thunk).

One program was checked with this set. That does not establish other 4831
titles. This directory has no game code, assets or title-specific hooks.
