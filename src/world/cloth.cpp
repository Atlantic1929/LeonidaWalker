#include "cloth.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

namespace cloth {
constexpr const char* TABLE = "packs/packs/base/secondary_motion/environments_secondary_motion_asset_map/environments_secondary_motion_asset_map";
constexpr const char* FOLDER = "packs/packs/base/secondary_motion/environments_secondary_motion/";
constexpr uint32_t DEFAULT = 0xE4DF46D5;      // "default": the mask that says how free a point is

static float Half(uint16_t h) { const int e = h >> 10 & 31, m = h & 1023; return !e ? ldexpf((float)m, -24) : ldexpf((float)(m + 1024), e - 25); }
static bool Pointer(const rpf9::Resource& r, size_t at) { return at + 8 <= r.data.size() && r.u64(at) >> 28 == 5; }
// what one sheet, or the rope it hangs on, is made of; at: its description; first: of its points
static size_t Points(const rpf9::Resource& r, Sheet& s, size_t at) {
    const size_t first = s.points.size(), n = r.u16(at + 0x10), p = r.must(at + 8); s.points.resize(first + n);
    for (size_t i = 0; i < n; i++) { Point& q = s.points[first + i]; q = {{r.f32(p + 16 * i), r.f32(p + 16 * i + 4), r.f32(p + 16 * i + 8)}, std::max(r.f32(p + 16 * i + 12), 0.0f), -1, 0, -1}; }
    return n;
}
static void Links(const rpf9::Resource& r, Sheet& s, size_t at, size_t first, size_t n) {
    const size_t p = r.must(at + 0x18); const uint32_t count = r.u16(at + 0x20);
    for (size_t i = 0; i < count; i++) {
        // two points; metres; how soft; how much longer it may get, as a share (half a float: 65504 any); the least share of its length it may have
        const size_t l = p + 16 * i; const uint16_t a = r.u16(l), b = r.u16(l + 2); const float length = r.f32(l + 4), gives = r.f32(l + 8); if (a == b || a >= n || b >= n || !std::isfinite(length) || !std::isfinite(gives)) continue;      // (the rest fills up rows of eight)
        s.links.push_back({(uint16_t)(first + a), (uint16_t)(first + b), length, length * std::min(r.u16(l + 14) / 65534.0f, 1.0f), length * (1 + Half(r.u16(l + 12))), std::max(gives, 0.0f)});
    }
}
static void Masks(const rpf9::Resource& r, Sheet& s, size_t at, size_t first, size_t n) {
    if (Pointer(r, at + 8)) for (uint32_t k = 0, masks = (uint32_t)r.must(at + 8); k < std::min(r.u32(at), 16u); k++) {
        const size_t m = masks + 24 * k; if (r.u32(m) != DEFAULT || r.u32(m + 8) != n) continue;
        const size_t v = r.must(m + 16); for (size_t i = 0; i < n; i++) s.points[first + i].free *= r.u8(v + i) / 255.0f;
    }
}

// a sheet; false: it is one of the bodies cloth lies against, whose boxes are added
static bool ReadOne(const rpf9::Resource& r, Sheet& s, std::vector<Box>& boxes) {
    if (!Pointer(r, 0x28)) {
        if (!Pointer(r, 0x30) || r.u32(0x3C) > 256) return false;
        for (size_t i = 0, at = r.must(0x30); i < r.u32(0x3C); i++) {
            const size_t b = at + i * 0x90; if ((r.u32(b + 0x5C) & ~0x40u) != 6) continue;        // (the few of another shape are left out)
            Box q; for (int k = 0; k < 3; k++) q.at[k] = r.f32(b + 4 * k), q.half[k] = r.f32(b + 0x50 + 4 * k); for (int k = 0; k < 4; k++) q.turn[k] = r.f32(b + 0x10 + 4 * k);
            boxes.push_back(q);
        }
        return false;
    }
    const size_t n = Points(r, s, 0x20), how = r.must(0x160); s.own = (uint32_t)n;
    for (size_t i = 0; i < n; i++) {
        Point& p = s.points[i]; auto u = [&](int k) { return r.u16(how + 22 * i + 2 * k); };      // 4095: a metre
        if (u(0) != 0xFFFF) p.reach = u(0) / 4095.0f; if (!u(0)) p.free = 0; if (u(2) != 0xFFFF && u(3) < n && u(3) != i) p.to = u(3), p.tie = u(2) / 4095.0f;
    }
    Links(r, s, 0x20, 0, n); Masks(r, s, 0x250, 0, n);
    if (Pointer(r, 0x268)) for (uint32_t k = 0, f = (uint32_t)r.must(0x268); k + 3 < r.u32(0x260); k += 4) {
        uint16_t q[4]; bool ok = true; for (int c = 0; c < 4; c++) q[c] = r.u16(f + 2 * (k + c)), ok &= q[c] < n; if (ok) s.faces.insert(s.faces.end(), q, q + 4);
    }
    // the rope, after two levels of detail of the sheet
    constexpr size_t rope = 0x580; if (r.data.size() < 0x7A0 || !Pointer(r, rope + 8) || !Pointer(r, rope + 0x18) || !r.u16(rope + 0x10) || r.u16(rope + 0x10) != r.u16(rope + 0x12)) return true;
    const size_t m = Points(r, s, rope); Links(r, s, rope, n, m); Masks(r, s, 0x730, n, m);
    if (Pointer(r, 0x728)) for (uint32_t k = 0, at = (uint32_t)r.must(0x728); k < r.u32(0x720); k++) {
        const size_t q = at + 16 * k; const uint16_t a = r.u16(q), b = r.u16(q + 2), p = r.u16(q + 12); if (a < m && b < m && p < n) s.knots.push_back({p, (uint16_t)(n + a), (uint16_t)(n + b), r.f32(q + 4), r.f32(q + 8)});
    }
    return true;
}

// what hangs on nothing (spare points next to a rope) stays where it is
static void HoldLoose(Sheet& s) {
    std::vector<int> up(s.points.size()); for (size_t i = 0; i < up.size(); i++) up[i] = (int)i; auto top = [&](int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; };
    for (auto& l : s.links) up[top(l.a)] = top(l.b); for (auto& k : s.knots) up[top(k.point)] = top(k.a), up[top(k.a)] = top(k.b);
    std::vector<char> held(up.size()); for (size_t i = 0; i < up.size(); i++) if (s.points[i].free <= 0) held[top((int)i)] = 1;
    for (size_t i = 0; i < up.size(); i++) if (!held[top((int)i)]) s.points[i].free = 0;
}

void Files::Open(rpf9::Archives& files) {
    auto u64 = [&](size_t a) { uint64_t v = 0; if (a + 8 <= map_.size()) memcpy(&v, &map_[a], 8); return v; };
    std::call_once(once_, [&] {
        // entries of 32 bytes: a model's name, 0, the next one, its list
        try { map_ = files.Read(TABLE); } catch (std::exception&) { return; }
        for (size_t a = 0x60; a + 40 < map_.size(); a += 16) {
            const uint64_t name = u64(a), next = u64(a + 16), list = u64(a + 24); auto place = [&](uint64_t p) { return p >> 28 == 5 && (p & 0xFFFFFFF) + 16 < map_.size(); };
            if (name >> 32 && !u64(a + 8) && (!next || place(next)) && place(list)) at_.emplace(name, (size_t)(list & 0xFFFFFFF));
        }
    });
}

std::vector<std::string> Files::All(rpf9::Archives& files) {
    Open(files); std::vector<std::string> o; for (auto& [key, list] : at_) { char b[20] = "#"; for (int k = 0; k < 8; k++) snprintf(b + 1 + 2 * k, 3, "%02x", (unsigned)(key >> (8 * k) & 255)); o.push_back(b); } std::sort(o.begin(), o.end()); return o;
}

std::shared_ptr<const Model> Files::Read(rpf9::Archives& files, const std::string& model) {
    Open(files); auto u64 = [&](size_t a) { uint64_t v = 0; if (a + 8 <= map_.size()) memcpy(&v, &map_[a], 8); return v; }; auto u32 = [&](size_t a) { return (uint32_t)u64(a); };
    const std::string own = model.substr(model.rfind('/') + 1); uint64_t key = 0;
    if (own.size() == 17 && own[0] == '#') for (int k = 0; k < 8; k++) key |= (uint64_t)strtoul(own.substr(1 + 2 * k, 2).c_str(), nullptr, 16) << (8 * k); else key = rpf9::NameHash(own);
    const auto it = at_.find(key); if (it == at_.end()) return nullptr;
    // a list: how many sheets | how many bodies << 3, then the names of the files. (More lists may follow; the corners name the sheets of the first)
    auto out = std::make_shared<Model>(); std::vector<Box> boxes; const uint32_t head = u32(it->second), n = (head & 7) + (head >> 3); if (n > 64) return nullptr;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t b[8]; const uint64_t h = u64(it->second + 4 + 8 * i); memcpy(b, &h, 8); char name[20] = "#"; for (int k = 0; k < 8; k++) snprintf(name + 1 + 2 * k, 3, "%02x", b[k]);
        Sheet s; try { rpf9::Entry e; auto d = files.Read(std::string(FOLDER) + name, &e); const rpf9::Resource r(std::move(d), e.system); if (ReadOne(r, s, boxes) || i < (head & 7)) { s.first = out->points; out->points += (uint32_t)s.points.size(); out->sheets.push_back(std::move(s)); } }
        catch (std::exception&) { if (i < (head & 7)) return nullptr; }
    }
    for (auto& s : out->sheets) s.boxes = boxes, HoldLoose(s);
    return out->points ? out : nullptr;
}

