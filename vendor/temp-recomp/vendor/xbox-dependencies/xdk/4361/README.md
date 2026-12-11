# XDK 4361 library recognition

This set was derived from one retail executable whose XAPILIB, D3D8, DSOUND,
XGRAPHC and CRT are all 4361. The scanner selects it from that library record
and does not alias other builds to it.

The 4361 D3D8 is the 4134 code with some device record fields moved (see
layout.toml), so the runtime treats it as a 4134 source device with these
offsets. Its controller code sits between 4134 and 4928 and keeps the older
error and report contracts; the controller type record is found from
XInputOpen's first call. DSOUND's stream class matches the later builds.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. Data locations come from
instructions in the reviewed bodies. The layouts were read from the same bodies.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, visibility results, lights and material, the
controller and file APIs, the buffer and stream audio
interface used by that executable.

One game was brought up with this set. That does not establish other 4361
titles. This directory has no game code, assets or title-specific hooks.
