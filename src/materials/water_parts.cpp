// Water that is part of a model: still, running, falling; marsh tiles
#include "part_maker.h"

#include <algorithm>
#include <cmath>

using namespace hash;

// goes the way of all water, with a medium and ripples of its own
void PartMaker::WaterBucket() {
    tex.clear(); noOne = true; decal = false; part.set("water", Yes(true));
    Vals k; for (double v : s.get(WATER_SCATTER, Vals(3))) k.push_back(v / 1000); for (double v : s.get(WATER_EXTINCT, Vals(3))) k.push_back(v / 1000);
    k.push_back(value(RIPPLE_BUMPINESS, 1)); k.push_back(value(RIPPLE_SCALE, 0.04)); Add(k, Vals(8)); part.set("material", Nums(k));
}

// What floats on the water: three layers with a scale and turn of their own, in a picture (the mask) that says how much there is and tints them
void PartMaker::Scum(const Vals& t0, const Vals& t1) {
    auto of = [&](uint32_t n, size_t k, double d) { Vals v = s.get(n, Vals(k, d)); v.resize(k, d); return v; };
    Vals f = of(SCUM_OPAQUE, 4, 0); for (int i = 0; i < 4; i++) f.push_back((i < (int)t0.size() ? t0[i] : 1) * (i < (int)t1.size() ? t1[i] : 1));
    for (uint32_t n : SCUM_PLACE) { const Vals p = of(n, 3, 0); f.insert(f.end(), {p[0], p[1], std::cos(p[2]), std::sin(p[2])}); }
    f.push_back(value(SCUM_NEAR, 500)); f.push_back(value(SCUM_FAR, 1500)); f.resize(63); f.push_back(4);
    std::vector<uint64_t> six; for (auto& list : {SCUM_COLOURS, SCUM_NORMALS}) for (int i = 0; i < 3; i++) six.push_back(id(list[i]));
    part.set("diffuse", Hex(id(WATER_COLOUR))); part.set("scum", Hexes(six)); part.set("flow", Nums(f)); part.set("water", Yes(true)); tex.clear(); noOne = true;
}

// false: an oil film, only reflections
bool PartMaker::Water() {
    const Vals t0 = s.get(WATER_TINTS[0], Vals(4, 1.0)), t1 = s.get(WATER_TINTS[1], Vals(4, 1.0));
    bool all = true; for (auto& list : {SCUM_COLOURS, SCUM_NORMALS}) for (int i = 0; i < 3; i++) all &= has(list[i]);
    const bool plants = extra.marsh || path.find("_waterveg") != std::string::npos, masked = all && !plants && hasUV && has(WATER_COLOUR) && id(WATER_COLOUR) != NO_SCUM;
    if (t0 != Vals(4, 1.0) || t1 != Vals(4, 1.0) || masked) {                          // scum: its texture, blended by its alpha
        if (*std::max_element(t1.begin(), t1.end()) <= 0 || !has(WATER_COLOUR) || !hasUV) return false;       // an oil film: only reflections
        if (all) Scum(t0, t1); else { tex = {{DIFFUSE, id(WATER_COLOUR)}}; decal = true; part.set("fade", Yes(true)); }
    } else {
        if (plants && hasUV && has(WATER_COLOUR) && has(PLANT_COLOUR)) { part.set("diffuse", Hex(id(PLANT_COLOUR))); part.set("masktex", Hex(id(WATER_COLOUR))); }
        if (hasUV && has(RIVER_FLOW) && has(RIVER_SURFACE) && std::find(std::begin(NO_FLOW), std::end(NO_FLOW), id(RIVER_FLOW)) == std::end(NO_FLOW)) { part.set("riverflow", Hex(id(RIVER_FLOW))); part.set("riversurface", Hex(id(RIVER_SURFACE))); }
        tex.clear(); noOne = true; part.set("water", Yes(true));
        Vals k; for (double v : s.get(WATER_SCATTER, Vals(3))) k.push_back(v / 1000); for (double v : s.get(WATER_EXTINCT, Vals(3))) k.push_back(v / 1000);
        Add(k, Vals(10)); part.set("material", Nums(k));
    }
    return true;
}

