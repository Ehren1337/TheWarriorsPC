# XDK 4134 library recognition

This set was derived from one retail executable whose XAPILIB, D3D8, DSOUND,
XGRAPHC and CRT are all 4134. The scanner selects it from that library record
and does not alias other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. Data locations come from
instructions in the reviewed bodies. The layouts were read from the same bodies.

As on 3925, the library keeps its own device record and writes its own command
stream. The runtime reads that record and walks the commands, so only the few
entries that touch hardware, time or the host are replaced. Draws, texture,
render-state and pixel-shader setters stay original.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, the controller and file APIs, and the 4134 buffer
audio interface. Audible buffer filters, oscillators and envelopes, recorded push
buffers, device reset and the last device release are refused with an error.
Sound cones are ignored.

One game reaches controllable play with this set. That does not establish other
4134 titles. This directory has no game code, assets or title-specific hooks.
