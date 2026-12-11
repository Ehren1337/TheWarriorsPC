# XDK 4928 library recognition

This set was derived from one retail executable whose XAPILIB, D3D8, DSOUND
and CRT are all 4928. The scanner selects it from that library record and does
not alias other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. Rows identical to 5849 were kept
only where the 5849 rule itself matches the 4928 body; the others were signed
from the 4928 bodies. Data locations come from instructions in the reviewed
bodies.

The D3D8 code is close to the 5849 code. Its device record has the 5849
fields, but it starts like the 4134 record (the time at 0x30 and the 4134 push
buffer ring), it keeps no depth pitch, no adjusted projection and no CPU copy
of the vertex program, and the device init selects only the FVF shader.
As with 5455 and the 5233 D3D8LTCG set, the library keeps that record and
writes its own command stream; the runtime reads the record and walks the
commands, so only the entries that touch hardware, time or the host are
replaced. `layout.toml` lists the offsets and where each was read.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, the controller and file APIs, and the buffer audio
interface the title calls, with `IDirectSound_GetSpeakerConfig`. The fiber
calls (`SwitchToFiber`, `DeleteFiber`) and the CRI middleware lock
(`ADXM_Lock`, `ADXM_Unlock`) have the same bodies as in 3925 and 4134; the lock
turns on the one-guest-processor mode, as for the other CRI titles. Tile
memory keeps the 5849 records, but the tile controller sits 0x160 after them,
not 0x168. `D3DDevice_LightEnable` and `D3DDevice_SetLight` have the 4134
bodies; `D3DDevice_SetMaterial` was signed from the 4928 body. The light
table, the enabled list and the material are in `layout.toml`, and the runtime
reads lighting from there for every table that names `CDevice_Material`.
Sound streams and the network library were not reviewed and stay unresolved.

One title was checked with this set. That does not establish other 4928 titles.
This directory has no game code, assets or title-specific hooks.