void PartMaker::Flow() {
    Vals f; auto add = [&](const Sized& c) { Vals v = s.get(c.name); v.resize(std::max<size_t>(v.size(), 4)); v.resize(c.size); Add(f, v); };
    if (shader == FLOW_FALL) for (auto& c : FLOW_CONSTANTS_FALL) add(c); else for (auto& c : FLOW_CONSTANTS_WATER) add(c);
    f.resize(63); f.push_back(shader == FLOW_FALL ? 3 : 2);
    double sway[3][2] = {}; for (int i = 0; i < 3; i++) { const Vals v = s.get(FLOW_SWAY[i]); for (size_t k = 0; k < v.size() && k < 2; k++) sway[i][k] = v[k]; }
    if (shader == FLOW_WATER) { const double share = f[55]; for (int i = 16; i < 24; i++) f[i] *= share; }
    if (shader == FLOW_WATER) { auto one = [&](uint32_t name) { const Vals v = s.get(name); return v.empty() ? 0.0 : v[0]; }; f[56] = one(FLOW_VIEW_SHARE); f[57] = one(FLOW_VIEW_MOST); }
    f[59] = sway[0][0]; f[60] = sway[0][1]; f[61] = sway[1][0]; f[62] = sway[2][0]; f[55] = sway[2][1];
    part.set("flow", Nums(f)); part.set("water", Yes(true)); flowTex = std::move(tex); tex.clear(); noOne = true; decal = false;
}

// A lens or a window. colour0: a how much of it there is; colour1: r, g which glass (a place in the picture of colours)
void PartMaker::Lens() {
    Vals f; for (auto& c : LENS_CONSTANTS) { Vals v = s.get(c.name); v.resize(c.size); Add(f, v); }
    if (s.one(LENS_OWN, 0) != 0) f[13] = 1;                  // (a whole vehicle: clear)
    f.resize(63); f.push_back(5); for (double& x : f) if (!std::isfinite(x)) x = 0;
    part.set("flow", Nums(f)); part.set("water", Yes(true)); part.set("diffuse", Hex(id(DIFFUSE))); part.set("overlay", Hex(id(LENS_COLOURS)));
    if (has(MATERIAL_MASK)) part.set("masktex", Hex(id(MATERIAL_MASK))); if (has(METAL_MAP)) part.set("metalmap", Hex(id(METAL_MAP)));
    if (has(NORMAL_MAP)) flowTex[FLOW_NORMAL] = id(NORMAL_MAP);
    Wide(colour0, 4); const bool glass = shader == LENS_SHADERS[1]; 
    if (const Stream* dirty = Wide(g.get(COLOUR2), 4); dirty && has(DIRT_MASK)) {      // colour2: r how much dirt stays there, g which way it looks; 255: a window
        part.set("dirt", Hexes({id(DIRT_MASK), id(DIRT_RAIN)})); tint.assign(n * 4, glass ? 255 : 0); for (size_t i = 0; i < n; i++) for (int c = 0; c < 2; c++) tint[i * 4 + c] = Byte(dirty->at(i, c));
    } const Stream* area = glass ? Wide(g.get(COLOUR2), 4) : colour0;      // which area of the vehicle it is, for its tint
    weights.assign(n * 4, 15); for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour0->at(i, 3)); if (area) weights[i * 4 + 3] = std::min<uint8_t>(Byte(area->at(i, glass ? 3 : 2)), 15); for (int c = 0; c < 2; c++) weights[i * 4 + 1 + c] = Byte(colour1->at(i, c)); }
    tex.clear(); noOne = true; decal = false;
}

