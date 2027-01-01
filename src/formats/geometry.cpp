// Reads a model's geometry
#include "geometry.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using rpf9::Resource;
constexpr size_t None = Resource::None;

// bit 31 set: octahedral, 10 bits each; clear: 8 bits each, the rest belongs to the tangent
static void Octahedral(uint32_t u, float* o) {
    const bool wide = u >> 31; const double a = (wide ? (u & 0x3FF) / 511.5 : (u & 0xFF) / 127.5) - 1, b = (wide ? (u >> 10 & 0x3FF) / 511.5 : (u >> 8 & 0xFF) / 127.5) - 1;
    const double z = 1 - fabs(a) - fabs(b), x = z < 0 ? (1 - fabs(b)) * (a < 0 ? -1 : 1) : a, y = z < 0 ? (1 - fabs(a)) * (b < 0 ? -1 : 1) : b;
    const double l = sqrt(x * x + y * y + z * z) + 1e-12;
    o[0] = (float)(x / l); o[1] = (float)(y / l); o[2] = (float)(z / l); o[3] = (float)(u >> 20);
}

static int Width(int dxgi) {                  // bytes of one value, 0: unknown
    switch (dxgi) { case 0x02: case 0x03: return 16; case 0x06: return 12; case 0x0A: case 0x0C: case 0x10: return 8;
    case 0x18: case 0x29: case 0x1C: case 0x1E: case 0x26: return 4; case 0x39: return 2; case 0x3E: return 1; } return 0;
}

Geometry::Geometry(const Resource& res, size_t g) : r(res) {
    Vertices(r.must(g + 8));
    const size_t packed = r.deref(g + 0x40), index = r.deref(g + 0x10);
    if (packed != None) Meshlets(r.must(packed)); else if (index != None) Plain(index); else throw std::runtime_error("no indices");
    for (uint32_t i : idx) if (i >= size()) throw std::runtime_error("index past the vertices");
}

void Geometry::Vertices(size_t vb) {
    format = r.must(vb + 0x40);
    count = r.u32(format + 0x138) >> 10;
    std::tie(vertices, bytes) = Buffer(vb);
    for (int s = 0; s < 52; s++) if (const size_t size = r.u8(format + 0xD0 + s)) {
        if (r.u32(format + 4 * s) + size * count > bytes) throw std::runtime_error("a stream runs past the vertex buffer");
        if (!Width(r.u8(format + 0x104 + s)) && !(s == 0 && r.u8(format + 0x104) == 0x10)) throw std::runtime_error("unknown vertex format");
    }
    Positions();
}

// a slot's bytes as they are in the file, one value after the other every step bytes; null: none
const uint8_t* Geometry::raw(int slot, int& step) const {
    if (replaced || count != size() || !r.u8(format + 0xD0 + slot)) return nullptr;
    step = Width(r.u8(format + 0x104 + slot)); return step ? r.data.data() + vertices + r.u32(format + 4 * slot) : nullptr;
}

// eight joints and weights a vertex, from two pairs of streams
void Geometry::Skin(size_t bones, std::vector<uint16_t>& j, std::vector<uint8_t>& w) const {
    if (replaced || count != size() || !bones) return; j.assign(count * 8, 0); w.assign(count * 8, 0); bool any = false;
    for (int set = 0; set < 2; set++) {
        const int is = 20 + set, ws = 16 + set; if (!r.u8(format + 0xD0 + is) || !r.u8(format + 0xD0 + ws)) continue; const int f = r.u8(format + 0x104 + is), step = Width(f); if (r.u8(format + 0x104 + ws) != 0x1C) continue;
        const int each = f == 0x1E ? 1 : f == 0x0A || f == 0x0C ? 2 : f == 0x02 || f == 0x03 ? 4 : 0; if (!each) continue; any = true;
        const uint8_t *p = r.data.data() + vertices + r.u32(format + 4 * is), *q = r.data.data() + vertices + r.u32(format + 4 * ws);
        for (size_t i = 0; i < count; i++) for (int k = 0; k < 4; k++) {
            const uint8_t* v = p + i * step + k * each; const uint32_t b = each == 1 ? *v : (v[0] | v[1] << 8) & 0xFFF;       // above the 12 bits: marks, and in heads another number
            const size_t o = i * 8 + set * 4 + k; w[o] = q[i * 4 + k]; j[o] = (uint16_t)b; if (b >= bones) j[o] = 0, w[o] = 0;
        }
    }
    if (!any) j.clear(), w.clear();
}

// the stream of a slot if it has one value a vertex, else null (as the callers want it)
const Stream* Geometry::get(int slot) {
    auto it = streams.find(slot);
    if (it == streams.end()) it = streams.emplace(slot, replaced ? nullptr : slot == FIRST ? First() : Decode(slot)).first;
    return it->second && it->second->n == size() ? it->second.get() : nullptr;
}

