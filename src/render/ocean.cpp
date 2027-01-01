// The sea's waves: the spectrum, the inverse Fourier transforms, the game's maps of them (ocean.h)
#include "ocean.h"

#include <DirectXPackedVector.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>

#include "texdict.h"

static const float kPi = 3.14159265f, kG = 9.81f;
// How wide a tile of each octave is, in metres. The game's program sets this itself and it is in none of its files: a stand-in, chosen so that the octaves join (their
// limits, 52, 64 and 128 waves a tile, are the game's) and the longest waves of a storm fit. So is kChop: how far the crests are pushed together
static const float kTile[3] = {400, 77, 15}, kChop = 1;

std::shared_ptr<Ocean::Data> Ocean::Read(rpf9::Archives& files) {
    auto out = std::make_shared<Data>(); rpf9::Entry e; const auto d = files.Read("levels/levels/americas/water/ocean_control_maps/ocean_control_maps", &e);
    for (auto& x : texdict::List(d, e.system)) for (auto [name, m] : {std::pair<const char*, Map*>{"ocean_wave_control", &out->waves}, {"ocean_roughness_control", &out->calm}})
        if (x.hash == rpf9::Joaat(name)) { m->width = x.width; m->height = x.height; m->dxgi = x.dxgi; m->px = texdict::Read(d, x, 0, 0); }
    if (out->waves.px.empty() || out->calm.px.empty()) throw std::runtime_error("sea: control maps");
    const auto w = files.Read("textures/textures/water/water", &e);
    for (auto& x : texdict::List(w, e.system)) for (auto [name, m] : {std::pair<const char*, Map*>{"waterfoam", &out->foam}, {"waterbump", &out->bump}})
        if (x.hash == rpf9::Joaat(name)) { m->width = x.width; m->height = x.height; m->dxgi = x.dxgi; m->px = texdict::Read(w, x, 0, 0); for (int l = 1; l < x.levels && (x.width >> l) >= 4 && (x.height >> l) >= 4; l++) m->sizes.push_back(texdict::Read(w, x, 0, l)); }
    if (out->foam.px.empty() || out->bump.px.empty()) throw std::runtime_error("sea: foam");
    const auto f = files.Read("common/data/levels/americas/water/oceansimpresets.xml"); const std::string t((const char*)f.data(), f.size());
    for (size_t p = 0; (p = t.find("<Id value=\"", p)) != std::string::npos;) {
        Preset q; q.id = (float)atof(t.c_str() + p + 11); const size_t end = std::min(t.find("</Octaves>", p), t.size());
        for (int o = 0; o < 3; o++) {
            p = t.find("vector2_array\">", p); if (p == std::string::npos || p > end) throw std::runtime_error("sea: presets"); p += 15; const char* c = t.c_str() + p;
            for (auto& k : q.curve[o]) for (float& v : k) { char* z; v = strtof(c, &z); if (z == c) throw std::runtime_error("sea: presets"); c = z; }
        }
        out->presets.push_back(q); p = end;
    }
    std::sort(out->presets.begin(), out->presets.end(), [](const Preset& a, const Preset& b) { return a.id < b.id; });
    if (out->presets.size() != 10) throw std::runtime_error("sea: presets"); return out;
}

