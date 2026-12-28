#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "native_mesh.h"
#include "pres.h"
#include "rpf9.h"
#include "ttpf.h"
#include "world_index.h"
#include "effects.h"

namespace fs = std::filesystem;
namespace world_index {
using pres::Obj; using pres::File;
constexpr int kVersion = 6;                  // of the files this makes: raise it when they change

// ---- member names (joaat; the ones in hexadecimal are not known as text)
enum : uint32_t {
    NAME = 0xE6E17F14, POSITION = 0x01166164, ROTATION = 0x77DD4010, ARCHETYPES = 0x018A3B1B, MIN = 0xFE30E6F3, MAX = 0x606068C4,
    ENTITIES = 0xCCAB9307, ARCHETYPE = 0xC8A7B90A, MODEL = 0xA023A02C, SCALE_XY = 0x9CA32637, SCALE_Z = 0x10FB7C42, LOD_DIST = 0xBF74DFA7, CHILD_LOD = 0xCA974BCD,
    CHILDREN = 0xA687AC89, LEVEL = 0x6C8F1715, PARENT_INDEX = 0xD89231BD, PARENT_MAP = 0x84799847, PARENTS = 0x75D16ADF, EXTENSIONS = 0xF17E7F28,
    ID = 0x8BFB6095, BOX_MIN = 0xD9EF8236, BOX_MAX = 0xE78AA618, INSTANCED = 0x9920DC29, BATCHES = 0xD3AF3360, RECORDS = 0x1C080BB9, MATRIX = 0x7EE6CC43,
    GRASS = 0x0F3773DD, GRASS_RECORD = 0x0C928991, GRASS_BOX = 0x6ECEBA6E, GRASS_SCALE = 0xA0664EE6, FADE_START = 0x8419A4AA, FADE_END = 0xC0156D12, ORIENT = 0xC72ADEFA,
    TEXTS = 0xF41297BE, TEXT_LIST = 0xE1C9C164,
    INTERIOR = 0x10506455, SETS = 0x45BCB930, SETS_ON = 0x53DF8649, ROOMS = 0xCD20D7A8, LIMBO = 0xE69E4C84,
    LIGHTS = 0x27922C43, VARIANTS = 0x7AF058F7, LIGHT_LIST = 0x10579DF2, VARIANT = 0x11867B6F,
    FAR_LAMPS = 0xB0199551, FLAGS = 0x67D26872, CATEGORY = 0x7A5C560D,
    EFFECTS = 0x89AE90E2, EFFECT_LIST = 0x69DFC05E,
};
constexpr const char* kTerrain = "/levels/americas/map/terrain/";         // in levels.rpf and, five tiles, in the packs story000 and shared_minigame000
 constexpr const char* kEnvironment = "/map/environment/";

// ============================================================ what a file gives
struct Box { float lo[3] = {-1, -1, -1}, hi[3] = {1, 1, 1}; float lod = -1; bool known = false; };
struct Arch { uint64_t id; Box box; };
struct Local { float pos[3], rot[4], sxy, sz, lod; uint32_t model; uint64_t arch; };       // an entity of an interior
struct Cut { float v[5]; };
struct Light {
    float pos[3], falloff, dir[3], inner, tan[3], outer, col[3], length; uint32_t hours, type, flags; int32_t inside; uint64_t picture; float fade; uint32_t planes;
    Cut cut[8]; uint32_t bulb, rgb; float at[3], turn[4], size[3];
};
constexpr size_t kLightRecord = 96;           // what of it the viewer takes (openvi_lights.RECORD)
static_assert(offsetof(Light, cut) == kLightRecord);
using LightList = std::vector<Light>;
struct Placed { uint64_t arch; float where[7], sxy, sz; uint32_t variant; bool hasOwn; LightList own; };
struct Lamp { uint64_t arch; LightList own; std::map<uint32_t, LightList> variants; };
struct Room { float box[6]; uint32_t mod[2], name; bool operator==(const Room& o) const { return !memcmp(this, &o, sizeof o); } };
struct Interior { uint64_t id; Box box; std::vector<Local> ents; std::vector<std::pair<uint32_t, std::vector<Local>>> sets; std::vector<Room> rooms;
                  std::vector<Placed> lit; std::vector<std::pair<uint32_t, std::vector<Placed>>> litSets; };
struct Place { uint64_t arch; std::array<float, 7> where; std::vector<uint32_t> on; auto key() const { return std::tie(arch, where, on); } };
struct Ent { float pos[3], rot[4], sxy, sz, lod, child; int kids, level, parent, parentMap; uint32_t model; uint64_t arch; };
struct Inst { uint32_t model; uint64_t arch; float lod; std::vector<float> m; };
struct Batch { uint32_t model; float lo[3], hi[3], scale[2], lod, start, end, orient; std::vector<uint8_t> raw; };
struct Text { uint32_t model; float pos[3]; int ent; std::string json; };
using world_index::Far;
struct Out {
    std::vector<Far> far_;
    int version = 0; std::string error; bool other = false;
    std::vector<Arch> arch; std::vector<Interior> inside; std::vector<Lamp> lamps; std::vector<std::pair<uint32_t, int>> dict;
    uint32_t name = 0; std::vector<uint32_t> parents; std::vector<Ent> ents; std::vector<Inst> inst; std::vector<Batch> grass; std::vector<Text> texts;
    std::vector<Place> places; std::vector<Placed> lit;
    std::vector<std::pair<uint64_t, std::vector<effects::Item>>> effects; std::vector<std::pair<int, effects::Item>> ownEffects;       // of an archetype; of one of ents
};

static bool Starts(const std::string& s, const std::string& a) { return !s.compare(0, a.size(), a); }
static bool Ends(const std::string& s, const std::string& a) { return s.size() >= a.size() && !s.compare(s.size() - a.size(), a.size(), a); }
static std::string Quote(const std::string& s) { return json::Quote(s); }
static std::string Real(double v) { char b[40]; snprintf(b, sizeof b, "%.9g", v); if (!strpbrk(b, ".en")) strcat_s(b, ".0"); return b; }

// ============================================================ reading
static Box ArchBox(const Obj& a) { Box b; b.known = true; for (int i = 0; i < 3; i++) b.lo[i] = b.hi[i] = 0; a.vec(BOX_MIN, b.lo, 3); a.vec(BOX_MAX, b.hi, 3); b.lod = a.n(LOD_DIST, 100); return b; }
static Local ReadLocal(const Obj& e) {
    Local l = {{}, {0, 0, 0, 1}}; e.vec(POSITION, l.pos, 3); e.vec(ROTATION, l.rot, 4);
    l.sxy = e.n(SCALE_XY, 1); l.sz = e.n(SCALE_Z, 1); l.lod = e.n(LOD_DIST, -1); l.model = (uint32_t)e.u(MODEL); l.arch = e.u(ARCHETYPE); return l;
}
static bool ReadLight(const Obj& l, Light& r) {
    memset(&r, 0, sizeof r);
    const float strength = l.n(0xEFCD993D);
    l.vec(0x30ECA388, r.pos, 3); r.falloff = l.n(0xCC6806E8); l.vec(0x34DF9828, r.dir, 3); l.vec(0x8E6F0BA9, r.tan, 3);
    r.inner = l.n(0x455C3938); r.outer = l.n(0xF8D9E344);
    float c[3] = {}; l.vec(0x5BDC13E3, c, 3);
    for (int i = 0; i < 3; i++) r.col[i] = (float)(c[i] > 10 ? pow((c[i] / 255.0 + 0.055) / 1.055, 2.4) * strength : c[i] / 255.0 / 12.92 * strength);      // sRGB -> linear
    l.vec(0x2D3F79C0, &r.length, 1); r.hours = (uint32_t)l.u(0x8609D52C, 0xFFFFFF); r.type = (uint32_t)l.u(0x1CBBBE30, 1);
    r.flags = (uint32_t)l.u(0x67D26872); r.picture = l.u(0x3593C602); r.fade = l.n(0x575E428D); r.bulb = (uint32_t)l.u(0x93C52D2C);
    if (r.bulb) {
        for (int i = 0; i < 3; i++) r.rgb |= (uint32_t)std::min(std::max(c[i], 0.0f), 255.0f) << 8 * i;
        r.turn[3] = 1; r.size[0] = r.size[1] = r.size[2] = 1;
        l.vec(0x52A89335, r.at, 3); l.vec(0x26854738, r.turn, 4); l.vec(0xCF0DE827, r.size, 3);
    }
    for (auto& p : l.objs(0x5D5B85C4)) {
        Cut k = {}; p.vec(POSITION, k.v, 4); k.v[4] = p.n(0x6E9C2BB6);
        if ((k.v[0] || k.v[1] || k.v[2]) && r.planes < 8) r.cut[r.planes++] = k;
    }
    r.inside = -1;
    return r.falloff >= 0.05f && std::max({r.col[0], r.col[1], r.col[2]}) > 0;
}
static const uint32_t kScale = File::Joaat("scale"), kValue = File::Joaat("value"), kColor = File::Joaat("color");
static LightList ReadLights(const Obj& x) { LightList o; for (auto& l : x.objs(LIGHT_LIST)) { Light r; if (ReadLight(l, r)) o.push_back(r); } return o; }
static bool OwnLights(const Obj& x, LightList& own, std::map<uint32_t, LightList>* variants = nullptr) {
    bool has = false;
    for (auto& e : x.objs(EXTENSIONS)) {
        if (e.type() == LIGHTS) { has = true; auto l = ReadLights(e); own.insert(own.end(), l.begin(), l.end()); }
        else if (e.type() == VARIANTS && variants) for (auto& v : e.objs(LIGHT_LIST)) (*variants)[(uint32_t)v.u(NAME)] = ReadLights(v);
    }
    return has;
}
static std::vector<effects::Item> ReadEffects(const Obj& x) {         // those the viewer draws
    std::vector<effects::Item> o;
    for (auto& e : x.objs(EXTENSIONS)) if (e.type() == EFFECTS) for (auto& i : e.objs(EFFECT_LIST)) {
        effects::Item r = {}; r.effect = (uint32_t)i.u(0x727CEE59); if (!effects::Known(r.effect)) continue;
        r.mesh = (uint32_t)i.u(0x6BBCEB55); r.tint = (uint32_t)i.u(kColor, ~0u); r.turn[3] = 1; i.vec(0xD8950703, r.at, 3); i.vec(0x52D24328, r.turn, 4); r.scale = i.n(kScale, 1);
        for (auto& s : i.objs(0x6F8C8277)) if (r.count < 12) r.set[r.count++] = {(uint32_t)s.u(NAME), s.n(kValue)};
        o.push_back(r);
    }
    return o;
}
static Placed ReadPlaced(const Obj& e) {
    Placed p = {}; p.where[6] = 1; p.arch = e.u(ARCHETYPE); e.vec(POSITION, p.where, 3); e.vec(ROTATION, p.where + 3, 4);
    p.sxy = e.n(SCALE_XY, 1); p.sz = e.n(SCALE_Z, 1); p.variant = (uint32_t)e.u(VARIANT); p.hasOwn = OwnLights(e, p.own); return p;
}
static std::string ReadTexts(const Obj& e) {                 // as openvi_signs.entity_texts, JSON; empty: none
    std::string o;
    for (auto& x : e.objs(EXTENSIONS)) if (x.type() == TEXTS) for (auto& t : x.objs(TEXT_LIST)) {
        o += (o.empty() ? "[" : ", ") + ("[" + Quote(t.text(0xA829E9FE))) + ", " + std::to_string((uint32_t)t.u(0x7B58E6A7));
        const std::pair<uint32_t, float> n[] = {{0xA80CC854, 1.f}, {0x91384D57, 0.f}, {0x420AC910, 0.f}, {0x004F9009, 0.f}, {0x8899FBE0, 1.f}, {0x54E9D68B, 1.f}};
        for (auto [k, d] : n) o += ", " + Real(t.n(k, d));
        o += ", " + std::to_string((uint32_t)t.u(0x1C389A17)) + ((uint32_t)t.u(0xC59856D1) == 0x8906C758 ? ", 1" : ", 0") + ((uint32_t)t.u(0xF9B3E658) == 0xDB4E5D09 ? ", 1]" : ", 0]");
    }
    return o.empty() ? o : o + "]";
}
static int Level(uint32_t h) { switch (h) { case 0x8E22C856: return 1; case 0x983C176C: return 2; case 0x12CD0C94: return 3; case 0x81046901: return 4; case 0x6F5D45B3: return 5; } return 0; }

struct Wants { const std::unordered_set<uint64_t>*interiors = nullptr, *rooms = nullptr, *lamps = nullptr; };       // ids of archetypes; null while they are being read

static void ReadFile74(const std::string& path, const Obj& root, bool map, Out& o) {
    const bool lit = path.find("/interiors/") != std::string::npos;
    for (auto& a : root.objs(ARCHETYPES)) {
        const uint64_t id = a.u(ID); const Box box = ArchBox(a); o.arch.push_back({id, box});
        if (auto fx = ReadEffects(a); !fx.empty()) o.effects.push_back({id, std::move(fx)});
        Lamp l; l.arch = id; OwnLights(a, l.own, &l.variants);
        if (!l.own.empty() || std::any_of(l.variants.begin(), l.variants.end(), [](auto& v) { return !v.second.empty(); })) o.lamps.push_back(std::move(l));
        if (a.type() != INTERIOR) continue;
        Interior in; in.id = id; in.box = box;
        auto read = [&](const Obj& of, std::vector<Local>& ents, std::vector<Placed>& placed) { for (auto& e : of.objs(ENTITIES)) if (e.has(POSITION)) { ents.push_back(ReadLocal(e)); if (lit) placed.push_back(ReadPlaced(e)); } };
        read(a, in.ents, in.lit);
        for (auto& s : a.objs(SETS)) { const uint32_t n = (uint32_t)s.u(NAME); in.sets.push_back({n, {}}); in.litSets.push_back({n, {}}); read(s, in.sets.back().second, in.litSets.back().second); }
        for (auto& r : a.objs(ROOMS)) {
            Room q = {}; r.vec(BOX_MIN, q.box, 3); r.vec(BOX_MAX, q.box + 3, 3); q.mod[0] = (uint32_t)r.u(0xA261E0A9); q.mod[1] = (uint32_t)r.u(0xC208509C); q.name = (uint32_t)r.u(NAME);
            if (q.name != LIMBO) in.rooms.push_back(q);
        }
        o.inside.push_back(std::move(in));
    }
}

// The lamps seen from far (LODLightCompiler's table, one of three classes a file): not those whose first flag is set, not tubes (4) and
// not type 32, as the game leaves them out
static void ReadFar(const Obj& t, std::vector<Far>& o) {
    if (!t) return;
    const pres::List at = t.list(POSITION), rgb = t.list(0x94720DEC), power = t.list(0xEFCD993D), type = t.list(0x1CBBBE30), flags = t.list(FLAGS), speed = t.list(0x699DD4D9), row = t.list(0xFDAFB23B), late = t.list(0xA13C79EF), way = t.list(0x5B92FA4B);
    if (!at.count || at.size < 12 || rgb.count != at.count || power.count != at.count || rgb.size != 4 || power.size != 4) return;
    const uint32_t kind = (uint32_t)t.u(CATEGORY); auto whole = [](const pres::List& l, size_t k) { return k < l.count ? (uint32_t)l.f->Whole(l.spec.type, l.spec.ref, l.at + k * l.size) : 0u; };
    for (size_t k = 0; k < at.count; k++) {
        const uint32_t w = whole(type, k); if (w == 4 || w == 32 || whole(flags, k) & 1) continue;
        Far f; memcpy(f.pos, &at.f->d[at.at + k * at.size], 12); f.rgb = rgb.f->get<uint32_t>(rgb.at + k * 4); f.power = power.f->get<float>(power.at + k * 4); f.bits = 0xFFFFFF | std::min(kind, 2u) << 24;
        f.pace = (whole(speed, k) & 0xFFFF) | whole(late, k) << 16; f.way = (whole(row, k) & 0xFFFF) | whole(way, k) << 16;
        if (f.power > 0 && std::isfinite(f.pos[0] + f.pos[1] + f.pos[2] + f.power)) o.push_back(f);
    }
}

static void ReadFile73(const Obj& root, bool map, const Wants& w, Out& o) {         // map: part of the index; else only interiors and lamps count
    o.name = (uint32_t)root.u(NAME); o.parents = root.hashes(PARENTS);
    for (auto& e : root.objs(ENTITIES)) {
        if (!e.has(POSITION)) continue;
        const uint64_t arch = e.u(ARCHETYPE);
        if (w.interiors->count(arch)) { Place p; p.arch = arch; p.where = {0, 0, 0, 0, 0, 0, 1}; e.vec(POSITION, p.where.data(), 3); e.vec(ROTATION, p.where.data() + 3, 4); p.on = e.hashes(SETS_ON); o.places.push_back(std::move(p)); }
        const bool more = e.list(EXTENSIONS).count != 0;
        if (more || w.lamps->count(arch)) { Placed p = ReadPlaced(e); if (p.hasOwn || w.lamps->count(arch)) o.lit.push_back(std::move(p)); }
        if (!map) continue;
        Ent x = {{}, {0, 0, 0, 1}}; e.vec(POSITION, x.pos, 3); e.vec(ROTATION, x.rot, 4);
        x.sxy = e.n(SCALE_XY, 1); x.sz = e.n(SCALE_Z, 1); x.lod = e.n(LOD_DIST, -1); x.child = e.n(CHILD_LOD, 0);
        x.kids = (int)(int64_t)e.u(CHILDREN); x.level = Level((uint32_t)e.u(LEVEL)); x.parent = (int)(int64_t)e.u(PARENT_INDEX, ~0ull); x.parentMap = std::max(0, (int)(int64_t)e.u(PARENT_MAP, ~0ull));
        x.model = (uint32_t)e.u(MODEL); x.arch = arch;
        if (more) for (auto& f : ReadEffects(e)) o.ownEffects.push_back({(int)o.ents.size(), f});
        if (more) if (std::string t = ReadTexts(e); !t.empty()) o.texts.push_back({x.model, {x.pos[0], x.pos[1], x.pos[2]}, (int)o.ents.size(), std::move(t)});
        o.ents.push_back(x);
    }
    if (!map) return;
    ReadFar(root.sub(FAR_LAMPS), o.far_);
    const Obj inst = root.sub(INSTANCED);
    for (auto& i : inst.objs(BATCHES)) {
        const pres::List l = i.list(RECORDS); if (!l.count || File::Base(l.spec.type) != 5) continue;
        const pres::Struct* s = l.f->Find(l.spec.ref); pres::Member m; Obj probe{l.f, s, l.at};
        if (!probe.find(MATRIX, m) || m.offset || File::Base(m.type) != 0x50 || m.ref != 3 || l.size < 48) throw std::runtime_error("instances without a matrix");
        Inst q; q.model = (uint32_t)i.u(MODEL); q.arch = i.u(ARCHETYPE); q.lod = i.n(LOD_DIST, -1); q.m.resize(l.count * 12);
        for (size_t k = 0; k < l.count; k++) memcpy(&q.m[k * 12], &l.f->d[l.at + k * l.size], 48);
        o.inst.push_back(std::move(q));
    }
    for (auto& b : inst.objs(GRASS)) {
        const pres::List l = b.list(RECORDS); if (!l.count || l.size != 16 || File::Base(l.spec.type) != 5) continue;
        pres::Member m; if (!Obj{l.f, l.f->Find(l.spec.ref), l.at}.find(GRASS_RECORD, m) || m.offset) continue;
        Batch q = {}; q.model = (uint32_t)b.u(MODEL); const Obj box = b.sub(GRASS_BOX); box.vec(MIN, q.lo, 3); box.vec(MAX, q.hi, 3);
        q.scale[0] = q.scale[1] = 1; b.vec(GRASS_SCALE, q.scale, 2);
        q.lod = b.n(LOD_DIST, 100); if (q.lod == 0) q.lod = 100; q.end = b.n(FADE_END); if (q.end == 0) q.end = q.lod; q.start = std::min(b.n(FADE_START), q.end); q.orient = b.n(ORIENT);
        q.raw.assign(l.f->d.begin() + l.at, l.f->d.begin() + l.at + l.count * 16); o.grass.push_back(std::move(q));
    }
}

// f(i) on threads, take(i, result) in order on this one, with no more than `ahead` results waiting
template <class T, class F, class G> static void InOrder(size_t n, int threads, size_t ahead, F f, G take) {
    std::vector<std::unique_ptr<T>> slot(ahead); std::mutex m; std::condition_variable made, room; size_t next = 0, taken = 0; bool stop = false; std::vector<std::thread> pool;
    for (int k = 0; k < threads; k++) pool.emplace_back([&] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        for (;;) {
            size_t i; { std::unique_lock<std::mutex> l(m); room.wait(l, [&] { return stop || next >= n || next < taken + ahead; }); if (stop || next >= n) return; i = next++; }
            auto r = std::make_unique<T>(f(i));
            { std::lock_guard<std::mutex> l(m); slot[i % ahead] = std::move(r); } made.notify_one();
        }
    });
    try {
        for (size_t i = 0; i < n; i++) {
            std::unique_ptr<T> r; { std::unique_lock<std::mutex> l(m); made.wait(l, [&] { return slot[i % ahead] != nullptr; }); r = std::move(slot[i % ahead]); }
            take(i, *r);
            { std::lock_guard<std::mutex> l(m); taken = i + 1; } room.notify_all();
        }
    } catch (...) { { std::lock_guard<std::mutex> l(m); stop = true; } room.notify_all(); for (auto& t : pool) t.join(); throw; }
    for (auto& t : pool) t.join();
}