// the n-th point a corner names, of its sheet or, after that in rows of eight, of the rope; none: -1
static int Which(const Sheet& s, uint32_t q) {
    const uint32_t k = (q >> 20) - 1, rope = (s.own + 7) & ~7u; if (k < s.own) return (int)k;
    return k >= rope && k - rope < s.points.size() - s.own ? (int)(k - rope + s.own) : -1;
}

bool Tie(const Model& m, const float* corners, size_t n, const uint32_t* raw, uint32_t* out) {
    std::vector<float> off(m.sheets.size()); std::vector<uint32_t> count(m.sheets.size()); bool any = false;
    auto sheet = [&](const uint32_t* q) -> const Sheet* {
        const uint32_t k = (q[3] >> 20 & 15) - 1; if (q[3] >> 24 != kMark || q[3] & 0x7FFFF || k >= m.sheets.size()) return nullptr;      // 0x80000: on a rope
        for (int c = 0; c < 3; c++) if (Which(m.sheets[k], q[c]) < 0 && q[c] >> 12 & 255) return nullptr;
        return &m.sheets[k];
    };
    for (size_t v = 0; v < n; v++) if (const Sheet* s = sheet(raw + v * 4)) {
        float d[3] = {corners[v * 3], corners[v * 3 + 1], corners[v * 3 + 2]}; for (int c = 0; c < 3; c++) for (int a = 0; a < 3; a++) d[a] -= s->points[std::max(Which(*s, raw[v * 4 + c]), 0)].rest[a] * ((raw[v * 4 + c] >> 12 & 255) / 255.0f);
        off[s - m.sheets.data()] += sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); count[s - m.sheets.data()]++;
    }
    for (size_t v = 0; v < n; v++) {
        const Sheet* s = sheet(raw + v * 4); uint32_t* o = out + v * 3; o[0] = o[1] = o[2] = 0; if (!s) continue;
        const size_t k = s - m.sheets.data(); if (off[k] > 0.5f * count[k]) continue;                // not the sheet this part hangs on
        for (int c = 0; c < 3; c++) o[c] = (s->first + std::max(Which(*s, raw[v * 4 + c]), 0)) << 8 | (raw[v * 4 + c] >> 12 & 255); any = true;
    }
    return any;
}

