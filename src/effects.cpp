#include "effects.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <unordered_map>

#include "decode.h"
#include "native_mesh.h"

namespace effects {
using rpf9::Resource;
constexpr size_t None = Resource::None;
constexpr float kNear = 1e-4f;

// ent_amb_fountain_shower and ent_amb_fountain_splash, by the names the map calls them
static const uint32_t kKnown[] = {0x86012CA2, 0x3076C98C};
bool Known(uint32_t e) { return std::find(std::begin(kKnown), std::end(kKnown), e) != std::end(kKnown); }
bool Read(const world_index::Paths& p, std::vector<Placed>& out) {
    std::ifstream f(std::filesystem::path(p.cache) / L"native_all.effects", std::ios::binary); uint64_t n = 0; if (!f.read((char*)&n, 8) || n > 10000000) return false;
    out.resize((size_t)n); return !n || (bool)f.read((char*)out.data(), (std::streamsize)(n * sizeof(Placed)));
}

// ============================================================ the rules
struct V4 { float v[4]; };
struct Key { float t; V4 v; };
using Keys = std::vector<Key>;
static V4 At(const Keys& k, float t, const V4& def) {
    if (k.empty()) return def; if (t <= k[0].t) return k[0].v;
    for (size_t i = 1; i < k.size(); i++) if (t < k[i].t) { const float w = (t - k[i - 1].t) / std::max(k[i].t - k[i - 1].t, 1e-6f); V4 o; for (int a = 0; a < 4; a++) o.v[a] = k[i - 1].v.v[a] + (k[i].v.v[a] - k[i - 1].v.v[a]) * w; return o; }
    return k.back().v;
}
// a setting over time, and what it turns into where one of the effect's evolutions is at 1
struct Track {
    Keys keys; V4 def{}; std::vector<std::pair<int, Keys>> to;       // which evolution
    V4 at(float t, const float* w) const {
        const V4 a = At(keys, t, def); V4 o = a;
        for (auto& [e, k] : to) if (w[e] > 0) { const V4 b = At(k, t, def); for (int i = 0; i < 4; i++) o.v[i] += (b.v[i] - a.v[i]) * w[e]; }
        return o;
    }
};
static V4 All(float x) { return {{x, x, x, x}}; }
enum : uint32_t { LOD = 0x2FBE6388 };
struct Event {
    std::vector<uint32_t> evolutions;
    Track rate, life, playback, speed, size, accel, damp;            // of the emitter
    int shape = 0; Track at, turn, outer, inner, along;               // where speeds come from: 1 box, 2 ball; along: speed (and angle) along the surface's normal
    bool hasAccel = false, hasDamp = false, hasTurn = false, hasSize = false, hasCull = false, accumulate = false, initialSpeed = false, proportional = true;
    Track accMin, accMax, dampMin, dampMax, turn0, turn1, spin0, spin1, wh0, wh1, sides, stretch, cullHeight, colA, colB, bend0, bend1;
    int align = 0; float flipU = 0, flipV = 0, depth = 0, soft = 0; Look look;
};
struct Rule { std::vector<std::unique_ptr<Event>> events; float fade = 140, cull = 150, lod0 = 15, lod1 = 45; };

static Track ReadTrack(const Resource& r, size_t at, V4 def, std::unordered_map<uint32_t, std::vector<Track*>>* names, Track& t) {
    auto keys = [&](size_t list) { Keys k; const size_t p = r.deref(list); const int n = r.u16(list + 8); if (p != None) for (int i = 0; i < n; i++) k.push_back({r.f32(p + 32 * i), {{r.f32(p + 32 * i + 16), r.f32(p + 32 * i + 20), r.f32(p + 32 * i + 24), r.f32(p + 32 * i + 28)}}}); return k; };
    t.keys = keys(at + 8); t.def = def; if (names) (*names)[r.u32(at + 0x28)].push_back(&t); return t;
}
static std::string Text(const Resource& r, size_t at) { const size_t p = r.deref(at); std::string s; if (p != None) for (size_t i = p; r.u8(i); i++) s += (char)r.u8(i); return s; }

static std::unique_ptr<Rule> ReadRule(const Resource& r, uint32_t name) {
    const size_t dict = r.must(0x28); size_t rule = None;
    for (size_t e : r.array(dict + 0x30)) if (e != None && rpf9::Joaat(Text(r, e + 0x20)) == name) { rule = e; break; }
    if (rule == None) return nullptr;
    auto o = std::make_unique<Rule>(); o->fade = r.f32(rule + 0xA4); o->cull = r.f32(rule + 0xA8); o->lod0 = r.f32(rule + 0xAC); o->lod1 = r.f32(rule + 0xB0);
    for (size_t ev : r.array(rule + 0x38)) {
        if (ev == None) continue;
        const size_t em = r.deref(ev + 0x50), pa = r.deref(ev + 0x58), evo = r.deref(ev + 0x30); if (em == None || pa == None) continue;
        auto e = std::make_unique<Event>(); std::unordered_map<uint32_t, std::vector<Track*>> names;
        auto track = [&](size_t at, Track& t, V4 def) { ReadTrack(r, at, def, &names, t); };
        track(em + 0x48, e->rate, All(0)); track(em + 0xC8, e->life, All(1)); track(em + 0x108, e->playback, All(1)); track(em + 0x148, e->speed, All(0));
        track(em + 0x188, e->size, All(100)); track(em + 0x1C8, e->accel, All(100)); track(em + 0x208, e->damp, All(100));
        if (const size_t d = r.deref(em + 0x30); d != None) { if (r.u32(d + 0x18C) != 4) continue; track(d + 0x148, e->along, All(0)); }       // only those that come from a surface
        if (const size_t d = r.deref(em + 0x38); d != None) { e->shape = (int)r.u32(d + 0x18C); track(d + 8, e->at, All(0)); track(d + 0x48, e->turn, All(0)); track(d + 0x88, e->outer, All(0)); track(d + 0xC8, e->inner, All(0)); }
        const uint64_t mask = r.u64(pa + 0x180); auto behaviours = r.array(pa + 0x188); size_t k = 0; bool sprite = false;
        for (int b = 0; b < 64 && k < behaviours.size(); b++) {
            if (!(mask >> b & 1)) continue; const size_t q = behaviours[k++]; if (q == None) continue;
            switch (b) {
            case 2: e->hasAccel = true; track(q + 8, e->accMin, All(0)); track(q + 72, e->accMax, All(0)); break;
            case 5: e->hasTurn = true; track(q + 8, e->turn0, All(0)); track(q + 72, e->turn1, All(0)); track(q + 136, e->spin0, All(0)); track(q + 200, e->spin1, All(0)); e->accumulate = r.u8(q + 276) != 0; break;
            case 7: e->hasSize = true; track(q + 8, e->wh0, All(1)); track(q + 72, e->wh1, All(1)); track(q + 136, e->sides, All(1)); track(q + 200, e->stretch, All(0)); e->proportional = r.u8(q + 268) != 0; e->initialSpeed = r.u8(q + 269) != 0; break;
            case 8: e->hasDamp = true; track(q + 8, e->dampMin, All(0)); track(q + 72, e->dampMax, All(0)); break;
            case 12: e->hasCull = r.u32(q + 152) == 1; track(q + 8, e->cullHeight, All(0)); break;
            case 18: track(q + 8, e->bend0, All(0)); track(q + 72, e->bend1, All(0)); for (int a = 0; a < 2; a++) { e->look.move[a] = r.f32(q + 136 + 4 * a); e->look.move[2 + a] = r.f32(q + 144 + 4 * a); e->look.tile[a] = r.f32(q + 152 + 4 * a); e->look.tile[2 + a] = r.f32(q + 160 + 4 * a); } break;
            case 19: track(q + 72, e->colA, All(1)); track(q + 136, e->colB, All(1)); break;
            case 27: sprite = !r.u8(q + 62); e->flipU = r.f32(q + 8); e->flipV = r.f32(q + 12); e->align = (int)r.u32(q + 28); e->depth = r.f32(q + 40); break;
            }
        }
        if (!sprite) continue;
        e->soft = std::max(r.f32(pa + 0x1F4), 0.0f);
        Look& l = e->look; l.normal = r.u64(pa + 0x2F8); l.mask = r.u64(pa + 0x338); l.distortion = r.u64(pa + 0x348); l.edge = r.u64(pa + 0x350); l.lies = e->align == 2;
        if (!l.mask) continue;
        if (evo != None) {
            const size_t list = r.deref(evo); for (int i = 0; list != None && i < r.u16(evo + 8); i++) e->evolutions.push_back(rpf9::Joaat(Text(r, list + 24 * i)));
            const size_t props = r.deref(evo + 0x10);
            for (int i = 0; props != None && i < r.u16(evo + 0x18); i++) {
                const size_t p = props + 24 * i, rec = r.deref(p); auto it = names.find(r.u32(p + 16)); if (rec == None || it == names.end()) continue;
                for (int j = 0; j < r.u16(p + 8); j++) {
                    const size_t q = rec + 0x30 * j; const uint32_t which = r.u32(q + 0x20); if (which >= e->evolutions.size()) continue;
                    Track t; const size_t keys = r.deref(q); for (int n = 0; keys != None && n < r.u16(q + 8); n++) t.keys.push_back({r.f32(keys + 32 * n), {{r.f32(keys + 32 * n + 16), r.f32(keys + 32 * n + 20), r.f32(keys + 32 * n + 24), r.f32(keys + 32 * n + 28)}}});
                    for (Track* to : it->second) to->to.push_back({(int)which, t.keys});
                }
            }
        }
        o->events.push_back(std::move(e));
    }
    return o;
}

// ============================================================ what the map's names mean, and the surfaces
struct Kind { std::unique_ptr<Rule> rule; float scale0 = 1, scale1 = 1; std::vector<std::pair<uint32_t, float>> set; };
static uint32_t Hash(const tree::V* v) { if (!v) return 0; if (v->t == tree::V::Str) return v->s.compare(0, 2, "0x") ? rpf9::Joaat(v->s) : (uint32_t)strtoull(v->s.c_str(), nullptr, 16); return v->t == tree::V::Int ? (uint32_t)v->n.i : v->t == tree::V::Whole ? (uint32_t)v->n.u : 0; }
static float Num(const tree::V* v, float def) { return !v ? def : v->t == tree::V::Real ? (float)v->n.r : v->t == tree::V::Int ? (float)v->n.i : def; }
static std::unordered_map<uint32_t, Kind> ReadKinds(rpf9::Archives& files) {
    std::unordered_map<uint32_t, Kind> o; tree::V info; if (!decode::Structured(files.Read("data/data/effects/vfxentityinfo"), 0, {}, info)) throw std::runtime_error("vfxentityinfo is of another kind");
    const tree::V* all = info.find("0x11c5d2b2"); if (!all) throw std::runtime_error("vfxentityinfo without its map");
    rpf9::Entry en; auto data = files.Read("data/data/effects/ptfx/fxlists/ent_core_amb", &en); const Resource core(std::move(data), en.system);
    for (auto& [key, v] : all->d) {
        const uint32_t name = key.compare(0, 2, "0x") ? rpf9::Joaat(key) : (uint32_t)strtoul(key.c_str(), nullptr, 16); if (!Known(name) || Hash(v.find("0x5e24d84c")) != 0x48F634AD) continue;
        Kind k; k.rule = ReadRule(core, Hash(v.find("0x3092b788"))); if (!k.rule) continue;
        k.scale0 = Num(v.find("0x95e0788a"), 1); k.scale1 = Num(v.find("0x630e9bab"), 1);
        if (const tree::V* s = v.find("0xd3b315a")) for (auto& x : s->l) k.set.push_back({Hash(x.find("0x309f70d0")), Num(x.find("0x109d7d5e"), 0)});
        o.emplace(name, std::move(k));
    }
    return o;
}
struct Surface { struct Tri { float p[3][3], n[3]; }; std::vector<Tri> tris; std::vector<float> sum; };       // sum: running share of the area
static std::shared_ptr<Surface> ReadSurface(rpf9::Archives& files, const std::string& path, int drawable, uint32_t mesh) {
    rpf9::Entry e; auto d = files.Read(path, &e); const Resource r(std::move(d), e.system); std::vector<size_t> ds;
    if (e.version == 2) ds.push_back(0); else if (e.version == 3) ds.push_back(r.must(0x18)); else if (e.version == 4) { for (size_t x : r.array(0x30)) if (x != None) ds.push_back(x); }
    if (ds.empty()) return nullptr; const size_t dr = ds[drawable >= 0 && drawable < (int)ds.size() ? drawable : 0], dict = r.deref(dr + 0xD0); if (dict == None) return nullptr;
    const size_t names = r.must(dict + 0x20); int i = 0;
    for (size_t s : r.array(dict + 0x30)) {
        if (r.u32(names + 4 * i++) != mesh || s == None) continue;
        auto o = std::make_shared<Surface>(); const size_t t = r.must(s + 0x18); const uint32_t n = r.u32(s + 0x20); float all = 0; if (!n || n > 100000) return nullptr;
        for (uint32_t k = 0; k < n; k++) {
            Surface::Tri q; for (int v = 0; v < 3; v++) for (int a = 0; a < 3; a++) q.p[v][a] = r.f32(t + 0x70 * k + 16 * v + 4 * a);
            float u[3], w[3], c[3]; for (int a = 0; a < 3; a++) { u[a] = q.p[1][a] - q.p[0][a]; w[a] = q.p[2][a] - q.p[0][a]; q.n[a] = (r.f32(t + 0x70 * k + 48 + 4 * a) + r.f32(t + 0x70 * k + 64 + 4 * a) + r.f32(t + 0x70 * k + 80 + 4 * a)) / 3; }
            for (int a = 0; a < 3; a++) c[a] = u[(a + 1) % 3] * w[(a + 2) % 3] - u[(a + 2) % 3] * w[(a + 1) % 3];
            all += sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]); o->sum.push_back(all); o->tris.push_back(q);
        }
        if (!(all > 0)) return nullptr; for (float& x : o->sum) x /= all; return o;
    }
    return nullptr;
}