// ============================================================ turning things (single precision, in the order the scripts do it)
struct V3 { float x, y, z; };
static V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 Turn(const float* q, V3 v) {           // by a stored, so inverted, quaternion
    const V3 u = {-q[0], -q[1], -q[2]}; const float w = q[3]; V3 t = Cross(u, v); t = {2 * t.x, 2 * t.y, 2 * t.z}; const V3 c = Cross(u, t);
    return {v.x + w * t.x + c.x, v.y + w * t.y + c.y, v.z + w * t.z + c.z};
}
static void TurnTo(const float* q, float* v) { const V3 r = Turn(q, {v[0], v[1], v[2]}); v[0] = r.x; v[1] = r.y; v[2] = r.z; }
static void Aim(Light& l, const float* q) { TurnTo(q, l.dir); TurnTo(q, l.tan); for (auto& c : l.cut) TurnTo(q, c.v); }
using Lamps = std::unordered_map<uint64_t, Lamp>;
static void Spread(const std::vector<Placed>& items, const Lamps& lamps, LightList& out) {
    for (auto& p : items) {
        const LightList* ls = nullptr;
        if (p.hasOwn) ls = &p.own; else if (auto it = lamps.find(p.arch); it != lamps.end()) { auto v = it->second.variants.find(p.variant); ls = v != it->second.variants.end() ? &v->second : &it->second.own; }
        if (ls) for (Light l : *ls) {
            const V3 at = Turn(p.where + 3, {l.pos[0] * p.sxy, l.pos[1] * p.sxy, l.pos[2] * p.sz});
            l.pos[0] = p.where[0] + at.x; l.pos[1] = p.where[1] + at.y; l.pos[2] = p.where[2] + at.z; Aim(l, p.where + 3); out.push_back(l);
        }
    }
}

