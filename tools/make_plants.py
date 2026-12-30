"""Makes data/plants.bin: which pictures the cards of plants far away show, and where the plant is in them.

usage: python make_plants.py TABLE OUT_FILE

TABLE is the member data/data/metadata/impostertiledtextureinfo, opened with OpenVI (it is encrypted in the archives). Kept for every
plant: the 64-bit hash of its name, centre, radius, up axis and the numbers of its three textures. No pictures, no keys.
Run it again when the game has been updated. Layout: "LWP1", u32 count, then 52 bytes each (u64, 4 f32, u32, 3 u64); src/materials/special.cpp.
"""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
n, = struct.unpack_from('<H', d, 0x38)
rows = sorted(struct.unpack_from('<QQ4fQ3Q', d, 0x40 + 64 * i) for i in range(n))
with open(sys.argv[2], 'wb') as f:
    f.write(b'LWP1' + struct.pack('<I', n))
    for name, _, x, y, z, r, axis, *tex in rows:
        f.write(struct.pack('<Q4fI3Q', name, x, y, z, r, axis, *tex))
print(n, 'plants')
