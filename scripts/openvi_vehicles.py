"""Materials of vehicle props (covered boats, wrecks, scrap parts): shaders standard_vehicle_2lyr_prop and relatives.

Such a part has no colour texture (its slots hold masks). Every vertex carries a material number, colour0.a x 255, and
the game looks the material up in a table it builds from PRES files (resource version 11), all found by name (joaat):

  prop name (murmur3 64) -> vehicle_metadata/*: record 0xf9749148, list 0x8856f65a has the prop, 0xcff74a31 names its kit
  kit: record 0xf14244fd (name 0xe6e17f14), list 0x78476477 = its colour sets; each has 0x2efff0ae, one entry a material:
      0x4f9f7603 colour, 0x96479496 clear coat, and names (0x5625e5d2) the list in 0x9ac2b332 with the surfaces:
      0x4e3e21e7, 0x8576d517 surface, 0x2cc72f7c how its top layer shines (stale where the surface has its own)
  colour 0xf1379639: a fixed colour 0x5bdc13e3 (0xAABBGGRR), or where that is black, a row 0x9bdd4c51 and layer 0x09714f5c
      of the ramp texture (fbc2b8d31c2f4684); 0xc8313558 / 0xadb52ec3 row and layer of the same colour worn (a second
      pair, 0xaa45174e / 0xbc3d1f2b, for surfaces that set 0x78b545dd)
  shine 0x307f162c: metalness 0xf763652d..0x09dd33c1, roughness 0xe4be3b70..0x26e5d460; the part's map picks between
  clear coat 0x2b84f07e: 0xf6d2a18e there is one, 0xf0310a8b how much, 0xc5cb49ba its roughness
  surface 0x9e4de959: 0x2cc72f7c how it shines, 0xe9aaa040 -> 0x1b1a2e6c, six kinds of wear 0xedad007e -> 0xcc518af0, whose bytes 27.. weigh the
      wear painted on the vertices, 0x993a1850 -> 0xfe5d32e7 (from..to: how worn), 0x879774bd / 0x02a27216 -> 0x3539c333
      (weights and tiling of the wear masks)

The game rolls dice for the kind of wear, for the place in each from..to range and for each vehicle's age; the map says
nothing about them, nor about which colour set an entity shows. Here the model's name picks the kind, the ranges stand at
their middle and the viewer's slider is the age."""
import json
import os
import struct
import zlib

METADATA = 'packs/packs/base/data/vehicles/vehicle_metadata/'
CATALOGUE = 'data/#d558a75e9e420947'
VERSION = 5
GREY = 0x6E6E6E
DEFAULT = 0xE4DF46D5                    # joaat('default')
# record types read by name -> the members kept
KINDS = {
    0xF1379639: ('0x5bdc13e3', '0x9bdd4c51', '0x9714f5c', '0xc8313558', '0xadb52ec3', '0xaa45174e', '0xbc3d1f2b'),
    0xE50EFCDE: ('0x8d7d1121',),
    0x307F162C: ('0xf763652d', '0x9dd33c1', '0xe4be3b70', '0x26e5d460'),
    0x2B84F07E: ('0xf6d2a18e', '0xf0310a8b', '0xc5cb49ba'),
    0x9E4DE959: ('0x96479496', '0xe9aaa040', '0x78b545dd', '0x2cc72f7c'),
    0x1B1A2E6C: ('0xedad007e',),
    0xCC518AF0: None,
    0xFE5D32E7: ('0x4e71efc8', '0xb5fcdec9'),
    0x3539C333: None,
}


def _num(v):
    return int(v, 16) if isinstance(v, str) else int(v or 0)


def _rgb(abgr):
    return (abgr & 0xFF) << 16 | (abgr & 0xFF00) | (abgr >> 16 & 0xFF)


def _half(v):
    return struct.unpack('<e', struct.pack('<H', v & 0xFFFF))[0]


def _layer(v):
    return v - 256 if v > 127 else v


ROWS = 10                               # rows of four numbers a material takes in the viewer's cbuffer V