// ============================================================ files
struct Writer {
    FILE* f; fs::path path, part;
    explicit Writer(const fs::path& p) : path(p), part(p.wstring() + L".part") { f = _wfopen(part.c_str(), L"wb"); if (!f) throw std::runtime_error("cannot write " + ttpf::Utf8(p.wstring())); setvbuf(f, nullptr, _IOFBF, 4 << 20); }
    ~Writer() { if (f) { fclose(f); std::error_code ec; fs::remove(part, ec); } }
    void Put(const void* p, size_t n) { if (n && fwrite(p, 1, n, f) != n) throw std::runtime_error("disk full?"); }
    // the open map reads the old file until the new one is there: that one is moved out of the way, and goes when nobody has it
    bool Swap() {
        const std::wstring old = path.wstring() + L".old"; DeleteFileW(old.c_str());
        if (MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        if (!MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
        const bool ok = MoveFileExW(part.c_str(), path.c_str(), 0); if (!ok) MoveFileExW(old.c_str(), path.c_str(), 0); else DeleteFileW(old.c_str()); return ok;
    }
    void Done() { const bool ok = !fclose(f); f = nullptr; if (!ok) throw std::runtime_error("disk full?"); if (!Swap()) throw std::runtime_error("cannot replace " + ttpf::Utf8(path.wstring())); }
};
std::string Stamp(const Paths& p) {          // changes with the game's archives and the names
    uint64_t h = 1469598103934665603ull; auto add = [&](const void* d, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t*)d)[i]) * 1099511628211ull; };
    std::error_code ec; std::vector<fs::path> files; for (fs::recursive_directory_iterator it(p.game, ec), end; !ec && it != end; it.increment(ec)) if (it->path().extension() == L".rpf") files.push_back(it->path());
    std::sort(files.begin(), files.end()); files.push_back(p.names);
    for (auto& f : files) { const uint64_t v[2] = {(uint64_t)fs::file_size(f, ec), (uint64_t)fs::last_write_time(f, ec).time_since_epoch().count()}; const std::wstring n = f.filename().wstring(); add(n.data(), n.size() * 2); add(v, 16); }
    add(&kVersion, 4); char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return b;
}

