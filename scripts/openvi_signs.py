"""Texts the maps put on signs: street names on traffic lights, headstones, plaques, rail and golf signs.

A map entity can carry an extension 0xf41297be with a list of texts (font, size, colour ...). The n-th text is
written on the n-th geometry of its model that uses the 'signs' shader: a quad whose texcoord0 runs 0..1 across and
0..height/width down. Fonts are the files under data/fonts/signfonts_metadata/signfonts: BMFont-like glyph tables;
the glyph atlas (a distance field, inside > 0.5) is a normal atlas texture named by the font's name hash."""
import struct

import numpy as np

import rpf9_namehash

SIGNS_SHADER = 0x8E0475A1
FONT_DIR = 'signfonts_metadata/signfonts/'
TEXTS = 0xF41297BE                    # entity extension type
TEXTS_BYTES = struct.pack('<I', TEXTS)
STAND_IN = 'overpassmedium'           # for a font hash no file has (0x2b6619ff, headstones)
LEFT = 0x8906C758                     # horizontal alignment; 0x1657144d: centred
WRAP = 0xDB4E5D09                     # words wrap at the box width; 0xb5095187: one line, shrunk to fit


def joaat(s):
    h = 0
    for c in s.lower().encode():
        h = (h + c) & 0xFFFFFFFF
        h = (h + (h << 10)) & 0xFFFFFFFF
        h ^= h >> 6
    h = (h + (h << 3)) & 0xFFFFFFFF
    h ^= h >> 11
    return (h + (h << 15)) & 0xFFFFFFFF


def _num(v):
    return int(v, 16) if isinstance(v, str) else int(v or 0) & 0xFFFFFFFF


def entity_texts(entity):
    """[[text, font, size, letter spacing, x, y, box width, line spacing, colour, left, wrap]] of a map entity."""
    out = []
    for x in entity.get('0xf17e7f28') or []:
        if not isinstance(x, dict) or _num(x.get('_type')) != TEXTS:
            continue
        for t in x.get('0xe1c9c164') or []:
            out.append([str(t.get('0xa829e9fe') or ''), _num(t.get('0x7b58e6a7')), float(t.get('0xa80cc854', 1)),
                        float(t.get('0x91384d57', 0)), float(t.get('0x420ac910', 0)), float(t.get('0x4f9009', 0)),
                        float(t.get('0x8899fbe0', 1)), float(t.get('0x54e9d68b', 1)), _num(t.get('0x1c389a17')),
                        int(_num(t.get('0xc59856d1')) == LEFT), int(_num(t.get('0xf9b3e658')) == WRAP)])
    return out


class Font:
    def __init__(self, name, data):
        def block(tag):
            at = data.find(bytes.fromhex(tag))
            size, ptr = struct.unpack_from('<II', data, at + 4)
            return at, size, ptr & 0xFFFFFFF
        self.atlas = int.from_bytes(rpf9_namehash.name_hash(name), 'little')
        at, size, ptr = block('3bc5e9d7')
        self.glyphs = {struct.unpack_from('<I', data, ptr + o)[0]: struct.unpack_from('<7f', data, ptr + o + 4)
                       for o in range(0, size, 32)}       # x, y, w, h, x offset, y offset, advance
        head = struct.unpack_from('<I', data, data.find(bytes.fromhex('16ec3187')) + 8)[0] & 0xFFFFFFF
        self.line, self.base, self.w, self.h = struct.unpack_from('<4I', data, head)
        self.kern = {}
        k = data.find(bytes.fromhex('cc3b39ac'))
        if 0 < k < at:
            size, ptr = struct.unpack_from('<II', data, k + 4)
            for o in range(0, size, 12):
                a, b, v = struct.unpack_from('<IIf', data, (ptr & 0xFFFFFFF) + o)
                self.kern[a, b] = v

    def place(self, text, spacing):
        """([(glyph, x)], width) of one line, in font pixels."""
        x, prev, out = 0.0, None, []
        for c in map(ord, text):
            g = self.glyphs.get(c)
            if g is None:
                prev = None
                continue
            x += self.kern.get((prev, c), 0)
            out.append((g, x))
            x += g[6] + spacing
            prev = c
        return out, max(0.0, x - spacing) if out else 0.0