// as the game's vertex shaders unpack it. Bit 30: mirrored. Bit 31 set: an angle around the normal in 10 bits; clear: octahedral, 7 bits each
std::unique_ptr<Stream> Geometry::First() const {
    if (r.u8(format + 0x104 + NORMAL) != 0x29 || r.u8(format + 0xD0 + NORMAL) != 4) { auto own = Decode(8); return own && own->k == 4 ? std::move(own) : nullptr; }      // (far buildings, signs)
    auto s = std::make_unique<Stream>(); s->n = count; s->k = 4; s->v.resize(count * 4); const uint8_t* p = r.data.data() + vertices + r.u32(format + 4 * NORMAL);
    for (size_t i = 0; i < count; i++) {
        uint32_t u; memcpy(&u, p + 4 * i, 4); float* o = &s->v[i * 4];
        if (u >> 31) {
            float n[4]; Octahedral(u, n); const float x = n[0], y = n[1], z = n[2], a = (u >> 20 & 0x3FF) * 0.0061418139f - 3.1415927f, c = cosf(a), d = sinf(a), side = z >= 0 ? 1.0f : -1.0f, k = 1 / (z + side);
            o[0] = (side * x * x * k - 1) * c - x * y * k * d; o[1] = side * x * y * k * c - (y * y * k - side) * d; o[2] = side * x * c - y * d;
        } else {
            const float a = (u >> 16 & 0x7F) / 63.5f - 1, b = (u >> 23 & 0x7F) / 63.5f - 1, z = 1 - fabsf(a) - fabsf(b);
            const float x = z < 0 ? (1 - fabsf(b)) * (a < 0 ? -1 : 1) : a, y = z < 0 ? (1 - fabsf(a)) * (b < 0 ? -1 : 1) : b, l = sqrtf(x * x + y * y + z * z) + 1e-12f;
            o[0] = x / l; o[1] = y / l; o[2] = z / l;
        }
        o[3] = u >> 30 & 1 ? 0.0f : 3.0f;
    }
    return s;
}

std::pair<size_t, size_t> Geometry::Buffer(size_t b) const {
    const size_t n = (size_t)r.u32(b + 8) * (r.u16(b + 0xC) & 0xFFF), at = r.must(b + 0x18); r.Need(at, n); return {at, n};
}

std::unique_ptr<Stream> Geometry::Decode(int slot) const {
    const size_t raw = r.u8(format + 0xD0 + slot) * count; const int f = r.u8(format + 0x104 + slot), w = Width(f);
    if (!r.u8(format + 0xD0 + slot)) return nullptr;
    if (!w || raw % w) throw std::runtime_error("vertex format");
    auto s = std::make_unique<Stream>(); s->n = raw / w;
    const uint8_t* p = r.data.data() + vertices + r.u32(format + 4 * slot);
    auto fill = [&](int k, auto one) { s->k = k; s->v.resize(s->n * k); for (size_t i = 0; i < s->v.size(); i++) s->v[i] = one(i); };
    auto u16 = [&](size_t i) { uint16_t v; memcpy(&v, p + 2 * i, 2); return v; };
    auto u32 = [&](size_t i) { uint32_t v; memcpy(&v, p + 4 * i, 4); return v; };
    auto f32 = [&](size_t i) { float v; memcpy(&v, p + 4 * i, 4); return v; };
    switch (f) {
    case 0x02: case 0x03: fill(4, [&](size_t i) { return (float)u32(i); }); break;
    case 0x06: fill(3, f32); break;
    case 0x10: fill(2, f32); break;
    case 0x0A: case 0x0C: fill(4, [&](size_t i) { return (float)u16(i); }); break;
    case 0x1C: fill(4, [&](size_t i) { return (float)(p[i] / 255.0); }); break;
    case 0x1E: fill(4, [&](size_t i) { return (float)p[i]; }); break;
    case 0x26: fill(2, [&](size_t i) { return (float)((int16_t)u16(i) / 8192.0); }); break;
    case 0x39: fill(1, [&](size_t i) { return (float)u16(i); }); break;
    case 0x3E: fill(1, [&](size_t i) { return (float)p[i]; }); break;
    case 0x18: fill(4, [&](size_t i) { const uint32_t u = u32(i / 4); return i % 4 < 3 ? (float)((u >> 10 * (i % 4) & 0x3FF) / 511.5 - 1) : (float)(u >> 30); }); break;
    case 0x29: s->k = 4; s->v.resize(s->n * 4); for (size_t i = 0; i < s->n; i++) Octahedral(u32(i), &s->v[i * 4]); break;
    }
    return s;
}

