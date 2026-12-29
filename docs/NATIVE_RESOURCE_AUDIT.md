# Native resource audit

Development by suvyy.

## Read-only evidence

The existing native reader is implemented in native_collision_preview.h and native_collision_decode.h. These observations describe the supported reader paths. Synthetic tests exercise the decoder. They do not establish a complete game writer specification.

| Resource | Existing reader path |
| --- | --- |
| Version 2 | Embedded bound pointer at resource offset 0xC8 |
| Version 3 | Fragment pointer at 0x10, then physics bound pointer at fragment offset 0x20 |
| Version 4 | Drawable pointer array at 0x30, then bound pointer at drawable offset 0xC8 |
| Version 6 | Root bound at offset zero |

Pointers are resolved through the resource reader. They are not raw file offsets. The bound reader checks the kind byte at 0x10, maximum bounds at 0x20 and minimum bounds at 0x30. Composite bounds use child and transform pointers at 0x70 and 0x78 and a count at 0x9A. The decoder limits nesting and geometry size.

The material identifier combines fields at 0x4C and 0x5C for supported primitive kinds. Unknown IDs are retained. Undocumented flag bits remain unverified.

## Writer boundary

LWResource v1 is an original editor format documented in WORLD_DEVELOPMENT.md. Its round-trip tests cover project assets only. A native game writer still needs independently validated pointer relocation, allocation, alignment, version and container rules. No original archive is opened for writing.