// ============================================================ the particles
struct Particle { float pos[3], vel[3], age, step, r[4], angle, spin, speed0, size[2], uv[4], seed; };      // age 0..1; step: of it a second
struct Emitter {
    const Placed* from; const Event* e; const Rule* rule; std::shared_ptr<Surface> surface; float m[9], pos[3], scale; std::vector<float> w; int lod = -1; float due = 0; uint32_t seed; std::vector<Particle> live;
    float rnd() { seed = seed * 1664525u + 1013904223u; uint32_t x = seed; x ^= x >> 15; x *= 0x27D4EB2Du; x ^= x >> 13; return (x >> 8) / 16777216.0f; }
};
struct Waiting { std::vector<Emitter> made; };
static void Turned(const float q[4], float sign, float m[9]) {         // rows
    const float x = q[0] * sign, y = q[1] * sign, z = q[2] * sign, w = q[3];
    const float r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}; memcpy(m, r, sizeof r);
}
static void Mul(const float m[9], const float v[3], float o[3]) { float t[3]; for (int a = 0; a < 3; a++) t[a] = m[a * 3] * v[0] + m[a * 3 + 1] * v[1] + m[a * 3 + 2] * v[2]; memcpy(o, t, 12); }
static float Len(const float v[3]) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static void Cross(const float a[3], const float b[3], float o[3]) { const float t[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; memcpy(o, t, 12); }
static bool Unit(float v[3]) { const float l = Len(v); if (l < 1e-6f) return false; for (int a = 0; a < 3; a++) v[a] /= l; return true; }
static float Mix(float a, float b, float t) { return a + (b - a) * t; }

static void Birth(Emitter& e, float head) {                             // head: seconds since it was due
    const Event& k = *e.e; const float* w = e.w.data(); Particle p = {}; for (float& x : p.r) x = e.rnd();
    const V4 life = k.life.at(0, w), play = k.playback.at(0, w), speed = k.speed.at(0, w), along = k.along.at(0, w);
    const float rate = Mix(play.v[0], play.v[1], e.rnd()), l = Mix(life.v[0], life.v[1], e.rnd()); if (!(l > 1e-3f) || !(rate > 1e-3f)) return;
    p.step = rate / l; p.size[0] = rate;                                   // the clock of a particle runs at its playback rate
    const Surface& s = *e.surface; const size_t t = std::min<size_t>(std::upper_bound(s.sum.begin(), s.sum.end(), e.rnd()) - s.sum.begin(), s.tris.size() - 1);
    float a = e.rnd(), b = e.rnd(); if (a + b > 1) { a = 1 - a; b = 1 - b; }
    float at[3], n[3]; for (int c = 0; c < 3; c++) at[c] = s.tris[t].p[0][c] * (1 - a - b) + s.tris[t].p[1][c] * a + s.tris[t].p[2][c] * b;
    Mul(e.m, at, at); memcpy(n, s.tris[t].n, 12); Mul(e.m, n, n); Unit(n); for (int c = 0; c < 3; c++) p.pos[c] = e.pos[c] + at[c];
    // the speed: a point of a box or ball beside the emitter, times a factor; and along the surface's normal
    float d[3] = {}; const V4 out = k.outer.at(0, w), in = k.inner.at(0, w), mid = k.at.at(0, w), turn = k.turn.at(0, w);
    if (k.shape == 2) { const float z = 2 * e.rnd() - 1, f = e.rnd() * 6.2831853f, q = sqrtf(std::max(1 - z * z, 0.0f)), rad = Mix(in.v[0], out.v[0], cbrtf(e.rnd())); d[0] = q * sinf(f) * rad; d[1] = z * rad; d[2] = q * cosf(f) * rad; }
    else for (int c = 0; c < 3; c++) d[c] = Mix(in.v[c], out.v[c], e.rnd()) * (e.rnd() < 0.5f ? -0.5f : 0.5f);
    for (int c = 0; c < 3; c++) { const float an = turn.v[c] * 0.01745329f, sn = sinf(an), cs = cosf(an); const int i = (c + 1) % 3, j = (c + 2) % 3; const float y = d[i], z = d[j]; d[i] = y * cs - z * sn; d[j] = y * sn + z * cs; }
    for (int c = 0; c < 3; c++) d[c] += mid.v[c]; Mul(e.m, d, d);
    const float f = Mix(speed.v[0], speed.v[1], e.rnd()), g = Mix(along.v[0], along.v[1], e.rnd()); for (int c = 0; c < 3; c++) p.vel[c] = d[c] * f + n[c] * g;
    p.speed0 = Len(p.vel);
    if (k.hasTurn) p.angle = Mix(k.turn0.at(0, w).v[0], k.turn1.at(0, w).v[0], p.r[1]);
    const int frame = (int)(e.rnd() * 4) & 3; const bool fu = e.rnd() < k.flipU, fv = e.rnd() < k.flipV;       // the images hold two by two
    p.uv[0] = (frame & 1) * 0.5f + (fu ? 0.5f : 0); p.uv[1] = (frame >> 1) * 0.5f + (fv ? 0.5f : 0); p.uv[2] = fu ? -0.5f : 0.5f; p.uv[3] = fv ? -0.5f : 0.5f; p.seed = e.rnd();
    p.age = head * p.step; e.live.push_back(p);
}
static void Step(Emitter& e, float dt) {
    const Event& k = *e.e; const float* w = e.w.data(); const V4 acc = k.accel.at(0, w), dmp = k.damp.at(0, w); float floor0 = 0, floor1 = 0; if (k.hasCull) { const V4 h = k.cullHeight.at(0, w); floor0 = h.v[0] * e.scale; floor1 = h.v[1] * e.scale; }
    for (size_t i = 0; i < e.live.size();) {
        Particle& p = e.live[i]; const float t = p.age, h = dt * p.size[0]; p.age += dt * p.step;
        if (k.hasAccel) { const V4 a = k.accMin.at(t, w), b = k.accMax.at(t, w); for (int c = 0; c < 3; c++) p.vel[c] += Mix(a.v[c], b.v[c], p.r[2]) * acc.v[c] * 0.01f * h; }
        if (k.hasDamp) { const V4 a = k.dampMin.at(t, w), b = k.dampMax.at(t, w); for (int c = 0; c < 3; c++) p.vel[c] *= std::max(0.0f, 1 - Mix(a.v[c], b.v[c], p.r[2]) * dmp.v[c] * 0.01f * h); }
        for (int c = 0; c < 3; c++) p.pos[c] += p.vel[c] * h;
        if (k.hasTurn) { const float v = Mix(k.spin0.at(t, w).v[0], k.spin1.at(t, w).v[0], p.r[1]); if (k.accumulate) p.angle += v * h; else p.spin = v; }
        if (p.age >= 1 || (k.hasCull && p.pos[2] < e.pos[2] + Mix(floor0, floor1, p.r[3]))) { p = e.live.back(); e.live.pop_back(); continue; }
        i++;
    }
    const V4 r = k.rate.at(0, w); e.due += dt * Mix(r.v[0], r.v[1], e.rnd());
    const float all = e.due; for (; e.due >= 1; e.due -= 1) if (e.live.size() < 600) Birth(e, all > 0 ? dt * (e.due - 1) / all : 0);
}

struct Particles::Impl {
    std::shared_ptr<NativeMeshes> meshes; std::vector<Placed> placed; std::vector<uint8_t> scripted; std::vector<std::string> paths; std::vector<int> drawables;
    std::unordered_map<int64_t, std::vector<uint32_t>> cells; std::unordered_map<uint32_t, std::vector<Emitter>> on;
    std::shared_ptr<const std::unordered_map<uint32_t, Kind>> kinds; std::future<std::shared_ptr<const std::unordered_map<uint32_t, Kind>>> reading;
    std::map<std::pair<int, uint32_t>, std::shared_ptr<Surface>> surfaces; std::unordered_map<uint32_t, std::future<std::shared_ptr<Surface>>> asked; std::string error;
    static constexpr float kCell = 64;
    static int64_t Cell(int x, int y) { return (int64_t)x << 32 | (uint32_t)y; }
    void Make(uint32_t i, const std::shared_ptr<Surface>& s) {
        const Placed& p = placed[i]; auto& list = on[i]; list.clear(); auto it = kinds->find(p.item.effect); if (!s || it == kinds->end()) return;
        const Kind& k = it->second; float obj[9], own[9]; Turned(p.rot, -1, obj); Turned(p.item.turn, 1, own);
        int n = 0;
        for (auto& ev : k.rule->events) {
            Emitter e; e.from = &p; e.e = ev.get(); e.rule = k.rule.get(); e.surface = s; e.seed = i * 2654435761u + 77 * ++n; const float a[3] = {p.item.at[0] * p.sxy, p.item.at[1] * p.sxy, p.item.at[2] * p.sz};
            Mul(obj, a, e.pos); for (int c = 0; c < 3; c++) e.pos[c] += p.pos[c];
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) { e.m[r * 3 + c] = 0; for (int q = 0; q < 3; q++) e.m[r * 3 + c] += obj[r * 3 + q] * (q == 2 ? p.sz : p.sxy) * own[q * 3 + c]; }
            e.scale = p.item.scale * p.sxy;
            for (uint32_t name : ev->evolutions) {
                float v = 0; for (auto& [m, x] : k.set) if (m == name) v = x; for (uint32_t c = 0; c < p.item.count; c++) if (p.item.set[c].name == name) v = p.item.set[c].value;
                if (name == LOD) { e.lod = (int)e.w.size(); v = 0; } e.w.push_back(std::clamp(v, 0.0f, 1.0f));
            }
            list.push_back(std::move(e));
        }
    }
};
Particles::Particles() : i_(new Impl) {}
Particles::~Particles() {}
void Particles::Start(std::shared_ptr<NativeMeshes> meshes) { *this->i_ = Impl(); i_->meshes = std::move(meshes); }
void Particles::Set(std::vector<Placed>&& placed, std::vector<std::string>&& paths, std::vector<int>&& drawables, std::vector<uint8_t>&& scripted) {
    Impl& s = *i_; s.on.clear(); s.asked.clear(); s.cells.clear(); s.surfaces.clear(); s.placed = std::move(placed); s.scripted = std::move(scripted); s.scripted.resize(s.placed.size()); s.paths = std::move(paths); s.drawables = std::move(drawables); sprites.clear(); batches.clear();
    for (uint32_t i = 0; i < s.placed.size(); i++) if (s.placed[i].model >= 0 && s.placed[i].model < (int)s.paths.size()) s.cells[Impl::Cell((int)floorf(s.placed[i].pos[0] / Impl::kCell), (int)floorf(s.placed[i].pos[1] / Impl::kCell))].push_back(i);
    if (s.placed.empty() || !s.meshes || s.kinds) return;
    s.reading = std::async(std::launch::async, [m = s.meshes] { return std::make_shared<const std::unordered_map<uint32_t, Kind>>(ReadKinds(m->files())); });
}