void Geometry::Positions() {
    if (!r.u8(format + 0xD0)) throw std::runtime_error("no positions");
    if (r.u8(format + 0x104) != 0x10) {
        auto s = Decode(0); if (s->k < 3) throw std::runtime_error("position format");
        pos.resize(s->n * 3); for (size_t i = 0; i < s->n; i++) for (int a = 0; a < 3; a++) pos[i * 3 + a] = s->at(i, a);
        return;
    }
    // packed: a header with origin, scale and the axis that gets 16 bits; the others 24
    if (bytes < 0x80) throw std::runtime_error("position header");
    double origin[3], scale[3]; for (int a = 0; a < 3; a++) { origin[a] = r.f32(vertices + 0x60 + 4 * a); scale[a] = r.f32(vertices + 0x70 + 4 * a); }
    const uint32_t narrow = r.u32(vertices + 0x6C); if (narrow > 2) throw std::runtime_error("position mode");
    int axes[3] = {2, 1, 0}; for (int& a : axes) if (a == (int)narrow) { a = axes[2]; break; } axes[2] = (int)narrow;
    const size_t raw = r.u8(format + 0xD0) * count; if (raw % 8) throw std::runtime_error("position size");
    const uint8_t* p = r.data.data() + vertices + r.u32(format); pos.resize(raw / 8 * 3);
    for (size_t i = 0; i < raw / 8; i++) {
        uint64_t q; memcpy(&q, p + 8 * i, 8);
        const uint64_t f[3] = {q >> 8 & 0xFFFFFF, (q & 0xFF) | (q >> 32 & 0xFFFF) << 8, q >> 48};
        for (int a = 0; a < 3; a++) pos[i * 3 + axes[a]] = (float)(origin[a] + (double)f[a] * scale[a]);
    }
}

void Geometry::Plain(size_t b) {
    const auto [at, n] = Buffer(b); const int w = r.u16(b + 0xC) & 0xFFF; if (w != 2 && w != 4) throw std::runtime_error("index size");
    idx.resize(n / w / 3 * 3);
    for (size_t i = 0; i < idx.size(); i++) { uint32_t v = 0; memcpy(&v, r.data.data() + at + i * w, w); idx[i] = v; }
}

void Geometry::Meshlets(size_t b) {
    const auto [at, n] = Buffer(b); if (n < 12) throw std::runtime_error("meshlets");
    const uint32_t head = r.u32(at), tris = r.u32(at + 4), verts = r.u32(at + 8), lets = head & 0xFFFF;
    if (!(head >> 31)) throw std::runtime_error("no meshlet flag");
    const size_t t0 = 12 + 16 * (size_t)lets, v0 = t0 + 4 * (size_t)tris; if (v0 + 2 * (size_t)verts > n) throw std::runtime_error("meshlets run past the buffer");
    idx.resize(tris * 3); std::vector<uint32_t> first(tris);
    std::vector<std::pair<uint32_t, uint32_t>> start(lets);                  // first triangle and slot; 16 bits each, so they start again at 0 in a large mesh
    for (uint32_t m = 0; m < lets; m++) {
        auto& [f, s] = start[m]; f = r.u16(at + 12 + 16 * m + 6); s = r.u16(at + 12 + 16 * m + 4);
        if (m) { f += start[m - 1].first & ~0xFFFFu; if (f < start[m - 1].first) f += 0x10000; s += start[m - 1].second & ~0xFFFFu; if (s < start[m - 1].second) s += 0x10000; }
    }
    for (uint32_t m = 0; m < lets; m++) {
        const uint32_t from = start[m].first, to = m + 1 < lets ? start[m + 1].first : tris, v = start[m].second;
        for (uint32_t t = from; t < to && t < tris; t++) first[t] = v;
    }
    for (uint32_t t = 0; t < tris; t++) {
        const uint32_t p = r.u32(at + t0 + 4 * (size_t)t);
        for (int c = 0; c < 3; c++) { const uint32_t s = (p >> 7 * c & 0x7F) + first[t]; if (s >= verts) throw std::runtime_error("meshlet slot"); idx[t * 3 + c] = r.u16(at + v0 + 2 * (size_t)s); }
    }
}

std::vector<float> SmoothNormals(const std::vector<float>& p, const std::vector<uint32_t>& idx) {
    std::vector<float> n(p.size()), face(idx.size());
    for (size_t t = 0; t < idx.size(); t += 3) {
        const float *a = &p[idx[t] * 3], *b = &p[idx[t + 1] * 3], *c = &p[idx[t + 2] * 3];
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        for (int k = 0; k < 3; k++) face[t + k] = u[(k + 1) % 3] * v[(k + 2) % 3] - u[(k + 2) % 3] * v[(k + 1) % 3];
    }
    for (int c = 0; c < 3; c++) for (size_t t = 0; t < idx.size(); t += 3) for (int k = 0; k < 3; k++) n[idx[t + c] * 3 + k] += face[t + k];
    for (size_t i = 0; i < n.size(); i += 3) {
        const float l = sqrtf(n[i] * n[i] + n[i + 1] * n[i + 1] + n[i + 2] * n[i + 2]);
        if (l > 1e-12f) for (int k = 0; k < 3; k++) n[i + k] /= l; else n[i] = n[i + 1] = 0, n[i + 2] = 1;
    }
    return n;
}