// the kept description only fits these very files (OpenVI's old scripts write some of the same names)
static std::string Mark(const Paths& p) {
    std::string o; std::error_code ec; for (auto n : {L"all.bin", L"all.grass", L"native_all.interiors", L"native_all.bulbs"}) { const fs::path f = fs::path(p.cache) / n; o += " " + std::to_string(fs::file_size(f, ec)) + ":" + std::to_string(fs::last_write_time(f, ec).time_since_epoch().count()); }
    return o;
}
struct Model { std::string path; int drawable; uint32_t name; std::string sign; };
struct Models {
    std::vector<Model> list; std::unordered_map<std::string, int> at;
    int Add(const std::string& path, int drawable, uint32_t name) {
        auto [it, fresh] = at.try_emplace(path + "|" + std::to_string(drawable), (int)list.size());
        if (fresh) list.push_back({path, drawable, name, ""});
        return it->second;
    }
};
static std::string ModelsJson(const std::vector<Model>& m) {
    std::string o = "["; char b[16];
    for (size_t i = 0; i < m.size(); i++) { snprintf(b, sizeof b, "%08x", m[i].name); o += (i ? ", {\"path\": " : "{\"path\": ") + Quote(m[i].path) + ", \"drawable\": " + std::to_string(m[i].drawable) + ", \"name\": \"" + b + "\"" + (m[i].sign.empty() ? "" : ", \"sign\": " + Quote(m[i].sign)) + "}"; }
    return o + "]";
}

Reply Kept(const Paths& p) {
    Reply r;
    std::ifstream f(fs::path(p.cache) / L"native_all.reply", std::ios::binary); std::string stamp; if (!f || !std::getline(f, stamp) || stamp != Stamp(p) + Mark(p)) return r;
    std::string text((std::istreambuf_iterator<char>(f)), {});
    try { r.head = json::Parse(text); } catch (std::exception&) { return r; }
    for (auto& name : {r.head["file"].str(), r.head["grass_file"].str(), r.head["interiors"]["file"].str(), r.head["bulbs"]["file"].str()}) { std::error_code ec; if (!name.empty() && !fs::exists(fs::u8path(name), ec)) return r; }
    r.ok = true; return r;
}
template <class T> static bool ReadAll(std::ifstream& f, std::vector<T>& v, size_t n) { v.resize(n); return !n || (bool)f.read((char*)v.data(), (std::streamsize)(n * sizeof(T))); }
bool ReadLights(const Paths& p, Lights& o) {
    std::ifstream f(fs::path(p.cache) / L"native_all.lights", std::ios::binary); uint64_t n[2]; if (!f.read((char*)n, 16)) return false;
    o.lights = (size_t)n[0]; o.cuts = (size_t)n[1]; return ReadAll(f, o.data, o.lights * kLightRecord + o.cuts * 20);
}
bool ReadFar(const Paths& p, std::vector<Far>& o) { std::ifstream f(fs::path(p.cache) / L"native_all.far", std::ios::binary); uint64_t n; return f.read((char*)&n, 8) && ReadAll(f, o, (size_t)n); }
bool ReadRooms(const Paths& p, Rooms& o) { std::ifstream f(fs::path(p.cache) / L"native_all.rooms", std::ios::binary); uint64_t n; return f.read((char*)&n, 8) && ReadAll(f, o.rows, (size_t)n * 18) && ReadAll(f, o.names, (size_t)n * 3); }

// ============================================================ the build
struct Record { float pos[3], rot[4], sxy, sz, lod, child, lo[3], hi[3]; int model, kids, level, parent; };      // openvi_world.ENTITY
static_assert(sizeof(Record) == 84);

