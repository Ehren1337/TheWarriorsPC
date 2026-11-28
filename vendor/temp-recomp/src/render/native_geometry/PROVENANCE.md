# Native geometry provenance

These files retain the existing terms of the bundled XboxXBERecomp component. The accompanying [MIT notice](LICENSE) applies to material carried forward from that component.

| SDK header | Previous location in the bundled runtime |
| --- | --- |
| `input.h` | Draw input types from `runtime/gpu/vertex.h` |
| `resource.h` | `runtime/gpu/geometry_resource.h` |
| `record.h` | `runtime/gpu/geometry_record.h` |
| `vertex_fetch.h` | Packed vertex validation and HLSL from `runtime/gpu/native_vertex_fetch.h` |

The import manifest for revision `b3b8b9d9469a39f232601ed3aa81e2bf3846d904` lists `vertex.h`. Its later draw types also include project changes. The manifest does not list the other three headers. Repository history first adds `geometry_record.h` in `4cb1142` and both `geometry_resource.h` and `native_vertex_fetch.h` in `4a770d5`, with Ehren1337 recorded as the author of those commits. The extraction preserves that implementation and its licensing.
