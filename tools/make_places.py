"""Makes data/places.bin: where in the game's archives each file lies, so that nobody has to make tables of contents first.

usage: python make_places.py GAME_FOLDER OUT_FILE [TABLES_FOLDER]

Reads the tables that OpenVI makes (tools/make_tables.py) and keeps, for every file: the 64-bit hash of its name, place, sizes and
type. Nothing of the files themselves, no keys, and of the encrypted ones only that they are. Goes with one version of the game:
an archive is known by a checksum of its first 64 bytes. Run it again when the game has been updated. Needs numpy.
Layout: src/world/places.cpp.
"""
import os
import struct
import sys
import zlib

import numpy as np

NAME, ENCRYPTION = 0x73BCB72DCE74F11F, 0x286030A358A789FB
RESOURCE, WIDE, COMPACT = 0xBA180AFB232D1B4B, 0x33F70DFAF2C50989, 0x4EAA16DD829995BC
NAMED, ENCRYPTED, NOWHERE = 1, 2, 4


def fnv(data):
    h = 14695981039346656037
    for b in data:
        h = (h ^ b) * 1099511628211 & 0xFFFFFFFFFFFFFFFF
    return h


def columns(b):
    """rows, {column hash: (value of each row, which rows have none)}"""
    second, = struct.unpack_from('<I', b, 8)
    n1, size2, count, trailing, rows = struct.unpack_from('<HIHHI', b, 26)
    w, a = b[44], b[45] & 1
    mask = ~15 if a else ~7
    s2 = (64 + 8 * n1 + 8 * a + 7) & mask
    at = (s2 + size2 + 8 * a + 7) & mask
    main = count - trailing
    index = (at + 24 * count + w - 1) & ~(w - 1)
    values = (index + w * rows * main + 7) & ~7
    index2 = (second + w - 1) & ~(w - 1)
    values2 = (index2 + w * rows * trailing + 7) & ~7
    out = {}
    for c in range(count if rows else 0):
        key, = struct.unpack_from('<Q', b, at + 24 * c)
        if key not in (NAME, ENCRYPTION, RESOURCE, WIDE, COMPACT):
            continue
        start, size = struct.unpack_from('<IH', b, at + 24 * c + 12)
        tail = c >= main
        n = trailing if tail else main
        i = np.frombuffer(b, {1: 'u1', 2: '<u2', 4: '<u4'}[w], rows * n, index2 if tail else index)
        i = i.reshape(rows, n)[:, c - main if tail else c].astype(np.int64)
        base = (values2 if tail else values) + start
        none = (w < 4) & (i == (1 << 8 * w) - 1) | (base + (i + 1) * size > len(b))
        i = np.where(none, 0, i)
        out[key] = np.frombuffer(b, 'u1', (int(i.max()) + 1) * size, base).reshape(-1, size)[i], none
    return rows, out


def words(v, kind, first, n):
    return np.ascontiguousarray(v[:, first:first + n * np.dtype(kind).itemsize]).view(kind)


def places(b):
    rows, c = columns(b)
    z = lambda t: np.zeros(rows, t)
    name, offset, stored, decoded, system = z('<u8'), z('<u8'), z('<u8'), z('<u8'), z('<u8')
    version, flags = np.full(rows, 255, 'u1'), np.full(rows, NOWHERE, 'u1')
    for key in (COMPACT, WIDE, RESOURCE):                  # the later one counts, as in rpf9.cpp
        if key not in c:
            continue
        v, none = c[key]
        if key == RESOURCE:
            q = words(v, '<u4', 0, 4).astype('<u8')
            s = q[:, 0] & 0x7FFFFFF0
            got = 16 * q[:, 3], 16 * q[:, 2], s + (q[:, 1] & 0xFFFFFFF0), s, v[:, 16]
        elif key == WIDE:
            q = words(v, '<u8', 0, 3)
            got = 16 * q[:, 0] & 0xFFFFFFFFFF0, 16 * q[:, 1] & 0xFFFFFFFFFF0, q[:, 2] & (1 << 44) - 1, z('<u8'), np.full(rows, 255, 'u1')
        else:
            q = words(v, '<u4', 0, 2).astype('<u8')
            got = 16 * q[:, 1], 16 * q[:, 0], words(v, '<u8', 8, 1)[:, 0] & (1 << 48) - 1, z('<u8'), np.full(rows, 255, 'u1')
        for to, new in zip((offset, stored, decoded, system, version), got):
            to[~none] = new[~none]
        flags[~none] &= ~np.uint8(NOWHERE)
    if NAME in c:
        v, none = c[NAME]
        name[~none] = words(v, '<u8', 0, 1)[:, 0][~none]
        flags[~none] |= NAMED
    if ENCRYPTION in c:
        flags[~c[ENCRYPTION][1]] |= ENCRYPTED
    return name, offset, stored, decoded, system, version, flags


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    game, out = sys.argv[1:3]
    folder = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.expanduser('~'), '.cache', 'openvi', 'toc')
    archives = {}
    for root, _, files in os.walk(game):
        for f in sorted(files):
            if f.endswith('.rpf'):
                archives.setdefault(f[:-4], os.path.join(root, f))
    made = []
    for name, path in sorted(archives.items()):
        with open(path, 'rb') as f:
            head = f.read(64)
        tables = sorted(f for f in os.listdir(os.path.join(folder, name)) if f.endswith('.toc.bin'))
        data = [open(os.path.join(folder, name, f), 'rb').read() for f in tables]
        if int(tables[0][:12], 16) or data[0][:64] != head:
            sys.exit(f'{name}: its tables are of another version of the game')
        parts = [places(b) for b in data]
        whole = [np.concatenate([p[k] for p in parts]) for k in range(7)]
        offset, stored, decoded, system = whole[1:5]
        assert not ((offset | stored | system) & 15).any() and (offset >> 44 | stored >> 36 | system >> 36 | decoded >> 48 == 0).all()
        # one byte of every row after the other: like lies beside like, which packs better
        planes = [np.ascontiguousarray(a.astype('<u8')).view('u1').reshape(-1, 8)[:, :n].T.tobytes()
                  for a, n in ((whole[0], 8), (offset >> 4, 5), (stored >> 4, 4), (decoded, 6), (system >> 4, 4))]
        blob = b''.join(struct.pack('<QI', int(f[:12], 16), len(p[0])) for f, p in zip(tables, parts))
        blob += b''.join(planes) + whole[5].tobytes() + whole[6].tobytes()
        packed = zlib.compress(blob, 9)
        made.append(struct.pack('<B', len(name)) + name.encode() + struct.pack('<QIIII', fnv(head), len(tables), len(whole[0]), len(blob), len(packed)) + packed)
        print(f'{name}: {len(tables)} tables, {len(whole[0])} files, {len(packed) / 1e6:.1f} MB')
    with open(out, 'wb') as f:
        f.write(b'LWP1' + struct.pack('<I', len(made)) + b''.join(made))
    print(os.path.getsize(out), 'bytes')


if __name__ == '__main__':
    main()