template <class T> static T Median(std::vector<T>& v) {
    const size_t m = v.size() / 2; std::nth_element(v.begin(), v.begin() + m, v.end()); const T hi = v[m];
    return v.size() % 2 ? hi : (*std::max_element(v.begin(), v.begin() + m) + hi) / 2;
}
// Fraction of the large faces (> 0.5 m2) whose UV area is under 1 % of the usual there: a texture stretched into streaks
double CollapsedArea(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv) {
    std::vector<float> area, ratio;
    for (size_t t = 0; t < idx.size(); t += 3) {
        const float *a = &p[idx[t] * 3], *b = &p[idx[t + 1] * 3], *c = &p[idx[t + 2] * 3]; float n[3];
        for (int k = 0; k < 3; k++) { const int i = (k + 1) % 3, j = (k + 2) % 3; n[k] = (b[i] - a[i]) * (c[j] - a[j]) - (b[j] - a[j]) * (c[i] - a[i]); }
        const float w = 0.5f * sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (!(w > 0.5f)) continue;
        const uint32_t i = idx[t], j = idx[t + 1], k = idx[t + 2];
        const float x1 = uv.at(j, 0) - uv.at(i, 0), y1 = uv.at(j, 1) - uv.at(i, 1), x2 = uv.at(k, 0) - uv.at(i, 0), y2 = uv.at(k, 1) - uv.at(i, 1);
        area.push_back(w); ratio.push_back(0.5f * fabsf(x1 * y2 - y1 * x2) / w);
    }
    if (area.empty()) return 0;
    std::vector<float> r = ratio; const float m = 0.01f * Median(r); double bad = 0, all = 0;
    for (size_t i = 0; i < area.size(); i++) { all += area[i]; if (ratio[i] < m) bad += area[i]; }
    return bad / all;
}
// (fraction of the surface where the mapping is stretched more than 6 : 1 in one direction, median texels a m2)
std::pair<double, double> Stretched(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv) {
    double bad = 0, all = 0; std::vector<double> density;
    for (size_t t = 0; t < idx.size(); t += 3) {
        double a[3], b[3], n[3]; const uint32_t i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
        for (int k = 0; k < 3; k++) { a[k] = (double)p[i1 * 3 + k] - p[i0 * 3 + k]; b[k] = (double)p[i2 * 3 + k] - p[i0 * 3 + k]; }
        for (int k = 0; k < 3; k++) { const int i = (k + 1) % 3, j = (k + 2) % 3; n[k] = a[i] * b[j] - a[j] * b[i]; }
        const double twice = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), area = 0.5 * twice; if (!(area > 1e-4)) continue;
        const double la = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), bx = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / la, by = twice / la;
        const double u1 = (double)uv.at(i1, 0) - uv.at(i0, 0), v1 = (double)uv.at(i1, 1) - uv.at(i0, 1), u2 = (double)uv.at(i2, 0) - uv.at(i0, 0), v2 = (double)uv.at(i2, 1) - uv.at(i0, 1);
        const double j00 = u1 / la, j01 = v1 / la, j10 = (u2 - bx * j00) / by, j11 = (v2 - bx * j01) / by;       // d(uv) / d(surface)
        const double s = j00 * j00 + j01 * j01 + j10 * j10 + j11 * j11, d = fabs(j00 * j11 - j01 * j10), q = sqrt(std::max(0.0, s * s - 4 * d * d));
        const double big = sqrt((s + q) / 2), small = big > 0 ? d / big : 0;
        all += area; if (small < big / 6) bad += area; density.push_back(d);
    }
    return density.empty() ? std::pair(0.0, 0.0) : std::pair(bad / all, Median(density));
}

std::map<int, std::vector<GeometryRef>> DrawableLevels(const Resource& r, size_t drawable) {
    std::map<int, std::vector<GeometryRef>> o; static const int at[] = {0x50, 0x58, 0x60, 0x68};
    for (int l = 0; l < 4; l++) {
        const size_t list = r.deref(drawable + at[l]); if (list == None) continue;
        for (size_t m : r.array(list)) if (m != None) { int i = 0; for (size_t g : r.array(m + 8)) { if (g == None) throw std::runtime_error("no geometry"); o[l].push_back({m, g, i++}); } }
    }
    return o;
}
