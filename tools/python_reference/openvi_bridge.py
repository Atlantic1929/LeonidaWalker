"""LeonidaWalker <-> OpenVI köprüsü.

LeonidaWalker bu betiği alt süreç olarak başlatır ve stdin/stdout üzerinden konuşur.
İstek: tek satır JSON  {"id": N, "cmd": "...", ...}
Yanıt: tek satır JSON  {"id": N, "ok": true/false, ..., "bin": B}  ardından B bayt ikili veri.

Arşiv açma, şifre çözme ve okuyucuların hepsi OpenVI'den gelir (OPENVI_DIR/openvi).
Ayarlar ortam değişkenleriyle verilir: RPF9_GAME, RPF9_EXE, RPF9_KEYBANK, RPF9_CRYPT_CFG.
"""
import hashlib
import json
import os
import struct
import sys
import traceback

PROTOCOL = sys.stdout.buffer
sys.stdout = sys.stderr          # OpenVI'nin print'leri protokolü bozmasın

OPENVI = os.environ.get('OPENVI_DIR', '')
sys.path.insert(0, os.path.join(OPENVI, 'openvi') if OPENVI else os.path.dirname(__file__))

import numpy as np                      # noqa: E402

import explorer_preview as preview      # noqa: E402
import rpf9_fs                          # noqa: E402
import rpf9_model                       # noqa: E402
import openvi_world                     # noqa: E402
from rpf9_fs import Node                # noqa: E402

TYPE_BATCH_LIMIT = 4000
SEARCH_LIMIT = 5000
HEX_BYTES = 256 * 1024
MESH_VERSIONS = tuple(rpf9_fs.MODEL_VERSIONS) + (rpf9_fs.BOUNDS_VERSION, rpf9_fs.NAVMESH_VERSION, 18)