def material(number_of, colour, coat, surface, shine, kind):
    """The ROWS x 4 numbers the viewer's shader takes for one material."""
    colours, plain = number_of[0xF1379639], number_of[0xE50EFCDE]
    c = colours.get(colour)
    rgb = _rgb(_num(c['0x5bdc13e3']) & 0xFFFFFFFF) if c else _rgb(plain[colour]['0x8d7d1121'] & 0xFFFFFFFF) if colour in plain else GREY
    row, layer, worn_row, worn_layer = -1, -1, -1, -1
    s = number_of[0x9E4DE959].get(surface)
    if c:
        if not rgb and _layer(c['0x9714f5c']) >= 0:
            row, layer = c['0x9bdd4c51'], _layer(c['0x9714f5c'])
        a, b = ('0xaa45174e', '0xbc3d1f2b') if s and s['0x78b545dd'] else ('0xc8313558', '0xadb52ec3')
        if _layer(c[b]) >= 0 and c[a] >= 0:
            worn_row, worn_layer = c[a], _layer(c[b])
    if coat == DEFAULT and s:                                   # the kit leaves it to the surface
        coat = _num(s['0x96479496'])
    k = number_of[0x2B84F07E].get(coat)
    amount, coat_rough = (_half(k['0xf0310a8b']), _half(k['0xc5cb49ba'])) if k and k['0xf6d2a18e'] else (0.0, 0.0)
    # the kit's own shine is left over from an earlier surface wherever it names one: "black plastic" with chrome
    p = number_of[0x307F162C].get(_num(s['0x2cc72f7c']) if s else shine) or number_of[0x307F162C].get(shine)
    p = [p[n] for n in KINDS[0x307F162C]] if p else [0.0, 0.0, 0.5, 0.5]
    lin = lambda v: v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    out = [lin((rgb >> n & 255) / 255) for n in (16, 8, 0)] if row < 0 else [-1.0, 0.0, 0.0]
    out += [amount, *p, (row + 0.5) / 256, layer, (worn_row + 0.5) / 256, worn_layer]
    wear = None
    group = number_of[0x1B1A2E6C].get(_num(s['0xe9aaa040'])) if s else None
    if group and worn_layer >= 0:
        wear = number_of[0xCC518AF0].get(_num(group['0xedad007e'][kind % 6]))
    age = number_of[0xFE5D32E7].get(_num(wear['0x993a1850'])) if wear else None
    mask = number_of[0x3539C333].get(_num(wear['0x879774bd'])) if wear else None
    first = number_of[0x3539C333].get(_num(wear['0x2a27216'])) if wear else None
    if not (age and mask and first):
        return [round(v, 4) for v in out + [coat_rough] + [0.0] * 27]
    w, m = list(wear.values()), list(mask.values())           # members in the order of their bytes; the names lead
    byte = lambda i: w[i - 23] / 255                           # wear: bytes 28.. follow five names
    mid = lambda i: (m[i] + m[i + 3]) / 510                    # mask: from r g b, to r g b
    one = byte(29) > 0                                         # which of the two masks, each with its own tiling
    tile = list((first if one else mask).values())
    width = lambda a, b: max(byte(b) - byte(a), 1 / 255)
    # the last of each row: how far the worn colour's ramp runs; wear shows from, within; r less so much of g and b; the ramp's start
    out += [coat_rough, float(one), (_half(tile[21]) + _half(tile[22])) / 2, width(0x44, 0x45)]
    out += [mid(1), mid(2), mid(3), byte(0x42), mid(7), mid(8), mid(9), width(0x42, 0x43)]
    out += [mid(13), mid(14), mid(15), byte(0x1F)]
    out += [byte(39), byte(45), byte(51), age['0x4e71efc8']]
    out += [byte(40), byte(46), byte(52), age['0xb5fcdec9'], byte(41), byte(47), byte(53), byte(0x44)]
    return [round(v, 4) for v in out]