static void Local(const Box& b, const float* p, float* o) {      // into the box's own axes
    const float d[3] = {p[0] - b.at[0], p[1] - b.at[1], p[2] - b.at[2]}, x = -b.turn[0], y = -b.turn[1], z = -b.turn[2], w = b.turn[3];
    const float t[3] = {2 * (y * d[2] - z * d[1]), 2 * (z * d[0] - x * d[2]), 2 * (x * d[1] - y * d[0])};
    o[0] = d[0] + w * t[0] + y * t[2] - z * t[1]; o[1] = d[1] + w * t[1] + z * t[0] - x * t[2]; o[2] = d[2] + w * t[2] + x * t[1] - y * t[0];
}

void State::Start(std::shared_ptr<const Model> m) {
    model = std::move(m); now.clear(); under.clear(); late = 0; torn = false;
    for (auto& s : model->sheets) for (auto& p : s.points) {
        now.insert(now.end(), p.rest, p.rest + 3);
        for (auto& b : s.boxes) { float q[3]; Local(b, p.rest, q); under.push_back(std::max(std::min({b.half[0] - fabsf(q[0]), b.half[1] - fabsf(q[1]), b.half[2] - fabsf(q[2])}), 0.0f)); }
    }
    before = now;
}

// Ours, not the game's: points that keep their speed, pulled back to what their links allow (position based, with the give of each link). Weights,
// links, ropes and reaches are the game's; how the air pushes (its density, a flat plate's drag) and how soon a swing dies down are not read from it
void State::Step(float dt, const float* m, const float* wind) {
    constexpr float h = 1 / 240.0f, kAir = 0.5f * 1.2f * 1.2f, kKeep = 0.9975f; constexpr int kRounds = 4;
    if (torn) return;
    const float scale2 = std::max(m[0] * m[0] + m[4] * m[4] + m[8] * m[8], 1e-6f); auto own = [&](float x, float y, float z, float* o) { for (int k = 0; k < 3; k++) o[k] = (m[k] * x + m[4 + k] * y + m[8 + k] * z) / scale2; };
    float down[3], blow[3]; own(0, 0, -9.81f, down); own(wind[0], wind[1], wind[2], blow); static thread_local std::vector<float> push, pull;
    for (late = std::min(late + dt, 8 * h); late >= h; late -= h) {
        size_t lie = 0;
        for (auto& s : model->sheets) {
            const size_t n = s.points.size(); float *p = &now[s.first * 3], *q = &before[s.first * 3]; push.assign(n * 3, 0); pull.assign(s.links.size(), 0);
            for (size_t f = 0; f + 3 < s.faces.size(); f += 4) {
                const uint16_t* c = &s.faces[f]; float a[3], b[3], v[3] = {}; for (int k = 0; k < 3; k++) { a[k] = p[c[2] * 3 + k] - p[c[0] * 3 + k]; b[k] = p[c[3] * 3 + k] - p[c[1] * 3 + k]; for (int j = 0; j < 4; j++) v[k] += (p[c[j] * 3 + k] - q[c[j] * 3 + k]) / (4 * h); }
                const float x[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}, l = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]); if (l < 1e-9f) continue;
                const float against = ((blow[0] - v[0]) * x[0] + (blow[1] - v[1]) * x[1] + (blow[2] - v[2]) * x[2]) / l, force = kAir * (l / 2) * against * fabsf(against);
                for (int j = 0; j < 4; j++) for (int k = 0; k < 3; k++) push[c[j] * 3 + k] += force * x[k] / l / 4;
            }
            for (size_t i = 0; i < n; i++) if (const float w = s.points[i].free; w > 0)
                for (int k = 0; k < 3; k++) { const float is = p[i * 3 + k], go = std::clamp((is - q[i * 3 + k]) * kKeep + (down[k] + std::clamp(push[i * 3 + k] * w, -80.0f, 80.0f)) * h * h, -0.1f, 0.1f); q[i * 3 + k] = is; p[i * 3 + k] = is + go; }
            for (int round = 0; round < kRounds; round++) {
                for (size_t i = 0; i < s.links.size(); i++) {
                    const Link& l = s.links[i]; const float wa = s.points[l.a].free, wb = s.points[l.b].free; if (wa + wb <= 0) continue; float *a = p + l.a * 3, *b = p + l.b * 3;
                    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, is = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), off = is - l.length; if (is < 1e-6f) continue;
                    const float give = l.gives / (h * h); float by = (off - give * pull[i]) / (wa + wb + give); pull[i] += by;
                    const float then = is - by * (wa + wb); if (then > l.most) by = (is - l.most) / (wa + wb); else if (then < l.least) by = (is - l.least) / (wa + wb); by /= is; for (int k = 0; k < 3; k++) a[k] += d[k] * by * wa, b[k] -= d[k] * by * wb;
                }
                for (auto& c : s.knots) {
                    const float w = s.points[c.point].free, wa = s.points[c.a].free, wb = s.points[c.b].free, all = w + wa * c.wa * c.wa + wb * c.wb * c.wb; if (all <= 0) continue; float *x = p + c.point * 3, *a = p + c.a * 3, *b = p + c.b * 3;
                    for (int k = 0; k < 3; k++) { const float off = (a[k] * c.wa + b[k] * c.wb - x[k]) / all; x[k] += off * w; a[k] -= off * wa * c.wa; b[k] -= off * wb * c.wb; }
                }
                for (size_t i = 0; i < n; i++) {
                    const Point& t = s.points[i]; if (t.free <= 0) continue; float* a = p + i * 3;
                    auto within = [&](const float* o, float far_) { const float d[3] = {a[0] - o[0], a[1] - o[1], a[2] - o[2]}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); if (l > far_) for (int k = 0; k < 3; k++) a[k] = o[k] + d[k] * (far_ / l); };
                    if (t.to >= 0) within(p + t.to * 3, t.tie); if (t.reach >= 0) within(t.rest, t.reach);
                }
            }
            for (size_t i = 0; i < n; i++) for (auto& b : s.boxes) {
                const float deep = under[lie++]; if (s.points[i].free <= 0) continue; float o[3], *a = p + i * 3; Local(b, a, o); int out = -1; float least = 1e9f;      // no deeper in it than it rests
                for (int k = 0; k < 3; k++) { const float in = b.half[k] - deep - fabsf(o[k]); if (in <= 0) { out = -1; break; } if (in < least) least = in, out = k; } if (out < 0) continue;
                const float x = b.turn[0], y = b.turn[1], z = b.turn[2], w = b.turn[3], e[3] = {out == 0 ? 1.0f : 0, out == 1 ? 1.0f : 0, out == 2 ? 1.0f : 0}, t[3] = {2 * (y * e[2] - z * e[1]), 2 * (z * e[0] - x * e[2]), 2 * (x * e[1] - y * e[0])};
                const float g[3] = {e[0] + w * t[0] + y * t[2] - z * t[1], e[1] + w * t[1] + z * t[0] - x * t[2], e[2] + w * t[2] + x * t[1] - y * t[0]}, by = o[out] < 0 ? -least : least;
                for (int k = 0; k < 3; k++) { a[k] += g[k] * by; q[i * 3 + k] += (a[k] - q[i * 3 + k]) * 0.3f; }        // (and it rubs)
            }
            bool apart = false; for (size_t i = 0; i < n * 3; i++) apart |= !std::isfinite(p[i]);
            for (auto& l : s.links) { const float *a = p + l.a * 3, *b = p + l.b * 3; const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, most = 3 * l.most + 0.3f; apart |= d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > most * most; }
            if (apart) { Start(model); torn = true; return; }
        }
    }
}