// the game's CS_GeneratePowerSpectrum: JONSWAP by wind and fetch; the waves run against y of the tile (the first octave, which the map turns) or with the wind
void Ocean::Spectrum() {
    const float U = std::max(0.836f * powf(std::max(wind_[0], 0.3f), 1.5f), 0.2f), F = std::max(wind_[1], 0.1f) * 1000, X = kG * F / (U * U), peak = 22 * cbrtf(kG * kG / (U * F)), alpha = 0.076f * powf(X, -0.22f);
    float dk[3]; for (int o = 0; o < 3; o++) dk[o] = 2 * kPi / kTile[o];
    const float from[3] = {dk[0], std::max(dk[1], 52 * dk[0]), std::max(dk[2], 64 * dk[1])}, to[3] = {52 * dk[0], 64 * dk[1], 128 * dk[2]};
    for (int o = 0; o < 3; o++) {
        Octave& q = oct_[o]; q.re.assign(N * N, 0); q.im.assign(N * N, 0); q.omega.assign(N * N, 0); std::mt19937 rnd(1234 + o); std::normal_distribution<float> gauss;
        const float dx = o ? -wind_[2] : 0, dy = o ? -wind_[3] : 1;
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            const float a = gauss(rnd), b = gauss(rnd), kx = (x - N / 2) * dk[o], ky = (y - N / 2) * dk[o], k = sqrtf(kx * kx + ky * ky); if (k < from[o] || k >= to[o] || !x || !y) continue;
            const float w = sqrtf(kG * k), s = w <= peak ? 0.07f : 0.09f, r = (w / peak - 1) / s, S = alpha * kG * kG * powf(w, -5) * expf(-1.25f * powf(peak / w, 4)) * powf(3.3f, expf(-0.5f * r * r));
            const float c = std::max((kx * dx + ky * dy) / k, 0.0f), h = sqrtf(S * 0.5f * sqrtf(kG / k) * (2 / kPi * c * c) / k) * dk[o] / 2;
            q.re[y * N + x] = h * a; q.im[y * N + x] = h * b; q.omega[y * N + x] = w;
        }
    }
}

// inverse transform of 256 columns at once, rows in bit reversed order first
static void Columns(float* re, float* im) {
    constexpr int N = 256; static const std::vector<float> turn = [] { std::vector<float> t(256); for (int i = 0; i < 128; i++) { t[i * 2] = cosf(2 * kPi * i / 256); t[i * 2 + 1] = sinf(2 * kPi * i / 256); } return t; }();
    for (int i = 0; i < N; i++) { int j = 0; for (int b = 0; b < 8; b++) j |= (i >> b & 1) << (7 - b); if (j > i) { std::swap_ranges(re + i * N, re + i * N + N, re + j * N); std::swap_ranges(im + i * N, im + i * N + N, im + j * N); } }
    for (int half = 1; half < N; half *= 2) for (int at = 0; at < N; at += half * 2) for (int i = 0; i < half; i++) {
        const float c = turn[i * (N / 2 / half) * 2], s = turn[i * (N / 2 / half) * 2 + 1]; float *ar = re + (at + i) * N, *ai = im + (at + i) * N, *br = ar + half * N, *bi = ai + half * N;
        for (int x = 0; x < N; x++) { const float r = br[x] * c - bi[x] * s, m = br[x] * s + bi[x] * c; br[x] = ar[x] - r; bi[x] = ai[x] - m; ar[x] += r; ai[x] += m; }
    }
}
static void Turn(float* a) { for (int y = 0; y < 256; y++) for (int x = 0; x < y; x++) std::swap(a[y * 256 + x], a[x * 256 + y]); }