class Bridge:
    def __init__(self):
        self.browser = rpf9_fs.Browser()
        self.nodes = []                 # id -> Node
        self.cache = (None, None)       # (node id, member bytes)
        self.pso_names = preview.load_pso_names()
        self.search = None
        self.world = openvi_world.World(self)

    # --- düğümler ------------------------------------------------------------------------------
    def add_node(self, node):
        self.nodes.append(node)
        return len(self.nodes) - 1

    def describe(self, label, node):
        entry = node.entry
        row = {'id': self.add_node(node), 'label': label}
        if entry is None:
            row['kind'] = 'folder'
            return row
        row['kind'] = 'archive' if node.archive.is_archive(entry) else 'member'
        row['size'] = entry.decoded
        row['version'] = entry.resource_version
        return row

    def member_bytes(self, node_id):
        if self.cache[0] != node_id:
            node = self.nodes[node_id]
            self.cache = (node_id, node.archive.read(node.entry))
        return self.cache[1]

    # --- komutlar ------------------------------------------------------------------------------
    def cmd_roots(self, req):
        rows = []
        for name in sorted(self.browser.paths):
            node = Node(self.browser.archive(name), 0)
            rows.append({'id': self.add_node(node), 'label': name, 'kind': 'root'})
        return {'rows': rows, 'game': rpf9_fs.GAME}, b''

    def cmd_ls(self, req):
        node = self.nodes[req['node']]
        rows = []
        for label, entry in self.browser.children(node):
            rows.append(self.describe(label, self.browser.child_node(node, label, entry)))
        return {'rows': rows}, b''

    def cmd_types(self, req):
        out = {}
        for node_id in req['nodes'][:TYPE_BATCH_LIMIT]:
            node = self.nodes[node_id]
            try:
                out[str(node_id)] = node.archive.content_type(node.entry)
            except Exception:                       # okunamayan üye listeyi bozmasın
                out[str(node_id)] = 'unreadable'
        return {'types': out}, b''

    def cmd_open_path(self, req):
        node = self.browser.resolve(req['path'])
        label = req['path'].rstrip('/').rsplit('/', 1)[-1]
        return {'row': self.describe(label, node)}, b''

    def search_index(self):
        if self.search is None:
            from explorer_search import SearchIndex
            for name in self.browser.paths:     # without the top table, nested archives get no path
                try:
                    self.browser.archive(name).table(0)
                except Exception:
                    traceback.print_exc()
            self.search = SearchIndex(self.browser)
        return self.search

    def cmd_world_tile(self, req):
        return self.world.tile(req['tile'], bool(req.get('rebuild')))

    def cmd_world_tiles(self, req):
        return {'tiles': self.world.tiles()}, b''

    def cmd_world_water(self, req):
        return self.world.water()

    def cmd_timecycle(self, req):
        import openvi_timecycle
        return openvi_timecycle.timecycle(self.world.bridge.browser), b''

    def cmd_rooms(self, req):
        return self.world.rooms()

    def cmd_modifiers(self, req):
        """The timecycle modifiers with these hashes (the program found the rooms that name them itself)."""
        import openvi_timecycle
        mods = openvi_timecycle.modifiers(self.world.bridge.browser, [p for p, e in self.search_index().rows], req['hashes'])
        return {'mods': [{'hash': h, 'name': n, 'v': v} for h, (n, v) in mods.items()]}, b''

    def cmd_lights(self, req):
        """The world's lamps (openvi_lights.RECORD) and, after them, the planes that stop their light (5 floats each)."""
        import openvi_lights
        lights, cuts = openvi_lights.load(self.world, openvi_world.CACHE_DIR, openvi_world.log)
        return {'lights': len(lights), 'cuts': len(cuts)}, lights.tobytes() + cuts.astype('<f4').tobytes()

    def cmd_shared(self, req):
        return self.world.shared()

    def cmd_world_mesh(self, req):
        return self.world.mesh(req['path'], int(req.get('drawable', -1)), int(req.get('lod', 0)),
                               geometry_textures, smooth_normals, req.get('sign'))

    def cmd_model_find(self, req):
        """Models whose name contains the text: those placed on the map (quick, from its index), or with 'all' (and
        when the map has none) every model of the archives. A full path is taken as it is."""
        text = req['text'].strip()
        if '/' in text:
            return {'rows': [{'path': text, 'drawable': -1, 'name': text.rsplit('/', 1)[-1]}], 'more': False}, b''
        low, rows = text.lower(), []
        if not req.get('all'):
            for name, places in self.world.model_names().items():
                if low in name.lower():
                    rows += [(name, p, d) for p, d in places]
        if not rows:
            self.search_index()
            rows = [(p.rsplit('/', 1)[-1], p, -1) for p, e in self.search.rows
                    if e.resource_version in (2, 3, 4) and low in p.rsplit('/', 1)[-1].lower()]
        rows.sort(key=lambda r: (r[0].lower() != low, not r[0].lower().startswith(low), len(r[0]), r[0]))
        return {'rows': [{'name': n, 'path': p, 'drawable': d} for n, p, d in rows[:300]], 'more': len(rows) > 300}, b''

    def cmd_model_mesh(self, req):
        """world_mesh for the model viewer. 'text' (one string a board, '|' between them) is written with the layout of
        a text the map puts on this model, the first one's if it is empty; 'sample' picks which, or 'sign' (JSON) says."""
        path = req['path']
        samples = self.world.sign_samples(path)
        sign, sample = None, int(req.get('sample', 0))
        kit = None if samples else self.world.vehicle_kit(path)
        if kit:                                   # a vehicle prop: 'sample' or 'sign' is its colour set
            sample = min(max(int(req.get('sign') or sample), 0), len(kit['sets']) - 1)
            sign = sample
        elif req.get('sign'):                     # the texts of an entity picked in the world view
            want = json.loads(req['sign'])
            plain = [json.loads(json.dumps(s)) for s in samples]
            if want not in plain:
                samples.insert(0, want)
                plain.insert(0, want)
            sample = plain.index(want)
        if samples:
            sign = [list(t) for t in samples[min(max(sample, 0), len(samples) - 1)]]
            for t, s in zip(sign, req['text'].split('|') if req.get('text') else []):
                t[0] = s
        head, blob = self.world.mesh(path, int(req.get('drawable', -1)), int(req.get('lod', 0)), geometry_textures,
                                     smooth_normals, json.dumps(sign) if sign is not None else None, True, bool(req.get('standins')))
        head['texts'] = ['Colour set %d' % (i + 1) for i in range(len(kit['sets']))] if kit else \
            [' | '.join(t[0] for t in s) for s in samples]
        head['sample'] = sample
        return head, blob

    def cmd_search(self, req):
        self.search_index()
        found = self.search.find(req['text'], SEARCH_LIMIT)
        rows = [{'path': path, 'size': entry.decoded, 'version': entry.resource_version} for path, entry in found]
        return {'rows': rows, 'total_indexed': len(self.search.rows)}, b''

    def cmd_preview(self, req):
        node_id = req['node']
        node = self.nodes[node_id]
        data = self.member_bytes(node_id)
        entry = node.entry
        out = {'errors': {}}
        try:
            ctype = node.archive.content_type(entry)
        except Exception:
            ctype = 'unreadable'
        out['type'] = ctype
        out['info'] = preview.info_text(req.get('label', ''), req.get('path', ''), entry, ctype)
        out['size'] = len(data)
        decoded, error = preview.decode_safely(preview.decoded_text, data, entry, self.pso_names)
        if error:
            out['errors']['decoded'] = error
        out['decoded'] = decoded
        if decoded and decoded.startswith('{\n "name": "'):     # parçalar/kaynaklar kendi adını taşıyabilir
            out['display_name'] = decoded[12:decoded.index('"', 12)]
        text, _ = preview.decode_safely(preview.text_view, data)
        out['text'] = text
        lods, error = preview.decode_safely(preview.lod_count, data, entry)
        out['lods'] = lods or 1
        out['is_mesh'] = entry.resource_version in MESH_VERSIONS
        out['is_script'] = entry.resource_version == preview.SCRIPT_VERSION
        textures = []
        if entry.resource_version == rpf9_fs.TEXTURE_DICTIONARY_VERSION:
            listed, error = preview.decode_safely(texture_list, data, entry.system_size)
            if error:
                out['errors']['textures'] = error
            textures = listed or []
        elif data[:4] in (b'DDS ', b'\x89PNG'):
            textures = [{'index': -1, 'name': 'image', 'width': 0, 'height': 0, 'dxgi': 0, 'levels': 1, 'kind': 'file'}]
        out['textures'] = textures
        head = data[:HEX_BYTES]
        return out, head

    def cmd_texture(self, req):
        node_id = req['node']
        node = self.nodes[node_id]
        data = self.member_bytes(node_id)
        index = req['index']
        if index < 0:
            image = preview.image_file(data)
        else:
            dictionary = rpf9_texture_dictionary(data, node.entry.system_size)
            image = preview.texture_image(data, dictionary[index][1])
        image = image.convert('RGBA')
        return {'width': image.width, 'height': image.height}, image.tobytes()

    def cmd_mesh(self, req):
        """Her parça için: ad, köşe sayısı, üçgen sayısı, konum (f32x3), normal (f32x3), uv (f32x2), indis (u32)."""
        node_id = req['node']
        node = self.nodes[node_id]
        data = self.member_bytes(node_id)
        parts = mesh_parts(data, node.entry, req.get('lod', 0))
        info, blob = [], bytearray()
        for name, positions, normals, uvs, triangles, textures in parts:
            positions = np.ascontiguousarray(positions[:, :3], dtype='<f4')
            triangles = np.ascontiguousarray(triangles, dtype='<u4').reshape(-1, 3)
            if len(triangles):
                triangles = triangles[(triangles < len(positions)).all(axis=1)]
            normals = smooth_normals(positions, triangles) if normals is None else \
                np.ascontiguousarray(normals[:, :3], dtype='<f4')
            has_uv = uvs is not None and len(uvs) == len(positions)
            part = {'name': name, 'vertices': len(positions), 'triangles': len(triangles), 'uv': has_uv}
            if textures:
                part['textures'] = {'%08x' % k: '%016x' % v for k, v in textures.items()}
                if DIFFUSE_PARAM in textures:
                    part['diffuse'] = '%016x' % textures[DIFFUSE_PARAM]
            info.append(part)
            blob += positions.tobytes() + normals.tobytes()
            if has_uv:
                blob += np.ascontiguousarray(uvs[:, :2], dtype='<f4').tobytes()
            blob += triangles.tobytes()
        return {'parts': info}, bytes(blob)

    def cmd_extract(self, req):
        data = self.member_bytes(req['node'])
        with open(req['out'], 'wb') as f:
            f.write(data)
        return {'written': len(data)}, b''

    def cmd_obj(self, req):
        node = self.nodes[req['node']]
        data = self.member_bytes(req['node'])
        res = rpf9_model.Resource(data, node.entry.system_size)
        meshes = []
        for name_hash, drawable in rpf9_model.resource_drawables(res, node.entry.resource_version):
            label = 'drawable' if name_hash is None else '%08x' % name_hash
            for level, _, geometry, mesh in rpf9_model.drawable_meshes(res, drawable):
                if level == req.get('lod', 0):
                    meshes.append(('%s_geometry_%d' % (label, geometry), mesh))
        with open(req['out'], 'w', encoding='utf-8') as f:
            f.write(rpf9_model.obj_text(meshes))
        return {'written': len(meshes)}, b''