int Check(rpf9::Archives& files, const std::wstring& to, float wind) {
    FILE* f = _wfopen(to.c_str(), L"wb"); if (!f) return 2; Files all; const auto names = all.All(files); std::vector<std::string> said(names.size()); std::atomic<size_t> next{0}; std::vector<std::thread> t;
    for (unsigned w = 0; w < std::max(std::thread::hardware_concurrency() * 3 / 4, 2u); w++) t.emplace_back([&] { for (size_t n; (n = next++) < said.size();) {
        char b[200]; std::shared_ptr<const Model> m; try { m = all.Read(files, names[n]); } catch (std::exception& e) { said[n] = names[n] + "\t! " + e.what(); continue; } if (!m) { said[n] = names[n] + "\tno sheets"; continue; }
        const float stands[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; State s; s.Start(m); float calm = 0; size_t loose = 0, ropes = 0, fixed = 0;
        for (auto& x : m->sheets) { ropes += x.points.size() > x.own; bool any = false; for (auto& p : x.points) { any |= p.free <= 0; fixed += p.free <= 0; } loose += !any; }
        auto far_ = [&] { float o = 0; size_t i = 0; for (auto& x : m->sheets) for (auto& p : x.points) { float d = 0; for (int k = 0; k < 3; k++) d += (s.now[i * 3 + k] - p.rest[k]) * (s.now[i * 3 + k] - p.rest[k]); o = std::max(o, sqrtf(d)); i++; } return o; };
        for (int k = 0; k < 240; k++) { const float still[3] = {}; s.Step(1 / 60.0f, stands, still); } calm = far_();
        for (int k = 0; k < 240; k++) { const float blow[3] = {wind * sinf(k * 0.05f), wind * cosf(k * 0.05f), 0}; s.Step(1 / 60.0f, stands, blow); }
        float over = 0; for (auto& x : m->sheets) for (auto& l : x.links) { if (l.most > 1e3f || l.most <= 0) continue; const float *p = &s.now[(x.first + l.a) * 3], *q = &s.now[(x.first + l.b) * 3]; over = std::max(over, sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2])) / l.most); }
        float size = 0; for (auto& x : m->sheets) for (auto& p : x.points) for (auto& q : {x.points[0]}) size = std::max(size, sqrtf((p.rest[0] - q.rest[0]) * (p.rest[0] - q.rest[0]) + (p.rest[1] - q.rest[1]) * (p.rest[1] - q.rest[1]) + (p.rest[2] - q.rest[2]) * (p.rest[2] - q.rest[2])));
        snprintf(b, sizeof b, "%s\tsheets %zu\tropes %zu\tloose %zu\tfixed %zu\tpoints %u\tsize %.2f\tcalm %.2f\tblown %.2f\tstretch %.2f", names[n].c_str(), m->sheets.size(), ropes, loose, fixed, m->points, size, calm, far_(), over); said[n] = b;
    } });
    for (auto& x : t) x.join(); for (auto& s : said) fprintf(f, "%s\n", s.c_str()); fclose(f); return 0;
}
}  // namespace cloth
