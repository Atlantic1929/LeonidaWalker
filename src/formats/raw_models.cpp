// The geometry alone, for the archive browser and the clothes: models, bones, what is worn
#include "raw_models.h"

#include <algorithm>

#include "geometry.h"
#include "shader_params.h"

std::vector<raw::Model> raw::Models(const Resource& r, int version, int lod, bool looks) {
    std::vector<raw::Model> out; std::vector<std::pair<size_t, raw::Model>> ds;
    if (version == 2) ds.push_back({0, {}}); else if (version == 3) { if (const size_t d = r.deref(0x18); d != None) ds.push_back({d, {}}); }
    else if (version == 4) { const size_t h = r.deref(0x20); const auto items = r.array(0x30); for (size_t i = 0; i < items.size(); i++) if (items[i] != None) ds.push_back({items[i], {h != None, h != None ? r.u32(h + 4 * i) : 0}}); } else throw std::runtime_error("not a model");
    for (auto& [d, m] : ds) {
        for (auto& [level, refs] : DrawableLevels(r, d)) {
            std::vector<size_t> seen;
            for (auto& ref : refs) {
                Geometry g(r, ref.geometry); if (lod >= 0 && level != lod) continue; size_t k = std::find(seen.begin(), seen.end(), ref.model) - seen.begin(); if (k == seen.size()) seen.push_back(ref.model);
                raw::Part p{level, (int)k, ref.index}; if (looks) {
                    if (const Stream* n = g.get(NORMAL); n && n->k >= 3) for (size_t i = 0; i < n->n; i++) p.nrm.insert(p.nrm.end(), &n->v[i * n->k], &n->v[i * n->k] + 3);
                    if (const Stream* u = g.get(UV0); u && u->k >= 2) for (size_t i = 0; i < u->n; i++) p.uv.insert(p.uv.end(), &u->v[i * u->k], &u->v[i * u->k] + 2);
                    try { const Shader s(r, d, ref.model, ref.index); if (auto it = s.tex.find(DIFFUSE); it != s.tex.end()) p.diffuse = it->second; } catch (std::exception&) {}
                } p.pos = std::move(g.pos); p.idx = std::move(g.idx); m.parts.push_back(std::move(p));
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}
int raw::Lods(const Resource& r, int version) {
    int most = 0; std::vector<size_t> ds; if (version == 2) ds = {0}; else if (version == 3) { if (const size_t d = r.deref(0x18); d != None) ds = {d}; } else for (size_t d : r.array(0x30)) if (d != None) ds.push_back(d);
    for (size_t d : ds) { static const int at[] = {0x50, 0x58, 0x60, 0x68}; for (int l = 0; l < 4; l++) if (const size_t list = r.deref(d + at[l]); list != None) for (size_t x : r.array(list)) if (x != None) most = std::max(most, l + 1); } return std::max(most, 1);
}
std::vector<std::pair<std::vector<float>, std::vector<int>>> raw::VertexSets(const Resource& r) {
    std::vector<std::pair<std::vector<float>, std::vector<int>>> o; for (size_t b : r.array(0x10)) if (b != None) { Geometry g(r); g.Vertices(b); std::vector<int> s; for (int i = 0; i < 52; i++) if (r.u8(g.format + 0xD0 + i)) s.push_back(i); o.push_back({std::move(g.pos), std::move(s)}); } return o;
}
std::vector<raw::Bone> raw::Bones(const Resource& r, size_t d) {
    std::vector<Bone> out; std::vector<size_t> all = {r.deref(d + 0x18)}; if (const size_t more = r.deref(d + 0xA0); more != None) for (int i = 0, n = r.u16(d + 0x9C); i < n; i++) all.push_back(r.deref(more + i * 8));
    for (size_t s : all) if (s != None) {
        const int n = r.u16(s + 0x6C), first = (int)out.size(); if (!n) continue; const size_t rec = r.must(s + 0x28), local = r.must(s + 0x38), up = r.must(s + 0x40);
        for (int i = 0; i < n; i++) {
            Bone b; const size_t at = rec + i * 80; b.hash = r.u32(at + 0x1C); b.attach = r.u32(at + 0x2C); const uint16_t p = r.u16(up + i * 2); b.parent = p == 0xFFFF ? -1 : first + p;
            if (size_t t = r.deref(at + 0x30); t != None) for (char c; b.name.size() < 100 && (c = (char)r.u8(t)) != 0; t++) b.name += isalnum((unsigned char)c) || c == '_' ? c : '_'; if (b.name.empty()) b.name = "bone_" + std::to_string(b.hash);
            for (int k = 0; k < 16; k++) b.local[k] = k % 4 == 3 ? (k == 15 ? 1.0f : 0.0f) : r.f32(local + i * 64 + k * 4); out.push_back(std::move(b));
        }
    }
    return out;
}
std::vector<std::tuple<size_t, std::array<float, 3>, std::array<float, 3>>> raw::BoneBoxes(const Resource& r, size_t d, const std::vector<std::array<float, 16>>& world) {
    std::map<size_t, std::pair<std::array<float, 3>, std::array<float, 3>>> box; const auto levels = DrawableLevels(r, d);
    if (!levels.empty()) for (auto& ref : levels.begin()->second) {
        Geometry g(r, ref.geometry); const Stream* s = g.get(BONES); if (!s) continue;
        for (size_t i = 0; i < g.size(); i++) {
            const size_t b = (size_t)s->v[i * s->k]; if (b >= world.size()) continue; auto [it, fresh] = box.try_emplace(b); auto& [lo, hi] = it->second; const auto& w = world[b];
            for (int k = 0; k < 3; k++) { float v = 0; for (int a = 0; a < 3; a++) v += (g.pos[i * 3 + a] - w[12 + a]) * w[k * 4 + a]; lo[k] = fresh ? v : std::min(lo[k], v); hi[k] = fresh ? v : std::max(hi[k], v); }
        }
    }
    std::vector<std::tuple<size_t, std::array<float, 3>, std::array<float, 3>>> o; for (auto& [b, x] : box) o.push_back({b, x.first, x.second}); return o;
}
std::vector<raw::Worn> raw::Wearable(const Resource& r, std::vector<Bone>* bones) {
    std::vector<raw::Worn> out;
    for (size_t d : r.array(0x30)) if (d != None) {
        const auto levels = DrawableLevels(r, d); if (levels.empty()) continue;
        for (auto& ref : levels.begin()->second) {
            Geometry g(r, ref.geometry); raw::Worn w; const size_t n = g.size();
            auto take = [&](int slot, int k, std::vector<float>& o) { if (const Stream* s = g.get(slot); s && s->k >= k) { o.reserve(n * k); for (size_t i = 0; i < n; i++) o.insert(o.end(), &s->v[i * s->k], &s->v[i * s->k] + k); } };
            take(NORMAL, 3, w.nrm); take(UV0, 2, w.uv); take(UV1, 2, w.uv1);
            if (w.nrm.empty()) w.nrm = SmoothNormals(g.pos, g.idx); if (w.uv.empty()) w.uv.assign(n * 2, 0.0f); if (w.uv1.empty()) w.uv1 = w.uv;
            const Shader s(r, d, ref.model, ref.index); w.shader = s.hash; w.tex = s.tex; if (bones) if (const size_t list = r.deref(ref.model + 0x28); list != None) { const int k = r.u16(ref.model + 0x14); for (int i = 0; i < k; i++) w.bones.push_back(r.u32(list + i * 4)); g.Skin(k, w.joints, w.weights); }
            w.pos = std::move(g.pos); w.idx = std::move(g.idx); out.push_back(std::move(w));
        }
        if (bones) try { *bones = Bones(r, d); } catch (...) {}      // it can still be looked at
        break;
    }
    return out;
}
std::vector<float> raw::Normals(const std::vector<float>& p, const std::vector<uint32_t>& i) { return SmoothNormals(p, i); }