void PartMaker::FlowColours() {
    // colour0.a: opacity, colour0.b: palette entry; colour2: foam, how far it sways along the normal and the tangent
    auto fid = [&](uint32_t t) { auto it = flowTex.find(t); return it == flowTex.end() ? 0 : it->second; };
    const Stream* colour2 = Wide(g.get(COLOUR2), 3); weights.assign(n * 4, 255); tint.assign(n * 4, 0);
    if (colour0) {
        Wide(colour0, 4); const Palette* pal = flowTex.count(PALETTE) ? palette(fid(PALETTE)) : nullptr;
        for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour0->at(i, 3)); if (pal) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3); }
    }
    if (colour2) for (size_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) tint[i * 4 + c] = Byte(colour2->at(i, c));
    if (shader == FLOW_FALL && hasUV) { if (flowTex.count(DIFFUSE)) part.set("diffuse", Hex(fid(DIFFUSE))); if (flowTex.count(FLOW_TEXTURE1)) part.set("overlay", Hex(fid(FLOW_TEXTURE1))); }
}

// A far tile of marsh water stands for near tiles of 64 m: one square each instead of its own flat one, the picture of the plants on it as before
void Spread(Geometry& g, const std::vector<float>& tiles) {
    static const float c[4][2] = {{-32, -32}, {32, -32}, {32, 32}, {-32, 32}}; const size_t n = tiles.size() / 3;
    auto up = std::make_unique<Stream>(), lay = std::make_unique<Stream>(); up->k = 3; up->n = n * 4; std::vector<float> pos; std::vector<uint32_t> idx;
    for (size_t t = 0; t < n; t++) { for (auto& k : c) { pos.insert(pos.end(), {tiles[t * 3] + k[0], tiles[t * 3 + 1] + k[1], tiles[t * 3 + 2]}); up->v.insert(up->v.end(), {0, 0, 1}); } for (uint32_t i : {0, 1, 2, 0, 2, 3}) idx.push_back((uint32_t)(t * 4) + i); }
    if (const Stream* uv = g.get(UV0)) {
        double m[4] = {}, x = 0, y = 0, xx = 0, yy = 0, xy = 0, a[2] = {}, b[2] = {}; const size_t k = g.size();
        for (size_t i = 0; i < k; i++) { x += g.pos[i * 3]; y += g.pos[i * 3 + 1]; for (int q = 0; q < 2; q++) m[q] += uv->at(i, q); } x /= k; y /= k; m[0] /= k; m[1] /= k;
        for (size_t i = 0; i < k; i++) { const double dx = g.pos[i * 3] - x, dy = g.pos[i * 3 + 1] - y; xx += dx * dx; yy += dy * dy; xy += dx * dy; for (int q = 0; q < 2; q++) { a[q] += dx * (uv->at(i, q) - m[q]); b[q] += dy * (uv->at(i, q) - m[q]); } }
        const double det = xx * yy - xy * xy; if (!(det > 0)) throw std::runtime_error("marsh tile"); lay->k = 2; lay->n = n * 4;
        for (size_t i = 0; i < n * 4; i++) for (int q = 0; q < 2; q++) lay->v.push_back((float)(m[q] + (pos[i * 3] - x) * (a[q] * yy - b[q] * xy) / det + (pos[i * 3 + 1] - y) * (b[q] * xx - a[q] * xy) / det));
    }
    g.replaced = true; g.streams.clear(); g.pos = std::move(pos); g.idx = std::move(idx); g.streams[NORMAL] = std::move(up); if (lay->n) g.streams[UV0] = std::move(lay);
}
// Marsh water with four faces besides the two flat ones (above and below, for the bounds): the flat ones
void Trim(Geometry& g) {
    std::vector<uint32_t> flat; int above = 0, below = 0;
    for (size_t t = 0; t < g.idx.size(); t += 3) {
        const float h[3] = {g.pos[g.idx[t] * 3 + 2], g.pos[g.idx[t + 1] * 3 + 2], g.pos[g.idx[t + 2] * 3 + 2]}; const float lo = std::min({h[0], h[1], h[2]}), hi = std::max({h[0], h[1], h[2]});
        if (lo > -1e-3f && hi < 1e-3f) flat.insert(flat.end(), &g.idx[t], &g.idx[t] + 3); above += lo > 1e-3f; below += hi < -1e-3f;
    }
    if (flat.size() == 6 && above == 2 && below == 2) g.idx = std::move(flat);
}
