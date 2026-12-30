// Colours: one texture with an overlay, terrain of four layers, walls of two to four layers, weathered paint
#include "part_maker.h"

#include <algorithm>
#include <cmath>

using namespace hash;

void PartMaker::OneTexture() {
    part.set("diffuse", Hex(id(DIFFUSE)));
    if (has(OVERLAY) && hasUV && g.get(UV1)) {
        overlayWeight = Clamp(s.one(OVERLAY_LEVEL, 1) * s.one(OVERLAY_OPACITY, 1), 0, 1);
        if (overlayWeight > 0) {
            part.set("overlay", Hex(id(OVERLAY))); part.set("overlaymode", Num(s.one(OVERLAY_MODE, 0) != 0));
            overlayScale = s.get(OVERLAY_SCALE, {1, 1}); overlayOffset = s.get(OVERLAY_OFFSET, {0, 0});
        }
    }
}

void PartMaker::Terrain() {
    // four colour layers, a weight each (colour1.rgb, colour2.a) or the lookup texture's where colour1.a is 0
    std::vector<uint64_t> l, k; for (uint32_t t : TERRAIN_LAYERS) l.push_back(id(t)); for (uint32_t t : TERRAIN_MATERIALS) k.push_back(id(t));
    part.set("layers", Hexes(l)); part.set("mats", Hexes(k)); if (has(BLEND_NOISE)) part.set("noise", Hex(id(BLEND_NOISE)));
    const Stream* colour2 = Wide(g.get(COLOUR2), 4); Wide(colour1, 4); Wide(colour0, 4);
    weights.assign(n * 4, 0); tint.assign(n * 4, 255); if (colour0) tintOff.resize(n);
    for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < 3; c++) weights[i * 4 + c] = Byte(colour1->at(i, c));
        tint[i * 4 + 3] = Byte(colour1->at(i, 3)); if (colour2) weights[i * 4 + 3] = Byte(colour2->at(i, 3));
        if (colour0) { for (int c = 0; c < 3; c++) tint[i * 4 + c] = Byte(colour0->at(i, c)); tintOff[i] = Byte(colour0->at(i, 3)); }
    }
    Vals k64 = TerrainConstants(s); k64[93] = has(BLEND_NOISE);
    if (In(shader, TERRAIN_DECALS) || std::none_of(k64.begin() + 80, k64.begin() + 84, [](double v) { return v != 0; })) k64[92] = 0;
    if (k64[92] > 0) for (size_t i = 0; i < n; i++) weights[i * 4 + 3] = colour2 ? 255 - Byte(colour2->at(i, 0)) : 255;      // raised ground: how much of it (no patch, whose opacity it would be)
    if (In(shader, DEEP_GROUND)) for (size_t i = 0; i < n; i++) weights[i * 4 + 3] = colour2 ? 255 - Byte(colour2->at(i, 0)) : 255;      // how much depth
    part.set("terrain", Nums(k64));
    if (has(TINT_TEXTURE) && *std::max_element(k64.begin() + 16, k64.begin() + 20) > 0) part.set("tinttex", Hex(id(TINT_TEXTURE)));
    if (has(TINT_BUMP_TEXTURE) && std::any_of(k64.begin() + 64, k64.begin() + 68, [](double v) { return v != 0; })) part.set("tintbump", Hex(id(TINT_BUMP_TEXTURE)));
}

void PartMaker::TwoLayers() {
    // two layers: colour1.r times the mask blends the second over the first, the palette colours each by its own amount, dirt by colour0.a
    int count = 2; for (auto& t : MORE_TEXTURES) count += has(t[0]);
    std::vector<uint64_t> l; for (uint32_t t : PAINT_LAYERS) l.push_back(id(t)); l.push_back(id(PAINT_GRIME));
    part.set("layers", Hexes(l)); part.set("paint", Yes(true)); Wide(colour0, 4); Wide(colour1, 4);
    weights.assign(n * 4, 255); tint.assign(n * 4, 255); tintOff.resize(n);
    for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour1->at(i, 0)); tint[i * 4 + 3] = Byte(colour0->at(i, 3)); tintOff[i] = Byte(colour1->at(i, 1)); }
    const bool own[2] = {s.one(TWO_LAYER_first0, 1) == 1, s.one(TWO_LAYER_first1, 1) == 1};
    if (has(PALETTE)) if (const Palette* pal = palette(id(PALETTE))) {
        const bool a = count > 2 || own[0], b = count <= 2 && own[1];         // (more layers: any may take either, the shader picks)
        for (size_t i = 0; i < n; i++) { const float e0 = colour0->at(i, 2), e1 = colour1->at(i, 3); memcpy(&weights[i * 4 + 1], Tint(*pal, a ? e0 : e1), 3); memcpy(&tint[i * 4], Tint(*pal, b ? e0 : e1), 3); }
        part.set("palette", Yes(true));
        if (two[18] > 0) {
            if (two[16] > 0 && has(PAINT_MATERIAL0)) part.set("noise", Hex(id(PAINT_MATERIAL0)));
            if (two[17] > 0 && has(PAINT_MATERIAL1)) part.set("tinttex", Hex(id(PAINT_MATERIAL1)));
        }
    }
    if (count > 2) {
        std::vector<uint64_t> a, b; for (auto& t : MORE_TEXTURES) { a.push_back(id(t[0])); a.push_back(id(t[1])); b.push_back(id(t[3])); }
        part.set("mats", Hexes(a)); part.set("matmaps", Hexes(b)); Add(two, LayeredConstants(s, own[0], own[1], count));
    }
    if ((shader == EDGE_BLEND || shader == WET_PATCH) && minAlpha(*colour0) < 0.98f) { part.set("valpha", Yes(true)); part.set("fade", Yes(true)); two[3] = 0; }     // a strip that fades out, not dirt
    if (In(shader, TWO_LAYER_DECALS)) part.set("adecal", Yes(true));
    part.set("twolayer", Nums(two));
}

void PartMaker::Paint() {
    // clean paint, weathered paint by a mask, and what is under it by colour1.r
    const uint64_t mask = id(PAINT_LAYERS[2]); json::Value l = Arr();
    l.arr = {Hex(id(PAINT_BASE)), Hex(id(has(PAINT_LAYERS[2]) ? PAINT_LAYERS[1] : PAINT_BASE)), has(PAINT_LAYERS[2]) ? Hex(mask) : Text("0"), Hex(id(PAINT_GRIME))};
    part.set("layers", std::move(l)); part.set("paint", Yes(true));
    weights.assign(n * 4, 255); for (size_t i = 0; i < n; i++) weights[i * 4] = has(PAINT_GRIME) && colour1 ? Byte(colour1->at(i, 0)) : 0;
    if (colour0) Wide(colour0, 4);
    if (has(PALETTE) && colour0) if (const Palette* pal = palette(id(PALETTE))) { for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3); part.set("palette", Yes(true)); }
    if ((shader == EDGE_BLEND || shader == WET_PATCH) && colour0 && minAlpha(*colour0) < 0.98f) {
        for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3));
        part.set("valpha", Yes(true)); part.set("fade", Yes(true));
    }
    if (shader == LAYERED_DECAL) part.set("adecal", Yes(true));
}