// One octave at one moment: the height and how far each point is pushed aside, the height map of that (the game's CS_ApplyOceanDisplacement), its slopes, their
// squares (what is too small for a pixel makes the water rough) and how the surface is squeezed (foam), in all sizes
void Ocean::Waves(int o, float time) {
    Octave& q = oct_[o]; const int M = N - 1; std::vector<float> a(N * N), b(N * N), c(N * N), d(N * N);
    for (int y = 1; y < N; y++) for (int x = 1; x < N; x++) {
        const int i = y * N + x, j = (N - y) * N + N - x; const float w = q.omega[i]; if (w == 0) continue;
        const float t = fmodf(w * time, 2 * kPi), cs = cosf(t), sn = sinf(t), hr = q.re[i] * cs - q.im[i] * sn + q.re[j] * cs - q.im[j] * sn, hi = q.re[i] * sn + q.im[i] * cs - q.re[j] * sn - q.im[j] * cs;
        const float kx = (float)(x - N / 2), ky = (float)(y - N / 2), l = kChop / sqrtf(kx * kx + ky * ky), ux = kx * l, uy = ky * l; const int at = ((y + N / 2) & M) * N + ((x + N / 2) & M);
        a[at] = hr; b[at] = hi; c[at] = -hi * ux - hr * uy; d[at] = hr * ux - hi * uy;             // i u h, x and y in one
    }
    for (auto* p : {&a, &c}) { float *re = p->data(), *im = p == &a ? b.data() : d.data(); Columns(re, im); Turn(re); Turn(im); Columns(re, im); Turn(re); Turn(im); }
    // a: height, c, d: pushed aside (towards the crests), metres
    const float cell = kTile[o] / N, inv = 1 / cell, two = 0.5f * inv; std::vector<float> px(N * N * 4), h(N * N), foam(N * N); q.highest = 0;
    auto at = [&](const std::vector<float>& f, float x, float y) { const float fx = floorf(x), fy = floorf(y); const int X = (int)fx, Y = (int)fy, x0 = X & M, x1 = (X + 1) & M, y0 = (Y & M) * N, y1 = ((Y + 1) & M) * N; x -= fx; y -= fy; return (f[y0 + x0] * (1 - x) + f[y0 + x1] * x) * (1 - y) + (f[y1 + x0] * (1 - x) + f[y1 + x1] * x) * y; };
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float u = (float)x, v = (float)y; for (int k = 0; k < 4; k++) { const float du = at(c, u, v), dv = at(d, u, v); u += 0.7f * (x - du * inv - u); v += 0.7f * (y - dv * inv - v); }
        h[y * N + x] = at(a, u, v); q.highest = std::max(q.highest, fabsf(h[y * N + x]));
        const int l = y * N + ((x - 1) & M), r = y * N + ((x + 1) & M), s = ((y - 1) & M) * N + x, n = ((y + 1) & M) * N + x;
        const float xx = (c[r] - c[l]) * two, yy = (d[n] - d[s]) * two, xy = (c[n] - c[s]) * two, yx = (d[r] - d[l]) * two; foam[y * N + x] = xx + yy + xx * yy - xy * yx;
    }
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float* p = &px[(y * N + x) * 4]; p[0] = (h[y * N + ((x + 1) & M)] - h[y * N + ((x - 1) & M)]) * two; p[1] = (h[((y + 1) & M) * N + x] - h[((y - 1) & M) * N + x]) * two; p[2] = p[0] * p[0] + p[1] * p[1]; p[3] = foam[y * N + x];
    }
    for (int m = 0, n = N;; m++, n /= 2) {
        q.half[m].resize((size_t)n * n * 4); DirectX::PackedVector::XMConvertFloatToHalfStream(q.half[m].data(), 2, px.data(), 4, (size_t)n * n * 4); if (n == 1) break;
        for (int y = 0; y < n / 2; y++) for (int x = 0; x < n / 2; x++) for (int k = 0; k < 4; k++) px[((size_t)y * (n / 2) + x) * 4 + k] = 0.25f * (px[((size_t)y * 2 * n + x * 2) * 4 + k] + px[((size_t)y * 2 * n + x * 2 + 1) * 4 + k] + px[((size_t)(y * 2 + 1) * n + x * 2) * 4 + k] + px[((size_t)(y * 2 + 1) * n + x * 2 + 1) * 4 + k]);
    }
}

bool Ocean::Make(ID3D11Device* dev) {
    if (cb_) return true; if (!data_ || failed_) return false; failed_ = true;
    const Map* m[4] = {&data_->waves, &data_->calm, &data_->foam, &data_->bump};
    for (int i = 0; i < 4; i++) {
        D3D11_TEXTURE2D_DESC t = {}; t.Width = m[i]->width; t.Height = m[i]->height; t.MipLevels = 1 + (UINT)m[i]->sizes.size(); t.ArraySize = 1; t.Format = (DXGI_FORMAT)m[i]->dxgi; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> s;
        for (UINT l = 0; l < t.MipLevels; l++) { const auto& px = l ? m[i]->sizes[l - 1] : m[i]->px; s.push_back({px.data(), (UINT)((t.Width >> l) / 4 * (m[i]->dxgi == 71 ? 8 : 16)), 0}); if (px.size() < (size_t)s[l].SysMemPitch * ((t.Height >> l) / 4)) return false; }
        ID3D11Texture2D* x = nullptr; if (FAILED(dev->CreateTexture2D(&t, s.data(), &x))) return false; const bool ok = SUCCEEDED(dev->CreateShaderResourceView(x, nullptr, (ID3D11ShaderResourceView**)&maps_[i])); x->Release(); if (!ok) return false;
    }
    D3D11_TEXTURE2D_DESC t = {}; t.Width = t.Height = N; t.MipLevels = 9; t.ArraySize = 3; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_DEFAULT; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&t, nullptr, (ID3D11Texture2D**)&tex_)) || FAILED(dev->CreateShaderResourceView((ID3D11Texture2D*)tex_, nullptr, (ID3D11ShaderResourceView**)&view_))) return false;
    D3D11_BUFFER_DESC b = {}; b.ByteWidth = 16 * 13; b.Usage = D3D11_USAGE_DEFAULT; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&cb_))) return false;
    failed_ = false; return true;
}

