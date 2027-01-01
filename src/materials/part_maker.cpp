// The steps every part goes through
#include "part_maker.h"

#include <algorithm>
#include <cmath>

using namespace hash;

// One geometry with its material; false: nothing of it is drawn
bool PartMaker::Make() {
    Start();
    if (shader == CABLE) return Cable();
    if (!Kind()) return false;
    if (shader == WATER_BUCKET) WaterBucket();
    if (shader == WATER && !Water()) return false;
    flow = shader == FLOW_WATER || shader == FLOW_FALL;
    if (flow) Flow();
    lens = In(shader, LENS_SHADERS) && has(LENS_COLOURS) && hasUV && colour0 && colour1;
    if (lens) Lens();
    Lettering();
    if (In(shader, VEHICLE_SHADERS) || (extra.vehicle && In(shader, VEHICLE_BODIES))) Vehicle();
    // its colours
    const bool terrain = std::all_of(std::begin(TERRAIN_LAYERS), std::end(TERRAIN_LAYERS), [&](uint32_t t) { return has(t); }) && colour1;
    if (has(DIFFUSE)) OneTexture();
    else if (terrain) Terrain();
    else if (has(PAINT_BASE) && colour1 && colour0 && !(two = TwoLayerConstants(s, has(PAINT_GRIME))).empty()) TwoLayers();
    else if (has(PAINT_BASE) && has(PAINT_LAYERS[1])) Paint();
    else if (has(SIGN_MASK)) part.set("diffuse", Hex(id(SIGN_MASK)));
    else if (has(PAINT_BASE)) part.set("diffuse", Hex(id(PAINT_BASE)));
    PaletteTint();
    FarGround();
    Cloth();
    // its constants
    Look();
    Detail();
    if (more != Vals{1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0} && (part.has("diffuse") || part.has("twolayer") || part.has("plain") || bare)) part.set("material", Nums(more));
    if (bare) part.set("fade", Yes(true));
    Opacity();
    if (decal && !bare && !part.has("diffuse") && !part.has("layers") && !part.has("sdf")) return false;
    if (flow) FlowColours();
    if ((part.has("diffuse") || part.has("plain")) && has(METAL_MAP) && shader != CLOTH && (!decal || gloss > 0) && !part.has("layers") && !part.has("sdf") && !part.has("water")) part.set("metalmap", Hex(id(METAL_MAP)));
    if (shader == FAR_BUILDING && has(FAR_GLOSS) && part.has("diffuse")) part.set("metalmap", Hex(id(FAR_GLOSS)));
    if (part.has("twolayer") && has(PAINT_GLOSS0) && has(PAINT_GLOSS1)) { part.set("metalmap", Hex(id(PAINT_GLOSS0))); part.set("metalmap1", Hex(id(PAINT_GLOSS1))); }
    Glow();
    part.set("weights", Yes(!weights.empty())); part.set("tint", Yes(!tint.empty()));
    NormalMaps();
    SecondUV();
    Tangents();
    Room();
    Depth();
    Dirt();
    Covers();
    Gloss();
    ShineBack();
    if (const double hard = value(HARD_ALPHA, 0); hard > 0) part.set("hard", Num(Clamp(hard, 0, 1)));
    Sway();
    Hang();
    Write();
    return true;
}