def layout(text, font, height):
    """Glyph quads of one text: (n, 8) of u0, v0, u1, v1 on the sign and s0, t0, s1, t1 in the atlas."""
    s, _, size, spacing, dx, dy, box, line, _, left, wrap = text
    px = size / 1024.0                                   # one font pixel, in sign widths
    spacing /= max(size, 1e-3)                           # given in 1/1024 of the sign, not in font pixels
    if not wrap:
        dx = dy = 0.0                                    # the one-line mode ignores the offsets
    if all(len(w) < 2 for w in s.split(' ')):            # W O O D: one name
        wrap = 0
    lines = []
    for para in s.replace('\r', '').split('\n'):
        if not wrap:
            lines.append(para.strip())
            continue
        cur = ''
        for word in para.split(' '):                     # runs of spaces are kept: they place the arrows
            grown = cur + ' ' + word if cur else word
            # 1.05: the longest hand-placed second lines of street signs measure 0.985 in a box of 0.95
            if word and cur.strip() and font.place(grown.strip(), spacing)[1] * px > box * 1.05:
                lines.append(cur.strip()); cur = word
            else:
                cur = grown
        lines.append(cur.strip())
    lines = [font.place(l, spacing) for l in lines]
    widest = max([w for _, w in lines] or [0])
    if not wrap and widest * px > box > 0:
        px *= box / (widest * px)
    step = font.line * (line or 1)
    top = height * (0.5 - dy) - (font.line + step * (len(lines) - 1)) * px / 2
    out = []
    for i, (glyphs, width) in enumerate(lines):
        x0 = ((1 - box) / 2 if left else 0.5 - width * px / 2) + dx
        y0 = top + i * step * px
        for (x, y, w, h, ox, oy, _), at in glyphs:
            u0, v0 = x0 + (at + ox) * px, y0 + oy * px
            u1, v1 = u0 + w * px, v0 + h * px
            a, b, c, d = max(u0, 0), max(v0, 0), min(u1, 1), min(v1, height)      # cut at the sign's edges
            if a < c and b < d:
                k = 1 / px
                out.append((a, b, c, d, (x + (a - u0) * k) / font.w, (y + (b - v0) * k) / font.h,
                            (x + (c - u0) * k) / font.w, (y + (d - v0) * k) / font.h))
    return np.array(out, np.float32).reshape(-1, 8)


class Fonts:
    """The sign fonts by the hash the maps name them with, read on first use."""

    def __init__(self, browser, paths):
        self.browser, self.loaded = browser, {}
        self.paths = {joaat(path.rsplit('/', 1)[-1]): path for path in paths}

    @staticmethod
    def find(rows):
        """The paths of the font files among the archives' (path, entry) rows."""
        return [path for path, _ in rows if FONT_DIR in path]

    def get(self, key):
        if key not in self.paths:
            key = joaat(STAND_IN)
        if key not in self.loaded:
            font = None
            if key in self.paths:
                node = self.browser.resolve(self.paths[key])
                font = Font(self.paths[key].rsplit('/', 1)[-1], node.archive.read(node.entry))
            self.loaded[key] = font
        return self.loaded[key]


def _faces(count, triangles):
    """The vertex index arrays of a geometry's connected pieces: a tee marker has the same board on its four sides."""
    root = list(range(count))

    def find(a):
        while root[a] != a:
            root[a] = root[root[a]]
            a = root[a]
        return a
    for a, b, c in np.asarray(triangles).tolist():
        root[find(b)] = find(a)
        root[find(c)] = find(a)
    pieces = {}
    for v in range(count):
        pieces.setdefault(find(v), []).append(v)
    return [np.array(p) for p in pieces.values() if len(p) >= 3]


def sign_part(text, fonts, positions, normals, uvs, triangles):
    """(atlas hash, colour, positions, normals, uvs, triangles) of a text on a sign geometry, or None."""
    font = fonts.get(text[1])
    if font is None:
        return None
    P, N, ST = [], [], []
    for face in _faces(len(positions), triangles):
        uv = np.asarray(uvs, np.float64)[face, :2]
        m, _, rank, _ = np.linalg.lstsq(np.c_[uv, np.ones(len(uv))], np.asarray(positions, np.float64)[face], rcond=None)
        quads = layout(text, font, float(uv[:, 1].max() + uv[:, 1].min()))
        if rank < 3 or not len(quads):
            continue
        u, v = quads[:, [0, 2, 2, 0]], quads[:, [1, 1, 3, 3]]
        P.append(np.stack([u, v, np.ones_like(u)], -1).reshape(-1, 3) @ m)
        ST.append(np.stack([quads[:, [4, 6, 6, 4]], quads[:, [5, 5, 7, 7]]], -1).reshape(-1, 2))
        n = np.asarray(normals, np.float64)[face].mean(0)
        N.append(np.repeat(n[None] / max(np.linalg.norm(n), 1e-6), len(P[-1]), 0))
    if not P:
        return None
    pos, st, n = np.concatenate(P), np.concatenate(ST), np.concatenate(N)
    tri = (np.arange(len(pos) // 4)[:, None, None] * 4 + np.array([[0, 1, 2], [0, 2, 3]])).reshape(-1, 3)
    c = text[8]
    return (font.atlas, (c & 255, c >> 8 & 255, c >> 16 & 255), pos.astype('<f4'), n.astype('<f4'), st.astype('<f4'),
            tri.astype('<u4'))
