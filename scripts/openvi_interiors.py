"""Building interiors (GTA V's MLOs) for the world view.

  pres.v74 in levels/.../interiors/*_metadata: an archetype of type 0x10506455 is an interior. It lists its own entities
           ('0xccab9307', records like a map's, relative to the interior), rooms ('0xcd20d7a8'), portals ('0x89f7e992')
           and entity sets ('0x45bcb930': optional furniture, each with a name and its entities).
  pres.v73 a map file of its own places each one: an entity of type 0x09cc28be whose archetype id ('0xc8a7b90a') is the
           interior's, with the names of the sets that are on from the start in '0x53df8649'. Its rotation is not inverted (portals to the outside then fall on the map's doors).

The placements are searched for once over every map file (the archetype ids in the raw bytes first, only hits are decoded)
and kept with the interiors in ~/.cache/openvi/world/interiors.npz; add() turns them into world entities for one index."""
import json
import multiprocessing
import os
import time

import numpy as np

VERSION = 1
FOLDER = '/interiors/'
INTERIOR = 0x10506455
WORKERS = max(2, min(12, (os.cpu_count() or 4) - 2))
FIELDS = 18                 # a local entity: pos 3, rot 4, scale xy, scale z, lodDist, box 6, model (as int bits), sets' owner (int)
_I = {}


def _init(ids=None):
    import openvi_world
    openvi_world._worker_init()
    _I['w'], _I['ids'] = openvi_world, ids