// normals, texture coordinates, and the textures that count
void PartMaker::Start() {
    if (const Stream* ns = Wide(g.get(NORMAL), 3)) { normals.resize(n * 3); for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) normals[i * 3 + k] = ns->at(i, k); }
    else normals = SmoothNormals(g.pos, g.idx);
    uvs = g.get(UV0); hasUV = uvs != nullptr;
    part.set("vertices", Num((double)n)); part.set("triangles", Num((double)g.triangles())); part.set("uv", Yes(hasUV));
    tex = s.tex; blank = tex.count(DIFFUSE) && tex[DIFFUSE] == NO_TEXTURE;
    // Blank slots hold the game's texture "blank_white". Where white changes nothing they count as empty; the colours, masks and dirt of layers are read as white. (Banners have two white layers, and their picture where
    // others have dirt)
    std::set<uint32_t> white;
    if (tex.count(PAINT_BASE) && g.get(COLOUR0) && g.get(COLOUR1) && !In(shader, VEHICLE_SHADERS) && !TwoLayerConstants(s, false).empty()) { white = {PAINT_LAYERS[0], PAINT_LAYERS[1], PAINT_LAYERS[2]}; for (auto& t : MORE_TEXTURES) { white.insert(t[0]); white.insert(t[1]); }
        if (s.like(TWO_LAYER_dirt, {1})[0] * s.like(TWO_LAYER_dirtmix, {1})[0] > 0) white.insert(PAINT_GRIME); }
    for (auto it = tex.begin(); it != tex.end();) it = it->second == NO_TEXTURE && !white.count(it->first) ? tex.erase(it) : std::next(it);
    colour0 = g.get(COLOUR0); colour1 = g.get(COLOUR1);
}

// how it lies on what is under it; false: a decal of wetness alone
bool PartMaker::Kind() {
    decal = isOne(DECAL_MARK) || isOne(COLOUR_OPACITY); opacity = value(COLOUR_OPACITY, 1);
    if (In(shader, RELIEF_DECALS) || In(shader, TERRAIN_DECALS)) decal = true;
    if (decal || In(shader, TWO_LAYER_DECALS)) relief = Clamp(value(RELIEF_OPACITY, 1), 0, 1);
    if (decal && has(METAL_MAP)) { gloss = Clamp(value(DECAL_ROUGH, 1), 0, 1); if (gloss > 0) opacity = std::max(opacity, 0.004); }      // (without colour, only gloss: next to none, or the blend drops both)
    if (decal && std::max(opacity, relief) <= 0) return false;                   // only wetness
    return true;
}

void PartMaker::PaletteTint() {
    if (weights.empty() && !part.has("layers") && has(PALETTE) && colour0) if (const Palette* pal = palette(id(PALETTE))) {      // their textures are grey
        Wide(colour0, 3); weights.assign(n * 4, 0); for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3);
        part.set("palette", Yes(true)); if (blank && !part.has("diffuse") && !part.has("sdf") && !decal) part.set("plain", Yes(true));
    }
}

// far ground: its gloss and its second layer (after PS_TexturedDeferred_062b2704), whose weight is in colour1
void PartMaker::FarGround() {
    if (!In(shader, FAR_GROUND) || !part.has("diffuse")) return;
    const bool two = part.has("overlay") && colour1 && has(FAR_GLOSS2) && has(FAR_MATERIAL_B2);
    if (has(FAR_GLOSS)) { std::vector<uint64_t> maps = {id(FAR_GLOSS)}; if (two) { maps.push_back(id(FAR_GLOSS2)); maps.push_back(id(FAR_MATERIAL_B2)); } part.set("farmaps", Hexes(maps)); }
    if (part.has("overlay") && colour1) { weights.assign(n * 4, 255); for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour1->at(i, 0)); }
}

