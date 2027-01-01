// Kinds with a way of their own: power lines, sign lettering, vehicle props, cloth, rooms behind windows
#include "part_maker.h"

#include <algorithm>
#include <cmath>

using namespace hash;

bool PartMaker::Cable() {
    const Stream* uv1 = g.get(UV1);
    if (!hasUV || !uv1 || !colour0) return false;
    Vals k; for (auto& c : CABLE_CONSTANTS) { Vals v = s.get(c.name); v.resize(std::max<size_t>(v.size() + 3, c.size)); v.resize(c.size); Add(k, v); } k.resize(16);
    part.set("cable", Yes(true)); part.set("material", Nums(k)); part.set("tint", Yes(true)); part.set("uv1", Yes(true));
    if (has(DIFFUSE)) part.set("diffuse", Hex(id(DIFFUSE)));
    Put(blob, g.pos.data(), n * 3); Put(blob, normals.data(), n * 3); PutUV(blob, *uvs); PutUV(blob, *uv1);
    std::vector<uint8_t> c(colour0->v.size()); for (size_t i = 0; i < c.size(); i++) c[i] = (uint8_t)std::min(std::max(nearbyintf(colour0->v[i] * 255), 0.0f), 255.0f);
    Put(blob, c.data(), c.size()); Put(blob, g.idx.data(), g.idx.size()); return true;
}

void PartMaker::Lettering() {
    if (has(SDF_MASK)) {
        if (const Stream* glyph = g.get(UV2)) { uvs = glyph; hasUV = true; part.set("uv", Yes(true)); }
        if (hasUV) { part.set("sdf", Hex(id(SDF_MASK))); if (!has(DIFFUSE) && has(PAINT_BASE)) tex[DIFFUSE] = id(PAINT_BASE); }
    }
}

// masks everywhere, the colour slot too: the kit has its colours
void PartMaker::Vehicle() {
    static const uint32_t MAPS[] = {0x346394EA, 0x4D56D7FE, 0xD37026CB, 0xB9F4BDAC}; std::vector<uint64_t> maps; for (uint32_t t : MAPS) maps.push_back(id(t));
    if (extra.vehicle) maps[1] = id(PAINT_GLOSS0);
    for (uint32_t t : PAINT_LAYERS) tex.erase(t); tex.erase(DIFFUSE);
    if (extra.vehicle && colour0 && g.triangles()) {                          // whose materials they are is not in the model: the Vehicles tab knows
        Wide(colour0, 4); weights.assign(n * 4, 255); tint.assign(n * 4, 0);
        for (size_t i = 0; i < n; i++) { for (int c = 0; c < 3; c++) weights[i * 4 + 1 + c] = Byte(colour0->at(i, c)); tint[i * 4 + 3] = Byte(colour0->at(i, 3)); }
        if (colour1) {      // dirt: how much of it stays at this corner; streaks of rain: which way the surface looks (and whether it is a wheel: 64 on, others 128 on)
            Wide(colour1, 4); const bool wheel = In(shader, WHEEL_SHADERS);
            for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour1->at(i, 0)); const int up = Byte(colour1->at(i, 1)); tint[i * 4 + 2] = (uint8_t)(wheel ? 64 + up / 4 : 128 + up / 2); }
            part.set("dirt", Hexes({id(DIRT_MASK), id(DIRT_RAIN)}));
        }
        if (const Stream* side = shader == TYRE ? Wide(g.get(COLOUR2), 4) : nullptr) {        // a tyre: its tread, and its wall (100 on) with pictures of its own
            for (size_t i = 0; i < n; i++) tint[i * 4] = Byte(side->at(i, 2)) < 100 ? 0 : 255;
            part.set("wall", Hexes({id(0x7D4F12E2), id(PAINT_GLOSS1), id(PAINT_NORMAL1)}));
        }
        part.set("vehiclemaps", Hexes(maps)); part.set("plain", Yes(true)); if (shader == NUMBER_PLATE) part.set("plate", Yes(true)); if (shader == VEHICLE_FAINT) part.set("faint", Yes(true)); if (has(PAINT_NORMAL)) tex[NORMAL_MAP] = id(PAINT_NORMAL); return;
    }
    const special::Kit* kit = specials.Vehicle(path);
    if (kit && colour0 && g.triangles()) {
        Wide(colour0, 4); const auto& set = kit->sets[Clamp(extra.set, 0, (double)kit->sets.size() - 1)]; std::vector<int> of(n), used;
        weights.assign(n * 4, 255); tint.assign(n * 4, 0);
        for (size_t i = 0; i < n; i++) { of[i] = set[std::min<size_t>(Byte(colour0->at(i, 3)), set.size() - 1)]; for (int c = 0; c < 3; c++) weights[i * 4 + 1 + c] = Byte(colour0->at(i, c)); }      // the rest: where it wears
        used = of; std::sort(used.begin(), used.end()); used.erase(std::unique(used.begin(), used.end()), used.end());
        for (size_t i = 0; i < n; i++) tint[i * 4 + 3] = (uint8_t)(std::lower_bound(used.begin(), used.end(), of[i]) - used.begin());
        Vals v; for (int u : used) for (float x : kit->mats[u]) v.push_back(x); part.set("vehicle", Nums(v)); part.set("vehiclemaps", Hexes(maps));
        if (has(PAINT_NORMAL)) tex[NORMAL_MAP] = id(PAINT_NORMAL);
        part.set("plain", Yes(true));
    }
}

void PartMaker::Cloth() {
    if (shader == CLOTH && weights.empty() && !part.has("diffuse")) for (auto& c : CLOTHS) if (path.substr(path.rfind('/') + 1) == c.model) {
        weights.assign(n * 4, 0); for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], c.rgb, 3);
        part.set("palette", Yes(true)); part.set("plain", Yes(true));
    }
}

// A room behind the glass: where in it a point lies (texcoord2), its measures (colour2, texcoord3), which way is along the wall
void PartMaker::Room() {
    uv2 = (part.has("terrain") || part.has("glowover")) && hasUV ? g.get(UV2) : nullptr;
    if (In(shader, ROOM_SHADERS) && hasUV && !decal && !part.on("fade") && (part.has("diffuse") || part.has("twolayer")) && has(ROOM_TEXTURES[0]) && has(ROOM_TEXTURES[1])) {
        const Stream *t = g.get(TANGENT1), *c = g.get(COLOUR2), *m = g.get(UV3), *at = g.get(UV2); if (!t) t = g.get(TANGENT);
        if (t && c && m && at && t->k > 2 && c->k > 3 && m->k > 1 && at->k > 1) {
            behind.resize(n); uv2 = at;
            for (size_t i = 0; i < n; i++) {
                Behind& b = behind[i]; for (int k = 0; k < 3; k++) b.t[k] = (int8_t)std::min(std::max(nearbyintf(t->at(i, k) * 127), -127.0f), 127.0f); b.t[3] = t->k > 3 && t->at(i, 3) < 0 ? -127 : 127;
                for (int k = 0; k < 4; k++) b.c[k] = Byte(c->at(i, k)); b.uv[0] = m->at(i, 0); b.uv[1] = m->at(i, 1);
            }
            Vals k; for (auto& x : ROOM_CONSTANTS) { Vals v = s.get(x.name); v.resize(x.size, x.def); Add(k, v); }
            for (double& x : k) if (!std::isfinite(x)) x = 0;
            k.resize(24); part.set("room", Nums(k)); part.set("roomtex", Hexes({id(ROOM_TEXTURES[0]), id(ROOM_TEXTURES[1]), id(ROOM_TEXTURES[2])}));
        }
    }
}