void Ocean::Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float beaufort, float fetch, float toX, float toY, bool exact, bool on) {
    float k[13][4] = {}; const bool ok = on && Make(dev); k[2][0] = time; k[2][1] = ok;
    if (ok) {
        // threads make the next moment's waves while this one is drawn
        bool done = true; for (auto& j : jobs_) if (j.valid() && !exact && j.wait_for(std::chrono::seconds(0)) != std::future_status::ready) done = false;
        if (done || !shown_) {
            Wait(); const float l = std::max(sqrtf(toX * toX + toY * toY), 1e-3f), now[4] = {roundf(beaufort * 20) / 20, fetch, roundf(toX / l * 16) / 16, roundf(toY / l * 16) / 16};
            if (memcmp(now, wind_, sizeof now)) { memcpy(wind_, now, sizeof now); Spectrum(); shown_ = false; }
            auto go = [&] { for (int o = 0; o < 3; o++) jobs_[o] = std::async(std::launch::async, [this, o, time] { Waves(o, time); }); };
            if (!shown_ || exact) { go(); Wait(); }
            for (int o = 0; o < 3; o++) { high_[o] = oct_[o].highest; for (int m = 0; m < 9; m++) ctx->UpdateSubresource((ID3D11Texture2D*)tex_, D3D11CalcSubresource(m, o, 9), nullptr, oct_[o].half[m].data(), (N >> m) * 8, 0); }
            shown_ = true; if (!exact) go();
        }
        for (int o = 0; o < 3; o++) { k[0][o] = 1 / kTile[o]; k[1][o] = std::max(high_[o], 1e-4f); } k[0][3] = 1;
        // the presets' curves at this wind (Bezier; its position along x is looked for)
        const float x = std::clamp(beaufort / 12, 0.0f, 1.0f);
        for (int i = 0; i < 10; i++) for (int o = 1; o < 3; o++) {
            const auto& c = data_->presets[i].curve[o]; auto along = [&](float t, int a) { const float s = 1 - t; return s * s * s * c[0][a] + 3 * s * s * t * c[1][a] + 3 * s * t * t * c[2][a] + t * t * t * c[3][a]; };
            float lo = 0, hi = 1; for (int n = 0; n < 16; n++) { const float t = (lo + hi) / 2; (along(t, 0) < x ? lo : hi) = t; } k[3 + i][o - 1] = along(lo, 1);
        }
    }
    if (!cb_) { D3D11_BUFFER_DESC b = {}; b.ByteWidth = sizeof k; b.Usage = D3D11_USAGE_DEFAULT; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; ID3D11Buffer* x = nullptr; if (FAILED(dev->CreateBuffer(&b, nullptr, &x))) return; ctx->UpdateSubresource(x, 0, nullptr, k, 0, 0); ctx->PSSetConstantBuffers(7, 1, &x); x->Release(); return; }      // no sea read (yet)
    ctx->UpdateSubresource((ID3D11Buffer*)cb_, 0, nullptr, k, 0, 0); ctx->PSSetConstantBuffers(7, 1, (ID3D11Buffer**)&cb_);
    ID3D11ShaderResourceView* v[3] = {(ID3D11ShaderResourceView*)maps_[0], (ID3D11ShaderResourceView*)maps_[1], (ID3D11ShaderResourceView*)view_}; if (ok) { ctx->PSSetShaderResources(55, 3, v); ctx->PSSetShaderResources(58, 2, (ID3D11ShaderResourceView**)&maps_[2]); }
}

void Ocean::Release() {
    Wait(); shown_ = false; failed_ = false;
    for (void** p : {&cb_, &tex_, &view_, &maps_[0], &maps_[1], &maps_[2], &maps_[3]}) if (*p) { ((IUnknown*)*p)->Release(); *p = nullptr; }
}