// the constants of a part: colours, relief, foliage, decals of the ground
void PartMaker::Look() {
    Vals second = noOne ? Vals(3, 1.0) : s.get(SECOND_COLOUR, Vals(3, 1.0)); if (second.size() < 3) throw NotHere("second colour"); second.resize(3);
    if ((part.has("diffuse") || part.has("plain")) && !part.has("layers") && isOne(PALETTE_MASKED) &&
        (part.on("palette") || (value(PALETTE_SHARPEN, 0) > 0 && *std::min_element(second.begin(), second.end()) < 1))) {
        part.set("tintmask", Nums({value(PALETTE_MASKED, 0), value(PALETTE_SHARPEN, 0)}));
        if (value(PALETTE_MASKED, 0) > 0 && has(MATERIAL_MASK)) part.set("masktex", Hex(id(MATERIAL_MASK)));
        else if (shader == FAR_BUILDING && has(FAR_MATERIAL_B)) { part.set("masktex", Hex(id(FAR_MATERIAL_B))); part.set("maskblue", Yes(true)); }
    }
    const bool farGround = In(shader, FAR_GROUND) && has(FAR_MATERIAL_B) && part.has("diffuse"); if (farGround) part.set("thinmap", Hex(id(FAR_MATERIAL_B)));
    for (double x : second) more.push_back(x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4));
    Add(more, {value(NORMAL_STRENGTH, 1), 0, 1, 1, 0, 0, 1, 0, 0, opacity, (double)In(shader, CUTOUTS), relief > 0 || decal ? relief : farGround ? -2.0 : -Clamp(value(TRANSLUCENCY, 0), 0, 1), 0});
    bare = decal && relief > 0 && hasUV && has(NORMAL_MAP) && !part.has("diffuse") && !part.has("layers") && !part.has("sdf") && !part.has("water");      // relief alone
    if (isOne(FOLIAGE[0]) || isOne(FOLIAGE[1])) { more[13] = 2; for (int i = 0; i < 3; i++) more[4 + i] = value(FOLIAGE_EDGE[i], 0); more[9] = value(FOLIAGE_GAIN, 1); }
    if (In(shader, TERRAIN_DECALS) && (part.has("diffuse") || bare)) {
        const double t[] = {value(TD_LOW, 0), value(TD_HIGH, 1), 1 + 19 * value(TD_SHARP, 0), value(TD_IGNORE_ALPHA, 1) != 0 ? 1.0 : 2.0, value(TD_AMOUNT, 0), value(TD_GAIN, 1), value(TD_KEEPS_COLOUR, 0), value(TD_BY_ALPHA, 0)};
        std::copy(t, t + 8, more.begin() + 4);
        if (has(MATERIAL_MASK)) { part.set("tintmask", Nums({1, 0})); part.set("masktex", Hex(id(MATERIAL_MASK))); }
    }
}

void PartMaker::Detail() {
    if ((part.has("diffuse") && !part.has("sdf") && !part.has("layers")) || part.has("twolayer") || part.has("terrain")) {
        const Vals fine = DetailConstants(s, part.has("terrain"), part.has("twolayer") ? (part.has("mats") ? 4 : 2) : 1);
        if (!fine.empty() && hasUV) {
            part.set("detail", Nums(fine));
            if (part.has("twolayer")) { const std::pair<const char*, uint32_t> at[] = {{"noise", PAINT_MATERIAL0}, {"tinttex", PAINT_MATERIAL1}}; for (int i = 0; i < 2; i++) if (std::min(fine[16 + 4 * i], fine[17 + 4 * i]) < 0 && has(at[i].second)) part.set(at[i].first, Hex(id(at[i].second))); }
            else if (!part.has("terrain") && std::min(fine[16], fine[17]) < 0) { if (has(MATERIAL_MASK)) part.set("masktex", Hex(id(MATERIAL_MASK))); else part.del("detail"); }
        }
    }
}

void PartMaker::Opacity() {
    if ((part.has("diffuse") || bare) && !part.has("layers") && colour0) {
        // colour0.a: a decal's opacity, the overlay's weight; elsewhere dirt
        Wide(colour0, 4);
        if (part.has("overlay") && !lens) { if (weights.empty()) weights.assign(n * 4, 255); const float w = (float)overlayWeight; for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3) * w); }
        else if (!has(OVERLAY) && (decal || minAlpha(*colour0) < 0.98f)) {
            if (weights.empty()) weights.assign(n * 4, 255);
            for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3));
            part.set("valpha", Yes(true)); part.set("fade", Yes(decal));
        }
    }
}

