"""Makes data/weathermaps.bin: where on the map the game's weather masks lie (where the air is polluted, where lamps light the night).

usage: python make_weathermaps.py TABLE OUT_FILE

TABLE is the member data/data/weathermaps, opened with OpenVI (it is encrypted in the archives; the masks themselves are not). Kept for
every map: the hashes of its name, its texture and its four channels' names, what a channel's darkest and brightest value stand for, the
box it covers in metres and the value outside. No pictures, no keys. Run it again when the game has been updated.
Layout: "LWW1", u32 count, then 88 bytes each (6 u32, 4 f32 low, 4 f32 high, 2 f32 from, 2 f32 to, 4 f32 outside); src/formats/timecycle_files.cpp.
"""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
rows = []
for at in range(0x50, len(d) - 0x9F, 0xA0):
    name, tex, r, g, b, a = struct.unpack_from('<6I', d, at)
    f = struct.unpack_from('<34f', d, at + 24)
    if not name or f[6] != 1 or not f[22] > f[18]:
        break
    rows.append(struct.pack('<6I16f', name, tex, r, g, b, a, *f[10:18], f[18], f[19], f[22], f[23], *f[26:30]))
with open(sys.argv[2], 'wb') as f:
    f.write(b'LWW1' + struct.pack('<I', len(rows)) + b''.join(rows))
print(len(rows), 'maps')
