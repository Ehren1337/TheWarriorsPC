# D3D8LTCG 5233 recognition

Used the same way as `../../5849/ltcg`: only when the image has a D3D8LTCG
library and the reviewed `Direct3D_CreateDevice` body in `abi-variants.toml`
matches it uniquely. The rows here then become the image's D3D rows and
`layout.toml` is added to the parent's layout.

The library has the 5849 device record fields in a shorter record, the older
six-word fence and a device init that sets fewer dirty bits; `layout.toml` has
the offsets and where each was read. Its `SetRenderTarget` takes the viewport
to set after the targets as a third stack argument. The argument map lists that
slot as `viewport`: the title passes its own, and a call from the host passes
the whole target, which is what the API call without that argument sets.

The functions the 5849 set also lists for CopyRects, vertex shader creation and
deletion, PersistDisplay, SetRenderTargetFast and IsBusy are not linked in the
reviewed image. Both files come from one retail executable. This directory has
no game code or locations.