void PartMaker::NormalMaps() {
    std::vector<uint64_t> maps; auto all = [&](auto& list) { return std::all_of(std::begin(list), std::end(list), [&](uint32_t t) { return has(t); }); };
    if (flow || lens) { for (uint32_t t : {FLOW_NORMAL, FLOW_NORMAL1}) if (auto it = flowTex.find(t); it != flowTex.end()) maps.push_back(it->second); }
    else if (part.has("sdf")) {}
    else if (part.has("layers") && !part.on("paint") && all(TERRAIN_NORMALS)) for (uint32_t t : TERRAIN_NORMALS) maps.push_back(id(t));
    else if (part.has("twolayer") && has(PAINT_NORMAL)) {
        const bool many = part.has("mats"); auto add = [&](uint32_t t) { if (has(t)) maps.push_back(id(t)); else if (many) maps.push_back(id(PAINT_NORMAL)); };
        add(PAINT_NORMAL); add(PAINT_NORMAL1); if (many) for (auto& t : MORE_TEXTURES) add(t[2]);
    }
    else if (part.on("paint") && has(PAINT_NORMAL)) maps.push_back(id(PAINT_NORMAL));
    else if (has(NORMAL_MAP) && (part.has("diffuse") || part.has("layers") || part.has("plain") || bare)) maps.push_back(id(NORMAL_MAP));
    else if (shader == FAR_BUILDING && has(FAR_BUMP) && part.has("diffuse")) maps.push_back(id(FAR_BUMP));
    if (part.has("farmaps") && has(FAR_BUMP)) { maps = {id(FAR_BUMP)}; if (part.has("overlay") && has(FAR_BUMP2)) maps.push_back(id(FAR_BUMP2)); part.set("normals", Hexes(maps)); return; }      // (no tangents)
    if (!maps.empty() && hasUV && (g.get(TANGENT) || g.get(FIRST))) part.set("normals", Hexes(maps));
}

// Which way the pictures lie: a tangent for the first texture coordinates (in the normal) and one for the second (its own stream, where there
// is one). What has one texture takes the first; layers take the second, and the first for those that lie by it
void PartMaker::Tangents() {
    auto fill = [&](const Stream* t, std::vector<int8_t>& to) {
        if (!t) return; to.resize(n * 4);
        for (size_t i = 0; i < n; i++) { for (int c = 0; c < 3; c++) to[i * 4 + c] = (int8_t)std::min(std::max(nearbyintf(t->at(i, c) * 127), -127.0f), 127.0f); to[i * 4 + 3] = t->k > 3 && t->at(i, 3) < 1.5f ? -127 : 127; }     // (two bits, as 0 .. 1 x 2 - 1)
    };
    if (part.has("normals")) {
        const Stream *one = g.get(FIRST), *two = Wide(g.get(TANGENT), 3); const bool second = two && (!one || (uv1 && part.has("layers")));
        fill(second ? two : one, tangent); if (second && one) fill(one, first);
    }
    part.set("tangent", Yes(!tangent.empty())); part.set("first", Yes(!first.empty()));
}

// the second texture coordinates, unless they are worse than the first
void PartMaker::SecondUV() {
    const bool paintOnly = part.on("paint") && !part.has("twolayer");
    uv1 = hasUV && (part.has("layers") || part.has("overlay") || part.has("flow") || (!glow.empty() && glow[8] != 0)) ? g.get(UV1) : nullptr;
    if (uv1 && paintOnly && CollapsedArea(g.pos, g.idx, *uv1) > CollapsedArea(g.pos, g.idx, *uvs)) uv1 = nullptr;
    if (uv1 && part.on("fade") && paintOnly) uv1 = nullptr;                       // trim sheets lie along the strip by texcoord0
    if (uv1 && part.has("layers") && !part.has("terrain") && !part.has("twolayer")) {
        const auto [s1, d1] = Stretched(g.pos, g.idx, *uv1);
        if (s1 > 0.1) { const auto [s0, d0] = Stretched(g.pos, g.idx, *uvs); if (s0 < s1 - 0.1 && d1 > 0 && 0.0625 < d0 / d1 && d0 / d1 < 16) uv1 = nullptr; }
    }
    if (uv1 && part.has("overlay") && !part.has("flow") && (overlayScale != Vals{1, 1} || overlayOffset != Vals{0, 0})) {
        if (overlayScale.size() != 2 || overlayOffset.size() != 2) throw NotHere("overlay place");
        const float sx = (float)overlayScale[0], sy = (float)overlayScale[1], ox = (float)overlayOffset[0], oy = (float)overlayOffset[1];
        moved.k = 2; moved.n = n; moved.v.resize(n * 2);
        for (size_t i = 0; i < n; i++) { moved.v[i * 2] = uv1->at(i, 0) * sx + ox; moved.v[i * 2 + 1] = 1 - (1 - uv1->at(i, 1)) * sy + oy; }
        uv1 = &moved;
    }
}