def rpf9_texture_dictionary(data, system_size):
    import rpf9_texture
    return list(rpf9_texture.parse_dictionary(data, system_size))


def texture_list(data, system_size):
    out = []
    for i, (name_hash, t) in enumerate(rpf9_texture_dictionary(data, system_size)):
        out.append({'index': i, 'name': t.name or '%08x' % name_hash, 'width': t.width, 'height': t.height,
                    'dxgi': t.dxgi, 'levels': t.levels, 'kind': t.kind})
    return out


# Shader texture references (found on game data, not in OpenVI):
#   drawable +0x10 shader group; group +0x10 shader pointer array, +0x18 u16 count
#   model +0x20 u16 shader index per geometry
#   shader (0x40 bytes) +0x10 texture pointer array, +0x20 parameter table
#   parameter table: u8 version, u8 texture count, ..., then {u32 joaat name, u32 offset} per parameter;
#     for textures, offset * 2 is the byte offset into the texture pointer array
#   texture header +0x30 name record {string pointer (empty), u64 atlas hash, u64 6, u32}
#   the u64 atlas hash is the texture's hash in the ETPF hash list of the data/ttdb/*.ttpf atlases
DIFFUSE_PARAM = 0xC8E8C282      # joaat('diffusetex')


def geometry_textures(res, drawable, model, geometry):
    """{joaat parameter name: atlas hash} of a geometry's shader, or {} if it cannot be read."""
    try:
        group = res.deref(drawable + 0x10)
        shaders, count = res.deref(group + 0x10), res.u16(group + 0x18)
        index = res.u16(res.deref(model + 0x20) + 2 * geometry)
        if index >= count:
            return {}
        shader = res.deref(shaders + 8 * index)
        textures, params = res.deref(shader + 0x10), res.deref(shader + 0x20)
        if textures is None or params is None:
            return {}
        out = {}
        for i in range(res.data[params + 1]):
            name, offset = struct.unpack_from('<II', res.data, params + 8 + 8 * i)
            header = res.deref(textures + offset * 2)
            record = None if header is None else res.deref(header + 0x30)
            if record is not None:
                out[name] = struct.unpack_from('<Q', res.data, record + 8)[0]
        return out
    except Exception:
        return {}


