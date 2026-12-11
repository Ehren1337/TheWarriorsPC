# XDK 5455 library recognition

This set was derived from one retail executable whose XAPILIB, D3D8, DSOUND
and CRT are all 5455. The scanner selects it from that library record and does
not alias other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. Rows identical to 5849 were kept
only where the 5849 rule itself matches the 5455 body; the others were signed
from the 5455 bodies. Data locations come from instructions in the reviewed
bodies.

The D3D8 code is the 5849 code with a shorter device record. As with the 5849
D3D8LTCG set, the library keeps that record and writes its own command stream;
the runtime reads the record and walks the commands, so only the entries that
touch hardware, time or the host are replaced. `layout.toml` lists the moved
offsets and where each was read.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, the controller and file APIs, and the buffer audio
interface the title calls. Sound streams were not reviewed and stay
unresolved.

One title was checked with this set. That does not establish other 5455 titles.
This directory has no game code, assets or title-specific hooks.