// depth its pictures seem to have (surface.hlsl, Deep): how much, its heights, and where it is held back (texcoord2, colour1.b)
void PartMaker::Depth() {
    if (!hasUV || tangent.empty() || part.on("water") || part.has("flow") || part.has("sdf")) return;
    if (part.has("terrain")) { if (In(shader, DEEP_GROUND)) part.set("deep", Nums({1, 0, 0, 0})); return; }
    if (part.has("twolayer")) {
        const Vals k = {value(DEEP0, 0), value(DEEP0_FROM, 0), value(DEEP1, 0), value(DEEP1_FROM, 0)};
        if (part.has("mats") || std::max(k[0], k[2]) <= 0 || !has(PAINT_MATERIAL0) || !has(PAINT_MATERIAL1)) return;
        part.set("noise", Hex(id(PAINT_MATERIAL0))); part.set("tinttex", Hex(id(PAINT_MATERIAL1))); part.set("deep", Nums(k));
        if (part.has("room")) { for (size_t i = 0; i < behind.size() && i < n; i++) { int8_t& w = behind[i].t[3]; const int m = 127 - (int)(colour1->at(i, 2) * 63 + 0.5f); w = (int8_t)(w < 0 ? -m : m); } return; }      // (texcoord2 is taken)
        held.k = 2; held.n = n; held.v.assign(n * 2, 0); for (size_t i = 0; i < n; i++) held.v[i * 2] = colour1->at(i, 2);
        uv2 = &held; return;
    }
    const double deep = value(DEEP, 0); if (deep <= 0 || !has(METAL_MAP) || part.has("layers") || (!part.has("diffuse") && !bare) || part.has("room")) return;
    part.set("deep", Nums({deep, value(DEEP_FROM, 0), 0, 0})); part.set("heights", Hex(id(METAL_MAP))); uv2 = g.get(UV2);
}

// how dirt changes the gloss of what it lies on
void PartMaker::Dirt() {
    const bool two = part.has("twolayer"); if (!part.has("metalmap") || (!two && !part.has("overlay")) || !s.find(DIRT_ROUGH)) return;
    double height = 0; if (two) for (uint32_t h : DIRT_HEIGHT) if (s.find(h)) height = value(h, 0);
    if (height && !(has(PAINT_MATERIAL0) && has(PAINT_MATERIAL1))) height = 0;
    if (height) { part.set("noise", Hex(id(PAINT_MATERIAL0))); part.set("tinttex", Hex(id(PAINT_MATERIAL1))); }
    const double mix = two ? 1 : std::max(value(OVERLAY_OPACITY, 1), 1e-3);        // (what lies on one texture has it in its weight already)
    part.set("dirt", Nums({value(DIRT_ROUGH, 0) / mix, value(DIRT_METAL, 0) / mix, height, 0}));
}

// light that shines under a decal: how much of it stays
void PartMaker::Covers() {
    if (!decal || !s.find(DECAL_MARK)) return;
    const double stays = value(DECAL_BLEND_MODE, 0) == 2 ? 1 : 1 - Clamp(value(DECAL_MARK, 1), 0, 1);
    if (stays > 0) part.set("stays", Num(stays));
}

// traffic signs, barriers, road paint: how much of a light goes back to where it came from (by layer), how widely (roughness squared), 1: by the texture, 2: fades away far off
void PartMaker::ShineBack() {
    const double beads = 0.75 * 0.75, prisms = 0.15 * 0.15;      // retroreflectionLayerRoughness_* of the game's visualsettings.dat
    if (part.has("twolayer")) {
        const double a = value(BACK_LAYER0, 0), b = value(BACK_LAYER1, 0); const bool sign = shader == ROAD_SIGN;
        if (std::max(a, b) > 0) part.set("back", Nums({a, b, sign ? prisms : beads, sign ? 0.0 : 2.0}));
    } else if (part.has("diffuse")) {
        if (has(BACK_MAP) && !part.has("thinmap")) { part.set("thinmap", Hex(id(BACK_MAP))); part.set("back", Nums({1, 1, value(BACK_PRISMS, 0) != 0 ? prisms : beads, 1})); }
        else if (const double much = value(BACK_DECAL, 0); much > 0) part.set("back", Nums({much, much, beads, 2}));
    }
}