def mesh_parts(data, entry, lod):
    """[(ad, konum, normal ya da None, uv ya da None, üçgenler)]: modellerde normal ve uv akışlarıyla."""
    version = entry.resource_version
    if version not in rpf9_fs.MODEL_VERSIONS:
        return [(name, positions, None, None, triangles, {})
                for name, positions, triangles in preview.meshes(data, entry, lod)]
    res = rpf9_model.Resource(data, entry.system_size)
    out = []
    drawables = rpf9_model.resource_drawables(res, version)
    for name_hash, drawable in drawables:
        label = '' if name_hash is None else '%08x ' % name_hash
        models = {}
        for level, model, geometry, mesh in rpf9_model.drawable_meshes(res, drawable):
            if level != lod:
                continue
            m = models.setdefault(model, len(models))
            normal = mesh.streams.get('normal')
            uv = mesh.streams.get('texcoord0')
            if normal is not None and len(normal) != len(mesh.positions):
                normal = None
            textures = geometry_textures(res, drawable, model, geometry)
            out.append(('%smodel %d / geometry %d' % (label, m, geometry), mesh.positions, normal, uv, mesh.triangles,
                        textures))
    if version == 3:
        import rpf9_bounds
        collision = rpf9_bounds.holder_bound(res)
        if collision is not None:
            vertices, triangles = rpf9_bounds.collision_mesh(collision)
            out.append(('collision', vertices, None, None, triangles, {}))
    return out


def smooth_normals(positions, triangles):
    normals = np.zeros_like(positions, dtype=np.float32)
    if len(triangles):
        a, b, c = (positions[triangles[:, k]] for k in range(3))
        face = np.cross(b - a, c - a)
        for k in range(3):
            np.add.at(normals, triangles[:, k], face)
    length = np.linalg.norm(normals, axis=1, keepdims=True)
    normals = np.where(length > 1e-12, normals / np.maximum(length, 1e-12), np.array([0, 0, 1], np.float32))
    return np.ascontiguousarray(normals, dtype='<f4')