void Particles::Mark(std::vector<uint8_t>&& scripted) { i_->scripted = std::move(scripted); i_->scripted.resize(i_->placed.size()); }

void Particles::Move(const float cam[3], const float fwd[3], float dt, bool still) {
    const auto t0 = std::chrono::steady_clock::now(); Impl& s = *i_; sprites.clear(); batches.clear(); emitters = alive = 0; ms = 0; if (s.placed.empty()) return;
    auto ready = [](auto& f) { return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
    if (ready(s.reading)) { try { s.kinds = s.reading.get(); } catch (std::exception& e) { s.error = e.what(); } }
    if (!s.kinds) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    // who is near enough
    const float reach = 160; const int cx = (int)floorf(cam[0] / Impl::kCell), cy = (int)floorf(cam[1] / Impl::kCell), n = (int)(reach / Impl::kCell) + 1; auto away = [&](const Placed& p) { const float d[3] = {p.pos[0] - cam[0], p.pos[1] - cam[1], p.pos[2] - cam[2]}; return Len(d); };
    for (int y = cy - n; y <= cy + n; y++) for (int x = cx - n; x <= cx + n; x++) if (auto it = s.cells.find(Impl::Cell(x, y)); it != s.cells.end()) for (uint32_t i : it->second) {
        if (away(s.placed[i]) > reach || (s.scripted[i] && s.scripted[i] + scripts < 3) || s.on.count(i) || s.asked.count(i)) continue;
        const Placed& p = s.placed[i]; if (auto have = s.surfaces.find({p.model, p.item.mesh}); have != s.surfaces.end()) { s.Make(i, have->second); continue; }
        if (s.asked.size() < 4) s.asked.emplace(i, std::async(std::launch::async, [m = s.meshes, path = s.paths[p.model], d = s.drawables[p.model], mesh = p.item.mesh]() -> std::shared_ptr<Surface> { try { return ReadSurface(m->files(), path, d, mesh); } catch (std::exception&) { return nullptr; } }));
    }
    for (auto it = s.asked.begin(); it != s.asked.end();) { if (!ready(it->second)) { ++it; continue; } const Placed& p = s.placed[it->first]; auto f = it->second.get(); s.surfaces[{p.model, p.item.mesh}] = f; s.Make(it->first, f); it = s.asked.erase(it); }
    for (auto it = s.on.begin(); it != s.on.end();) if (away(s.placed[it->first]) > reach * 1.2f || (s.scripted[it->first] && s.scripted[it->first] + scripts < 3)) it = s.on.erase(it); else ++it;

    struct Seen { float far_, d; int order; const Event* e; Sprite s; }; static std::vector<Seen> seen; seen.clear();
    for (auto& [i, list] : s.on) for (Emitter& e : list) {
        const int order = (int)(&e - list.data()) + (int)(i % 100000) * 16; const float d[3] = {e.pos[0] - cam[0], e.pos[1] - cam[1], e.pos[2] - cam[2]}, dist = Len(d); if (dist > e.rule->cull) { e.live.clear(); e.due = -1; continue; }
        if (e.lod >= 0) e.w[e.lod] = std::clamp((dist - e.rule->lod0) / std::max(e.rule->lod1 - e.rule->lod0, 0.1f), 0.0f, 1.0f);
        emitters++;
        if (e.due < 0 || (e.live.empty() && e.due == 0)) { e.due = 0.001f; for (int k = 0; k < 90; k++) Step(e, 1 / 30.0f); }       // as if it had always run
        else if (!still) Step(e, dt);
        alive += (int)e.live.size(); if (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2] < -4) continue;
        const Event& k = *e.e; const float* w = e.w.data(); const V4 sz = k.size.at(0, w); const float fade = std::clamp((e.rule->cull - dist) / std::max(e.rule->cull - e.rule->fade, 0.1f), 0.0f, 1.0f);
        for (Particle& p : e.live) {
            Seen q; q.e = &k; q.far_ = dist; q.order = order; Sprite& o = q.s; const float t = p.age; const V4 a = k.colA.at(t, w), b = k.colB.at(t, w); for (int c = 0; c < 4; c++) o.colour[c] = a.v[c] * b.v[c]; o.colour[3] *= fade; if (o.colour[3] <= 0.002f) continue;
            // half sizes to its four sides; they grow with the speed
            const V4 lo = k.wh0.at(t, w), hi = k.wh1.at(t, w), sd = k.sides.at(t, w), st = k.stretch.at(t, w); const float wd = Mix(lo.v[0], hi.v[0], p.r[0]) * sz.v[0] * 0.01f, ht = Mix(lo.v[1], hi.v[1], k.proportional ? p.r[0] : p.r[1]) * sz.v[1] * 0.01f, speed = k.initialSpeed ? p.speed0 : Len(p.vel);
            float top = (sd.v[0] * 0.5f * ht + st.v[0] * speed) * e.scale, bottom = (sd.v[1] * 0.5f * ht + st.v[1] * speed) * e.scale, left = (sd.v[2] * 0.5f * wd + st.v[2] * speed) * e.scale, right = (sd.v[3] * 0.5f * wd + st.v[3] * speed) * e.scale;
            if (!(top + bottom > kNear) || !(left + right > kNear)) continue;
            float view[3] = {cam[0] - p.pos[0], cam[1] - p.pos[1], cam[2] - p.pos[2]}; q.d = Len(view); if (!Unit(view)) continue;
            float R[3], U[3], dir[3]; memcpy(dir, p.vel, 12); if (!Unit(dir)) { dir[0] = dir[1] = 0; dir[2] = 1; }
            const float z[3] = {0, 0, 1}, x[3] = {1, 0, 0};
            switch (k.align) {
            case 1: case 2: case 3: R[0] = 1; R[1] = R[2] = 0; U[0] = U[2] = 0; U[1] = 1; break;                       // flat
            case 4: memcpy(U, dir, 12); Cross(U, view, R); if (!Unit(R)) Cross(U, x, R), Unit(R); break;                                  // along its way, turned towards the camera
            default: { const float up[3] = {e.m[2], e.m[5], e.m[8]}; Cross(k.align == 11 ? dir : k.align == 10 ? up : z, view, R); if (!Unit(R)) { Cross(x, view, R); Unit(R); } Cross(view, R, U); }       // facing it; up: its way, the emitter's or the world's
            }
            const float an = (p.angle + p.spin) * 0.01745329f, sn = sinf(an), cs = cosf(an);
            for (int c = 0; c < 3; c++) { const float r = R[c] * cs - U[c] * sn, u = U[c] * cs + R[c] * sn; o.pos[c] = p.pos[c] + u * (top - bottom) * 0.5f + r * (right - left) * 0.5f; o.right[c] = r * (left + right) * 0.5f; o.up[c] = u * (top + bottom) * 0.5f; }
            memcpy(o.uv, p.uv, 16); o.soft = k.soft; o.seed = p.seed; o.time = p.age / p.step; o.depth = k.depth; const V4 bend = k.bend0.at(t, w), bend1 = k.bend1.at(t, w); o.distort[0] = Mix(bend.v[0], bend1.v[0], p.r[1]); o.distort[1] = Mix(bend.v[1], bend1.v[1], p.r[1]); o.pad = 0;
            seen.push_back(q);
        }
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) {         // an emitter's are drawn together, or thousands of small draws would be needed
        const bool la = a.e->look.lies, lb = b.e->look.lies; if (la != lb) return la; if (la && a.e != b.e) return a.order % 16 != b.order % 16 ? a.order % 16 < b.order % 16 : a.e < b.e;
        if (!la && a.far_ != b.far_) return a.far_ > b.far_; if (a.order != b.order) return a.order < b.order; return a.d > b.d; });
    for (auto& q : seen) { if (batches.empty() || batches.back().look != &q.e->look) batches.push_back({&q.e->look, (uint32_t)sprites.size(), 0}); batches.back().count++; sprites.push_back(q.s); }
    ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
} // namespace effects