// a decal's gloss hides that of the ground by its own measure; and what a glancing look does to it
void PartMaker::Gloss() {
    if (!part.has("metalmap")) return;
    const bool blended = decal || part.on("fade") || part.on("adecal"); const double glance = value(GLANCE, -0.3);
    part.set("shine", Nums({blended ? part.has("twolayer") ? Clamp(value(DECAL_ROUGH, 1), 0, 1) : gloss : 0, glance, Clamp(0.04 + 0.04 * value(REFLECTANCE, 0), 0, 1)}));
}

// a plant in the wind: colour0 says which branch a vertex is on, which leaf, how freely that flutters
void PartMaker::Sway() {
    if (!isOne(WIND_BENDS) || !colour0 || colour0->k < 3) return;
    const bool leaf = isOne(WIND_LEAF[2]); const Vals rest[] = {{0, 20}, {15, 35}, {0, 5}, {0, 15}, {0, 0}}; Vals k;
    for (int i = 0; i < 5; i++) Add(k, s.like(WIND_LEAF[i], rest[i])); Add(k, {leaf ? 1.0 : 0.0, value(WIND_LEAF_TIME, 1)});
    part.set("sway", Nums(k)); sway.resize(n * 4); for (size_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) sway[i * 4 + c] = Byte(colour0->at(i, c));
}

// cloth that moves: which points of its sheet a corner hangs on, as the file has it (world/cloth.h)
void PartMaker::Hang() {
    int step = 0; const uint8_t* p = extra.vehicle ? nullptr : g.raw(BONES, step); if (!p || step != 16) return;
    bool any = false; for (size_t i = 0; i < n && !any; i++) any = p[i * 16 + 15] == cloth::kMark;
    if (any) { hangs.assign(p, p + n * 16); part.set("hangs", Yes(true)); }
}

void PartMaker::Write() {
    part.set("uv1", Yes(uv1 != nullptr)); part.set("uv2", Yes(uv2 != nullptr)); part.set("tintoff", Yes(!tintOff.empty()));
    part.set("bucket", Num(s.bucket & 0x7F));
    Put(blob, g.pos.data(), n * 3); Put(blob, normals.data(), n * 3);
    if (hasUV) PutUV(blob, *uvs); if (uv1) PutUV(blob, *uv1); if (uv2) PutUV(blob, *uv2);
    Put(blob, weights.data(), weights.size()); Put(blob, tangent.data(), tangent.size()); Put(blob, first.data(), first.size()); Put(blob, tint.data(), tint.size());
    if (!tintOff.empty()) { tintOff.resize((n + 3) & ~(size_t)3); Put(blob, tintOff.data(), tintOff.size()); }
    Put(blob, behind.data(), behind.size()); Put(blob, sway.data(), sway.size()); Put(blob, hangs.data(), hangs.size());
    if (const Stream* of = !extra.vehicle || !hasUV ? nullptr : lens ? colour0 : colour1) {          // for stickers: the other texture coordinates, the panel each corner belongs to
        part.set("panels", Yes(true)); std::vector<float> sheets(n * 6); const uint32_t sets[] = {UV1, UV2, UV3};
        for (int t = 0; t < 3; t++) if (const Stream* q = g.get(sets[t])) for (size_t i = 0; i < n; i++) for (int c = 0; c < 2; c++) sheets[i * 6 + t * 2 + c] = (float)q->at(i, c);
        std::vector<uint8_t> panel((n + 3) & ~(size_t)3, 255); Wide(of, 4); for (size_t i = 0; i < n; i++) panel[i] = Byte(of->at(i, lens ? 0 : 3)); Put(blob, sheets.data(), sheets.size()); Put(blob, panel.data(), panel.size());
    }
    Put(blob, g.idx.data(), g.idx.size());
}
