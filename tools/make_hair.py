"""Makes data/hair.bin: the colours hair can have, and how thick and how glossy its strands are.

usage: python make_hair.py OPENVI_PSOLIB FOLDER OUT_FILE

FOLDER holds the members hair_color_database, hair_color_presets_database, hair_material_database, hair_material_presets_database,
hair_length_presets_database and hair_material_map_presets_database of
packs/packs/base/secondary_motion/material_databases, opened with OpenVI (they are encrypted in the archives; the strands themselves
are not); OPENVI_PSOLIB is OpenVI's folder openvi/psolib, whose rbf_decode reads them. The curves of the tables are kept as 16 values
from the root to the tip, which is how the game's shaders take them. No keys. Run it again when the game has been updated.
Layout: "LWH2", u32 colours, u32 presets, u32 materials, u32 material presets, u32 maps; a colour: u32 hash of its name, 16 x 3 u8 (sRGB); a preset:
u32 hash, 4 u16 colours (of the four kinds of strand), u16 how the average is used, u16 0; a material: u32 hash, f32 thickness (m), 16 u8
thickness, 16 u8 roughness, 16 u8 translucency; a material preset: u32 hash, 4 u16 materials, u8 fresnel, 3 u8 0; a map (how long
strands are, or of which kind, by their place on the head): u32 hash of its preset, u32 0 length or 1 kind, u64 its texture; then the names of
the colour presets and of the maps, each ended by a zero. src/characters/hair.cpp reads it.
"""
import os
import struct
import sys

sys.path.insert(0, sys.argv[1])
sys.path.insert(0, os.path.dirname(os.path.abspath(sys.argv[1])))
from rbf_decode import Rbf  # noqa: E402
import rpf9_namehash  # noqa: E402


class Raw(Rbf):
    """keeps the bytes of lists of numbers as they are"""
    def text(self, length):
        raw = self.data[self.pos:self.pos + length]
        self.pos += length
        return raw.decode('latin-1')


def joaat(s):
    x = 0
    for c in s.lower().encode():
        x = (x + c) & 0xFFFFFFFF
        x = (x + (x << 10)) & 0xFFFFFFFF
        x ^= x >> 6
    x = (x + (x << 3)) & 0xFFFFFFFF
    x ^= x >> 11
    return (x + (x << 15)) & 0xFFFFFFFF


def table(name):
    root = Raw(open(os.path.join(sys.argv[2], name), 'rb').read()).root()
    out = {}
    for item in root['_children'][0]['_children']:
        out[item['@key']] = {c['_name']: c.get('_value', c.get('_data', [k.get('_data', '') for k in c.get('_children', [])])) for c in item['_children']}
    return out


def curve(text):
    """y at 16 places of a curve of cubic pieces: 10 points, the last at x = 1 ends it"""
    raw = text.encode('latin-1').ljust(80, b'\0')
    p = [struct.unpack_from('<2f', raw, 8 * i) for i in range(10)]
    fine = []
    for piece in range(3):
        a, b, c, d = p[3 * piece:3 * piece + 4]
        for i in range(257):
            t, s = i / 256, 1 - i / 256
            fine.append(tuple(s * s * s * a[k] + 3 * s * s * t * b[k] + 3 * s * t * t * c[k] + t * t * t * d[k] for k in (0, 1)))
        if d[0] >= 1:
            break
    out = []
    for i in range(16):
        x = i / 15
        k = next((j for j in range(1, len(fine)) if fine[j][0] >= x), len(fine) - 1)
        (x0, y0), (x1, y1) = fine[k - 1], fine[k]
        out.append(y0 + (y1 - y0) * min(1, max(0, (x - x0) / (x1 - x0))) if x1 > x0 else y1)
    return out


def byte(v):
    return min(255, max(0, int(v * 255 + 0.5)))


colours, presets = table('hair_color_database'), table('hair_color_presets_database')
materials, kinds = table('hair_material_database'), table('hair_material_presets_database')
at = {k.lower(): i for i, k in enumerate(colours)}
mat = {k.lower(): i for i, k in enumerate(materials)}
maps = [(k, 0, v['LengthMapName']) for k, v in table('hair_length_presets_database').items()] + [(k, 1, v['TextureName']) for k, v in table('hair_material_map_presets_database').items()]
out = [b'LWH2' + struct.pack('<5I', len(colours), len(presets), len(materials), len(kinds), len(maps))]
for name, c in colours.items():
    steps = [c['Color%d' % i] for i in range(4)]
    ramp = b''
    for y in curve(c['ColorBezierPoints']):
        y = min(1, max(0, y)) * 3
        k = min(2, int(y))
        ramp += bytes(byte(steps[k][j] + (steps[k + 1][j] - steps[k][j]) * (y - k)) for j in range(3))
    out.append(struct.pack('<I', joaat(name)) + ramp)
missing = 0


def four(names, where):
    global missing
    got = [where.get(n.strip('\0').lower()) for n in names] + [None] * 4
    missing += sum(g is None for g in got[:4])
    first = next((g for g in got if g is not None), 0)
    return struct.pack('<4H', *[first if g is None else g for g in got[:4]])


for name, p in presets.items():
    out.append(struct.pack('<I', joaat(name)) + four(p['Colors'], at) + struct.pack('<2H', int(p.get('Average', 0)), 0))
for name, m in materials.items():
    row = struct.pack('<If', joaat(name), m.get('Thickness') or 0.00025)
    for what in ('Thickness', 'Roughness', 'Translucency'):
        scale = 1 if what == 'Thickness' else m.get(what, 1)
        row += bytes(byte(v * scale) for v in curve(m[what + 'BezierPoints']))
    out.append(row)
for name, p in kinds.items():
    out.append(struct.pack('<I', joaat(name)) + four(p['Materials'], mat) + bytes([int(p.get('FresnelScale', 255)), 0, 0, 0]))
for name, what, texture in maps:
    out.append(struct.pack('<2I', joaat(name), what) + rpf9_namehash.name_hash(texture.strip('\0'))[:8])
with open(sys.argv[3], 'wb') as f:
    f.write(b''.join(out))
    f.write(b'\0'.join(n.encode() for n in list(presets) + [m[0] for m in maps]) + b'\0')
print(len(colours), 'colours,', len(presets), 'presets,', len(materials), 'materials,', len(kinds), 'material presets;', missing, 'names not found')