def build(browser, rows):
    """{prop id (16 hex digits): {'mats': [the numbers of each different material], 'sets': [[index into mats of
    material number 0, 1, ...] per colour set]}}, sets that look alike merged."""
    from psolib.pres_decode import ParsedResource

    def parse(path):
        node = browser.resolve(path)
        p = ParsedResource(bytes(node.archive.read(node.entry)), None, node.entry.system_size)
        p.int14 = True                                         # rows are whole numbers
        return p

    def records(p):
        return [r for r in p.root().get('0xb411fa7e') or [] if r]

    numbers = {k: {} for k in KINDS}

    def keep(p):
        for r in records(p):
            kind = _num(r.get('_type'))
            if kind in KINDS:
                names = KINDS[kind] or [n for n in r if n != '_type']
                numbers[kind].setdefault(_num(r['0xe6e17f14']), {n: r[n] for n in names})

    keep(parse(CATALOGUE))
    want = [struct.pack('<I', k) for k in KINDS]
    link, kit = struct.pack('<I', 0xF9749148), struct.pack('<I', 0xF14244FD)
    props, holders = {}, []
    for path, entry in rows:
        # common_vehicle and lights_and_vehicleinfo repeat what the small files hold, a hundred times the size
        if not path.startswith(METADATA) or entry.resource_version != 11 or entry.decoded > 4 << 20:
            continue
        node = browser.resolve(path)
        data = bytes(node.archive.read(node.entry))
        if link in data:
            for r in records(ParsedResource(data, None, node.entry.system_size)):
                if _num(r.get('_type')) == 0xF9749148:
                    for p in r['0x8856f65a'] or []:
                        props['%016x' % _num(p)] = _num(r['0xcff74a31'])
        if kit in data:
            holders.append(path)
        elif any(k in data for k in want):
            keep(parse(path))
    found, wanted = {}, set(props.values()) - {0}
    ids = [struct.pack('<Q', k) for k in wanted]
    for path in holders:
        node = browser.resolve(path)
        data = bytes(node.archive.read(node.entry))
        if not any(i in data for i in ids):
            continue
        for r in records(ParsedResource(data, None, node.entry.system_size)):
            if _num(r.get('_type')) == 0xF14244FD and _num(r['0xe6e17f14']) in wanted:
                found[_num(r['0xe6e17f14'])] = r
    out = {}
    for prop, k in props.items():
        r = found.get(k)
        if not r:
            continue
        surfaces = {_num(s['0xe6e17f14']): s['0x4e3e21e7'] or [] for s in r['0x9ac2b332'] or []}
        mats, sets = {}, []
        for i, s in enumerate(r['0x78476477'] or []):
            under = surfaces.get(_num(s['0x5625e5d2'])) or next(iter(surfaces.values()), [])
            kind = zlib.crc32(('%s/%d' % (prop, i)).encode())
            row = []
            for n, m in enumerate(s['0x2efff0ae'] or []):
                u = under[min(n, len(under) - 1)] if under else {}
                key = tuple(material(numbers, _num(m['0x4f9f7603']), _num(m['0x96479496']), _num(u.get('0x8576d517')),
                                     _num(u.get('0x2cc72f7c')), kind))
                row.append(mats.setdefault(key, len(mats)))
            while len(row) > 1 and row[-1] == row[-2]:         # numbers past the end read the last one
                row.pop()
            if row and row not in sets:
                sets.append(row)
        if sets:
            out[prop] = {'mats': [list(m) for m in mats], 'sets': sets}
    return out


def load(cache, browser, rows):
    """build(), kept in the file `cache`. rows: a function giving the index (only called without the file)."""
    try:
        with open(cache, encoding='utf-8') as f:
            d = json.load(f)
        if d.get('version') == VERSION:
            return d['props']
    except (OSError, ValueError):
        pass
    props = build(browser, rows())
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    with open(cache + '.part', 'w', encoding='utf-8') as f:
        json.dump({'version': VERSION, 'props': props}, f)
    os.replace(cache + '.part', cache)
    return props
