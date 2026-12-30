#include "rain.h"

#include <algorithm>
#include <cmath>

const uint64_t Rain::kTexture[kKinds] = {0xade7e1c978ebcb5aull, 0xda9849e185cd8c46ull, 0x48e7e507e940239eull, 0x91a5fccc90dc6ea2ull};
namespace {
const size_t kMost = 16384, kMostSplashes = 6144;      // the first: rain.NumberParticles
// the game's curves: over how heavy it rains, 0, 0.5, 1
float Three(const float v[3], float h) { h = std::clamp(h, 0.0f, 1.0f) * 2; return h < 1 ? v[0] + (v[1] - v[0]) * h : v[1] + (v[2] - v[1]) * (h - 1); }
struct Range { float from[3], to[3]; };
const Range kFall = {{3, 5, 6}, {4, 6, 7.5f}}, kWide = {{0.20f, 0.21f, 0.21f}, {0.21f, 0.23f, 0.275f}}, kLong = {{0.29f, 0.30f, 0.30f}, {0.30f, 0.333f, 0.396f}};      // m/s, cm, cm
const Range kSplashW[3] = {{{5, 7, 8}, {4, 8, 12}}, {{5, 7, 8}, {6, 8.5f, 10}}, {{23, 27, 33}, {27, 30, 36}}}, kSplashH[3] = {{{8, 11, 13}, {8, 12, 16}}, {{8, 11, 13}, {9, 15, 20}}, {{23, 27, 33}, {27, 30, 36}}};      // cm
float Rate(float h) {        // drops a millisecond
    const float at[5] = {0, 0.01f, 0.3f, 0.5f, 1}, v[5] = {0, 1, 3, 10, 30};
    for (int k = 0; k < 4; k++) if (h <= at[k + 1]) return v[k] + (v[k + 1] - v[k]) * std::max(h - at[k], 0.0f) / (at[k + 1] - at[k]);
    return v[4];
}
}

void Rain::Move(const float cam[3], const float fwd[3], const float right[3], float tanX, float tanY, float dt, const Weather& w, const Ground& g) {
    for (auto& i : items) i.clear();
    if (w.heavy <= 0 && drops_.empty() && splashes_.empty()) return;
    dt = std::clamp(dt, 0.0f, 0.1f);
    auto pick = [&](const Range& r) { const float a = Three(r.from, w.heavy); return a + (Three(r.to, w.heavy) - a) * R(); };
    auto height = [&](float x, float y) {
        if (!g.z) return -1e9f; const int c = (int)floorf((x - g.x) / g.size * g.n), r = (int)floorf((y - g.y) / g.size * g.n);
        return c < 0 || r < 0 || c >= g.n || r >= g.n ? -1e9f : std::max(g.z[r * g.n + c], g.level);
    };
    const float up[3] = {right[1] * fwd[2] - right[2] * fwd[1], right[2] * fwd[0] - right[0] * fwd[2], right[0] * fwd[1] - right[1] * fwd[0]};
    const float blow = w.wind * 0.75f * std::clamp(w.strength, 0.0f, 1.0f), a = w.angle * 0.01745329f, wx = sinf(a) * blow, wy = cosf(a) * blow;
    // The box: 20 m deep before the camera, as wide and high as the view is at its far end. On the first frame it is full already
    const float deep = 20; float many = dt * 1000 * Rate(w.heavy) * w.density; const bool first = drops_.empty() && w.heavy > 0 && g.z; if (first) many = kMost;
    due_ = std::min(due_ + std::min(many, first ? (float)kMost : 4096.0f), (float)kMost);
    for (; due_ >= 1 && g.z; due_ -= 1) {
        if (drops_.size() >= kMost) { due_ = 0; break; }
        const float x = (R() - 0.5f) * 2 * deep * tanX, y = (R() - 0.5f) * 2 * deep * tanY, z = deep * R(); Drop d;
        for (int k = 0; k < 3; k++) d.p[k] = cam[k] + fwd[k] * z + right[k] * x + up[k] * y;
        d.v[0] = wx; d.v[1] = wy; d.v[2] = -pick(kFall); d.life = 3 + 3 * R(); d.width = pick(kWide) * 0.01f; d.length = pick(kLong) * 0.01f; d.frame = (uint8_t)(R() * 6); d.mirror = R() < 0.5f;
        const float s = sqrtf(d.v[0] * d.v[0] + d.v[1] * d.v[1] + d.v[2] * d.v[2]); d.length *= 1 + 89 * std::clamp((s - 3) / 6.3f, 0.0f, 1.0f);
        if (d.p[2] > height(d.p[0], d.p[1])) drops_.push_back(d);
    }
    for (size_t i = 0; i < splashes_.size();) { if ((splashes_[i].age += dt) >= splashes_[i].life) { splashes_[i] = splashes_.back(); splashes_.pop_back(); } else i++; }
    for (size_t i = 0; i < drops_.size();) {
        Drop& d = drops_[i]; for (int k = 0; k < 3; k++) d.p[k] += d.v[k] * dt;
        const float z = height(d.p[0], d.p[1]), dx = d.p[0] - cam[0], dy = d.p[1] - cam[1], dz = d.p[2] - cam[2]; const bool hit = d.p[2] <= z;
        if (hit && d.p[2] > z - 1 && splashes_.size() + 1 < kMostSplashes && dx * dx + dy * dy < 900) for (int k = 0; k < 2; k++) {       // a crown and its spray
            Splash s; const int kind = k ? 2 : R() < 0.5f; s.p[0] = d.p[0]; s.p[1] = d.p[1]; s.p[2] = z; s.age = 0; s.kind = (uint8_t)kind; s.life = kind == 2 ? 0.1f + 0.05f * R() : 0.15f + 0.05f * R();
            s.w = pick(kSplashW[kind]) * 0.01f; s.h = pick(kSplashH[kind]) * 0.01f; s.row = R() < 0.5f; s.mirror = R() < 0.5f; splashes_.push_back(s);
        }
        if (hit || (d.life -= dt) <= 0 || dx * dx + dy * dy + dz * dz > 45 * 45) { d = drops_.back(); drops_.pop_back(); continue; }
        const float s = 1 / sqrtf(d.v[0] * d.v[0] + d.v[1] * d.v[1] + d.v[2] * d.v[2]);
        items[kDrops].push_back({{d.p[0], d.p[1], d.p[2]}, d.width, {d.v[0] * s, d.v[1] * s, d.v[2] * s}, d.length, d.frame, 1, (float)d.mirror, 0}); i++;
    }
    for (auto& s : splashes_) {
        const float t = s.age / s.life; const float x = s.p[0] - cam[0], y = s.p[1] - cam[1], z = s.p[2] - cam[2]; const bool above = fabsf(z) > 0.7f * sqrtf(x * x + y * y + z * z);
        items[kCrown + s.kind].push_back({{s.p[0], s.p[1], s.p[2]}, above ? s.h : s.w, {0, 0, 0}, s.h, (uint32_t)((above ? 2 : 0) + s.row) * 4 + (uint32_t)std::min(t * 4, 3.0f), 1, (float)s.mirror, above ? 1.0f : 0.0f});
    }
}