KEPT = ('shared', 'world_water', 'rooms', 'modifiers', 'timecycle', 'lights', 'world_tile')      # the same answer until the game or a script changes


def files_stamp(browser):
    """Changes when an archive of the game, a script or one of the world's indexes changes."""
    paths = list(browser.paths.values())
    for folder in (os.path.dirname(os.path.abspath(__file__)), os.path.dirname(os.path.abspath(rpf9_fs.__file__))):
        paths += [os.path.join(folder, n) for n in os.listdir(folder) if n.endswith(('.py', '.npz'))]
    cache = openvi_world.CACHE_DIR
    if os.path.isdir(cache):
        paths += [os.path.join(cache, n) for n in os.listdir(cache) if n.endswith(('.json', '.npz', '.bin', '.grass'))]
    rows = []
    for p in sorted(str(p) for p in paths):
        st = os.stat(p)
        rows.append('%s|%d|%d' % (p, st.st_size, st.st_mtime_ns))
    return hashlib.sha1('\n'.join(rows).encode('utf-8')).hexdigest()


def kept_path(req):
    what = json.dumps({k: v for k, v in req.items() if k not in ('id', 'rebuild')}, sort_keys=True)
    return os.path.join(openvi_world.CACHE_DIR, 'replies', '%s_%s.reply' % (req['cmd'], hashlib.sha1(what.encode('utf-8')).hexdigest()[:12]))


def send_kept(browser, req):
    """Answers from the disk what an earlier start already worked out: True if it did. The file: stamp, the header (JSON without
    id), the data."""
    if req.get('rebuild') or os.environ.get('TTPF_NO_KEPT'):
        return False
    try:
        with open(kept_path(req), 'rb') as f:
            head = f.readline().split()
            if not head or head[0].decode() != files_stamp(browser):
                return False
            text, data = f.read(int(head[1])), f.read()
        if len(data) != int(head[2]):
            return False
        if req['cmd'] == 'world_tile' and not all(os.path.exists(p) for p in json.loads(head[3])):
            return False
    except (OSError, ValueError, IndexError):
        return False
    PROTOCOL.write(b'{"id": %d, ' % int(req.get('id') or 0) + text[1:] + b'\n')
    PROTOCOL.write(data)
    PROTOCOL.flush()
    return True


def keep(browser, req, header, payload):
    try:
        path = kept_path(req)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        text = json.dumps({**{k: v for k, v in header.items() if k != 'id'}, 'ok': True, 'bin': len(payload)}, ensure_ascii=False).encode('utf-8')
        need = [p for p in (header.get('file'), header.get('grass_file'), (header.get('interiors') or {}).get('file'),
                            (header.get('bulbs') or {}).get('file')) if p]
        with open(path + '.%d' % os.getpid(), 'wb') as f:
            f.write(b' '.join((files_stamp(browser).encode(), b'%d' % len(text), b'%d' % len(payload), json.dumps(need, separators=(',', ':')).encode())) + b'\n')
            f.write(text); f.write(payload)
        os.replace(path + '.%d' % os.getpid(), path)
    except OSError:
        traceback.print_exc()


def send(header, payload=b''):
    header['bin'] = len(payload)
    PROTOCOL.write(json.dumps(header, ensure_ascii=False).encode('utf-8') + b'\n')
    if payload:
        PROTOCOL.write(payload)
    PROTOCOL.flush()


def main():
    try:
        bridge = Bridge()
    except Exception as error:
        send({'id': 0, 'ok': False, 'error': '%s: %s' % (type(error).__name__, error), 'fatal': True})
        return
    send({'id': 0, 'ok': True, 'ready': True, 'archives': len(bridge.browser.paths)})
    for line in sys.stdin.buffer:
        line = line.strip()
        if not line:
            continue
        req = json.loads(line)
        handler = getattr(bridge, 'cmd_' + req.get('cmd', ''), None)
        try:
            if req.get('cmd') in KEPT and send_kept(bridge.browser, req):
                continue
            if handler is None:
                raise ValueError('unknown command: %r' % req.get('cmd'))
            header, payload = handler(req)
            header.update(id=req.get('id'), ok=True)
            send(header, payload)
            if req.get('cmd') in KEPT:
                keep(bridge.browser, req, header, payload)
        except Exception as error:
            traceback.print_exc()
            send({'id': req.get('id'), 'ok': False, 'error': '%s: %s' % (type(error).__name__, error)})


if __name__ == '__main__':
    main()
