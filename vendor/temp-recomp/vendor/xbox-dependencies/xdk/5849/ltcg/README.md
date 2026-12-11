# D3D8LTCG 5849 recognition

A game that links D3D8LTCG gets a Direct3D library the compiler specialized for
that game. Arguments move to registers or disappear, setters are inlined into
game code and the linked functions differ, so the rows in `../signatures.toml`
do not describe it.

The scanner uses this folder only when the image has a D3D8LTCG library and one
of the reviewed `Direct3D_CreateDevice` bodies in `abi-variants.toml` matches it
uniquely. It then replaces every D3D row of the parent with the rows here and
writes `xdk_library = "ltcg"` into the game's config, which adds `layout.toml`
to the parent's layout. Other D3D8LTCG images keep the parent's rows.

Such an image is supported the way 3925 and 4134 are: the original library keeps
its device record and writes its command stream, and the runtime reads both. The
device record has the ordinary 5849 fields. Inlined library code in the game
therefore works without being recognized.

`signatures.toml` lists the API contract of each function (arguments and stack
bytes) and the data locations. `abi-variants.toml` has the reviewed complete
bodies with the place of every argument, from three retail executables so far. A
body the compiler specialized differently, or one whose callees differ, needs
its own variant, with its data locations when they moved. Where a title inlined
the texture stage setters, `TEMP_D3DRestoreStateMetadata` (a library-internal
function) locates `D3D_DeferredTextureState`; where it links no input-table
selection, the device initialization `TEMP_D3DDeviceInit` locates
`D3D_VertexInputShader`. Neither is replaced. To support another D3D8LTCG game,
review its bodies and add them as variants.

Push buffers the game records are replayed with their fixups and jumps. Not
supported, with an error: nested recording, a clear or copy inside a recorded
push buffer, and images that link SetLight, LightEnable or SetMaterial. This directory has no game code or locations.
