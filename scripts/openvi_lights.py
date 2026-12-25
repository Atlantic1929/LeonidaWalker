"""The world's lamps.

  pres.v74  an archetype's extension 0x27922c43 lists its lights (0xf54b227b); 0x7af058f7 lists named variants of them.
  pres.v73  a placed entity may name a variant ('0x11867b6f') or bring its own lights (the same extension, which then holds
            instead). Entities of interiors (v74, openvi_interiors) do the same.
  A light: '0x30eca388' position in the model, direction, tangent, colour (bytes), intensity (candela: the sun of the same files is in
  lux), falloff (metres), '0x455c3938' / '0xf8d9e344' inner and outer half angle, '0x1cbbbe30' type (1 point, 2 spot, 4 capsule),
  extents[0] the capsule's length, '0x8609d52c' one bit per hour, '0x3593c602' picture the light throws,
  '0x5d5b85c4' up to 8 planes (normal, distance; around the light) with their softness: the light stops there, so that it stays in its room.

  Its bulb: '0x93c52d2c' names a model of props/lighting/am_lights_emitters, laid into the light (z along its direction, x along the
  tangent) by offset '0x52a89335', rotation '0x26854738' and scale '0xcf0de827'; add() makes world entities of them.

Searched for once over every map file (a file without lights and lamps is not decoded), kept in ~/.cache/openvi/world/lights.npz."""
import multiprocessing
import os
import struct
import time

import numpy as np
import numpy.lib.recfunctions as rf

import openvi_interiors as inn

VERSION = 4
WORKERS = inn.WORKERS
LIGHTS, VARIANTS, LIGHT = 0x27922C43, 0x7AF058F7, 0xF54B227B
LEAST = 0.05
RECORD = np.dtype([('pos', '<f4', 3), ('falloff', '<f4'), ('dir', '<f4', 3), ('inner', '<f4'), ('tan', '<f4', 3), ('outer', '<f4'),
                   ('col', '<f4', 3), ('length', '<f4'), ('hours', '<u4'), ('type', '<u4'), ('flags', '<u4'), ('inside', '<i4'),
                   ('picture', '<u8'), ('fade', '<f4'), ('planes', '<u4')])      # 96 bytes; planes: first << 4 | how many
WORK = np.dtype(RECORD.descr + [('cut', '<f4', (8, 5)), ('bulb', '<u4'), ('rgb', '<u4'), ('at', '<f4', 3), ('turn', '<f4', 4), ('size', '<f4', 3)])
RAW = ['pos', 'falloff', 'dir', 'tan', 'inside', 'fade', 'bulb', 'rgb', 'at', 'turn', 'size']      # what a bulb's place is worked out from
BULB = np.dtype([('m', '<f4', 12), ('lod', '<f4'), ('box', '<f4', 6), ('model', '<i4'), ('rgb', '<u4'), ('inside', '<i4')])      # 88 bytes
KEY = struct.pack('<I', LIGHT)
_I = inn._I


def _light(l):
    ow = _I['w']
    v = ow._vec
    g = lambda name, *d: l.get(name, *d)
    get = lambda *names: next((l[n] for n in names if n in l), 0)
    strength = float(get('Intensity', 'intensity', '0xefcd993d'))
    r = np.zeros((), WORK)
    r['pos'], r['falloff'] = v(g('0x30eca388')), float(get('falloff', 'Falloff', '0xcc6806e8'))
    r['dir'], r['tan'] = v(get('direction', 'Direction', '0x34df9828')), v(get('tangent', 'Tangent', '0x8e6f0ba9'))
    r['inner'], r['outer'] = float(g('0x455c3938', 0)), float(g('0xf8d9e344', 0))
    r['col'] = [((c / 255 + 0.055) / 1.055) ** 2.4 * strength if c > 10 else c / 255 / 12.92 * strength
                for c in v(get('colour', 'Colour', '0x5bdc13e3'))]
    r['length'] = v(get('extents', 'Extents', '0x2d3f79c0'))[0]
    r['hours'], r['type'] = ow.num(g('0x8609d52c', 0xFFFFFF)) & 0xFFFFFFFF, ow.num(g('0x1cbbbe30', 1))
    r['flags'], r['picture'] = ow.num(get('flags', 'Flags', '0x67d26872')) & 0xFFFFFFFF, ow.num(g('0x3593c602', 0)) & 0xFFFFFFFFFFFFFFFF
    r['fade'], r['bulb'] = float(g('0x575e428d', 0)), inn._name(g('0x93c52d2c', 0)) & 0xFFFFFFFF
    if r['bulb']:
        rgb = [int(min(max(c, 0), 255)) for c in v(get('colour', 'Colour', '0x5bdc13e3'))]
        r['rgb'], r['at'] = rgb[0] | rgb[1] << 8 | rgb[2] << 16, v(g('0x52a89335'))
        r['turn'], r['size'] = v(g('0x26854738', [0, 0, 0, 1]), 4), v(g('0xcf0de827', [1, 1, 1]))
    cuts = [v(c['position'], 4) + [float(c.get('0x6e9c2bb6', 0))] for c in g('0x5d5b85c4') or []]
    cuts = [c for c in cuts if c[0] or c[1] or c[2]][:8]
    if cuts:
        r['cut'][:len(cuts)], r['planes'] = cuts, len(cuts)
    r['inside'] = -1
    return r if r['falloff'] >= LEAST and r['col'].max() > 0 else None