def _decode(path):
    ow = _I['w']
    node = ow._W['browser'].resolve(path)
    data = bytes(node.archive.read(node.entry))
    if _I['ids'] is not None and not np.isin(np.frombuffer(data, np.uint64, len(data) // 8), _I['ids']).any():
        return None
    return ow._W['decode'](data, ow._W['names'], node.entry.system_size)


def _name(v):
    """A name as its joaat: the decoder writes the ones it knows as text."""
    ow = _I['w']
    return ow.joaat(v) if isinstance(v, str) and not v.startswith('0x') else ow.num(v)


def _ent(e):
    ow = _I['w']
    return (*ow._vec(e['position']), *ow._vec(e.get('Rotation', [0, 0, 0, 1]), 4), float(e.get('0x9ca32637', 1.0)),
            float(e.get('0x10fb7c42', 1.0)), float(e.get('0xbf74dfa7', -1)), _name(e.get('0xa023a02c', 0)), ow.num(e.get('0xc8a7b90a', 0)))


def _archetypes(path):
    """([(archetype id, box min, box max, lodDist)], [interiors]) of one v74 file."""
    ow = _I['w']
    try:
        plain, inside = [], []
        for a in _decode(path).get('Archetypes') or []:
            aid, lod = ow.num(a['0x8bfb6095']), float(a.get('0xbf74dfa7', 100.0))
            lo, hi = ow._vec(a.get('0xd9ef8236')), ow._vec(a.get('0xe78aa618'))
            if ow.num(a['_type']) != INTERIOR:
                plain.append((aid, lo, hi, lod))
                continue
            sets = [(_name(s['name']), [_ent(e) for e in s['0xccab9307']]) for s in a.get('0x45bcb930') or []]
            inside.append((aid, lo, hi, lod, [_ent(e) for e in a.get('0xccab9307') or []], sets))
        return plain, inside
    except Exception as ex:                      # one bad member must not stop the index
        return repr(ex), path


def _places(path):
    ow = _I['w']
    try:
        d = _decode(path)
        ids = set(_I['ids'].tolist())
        return [(ow.num(e['0xc8a7b90a']), ow._vec(e['position']), ow._vec(e['Rotation'], 4), [_name(s) for s in e.get('0x53df8649') or []])
                for e in (d.get('0xccab9307') if d else None) or [] if ow.num(e.get('0xc8a7b90a', 0)) in ids]
    except Exception as ex:
        return repr(ex)


def _search(world, log):
    t0 = time.time()
    rows = world.bridge.search_index().rows
    # the interiors' own archetypes and those of the props they use; a map's own are not needed
    side = [p for p, e in rows if e.resource_version == 74 and '/map/' not in p]
    ctx = multiprocessing.get_context('spawn')
    arch, inside, bad = {}, {}, 0
    with ctx.Pool(WORKERS, _init) as pool:
        for plain, more in pool.imap_unordered(_archetypes, side, chunksize=8):
            if isinstance(plain, str):
                bad += 1
                continue
            for aid, lo, hi, lod in plain:
                arch[aid] = (*lo, *hi, lod)
            for i in more:
                inside[i[0]] = i[1:]
    log('interiors: %d with %d archetypes, %d errors, %.0fs' % (len(inside), len(arch), bad, time.time() - t0))
    ids = np.array(sorted(inside), np.uint64)
    maps = [p for p, e in rows if e.resource_version == 73 and p.startswith('levels/')]
    places = []
    with ctx.Pool(WORKERS, _init, (ids,)) as pool:
        for r in pool.imap_unordered(_places, maps, chunksize=64):
            if isinstance(r, str):
                bad += 1
            else:
                places += r
    log('interiors: %d placed, %d errors, %.0fs' % (len(places), bad, time.time() - t0))
    places.sort()
    return inside, arch, places


def _build(world, path, log):
    inside, arch, places = _search(world, log)
    glob = world.names()
    models, index, order = [], {}, sorted(inside)
    ents, first, sets, unknown = [], [0], [], {}

    def add(e):
        name, aid = e[10], e[11]
        where = glob.get(name)
        m = -1
        if where:
            m = index.get(where)
            if m is None:
                m = index[where] = len(models)
                models.append({'path': where[0], 'drawable': where[1], 'name': '%08x' % name})
        else:
            unknown[name] = unknown.get(name, 0) + 1
        a = arch.get(aid, (-1, -1, -1, 1, 1, 1, -1))
        ents.append((*e[:9], e[9] if e[9] > 0 else a[6], *a[:6], m, 0))

    for aid in order:
        for e in inside[aid][3]:
            add(e)
        first.append(len(ents))
    where_set = {}
    for aid in order:
        for name, es in inside[aid][4]:
            at = len(ents)
            for e in es:
                add(e)
            where_set[aid, name] = (at, len(ents))
    at = {aid: i for i, aid in enumerate(order)}
    use, spans = [], []                          # per placement: interior, pos, rot, its spans of ents
    for aid, pos, rot, on in places:
        i = at[aid]
        spans.append([(first[i], first[i + 1])] + [where_set[aid, s] for s in on if (aid, s) in where_set])
        use.append((*pos, *rot, *inside[aid][0], *inside[aid][1], inside[aid][2]))
    log('interiors: %d entities, %d models, %d entities of %d names without a model'
        % (len(ents), len(models), sum(unknown.values()), len(unknown)))
    E = np.array([e[:16] for e in ents], np.float32)
    np.savez(path + '.part.npz', ents=E, model=np.array([e[16] for e in ents], np.int32), use=np.array(use, np.float32),
             spans=np.array(json.dumps(spans)), models=np.array(json.dumps(models)), version=np.array(VERSION),
             unknown=np.array(json.dumps(unknown)))
    os.replace(path + '.part.npz', path)


def _turn(q, v):
    """v turned by the stored (inverted) quaternions q."""
    u, w = -q[:, :3], q[:, 3:4]
    t = 2 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


def _after(c, p):
    """Stored quaternion of child c inside parent p: stored ones are inverted, so conj(p c) = conj(c) conj(p)."""
    a, b, aw, bw = c[:, :3], p[:, :3], c[:, 3:4], p[:, 3:4]
    return np.hstack([aw * b + bw * a + np.cross(a, b), aw * bw - (a * b).sum(1, keepdims=True)])


def load(world, cache_dir, log):
    path = os.path.join(cache_dir, 'interiors.npz')
    for fresh in (False, True):
        if os.path.exists(path):
            with np.load(path) as f:
                if int(f['version']) == VERSION:
                    return {k: f[k] for k in f.files}
        if not fresh:
            _build(world, path, log)
    return None


# Bedclothes the game drapes over a bed when somebody lies in it. Stored as a flat, stretched sheet without a colour texture,
# in the same place as a bed that has its own bedding: drawn as stored, the two flicker through each other.
UNDRAPED = {'prop_am_mattress_queen_megarig_01a'}


def add(world, head, bpath, cache_dir, entity, log):
    """Writes the interiors inside the index's area to <index>.interiors (records like the index's entities, their models added
    to head['models']) and names the file in head['interiors']."""
    try:
        d = load(world, cache_dir, log)
        spans, own = json.loads(str(d['spans'])), json.loads(str(d['models']))
        use, E, M = d['use'], d['ents'], d['model']
        lo, hi = head['min'], head['max']
        pick = [i for i in range(len(use)) if lo[0] <= use[i, 0] <= hi[0] and lo[1] <= use[i, 1] <= hi[1]]
        if not pick:
            return
        rows = np.concatenate([np.arange(a, b) for i in pick for a, b in spans[i]])
        of = np.concatenate([np.full(b - a, i) for i in pick for a, b in spans[i]])
        skip = [i for i, m in enumerate(own) if m['path'].rsplit('/', 1)[-1] in UNDRAPED]
        keep = ~np.isin(M[rows], skip)
        rows, of = rows[keep], of[keep]
        P, C = use[of], E[rows]
        P[:, 3:6] *= -1                          # an interior's rotation is stored as it is, unlike every other entity's
        rec = np.zeros((len(rows), entity.size // 4), np.float32)
        ri = rec.view(np.int32)
        rec[:, :3] = P[:, :3] + _turn(P[:, 3:7], C[:, :3])
        rec[:, 3:7] = _after(C[:, 3:7], P[:, 3:7])
        rec[:, 7:9] = C[:, 7:9]
        reach = P[:, 13] + 0.5 * np.linalg.norm(P[:, 10:13] - P[:, 7:10], axis=1)      # the game drops the whole interior there
        rec[:, 9] = np.minimum(np.where(C[:, 9] > 0, C[:, 9], 60.0), reach)
        rec[:, 11:17] = C[:, 10:16]
        base = {(m['path'], m['drawable']): i for i, m in enumerate(head['models']) if 'sign' not in m}
        to = np.array([base.setdefault((m['path'], m['drawable']), len(base) + 10 ** 9) for m in own] + [-1], np.int64)
        for i, m in enumerate(own):
            if to[i] >= 10 ** 9:
                to[i] = len(head['models'])
                head['models'].append(m)
        ri[:, 17] = to[M[rows]]
        ri[:, 20] = -1
        out = bpath + '.interiors'
        with open(out + '.part', 'wb') as f:
            f.write(rec.tobytes())
        os.replace(out + '.part', out)
        head['interiors'] = {'file': out, 'entities': len(rec), 'count': len(pick)}
        log('interiors: %d with %d entities' % (len(pick), len(rec)))
    except Exception as ex:                      # the map without its interiors is better than no map
        log('interiors:', repr(ex))


# Rooms: each names up to two timecycle modifiers ('0xa261e0a9', '0xc208509c') that hold while the camera is inside its box.
ROOMS = 1
LIMBO = 0xe69e4c84                               # the first room of every interior stands for the outside


def _rooms(path):
    ow = _I['w']
    try:
        out = []
        for a in _decode(path).get('Archetypes') or []:
            if ow.num(a['_type']) != INTERIOR:
                continue
            for r in a.get('0xcd20d7a8') or []:
                if _name(r['name']) != LIMBO:
                    out.append((ow._vec(a.get('0xd9ef8236')) + ow._vec(a.get('0xe78aa618')), ow._vec(r['0xd9ef8236']) + ow._vec(r['0xe78aa618']),
                                _name(r.get('0xa261e0a9', 0)), _name(r.get('0xc208509c', 0)), _name(r['name'])))
        return out
    except Exception as ex:                      # one bad member must not stop the search
        return repr(ex)


def rooms(world, cache_dir, log):
    """(per room of every placed interior: 3 x 4 matrix world -> interior, box 6; [(first, second modifier, name) hashes])"""
    path = os.path.join(cache_dir, 'interior_rooms.npz')
    d = load(world, cache_dir, log)
    if os.path.exists(path):
        with np.load(path) as f:
            if int(f['version']) == ROOMS and int(f['placed']) == len(d['use']):
                return f['rows'], f['names']
    t0 = time.time()
    side = [p for p, e in world.bridge.search_index().rows if e.resource_version == 74 and '/map/' not in p and 'interior' in p]
    of, bad = {}, 0                              # by the interior's own box: the placements keep that, not the id
    with multiprocessing.get_context('spawn').Pool(WORKERS, _init) as pool:
        for found in pool.imap_unordered(_rooms, side, chunksize=4):
            if isinstance(found, str):
                bad += 1
                continue
            for r in found:
                of.setdefault(np.array(r[0], np.float32).tobytes(), []).append(r[1:])
    rows, names, none = [], [], 0
    for u in d['use']:
        rs = of.get(u[7:13].astype(np.float32).tobytes(), [])
        none += not rs
        q = u[None, 3:7].astype(np.float64)
        q /= max(np.linalg.norm(q), 1e-9)
        m = np.array([_turn(q, np.eye(3)[None, k])[0] for k in range(3)]).T      # turned by the inverse: world -> interior
        for box, a, b, name in dict.fromkeys((tuple(r[0]), *r[1:]) for r in rs):
            rows.append((*np.hstack([m, -(m @ u[:3].astype(np.float64))[:, None]]).ravel(), *box))
            names.append((a, b, name))
    rows, names = np.array(rows, np.float32).reshape(-1, 18), np.array(names, np.uint32).reshape(-1, 3)
    np.savez(path + '.part.npz', rows=rows, names=names, version=np.array(ROOMS), placed=np.array(len(d['use'])))
    os.replace(path + '.part.npz', path)
    log('rooms: %d in %d interiors (%d without), %d errors, %.0fs' % (len(rows), len(d['use']), none, bad, time.time() - t0))
    return rows, names