Reply Build(const Paths& paths, Progress* progress, int threads) {
    using Clock = std::chrono::steady_clock; const auto t0 = Clock::now(); auto secs = [&] { return std::chrono::duration<double>(Clock::now() - t0).count(); };
    fs::create_directories(paths.cache); std::ofstream log(fs::path(paths.cache) / L"native_build.log"); log.precision(3); auto say = [&](const std::string& s) { log << secs() << " s  " << s << std::endl; };
    if (threads <= 0) threads = std::max(2, (int)std::thread::hardware_concurrency() - 2);
    const std::string stamp = Stamp(paths);
    { std::error_code ec; for (auto n : {L"native_all.reply", L"all.json"}) fs::remove(fs::path(paths.cache) / n, ec); }        // stopped half way there is no index, not a mixed one
    if (progress) progress->part = 1;                  // listing; 2: reading, counted; 3: writing
    rpf9::Archives files; files.Open(paths.game, paths.toc);
    files.Refresh(); say("tables of contents ready");
    std::vector<rpf9::Archives::Row> rows = files.All({2, 3, 4, 73, 74}, paths.names);
    say(std::to_string(rows.size()) + " members listed");

    // ---- model names, and which files to read
    struct Job { const rpf9::Archives::Row* row; bool map; }; std::vector<Job> side, maps; std::vector<std::string> hashed;
    std::unordered_map<uint32_t, std::pair<const std::string*, int>> named;                     // joaat of a file's name -> path, resource type
    for (auto& r : rows) {
        const std::string& p = r.path; const bool map = p.find(kTerrain) != std::string::npos || p.find(kEnvironment) != std::string::npos, any = p.find("/map/") != std::string::npos;
        if (r.e.version == 2 || r.e.version == 3) {
            const std::string label = p.substr(p.rfind('/') + 1);
            if (label[0] == '#') { if (any) hashed.push_back(p); } else { auto [it, fresh] = named.try_emplace(rpf9::Joaat(label), &p, r.e.version); if (!fresh && r.e.version == 2) it->second = {&p, 2}; }
        } else if (r.e.version == 74) side.push_back({&r, map});
        else if (r.e.version == 4) { if (map) side.push_back({&r, true}); }
        else if (map || Starts(p, "levels/")) maps.push_back({&r, map});
    }
    auto byPath = [](const Job& a, const Job& b) { return a.row->path < b.row->path; }; std::sort(side.begin(), side.end(), byPath); std::sort(maps.begin(), maps.end(), byPath); std::sort(hashed.begin(), hashed.end());
    if (progress) { progress->all = (int)(side.size() + maps.size() + hashed.size()); progress->done = 0; progress->part = 2; }
    int errors = 0, others = 0; auto step = [&] { if (progress) { progress->done++; if (progress->stop) throw std::runtime_error("stopped"); } };
    auto read = [&](const Job& j, const Wants& w) {
        Out o; o.version = j.row->e.version;
        try {
            const std::vector<uint8_t> d = files.Read(j.row->archive(), j.row->e);
            if (o.version == 4) {
                rpf9::Resource r(d, j.row->e.system); const size_t hashes = r.deref(0x20); int k = 0, i = 0;
                for (size_t x : r.array(0x30)) { if (x != rpf9::Resource::None) { if (hashes != rpf9::Resource::None) o.dict.push_back({r.u32(hashes + 4 * i), k}); k++; } i++; }
                return o;
            }
            const File f(d, j.row->e.system); if (!f.root) { o.other = true; return o; }
            if (o.version == 74) ReadFile74(j.row->path, f.root, j.map, o); else ReadFile73(f.root, j.map, w, o);
        } catch (std::exception& e) { const int v = o.version; o = Out(); o.version = v; o.error = e.what(); }
        return o;
    };
    auto failed = [&](const Job& j, const Out& o) { others += o.other; if (o.error.empty()) return false; if (errors++ < 20) say("error in " + j.row->path + ": " + o.error); return true; };

    // ---- archetypes, interiors, lamps, model dictionaries
    std::unordered_map<uint64_t, Box> archetypes, plain; std::map<uint64_t, Interior> inside; Lamps lamps; std::unordered_map<uint32_t, std::pair<const std::string*, int>> dict; std::unordered_map<uint64_t, std::vector<effects::Item>> withEffects; std::vector<effects::Placed> shown;
    InOrder<Out>(side.size(), threads, 4096, [&](size_t i) { return read(side[i], {}); }, [&](size_t i, Out& o) {
        step(); if (failed(side[i], o)) return;
        const std::string& p = side[i].row->path; const bool any = p.find("/map/") != std::string::npos;
        for (auto& [h, k] : o.dict) dict.try_emplace(h, &p, k);
        for (auto& [id, fx] : o.effects) withEffects.try_emplace(id, std::move(fx));
        if (side[i].map) for (auto& a : o.arch) archetypes[a.id] = a.box;
        for (auto& l : o.lamps) {
            auto [at, fresh] = lamps.try_emplace(l.arch); const Lamp& w = at->second;
            if (!fresh && (w.own.size() != l.own.size() || (!l.own.empty() && memcmp(w.own.data(), l.own.data(), l.own.size() * sizeof(Light))))) say("two lamps of one name: " + std::to_string(l.arch) + " in " + p);
            at->second = std::move(l);
        }
        if (any) return;
        for (auto& a : o.arch) plain[a.id] = a.box;
        for (auto& in : o.inside) inside[in.id] = std::move(in);
    });
    for (auto& [id, in] : inside) plain.erase(id);
    say(std::to_string(archetypes.size()) + " archetypes, " + std::to_string(lamps.size()) + " kinds of lamps, " + std::to_string(inside.size()) + " interiors, " + std::to_string(dict.size()) + " dictionary models");

    // ---- models stored under a hash only: found by their box
    std::map<std::array<int64_t, 6>, std::vector<std::pair<std::array<float, 6>, const std::string*>>> boxes;
    {
        NativeMeshes meshes(paths); struct R { bool ok; std::array<float, 6> b; }; int n = 0;
        InOrder<R>(hashed.size(), threads, 256, [&](size_t i) { R r{}; try { r.ok = meshes.Box(hashed[i], r.b.data(), r.b.data() + 3); } catch (std::exception&) { r.ok = false; } return r; }, [&](size_t i, R& r) {
            step(); if (!r.ok) return; std::array<int64_t, 6> k; for (int a = 0; a < 6; a++) k[a] = (int64_t)nearbyint(r.b[a]); boxes[k].push_back({r.b, &hashed[i]}); n++;
        });
        say(std::to_string(n) + " of " + std::to_string(hashed.size()) + " nameless models have a box");
    }
    Models models; const Box none;
    auto boxOf = [&](uint64_t id) -> const Box& { auto it = archetypes.find(id); return it == archetypes.end() ? none : it->second; };
    auto modelOf = [&](uint32_t name, const Box& b) {
        if (auto it = dict.find(name); it != dict.end()) return models.Add(*it->second.first, it->second.second, name);
        if (auto it = named.find(name); it != named.end()) return models.Add(*it->second.first, -1, name);
        if (!b.known) return -1;
        double near_ = 0.05; const std::string* best = nullptr;                // the nearest within 5 cm
        const float want[6] = {b.lo[0], b.lo[1], b.lo[2], b.hi[0], b.hi[1], b.hi[2]}; std::array<int64_t, 6> k; for (int a = 0; a < 6; a++) k[a] = (int64_t)nearbyint(want[a]);
        if (auto it = boxes.find(k); it != boxes.end()) for (auto& [x, p] : it->second) { double d = 0; for (int a = 0; a < 6; a++) d = std::max(d, fabs((double)x[a] - want[a])); if (d < near_) { near_ = d; best = p; } }
        return best ? models.Add(*best, -1, name) : -1;
    };

    // ---- the maps
    std::unordered_set<uint64_t> interiorIds, roomIds, lampIds; for (auto& [id, in] : inside) interiorIds.insert(id); for (auto& [id, l] : lamps) lampIds.insert(id);
    const Wants wants{&interiorIds, &roomIds, &lampIds};
    struct Map { uint32_t name; std::vector<uint32_t> parents; size_t first, count; }; std::vector<Map> list;
    std::vector<Record> recs; recs.reserve(1800000); std::vector<std::pair<int, int>> parent; parent.reserve(1800000);       // parentIndex, which of the parents
    std::vector<Text> texts; std::vector<Place> places; LightList lights; std::vector<Far> farLamps; size_t instances = 0, grassRecords = 0;
    auto carried = [](const Record& r, const effects::Item& f) { effects::Placed p; memcpy(p.pos, r.pos, 12); memcpy(p.rot, r.rot, 16); p.sxy = r.sxy; p.sz = r.sz; p.model = r.model; p.item = f; return p; };
    struct GrassRow { float lo[3], hi[3], scale[2], start, end, lod, orient; int model; uint32_t count; uint64_t first; }; static_assert(sizeof(GrassRow) == 64); std::vector<GrassRow> grassRows;
    const fs::path base = fs::path(paths.cache) / L"all.bin"; Writer inst(base.wstring() + L".inst"), grass(fs::path(paths.cache) / L"all.grass"); { const uint8_t zero[64] = {}; grass.Put(zero, 64); }
    InOrder<Out>(maps.size(), threads, 2048, [&](size_t i) { return read(maps[i], wants); }, [&](size_t i, Out& o) {
        step(); if (failed(maps[i], o)) return;
        for (auto& p : o.places) places.push_back(std::move(p));
        if (Starts(maps[i].row->path, "levels/")) Spread(o.lit, lamps, lights);
        if (Starts(maps[i].row->path, "levels/")) farLamps.insert(farLamps.end(), o.far_.begin(), o.far_.end());
        if (!maps[i].map || o.other) return;
        const size_t first = recs.size(); list.push_back({o.name, std::move(o.parents), first, o.ents.size()});
        for (auto& t : o.texts) { t.ent += (int)first; texts.push_back(std::move(t)); }
        for (auto& e : o.ents) {
            const Box& b = boxOf(e.arch); Record r; memcpy(r.pos, e.pos, 12); memcpy(r.rot, e.rot, 16); r.sxy = e.sxy; r.sz = e.sz; r.lod = e.lod > 0 ? e.lod : b.lod; r.child = e.child;
            memcpy(r.lo, b.lo, 12); memcpy(r.hi, b.hi, 12); r.model = modelOf(e.model, b); r.kids = e.kids; r.level = e.level; r.parent = -1; recs.push_back(r); parent.push_back({e.parent, e.parentMap});
            if (auto fx = withEffects.find(e.arch); fx != withEffects.end()) for (auto& f : fx->second) shown.push_back(carried(r, f));
        }
        for (auto& [k, f] : o.ownEffects) shown.push_back(carried(recs[first + k], f));
        for (auto& q : o.inst) {
            const Box& b = boxOf(q.arch); struct { float m[12], lod, lo[3], hi[3]; int model; } r; static_assert(sizeof r == 80);
            r.lod = q.lod > 0 ? q.lod : b.lod > 0 ? b.lod : 150; memcpy(r.lo, b.lo, 12); memcpy(r.hi, b.hi, 12); r.model = modelOf(q.model, b);
            for (size_t k = 0; k < q.m.size(); k += 12) { memcpy(r.m, &q.m[k], 48); inst.Put(&r, 80); } instances += q.m.size() / 12;
        }
        for (auto& g : o.grass) {
            GrassRow r; memcpy(r.lo, g.lo, 12); memcpy(r.hi, g.hi, 12); memcpy(r.scale, g.scale, 8); r.start = g.start; r.end = g.end; r.lod = g.lod; r.orient = g.orient;
            r.model = modelOf(g.model, none); r.count = (uint32_t)(g.raw.size() / 16); r.first = grassRecords; grassRecords += r.count; grassRows.push_back(r); grass.Put(g.raw.data(), g.raw.size());
        }
    });
    if (progress) progress->part = 3;
    say(std::to_string(list.size()) + " maps, " + std::to_string(recs.size()) + " entities, " + std::to_string(instances) + " instances, " + std::to_string(errors) + " errors, " + std::to_string(others) + " files of another kind");
    if (recs.empty()) throw std::runtime_error("no map was found in the game's archives (details: native_build.log in " + ttpf::Utf8(fs::path(paths.cache).wstring()) + ")");      // (not kept)
    grass.Put(grassRows.data(), grassRows.size() * 64); fseek(grass.f, 0, SEEK_SET);
    { struct { uint32_t magic = 0x31535247, version = 1, batches, zero = 0; uint64_t records, table; uint8_t pad[32] = {}; } h; h.batches = (uint32_t)grassRows.size(); h.records = grassRecords; h.table = 64 + grassRecords * 16; static_assert(sizeof h == 64); grass.Put(&h, 64); }
    grass.Done();

    // ---- parents. parentIndex counts the entities of the parent map PARENT_MAP names; it is only taken where that entity has children and
    // is near enough (elsewhere it counts that map's instances): the others stay roots with a distance band (World.link_parents)
    static const float kDefault[8] = {150, 500, 1500, 3000, 6000, 150, 150, 150};
    std::unordered_map<uint32_t, size_t> mapAt; for (size_t i = 0; i < list.size(); i++) mapAt.try_emplace(list[i].name, i);
    size_t withParent = 0, resolved = 0; float lo[3] = {1e18f, 1e18f, 1e18f}, hi[3] = {-1e18f, -1e18f, -1e18f}; std::vector<float> parentChild(recs.size());
    for (auto& m : list) for (size_t i = m.first; i < m.first + m.count; i++) {
        const auto [index, which] = parent[i]; if (index < 0 || (size_t)which >= m.parents.size()) continue;
        auto it = mapAt.find(m.parents[which]); if (it == mapAt.end() || (size_t)index >= list[it->second].count) continue;
        const size_t up = list[it->second].first + index; const Record& u = recs[up]; Record& r = recs[i]; if (u.kids <= 0) continue;
        const float dx = u.pos[0] - r.pos[0], dy = u.pos[1] - r.pos[1], reach = std::max(u.child * 1.5f, 150.0f);
        if (dx * dx + dy * dy < reach * reach) { r.parent = (int)up; parentChild[i] = u.child; withParent++; }
    }
    for (size_t i = 0; i < recs.size(); i++) {
        Record& r = recs[i]; const float d = kDefault[std::clamp(r.level, 0, 7)];
        if (!(r.lod > 0)) r.lod = r.parent >= 0 && parentChild[i] > 0 ? parentChild[i] : d;
        if (r.child > 0 && r.lod <= r.child) r.lod = std::max(r.child * 2.0f, d);          // a parent outlasts the distance it hands over at
        resolved += r.model >= 0; for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], r.pos[a]); hi[a] = std::max(hi[a], r.pos[a]); }
    }
    if (recs.empty()) for (int a = 0; a < 3; a++) { lo[a] = 0; hi[a] = 1; }
    {
        Writer w(base); w.Put(recs.data(), recs.size() * sizeof(Record)); inst.Done();
        FILE* f = _wfopen(inst.path.c_str(), L"rb"); std::vector<uint8_t> buf(16 << 20); size_t n; if (!f) throw std::runtime_error("instances lost");
        try { while ((n = fread(buf.data(), 1, buf.size(), f)) > 0) w.Put(buf.data(), n); } catch (...) { fclose(f); throw; } fclose(f); fs::remove(inst.path); w.Done();
    }
    say("records written");

    {   // far marsh water: where the near tiles below each far one lie, from it; one placement speaks for a model
        std::unordered_map<std::string, int> owner; std::map<std::string, std::vector<float>> tiles; std::vector<char> close(models.list.size()); for (size_t i = 0; i < close.size(); i++) close[i] = Ends(models.list[i].path, "_waterveg");
        for (size_t i = 0; i < recs.size(); i++) if (recs[i].model >= 0 && close[recs[i].model]) for (int up = recs[i].parent; up >= 0; up = recs[up].parent) if (const int m = recs[up].model; m >= 0) {
            const std::string key = models.list[m].path + "|" + std::to_string(models.list[m].drawable); if (owner.try_emplace(key, up).first->second != up) continue;
            auto& v = tiles[key]; for (int a = 0; a < 3; a++) v.push_back((float)(nearbyint((double)(recs[i].pos[a] - recs[up].pos[a]) * 1000) / 1000));
        }
        Writer w(fs::path(paths.cache) / L"native_all.marsh"); for (auto& [k, v] : tiles) { const uint32_t a = (uint32_t)k.size(), b = (uint32_t)v.size(); w.Put(&a, 4); w.Put(k.data(), a); w.Put(&b, 4); w.Put(v.data(), b * 4); } w.Done();
    }

    // ---- the reply: what the index's files do not hold
    auto file = [&](const wchar_t* name) { return Quote(ttpf::Utf8((fs::path(paths.cache) / name).wstring())); };
    auto three = [](const float* v) { return "[" + Real(v[0]) + ", " + Real(v[1]) + ", " + Real(v[2]) + "]"; };
    std::string head = "\"tile\": \"all\", \"version\": 10, \"entities\": " + std::to_string(recs.size()) + ", \"instances\": " + std::to_string(instances) + ", \"with_parent\": " + std::to_string(withParent) +
        ", \"resolved\": " + std::to_string(resolved) + ", \"maps\": " + std::to_string(list.size()) + ", \"districts\": [\"all\"], \"area\": [[-2048.0, -2048.0], [2048.0, 2048.0]], \"min\": " + three(lo) + ", \"max\": " + three(hi) +
        ", \"grass_batches\": " + std::to_string(grassRows.size()) + ", \"grass_instances\": " + std::to_string(grassRecords);
    { const std::string t = "{" + head + ", \"models\": " + ModelsJson(models.list) + "}"; Writer w(fs::path(paths.cache) / L"all.json"); w.Put(t.data(), t.size()); w.Done(); }
    {
        std::string t = "{\"version\": 1, \"texts\": ["; for (size_t i = 0; i < texts.size(); i++) t += (i ? ", [" : "[") + std::to_string(texts[i].model) + ", " + three(texts[i].pos) + ", " + texts[i].json + "]";
        t += "]}"; Writer w(fs::path(paths.cache) / L"all.texts.json"); w.Put(t.data(), t.size()); w.Done();
    }
    // an entity with texts of its own gets a model of its own: the same drawable and the texts
    std::string signs; size_t nsigns = 0; std::unordered_set<int> taken; auto sign = [&](int e, int m) { signs += (nsigns++ ? ", [" : "[") + std::to_string(e) + ", " + std::to_string(m) + "]"; };
    std::map<std::pair<int, std::string>, int> made;
    auto special = [&](int m, const std::string& what) { auto [it, fresh] = made.try_emplace({m, what}, (int)models.list.size()); if (fresh) { Model c = models.list[m]; c.sign = what; models.list.push_back(std::move(c)); } return it->second; };
    for (auto& t : texts) if (const int m = recs[t.ent].model; m >= 0 && taken.insert(t.ent).second) sign(t.ent, special(m, t.json));
    // vehicle props: their colour sets spread over the entities by position (the map does not say which one an entity shows)
    try {
        {
            const auto kits = special::Vehicles(files, paths); say(std::to_string(kits->size()) + " vehicle props with paint");
            std::vector<int> of(models.at.size());
            for (size_t i = 0; i < of.size(); i++) {
                if (models.list[i].sign.empty()) if (const special::Kit* k = special::Find(*kits, models.list[i].path)) of[i] = (int)k->sets.size();
            }
            for (size_t e = 0; e < recs.size(); e++) if (const int m = recs[e].model; m >= 0 && of[m] > 1) {
                int64_t at[3]; for (int a = 0; a < 3; a++) at[a] = (int64_t)nearbyintf(recs[e].pos[a] * 100);
                int64_t k = ((at[0] * 73856093 ^ at[1] * 19349663 ^ at[2] * 83492791) >> 7) % of[m]; if (k < 0) k += of[m];
                if (k && taken.insert((int)e).second) sign((int)e, special(m, std::to_string(k)));
            }
        }
    } catch (std::exception& e) { say(std::string("vehicle props: ") + e.what()); }
    say(std::to_string(texts.size()) + " entities with texts, " + std::to_string(nsigns) + " entities with a model of their own");
    head += ", \"signs\": [" + signs + "]"; const size_t lit = lights.size();

    // ---- interiors: their entities placed in the world
    std::sort(places.begin(), places.end(), [](auto& a, auto& b) { return a.key() < b.key(); });
    static const std::string undraped = "/prop_am_mattress_queen_megarig_01a";       // bedclothes stored as a flat sheet in the place of the made bed (openvi_interiors.UNDRAPED)
    std::vector<Record> inner; int count = 0; Rooms rooms;
    std::map<std::array<float, 6>, std::vector<Room>> roomsOf; for (auto& [id, in] : inside) { std::array<float, 6> k; memcpy(k.data(), in.box.lo, 12); memcpy(&k[3], in.box.hi, 12); auto& v = roomsOf[k]; for (auto& r : in.rooms) if (std::find(v.begin(), v.end(), r) == v.end()) v.push_back(r); }
    for (auto& p : places) {
        const Interior& in = inside[p.arch]; float pq[4] = {-p.where[3], -p.where[4], -p.where[5], p.where[6]};       // an interior's rotation is stored as it is, unlike every other entity's
        {   // its rooms: a matrix from the world into it, and their boxes
            double q[4] = {p.where[3], p.where[4], p.where[5], p.where[6]}; const double l = std::max(sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]), 1e-9); for (double& x : q) x /= l;
            double m[3][4]; for (int k = 0; k < 3; k++) { double v[3] = {}, u[3] = {-q[0], -q[1], -q[2]}, t[3]; v[k] = 1; for (int a = 0; a < 3; a++) t[a] = 2 * (u[(a + 1) % 3] * v[(a + 2) % 3] - u[(a + 2) % 3] * v[(a + 1) % 3]);
                for (int a = 0; a < 3; a++) m[a][k] = v[a] + q[3] * t[a] + (u[(a + 1) % 3] * t[(a + 2) % 3] - u[(a + 2) % 3] * t[(a + 1) % 3]); }
            for (auto& r : m) r[3] = -(r[0] * p.where[0] + r[1] * p.where[1] + r[2] * p.where[2]);
            std::array<float, 6> k; memcpy(k.data(), in.box.lo, 12); memcpy(&k[3], in.box.hi, 12);
            for (auto& r : roomsOf[k]) { for (auto& row : m) for (double x : row) rooms.rows.push_back((float)x); rooms.rows.insert(rooms.rows.end(), r.box, r.box + 6); rooms.names.insert(rooms.names.end(), {r.mod[0], r.mod[1], r.name}); }
        }
        if (!(p.where[0] >= lo[0] && p.where[0] <= hi[0] && p.where[1] >= lo[1] && p.where[1] <= hi[1])) continue;
        count++; const float sx = in.box.hi[0] - in.box.lo[0], sy = in.box.hi[1] - in.box.lo[1], sz = in.box.hi[2] - in.box.lo[2], reach = in.box.lod + 0.5f * sqrtf(sx * sx + sy * sy + sz * sz);     // the game drops the whole interior there
        auto put = [&](const std::vector<Local>& es) {
            for (auto& e : es) {
                auto it = named.find(e.model); if (it != named.end() && Ends(*it->second.first, undraped)) continue;
                const int m = it == named.end() ? -1 : models.Add(*it->second.first, -1, e.model); auto a = plain.find(e.arch); const Box& b = a == plain.end() ? none : a->second;
                Record r = {}; const V3 at = Turn(pq, {e.pos[0], e.pos[1], e.pos[2]}); r.pos[0] = p.where[0] + at.x; r.pos[1] = p.where[1] + at.y; r.pos[2] = p.where[2] + at.z;
                const float *c = e.rot, *q = pq; const V3 x = Cross({c[0], c[1], c[2]}, {q[0], q[1], q[2]});        // stored ones are inverted: conj(p c) = conj(c) conj(p)
                r.rot[0] = c[3] * q[0] + q[3] * c[0] + x.x; r.rot[1] = c[3] * q[1] + q[3] * c[1] + x.y; r.rot[2] = c[3] * q[2] + q[3] * c[2] + x.z; r.rot[3] = c[3] * q[3] - (c[0] * q[0] + c[1] * q[1] + c[2] * q[2]);
                const float lod = e.lod > 0 ? e.lod : b.lod; r.sxy = e.sxy; r.sz = e.sz; r.lod = std::min(lod > 0 ? lod : 60.0f, reach); memcpy(r.lo, b.lo, 12); memcpy(r.hi, b.hi, 12); r.model = m; r.parent = -1; inner.push_back(r);
                if (auto fx = withEffects.find(e.arch); fx != withEffects.end()) for (auto& f : fx->second) shown.push_back(carried(r, f));
            }
        };
        put(in.ents); for (uint32_t s : p.on) for (size_t k = in.sets.size(); k--;) if (in.sets[k].first == s) { put(in.sets[k].second); break; }
    }
    { Writer w(fs::path(paths.cache) / L"native_all.interiors"); w.Put(inner.data(), inner.size() * sizeof(Record)); w.Done(); Writer q(fs::path(paths.cache) / L"native_all.rooms"); const uint64_t n = rooms.names.size() / 3; q.Put(&n, 8); q.Put(rooms.rows.data(), rooms.rows.size() * 4); q.Put(rooms.names.data(), rooms.names.size() * 4); q.Done(); }
    if (count) head += ", \"interiors\": {\"file\": " + file(L"native_all.interiors") + ", \"entities\": " + std::to_string(inner.size()) + ", \"count\": " + std::to_string(count) + "}";
    say(std::to_string(count) + " interiors with " + std::to_string(inner.size()) + " entities, " + std::to_string(rooms.names.size() / 3) + " rooms");

    { Writer w(fs::path(paths.cache) / L"native_all.effects"); const uint64_t n = shown.size(); w.Put(&n, 8); w.Put(shown.data(), shown.size() * sizeof(effects::Placed)); w.Done(); }
    say(std::to_string(shown.size()) + " particle effects");

    // ---- lamps in them
    std::map<uint64_t, std::pair<LightList, std::map<uint32_t, LightList>>> litRooms;
    for (int n = 0; n < (int)places.size(); n++) {
        const Place& p = places[n]; auto it = litRooms.find(p.arch);
        if (it == litRooms.end()) { it = litRooms.emplace(p.arch, std::pair<LightList, std::map<uint32_t, LightList>>()).first; const Interior& in = inside[p.arch]; Spread(in.lit, lamps, it->second.first); for (auto& [s, l] : in.litSets) { auto& o = it->second.second[s]; o.clear(); Spread(l, lamps, o); } }
        const float q[4] = {-p.where[3], -p.where[4], -p.where[5], p.where[6]};
        auto put = [&](const LightList& ls) { for (Light l : ls) { const V3 at = Turn(q, {l.pos[0], l.pos[1], l.pos[2]}); l.pos[0] = p.where[0] + at.x; l.pos[1] = p.where[1] + at.y; l.pos[2] = p.where[2] + at.z; Aim(l, q); l.inside = n; lights.push_back(l); } };
        put(it->second.first); for (uint32_t s : p.on) if (auto x = it->second.second.find(s); x != it->second.second.end()) put(x->second);
    }
    // the bulbs (openvi_lights._bulbs): a model laid into each light, z along its direction and x along its tangent
    struct Bulb { float m[12], lod, box[6]; int model; uint32_t rgb; int inside; }; static_assert(sizeof(Bulb) == 88); std::vector<Bulb> bulbs;
    std::vector<Cut> cuts;
    {
        Writer w(fs::path(paths.cache) / L"native_all.lights"); for (auto& l : lights) for (uint32_t k = 0; k < l.planes; k++) cuts.push_back(l.cut[k]);
        const uint64_t n[2] = {lights.size(), cuts.size()}; w.Put(n, 16); uint32_t first = 0;
        for (auto& l : lights) { Light r = l; r.planes = first << 4 | l.planes; first += l.planes; w.Put(&r, kLightRecord); } w.Put(cuts.data(), cuts.size() * sizeof(Cut)); w.Done();
    }
    {   // the lamps seen from far: the table has no hours, they come from the lamp at the same place
        std::unordered_map<uint64_t, std::vector<uint32_t>> at; auto key = [](int x, int y, int z) { return (uint64_t)(x + (1 << 20)) << 42 | (uint64_t)(y + (1 << 20)) << 21 | (uint64_t)(z + (1 << 20)); };
        auto cell = [](float v) { return (int)floorf(v * 2); }; for (uint32_t i = 0; i < lights.size(); i++) if (lights[i].inside < 0) at[key(cell(lights[i].pos[0]), cell(lights[i].pos[1]), cell(lights[i].pos[2]))].push_back(i);
        size_t same = 0; for (auto& f : farLamps) {
            float best = 0.02f; const Light* l = nullptr; int lo[3], hi[3]; for (int a = 0; a < 3; a++) { lo[a] = cell(f.pos[a] - best); hi[a] = cell(f.pos[a] + best); }
            for (int x = lo[0]; x <= hi[0]; x++) for (int y = lo[1]; y <= hi[1]; y++) for (int z = lo[2]; z <= hi[2]; z++) if (auto it = at.find(key(x, y, z)); it != at.end()) for (uint32_t i : it->second) {
                const Light& q = lights[i]; const float d = std::max({fabsf(q.pos[0] - f.pos[0]), fabsf(q.pos[1] - f.pos[1]), fabsf(q.pos[2] - f.pos[2])}); if (d < best) { best = d; l = &q; }
            }
            if (l) { same++; f.bits = (f.bits & 0xFF000000) | (l->hours & 0xFFFFFF); }
        }
        Writer w(fs::path(paths.cache) / L"native_all.far"); const uint64_t n = farLamps.size(); w.Put(&n, 8); w.Put(farLamps.data(), farLamps.size() * sizeof(Far)); w.Done();
        say(std::to_string(farLamps.size()) + " lamps seen from far, " + std::to_string(same) + " of them known");
    }
    auto unit = [](V3 v) { const float l = std::max(sqrtf(v.x * v.x + v.y * v.y + v.z * v.z), 1e-6f); return V3{v.x / l, v.y / l, v.z / l}; };
    for (auto& l : lights) if (l.bulb) {
        const V3 z = unit({l.dir[0], l.dir[1], l.dir[2]}); const float d = l.tan[0] * z.x + l.tan[1] * z.y + l.tan[2] * z.z; const V3 x = unit({l.tan[0] - z.x * d, l.tan[1] - z.y * d, l.tan[2] - z.z * d}), y = Cross(z, x);
        const float R[3][3] = {{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}}, q[4] = {-l.turn[0], -l.turn[1], -l.turn[2], l.turn[3]}; Bulb b = {};
        for (int c = 0; c < 3; c++) { const V3 t = Turn(q, {c == 0 ? 1.f : 0.f, c == 1 ? 1.f : 0.f, c == 2 ? 1.f : 0.f}); const float m[3] = {t.x * l.size[c], t.y * l.size[c], t.z * l.size[c]}; for (int a = 0; a < 3; a++) b.m[a * 4 + c] = R[a][0] * m[0] + R[a][1] * m[1] + R[a][2] * m[2]; }
        for (int a = 0; a < 3; a++) b.m[a * 4 + 3] = l.pos[a] + (R[a][0] * l.at[0] + R[a][1] * l.at[1] + R[a][2] * l.at[2]);
        if (!std::all_of(b.m, b.m + 12, [](float v) { return std::isfinite(v); }) || !(b.m[3] >= lo[0] && b.m[3] <= hi[0] && b.m[7] >= lo[1] && b.m[7] <= hi[1])) continue;
        auto it = named.find(l.bulb); if (it == named.end() || it->second.first->find("/le_proxy") != std::string::npos) continue;         // le_proxy_*: only the game's probes see them
        b.model = models.Add(*it->second.first, -1, l.bulb); b.lod = l.inside < 0 && l.falloff >= 8 ? 150 : std::max(l.fade, 40.0f); for (int a = 0; a < 6; a++) b.box[a] = a < 3 ? -0.6f : 0.6f; b.rgb = l.rgb; b.inside = l.inside >= 0; bulbs.push_back(b);
    }
    { Writer w(fs::path(paths.cache) / L"native_all.bulbs"); w.Put(bulbs.data(), bulbs.size() * sizeof(Bulb)); w.Done(); }
    head += ", \"bulbs\": {\"file\": " + file(L"native_all.bulbs") + ", \"count\": " + std::to_string(bulbs.size()) + "}";
    say(std::to_string(lights.size()) + " lights (" + std::to_string(lights.size() - lit) + " inside), " + std::to_string(bulbs.size()) + " bulbs");

    const std::string text = "{" + head + ", \"file\": " + file(L"all.bin") + ", \"grass_file\": " + file(L"all.grass") + ", \"models\": " + ModelsJson(models.list) + "}";
    { const std::string first = stamp + Mark(paths) + "\n"; Writer w(fs::path(paths.cache) / L"native_all.reply"); w.Put(first.data(), first.size()); w.Put(text.data(), text.size()); w.Done(); }
    say("done, " + std::to_string(models.list.size()) + " models");
    Reply r; r.head = json::Parse(text); r.ok = true; return r;
}
} // namespace world_index