def _list(ext):
    return [r for r in map(_light, ext.get('0x10579df2') or []) if r is not None]


def _extensions(x):
    """(own lights or None, {variant: lights})."""
    ow = _I['w']
    own, more = None, {}
    for e in x.get('0xf17e7f28') or []:
        t = ow.num(e['_type']) if isinstance(e, dict) and '_type' in e else 0
        if t == LIGHTS:
            own = (own or []) + _list(e)
        elif t == VARIANTS:
            for v in e.get('0x10579df2') or []:
                name = v.get('0xe6e17f14', v.get('name'))
                more[inn._name(name)] = _list(v)
    return own, more


def _decode(path, need=True):
    ow = _I['w']
    node = ow._W['browser'].resolve(path)
    data = bytes(node.archive.read(node.entry))
    if need and KEY not in data and (_I['ids'] is None or not np.isin(np.frombuffer(data, np.uint64, len(data) // 8), _I['ids']).any()):
        return None
    return ow._W['decode'](data, ow._W['names'], node.entry.system_size)


def _placed(entities):
    """[(archetype id, position, rotation, scale xy, scale z, variant, own lights or None)] of the entities that may shine."""
    ow = _I['w']
    out = []
    for e in entities or []:
        if not isinstance(e, dict) or 'position' not in e:
            continue
        aid = ow.num(e.get('0xc8a7b90a', 0))
        own = _extensions(e)[0] if e.get('0xf17e7f28') else None
        if own is None and _I['known'] is not None and aid not in _I['known']:
            continue
        out.append((aid, (*ow._vec(e['position']), *ow._vec(e.get('Rotation', [0, 0, 0, 1]), 4)), float(e.get('0x9ca32637', 1)),
                    float(e.get('0x10fb7c42', 1)), inn._name(e.get('0x11867b6f', 0)), own))
    return out


def _archetypes(path):
    """[(archetype id, lights, variants)] of one file."""
    ow = _I['w']
    try:
        lamps = []
        for a in (_decode(path) or {}).get('Archetypes') or []:
            aid = ow.num(a['0x8bfb6095'])
            own, more = _extensions(a)
            if own or any(more.values()):
                lamps.append((aid, own or [], more))
        return lamps
    except Exception as ex:                      # one bad member must not stop the search
        return repr(ex)




def _interiors(path):
    """The interiors of a file, whether or not the file itself holds a light."""
    ow = _I['w']
    try:
        node = ow._W['browser'].resolve(path)
        data = bytes(node.archive.read(node.entry))
        if struct.pack('<I', inn.INTERIOR) not in data:
            return []
        d = ow._W['decode'](data, ow._W['names'], node.entry.system_size)
        return [(ow.num(a['0x8bfb6095']), _placed(a.get('0xccab9307')),
                 [(inn._name(s['name']), _placed(s['0xccab9307'])) for s in a.get('0x45bcb930') or []])
                for a in d.get('Archetypes') or [] if ow.num(a['_type']) == inn.INTERIOR]
    except Exception as ex:
        return repr(ex)


def _maps(path):
    ow = _I['w']
    try:
        d = _decode(path)
        if not d:
            return [], []
        es = d.get('0xccab9307') or []
        homes = [(ow.num(e['0xc8a7b90a']), ow._vec(e['position']) + ow._vec(e['Rotation'], 4), [inn._name(s) for s in e.get('0x53df8649') or []])
                 for e in es if isinstance(e, dict) and ow.num(e.get('0xc8a7b90a', 0)) in _I['homes']]
        return _placed(es), homes
    except Exception as ex:
        return repr(ex)


def _init(ids=None, known=None, homes=None):
    inn._init(ids)
    _I['known'], _I['homes'] = known, homes


def _aim(ls, q):
    ls['dir'], ls['tan'] = inn._turn(q, ls['dir']), inn._turn(q, ls['tan'])
    for k in range(8):
        ls['cut'][:, k, :3] = inn._turn(q, ls['cut'][:, k, :3])


def _spread(items, lamps):
    """The lights of placed entities, in the space the entities are placed in."""
    recs, pose = [], []
    for aid, where, sxy, sz, variant, own in items:
        base = lamps.get(aid)
        ls = own if own is not None else (base[1].get(variant, base[0]) if base else [])
        for l in ls:
            recs.append(l); pose.append((*where, sxy, sz))
    if not recs:
        return np.zeros(0, WORK)
    out, p = np.array(recs, WORK), np.array(pose, np.float32)
    scale = p[:, [7, 7, 8]]
    out['pos'] = p[:, :3] + inn._turn(p[:, 3:7], out['pos'] * scale)
    _aim(out, p[:, 3:7])
    return out


def _bulbs(W):
    """BULB rows; 'model' still holds the name."""
    unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=1, keepdims=True), 1e-6)
    z = unit(W['dir'])
    x = unit(W['tan'] - z * (W['tan'] * z).sum(1, keepdims=True))
    R = np.stack([x, np.cross(z, x), z], 2)
    q = np.concatenate([-W['turn'][:, :3], W['turn'][:, 3:]], 1)          # (_turn takes stored, inverted ones)
    M = np.stack([inn._turn(q, np.repeat(np.eye(3, dtype=np.float32)[a:a + 1], len(W), 0)) * W['size'][:, a:a + 1] for a in range(3)], 2)
    out = np.zeros(len(W), BULB)
    m = np.zeros((len(W), 3, 4), np.float32)
    m[:, :, :3], m[:, :, 3] = R @ M, W['pos'] + (R @ W['at'][:, :, None])[:, :, 0]
    out['m'], out['rgb'], out['inside'] = m.reshape(-1, 12), W['rgb'], W['inside'] >= 0
    out['model'] = W['bulb'].astype(np.uint32).view(np.int32)
    out['lod'] = np.where((W['inside'] < 0) & (W['falloff'] >= 8), 150, np.maximum(W['fade'], 40))
    out['box'] = [-0.6] * 3 + [0.6] * 3
    return out


def add(world, head, bpath, cache_dir, log):
    """Writes the bulbs inside the index's area to <index>.bulbs and names the file in head['bulbs']. Without the search's result
    (it runs later, when the viewer asks for the lamps) there are none until the next start."""
    try:
        with np.load(os.path.join(cache_dir, 'lights.npz')) as f:
            if int(f['version']) != VERSION:
                return
            B = _bulbs(f['bulbs'])
        lo, hi, glob = head['min'], head['max'], world.names()
        B = B[np.isfinite(B['m']).all(1)]
        B = B[(B['m'][:, 3] >= lo[0]) & (B['m'][:, 3] <= hi[0]) & (B['m'][:, 7] >= lo[1]) & (B['m'][:, 7] <= hi[1])]
        names, which = np.unique(B['model'].view(np.uint32), return_inverse=True)
        to = np.full(len(names), -1, np.int32)
        at = {(m['path'], m['drawable']): i for i, m in enumerate(head['models']) if 'sign' not in m}
        for i, n in enumerate(names.tolist()):
            where = glob.get(n)
            if where and '/le_proxy' not in where[0]:                      # le_proxy_*: only the game's probes see them
                if where not in at:
                    at[where] = len(head['models'])
                    head['models'].append({'path': where[0], 'drawable': where[1], 'name': '%08x' % n})
                to[i] = at[where]
        B['model'] = to[which]
        B = B[B['model'] >= 0]
        out = bpath + '.bulbs'
        with open(out + '.part', 'wb') as f:
            f.write(B.tobytes())
        os.replace(out + '.part', out)
        head['bulbs'] = {'file': out, 'count': len(B)}
        log('lights: %d bulbs of %d models' % (len(B), int((to >= 0).sum())))
    except FileNotFoundError:
        pass
    except Exception as ex:                      # the map without its bulbs is better than no map
        log('lights:', repr(ex))


def _build(world, path, log):
    t0 = time.time()
    rows = world.bridge.search_index().rows
    ctx = multiprocessing.get_context('spawn')
    side = [p for p, e in rows if e.resource_version == 74]
    lamps, bad = {}, 0
    with ctx.Pool(WORKERS, _init) as pool:
        for r in pool.imap_unordered(_archetypes, side, chunksize=8):
            if isinstance(r, str):
                bad += 1
                continue
            for aid, own, more in r:
                lamps[aid] = (own, more)
    log('lights: %d kinds of lamps, %d errors, %.0fs' % (len(lamps), bad, time.time() - t0))
    known = frozenset(lamps)
    rooms = {}
    with ctx.Pool(WORKERS, _init, (None, known)) as pool:
        for r in pool.imap_unordered(_interiors, [p for p in side if inn.FOLDER in p], chunksize=2):
            if isinstance(r, str):
                bad += 1
                continue
            for aid, es, sets in r:
                rooms[aid] = (_spread(es, lamps), {n: _spread(s, lamps) for n, s in sets})
    log('lights: %d interiors, %.0fs' % (len(rooms), time.time() - t0))
    ids = np.array(sorted(known | set(rooms)), np.uint64)
    maps = [p for p, e in rows if e.resource_version == 73 and p.startswith('levels/')]
    out, homes = [], []
    with ctx.Pool(WORKERS, _init, (ids, known, frozenset(rooms))) as pool:
        for k, r in enumerate(pool.imap_unordered(_maps, maps, chunksize=64)):
            if isinstance(r, str):
                bad += 1
                continue
            if r[0]:
                out.append(_spread(r[0], lamps))
            homes += r[1]
            if (k + 1) % 40000 == 0:
                log('lights: maps %d / %d (%.0fs)' % (k + 1, len(maps), time.time() - t0))
    homes.sort()
    for n, (aid, where, on) in enumerate(homes):
        base, sets = rooms[aid]
        ls = np.concatenate([base] + [sets[s] for s in on if s in sets])
        if not len(ls):
            continue
        q = np.repeat(np.array([[-where[3], -where[4], -where[5], where[6]]], np.float32), len(ls), axis=0)      # stored as it is, not inverted
        ls = ls.copy()
        ls['pos'] = np.array(where[:3], np.float32) + inn._turn(q, ls['pos'])
        _aim(ls, q)
        ls['inside'] = n
        out.append(ls)
    W = np.concatenate(out)
    many = W['planes'].astype(np.int64)
    cuts = W['cut'][np.arange(8) < many[:, None]]
    W['planes'] = (np.cumsum(many) - many) << 4 | many
    L = np.zeros(len(W), RECORD)
    for name in RECORD.names:
        L[name] = W[name]
    np.savez(path + '.part.npz', lights=L, cuts=cuts, bulbs=rf.repack_fields(W[W['bulb'] != 0][RAW]), version=np.array(VERSION))
    os.replace(path + '.part.npz', path)
    log('lights: %d (%d in %d interiors), %d errors, %.0fs' % (len(L), (L['inside'] >= 0).sum(), len(homes), bad, time.time() - t0))
    return L, cuts


def load(world, cache_dir, log):
    """(RECORD array, planes (n, 5))"""
    path = os.path.join(cache_dir, 'lights.npz')
    try:
        with np.load(path) as f:
            if int(f['version']) == VERSION:
                return f['lights'], f['cuts']
    except (OSError, KeyError, ValueError):
        pass
    return _build(world, path, log)
