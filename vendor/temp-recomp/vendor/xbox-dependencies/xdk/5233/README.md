# XDK 5233 library recognition

This set was derived from one retail executable whose XAPILIB, DSOUND, XONLINES
and CRT are 5233 and whose Direct3D library is D3D8LTCG 5233, and from three
programs on the same disc (a demo menu, a demo and a downloader) that link the
plain D3D8 5233 library. The scanner selects it from those library records and
does not alias other builds to it.

Every populated rule needs a unique complete masked body and its ordered callee
identities. Empty rules keep the runtime's names and leave the API unresolved,
so a game that needs one stops with an error. Rows identical to 5849 were kept
only where the 5849 rule itself matches the 5233 body. The sound, network and
controller rows were signed from the 5233 bodies: the 5849 sound rules match
the wrong one of several same-shaped wrappers here. Two buffer wrappers have the
same code down to their callees; they are told apart by their link order.

The parent's Direct3D rows describe the plain D3D8 library; `ltcg/` replaces
them for D3D8LTCG. Both keep their own device record and write their own command
stream, and the runtime reads both. The two have the same device record (checked
field by field in the plain bodies), so the parent layout repeats `ltcg/`'s
values. In both, `SetRenderTarget` takes a third stack argument, the viewport it
sets after the targets; the argument maps list it as `viewport`. The plain rows
were signed from the demo, with the reference title's names located by the
pairing tool and each body read: the internal routines take the device in ECX
as in 5344, the device init sets dirty bits 0x7F7F. The demo menu and
downloader do not link the vertex shader or stream APIs. `D3D_BlockOnResource`
is the 5849 body (the busy test and `D3D_BlockOnTime` below it are 5233's own);
`Lock2DSurface` calls it unless `D3DLOCK_NOOVERWRITE` is set. Without it the
runtime never learned that the demo menu writes its labels into the targets
it had drawn, and the labels stayed blank.

A callee written `[0x0, "0x0"]` is not compared. Three rows blank a helper whose
bytes belong to the title rather than the library: `D3DDevice_Swap` and
`XInputOpen` reach the thread-local last-error accessors, whose field offset follows
the title's TLS layout (+4 or +8 here), and `XInitDevices` reaches the
compiler's vector-constructor loop, which the game links from its own code and
the demo menu from the controller library.

`XGetDeviceEnumerationStatus` was signed from the demo menu (the downloader has
the same body; the game does not link it). The original reads the library's
USB driver, which the native `XInitDevices` never starts, so it was idle at
once; the menu waits on it and then counts its controllers.

The other three programs link sound methods the game does not. They were
signed from those programs and named from what the method below the wrapper
does: the listener or buffer 3D field it writes (the old layout: distance
0x68, rolloff 0x6C on the listener; cone angles 0x1C, cone outside volume 0x30,
distance 0x40, rolloff 0x44, Doppler 0x48 in the buffer's 3D record), the
headroom it subtracts from the volume, or the voice registers it reads
(`TEMP_DSoundVoiceProperties`). The buffer and stream `SetLFO`, `SetEG` and
`SetFilter` wrappers and the `GetVoiceProperties` ones are identical down to
the shared voice wrapper, so those rows name the voice method below it as
well. The game's `SetEG` reaches the same voice method and still matches.

The Tao Feng demo runs code on fibers. `SwitchToFiber` and `DeleteFiber` are
the 3925 to 4928 bodies.

Reviewed: device creation, targets, presentation, vertex shaders, streams,
fences, tile memory, gamma, the controller APIs, the buffer and stream audio
interfaces the title calls, and the socket layer. The online library is not
reviewed and stays unresolved.

One disc (four programs) was checked with this set. That does not establish other 5233 titles.
This directory has no game code, assets or title-specific hooks.
