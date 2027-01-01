#include "lamps.h"

#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
const float kCell = 64, kReach = 600;        // metres: a cell of the search grid; how far the big lamps still light the ground
int64_t Key(int x, int y) { return ((int64_t)x << 32) | (uint32_t)y; }
template <class T> void Drop(void*& p) { if (p) ((T*)p)->Release(); p = nullptr; }
float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
}

void Lamps::Mark(const std::vector<uint8_t>& marks) {
    for (size_t i = 0; i < lamps_.size(); i++) if (from_[i] < marks.size()) lamps_[i].hours = (lamps_[i].hours & 0x3FFFFFFF) | (uint32_t)marks[from_[i]] << 30;
}
void Lamps::Set(const uint8_t* data, size_t size, size_t n, size_t cuts) {
    if (size < n * sizeof(Lamp) + cuts * 20) return;
    lamps_.resize(n); cuts_.resize(cuts * 5); cells_.clear();
    if (n) memcpy(lamps_.data(), data, n * sizeof(Lamp));
    if (cuts) memcpy(cuts_.data(), data + n * sizeof(Lamp), cuts * 20);
    auto cell = [](const Lamp& l) { return Key((int)floorf(l.pos[0] / kCell), (int)floorf(l.pos[1] / kCell)); };
    from_.resize(n); for (uint32_t i = 0; i < n; i++) from_[i] = i;
    std::stable_sort(from_.begin(), from_.end(), [&](uint32_t a, uint32_t b) { return cell(lamps_[a]) < cell(lamps_[b]); });
    { std::vector<Lamp> sorted(n); for (size_t i = 0; i < n; i++) sorted[i] = lamps_[from_[i]]; lamps_ = std::move(sorted); }
    for (uint32_t i = 0; i < n;) {
        uint32_t k = i; int64_t c = cell(lamps_[i]);
        while (k < n && cell(lamps_[k]) == c) k++;
        cells_[c] = {i, k}; i = k;
    }
}

bool Lamps::Room(ID3D11Device* dev, int k, size_t bytes, int format) {
    if (buf_[k] && cap_[k] >= bytes) return true;
    Drop<ID3D11Buffer>(buf_[k]); Drop<ID3D11ShaderResourceView>(srv_[k]);
    cap_[k] = std::max<size_t>(bytes * 3 / 2, 4096) & ~(size_t)15;
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)cap_[k]; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&buf_[k]))) { cap_[k] = 0; return false; }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = (DXGI_FORMAT)format; sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = (UINT)(cap_[k] / (format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : format == DXGI_FORMAT_R32_UINT ? 4 : 2));
    return SUCCEEDED(dev->CreateShaderResourceView((ID3D11Buffer*)buf_[k], &sd, (ID3D11ShaderResourceView**)&srv_[k]));
}

void Lamps::Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, const View& v, float grid[4]) {
    LARGE_INTEGER qf, q0, q1; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    grid[0] = (float)kX / v.W; grid[1] = (float)kY / v.H; grid[2] = kZ / log2f(kReach + 100); grid[3] = 1;
    struct Pick { float rank, level, c[3], r; uint32_t i; };       // c, r: a sphere around what it lights, in view space
    static std::vector<Pick> picks; picks.clear();
    const float wx = sqrtf(1 + v.tanX * v.tanX), wy = sqrtf(1 + v.tanY * v.tanY);
    const int cx = (int)floorf(v.cam[0] / kCell), cy = (int)floorf(v.cam[1] / kCell), n = (int)(kReach / kCell) + 1;
    for (int y = cy - n; y <= cy + n; y++) for (int x = cx - n; x <= cx + n; x++) {
        auto it = cells_.find(Key(x, y));
        if (it == cells_.end()) continue;
        for (uint32_t i = it->second.first; i < it->second.second; i++) {
            const Lamp& l = lamps_[i];
            if (!(l.hours >> v.hour & 1) || (l.hours >> 30 && (int)(l.hours >> 30) + v.scripts < 3) || !(l.inside >= 0 ? v.inside : v.outside)) continue;
            float d[3] = {l.pos[0] - v.cam[0], l.pos[1] - v.cam[1], l.pos[2] - v.cam[2]}, dist = sqrtf(Dot(d, d));
            float fade = l.fade > 0 ? l.fade : 60, reach = l.inside < 0 && l.falloff >= 8 ? kReach : fade + l.falloff;
            if (dist > reach) continue;
            float r = l.falloff, move = 0;
            if (l.type == 2 && l.outer < 90) {                      // the sphere around a cone is smaller
                float c = cosf(l.outer * 0.0174533f), s = sinf(l.outer * 0.0174533f);
                if (l.outer <= 45) { r = l.falloff / (2 * c); move = r; } else { r = l.falloff * s; move = l.falloff * c; }
            } else if (l.type == 4) r += l.length * 0.5f;
            for (int a = 0; a < 3; a++) d[a] += l.dir[a] * move;
            Pick p; p.c[0] = Dot(d, v.right); p.c[1] = Dot(d, v.up); p.c[2] = Dot(d, v.fwd); p.r = r; p.i = i;
            if (p.c[2] < -r || (fabsf(p.c[0]) - p.c[2] * v.tanX) > r * wx || (fabsf(p.c[1]) - p.c[2] * v.tanY) > r * wy) continue;
            p.level = std::min(1.0f, (reach - dist) / (reach * 0.2f));
            p.rank = l.falloff / std::max(dist, 1.0f);
            picks.push_back(p);
        }
    }
    auto better = [](const Pick& a, const Pick& b) { return a.rank > b.rank; };
    if (picks.size() > kMost) { std::nth_element(picks.begin(), picks.begin() + kMost, picks.end(), better); picks.resize(kMost); }
    std::sort(picks.begin(), picks.end(), better);
    lit = (int)picks.size();

    static std::vector<float> texels; static std::vector<uint32_t> at; static std::vector<uint16_t> list; static std::vector<std::pair<uint32_t, uint16_t>> put;
    texels.assign(picks.size() * 16, 0); at.assign(kX * kY * kZ, 0); put.clear();
    for (size_t k = 0; k < picks.size(); k++) {
        const Pick& p = picks[k]; const Lamp& l = lamps_[p.i];
        const bool more = l.hours & (kDisc | kBeam); const uint32_t cuts = l.planes & 15, many = more ? 15 : cuts, first = l.planes >> 4, own = (uint32_t)(texels.size() / 4);
        if (more) {             // the disc it shines from, the picture it throws (the edge of the cone is the picture's), then the planes as for the others
            const bool disc = l.hours & kDisc; float radius = 0; if (disc) memcpy(&radius, &l.picture, 4);
            texels.insert(texels.end(), {l.tan[0], l.tan[1], l.tan[2], disc ? l.length : 0, radius, l.hours & kBeam ? float((l.picture >> 32) + 1) : 0, (float)cuts, 1 / tanf(std::clamp(l.outer, 1.0f, 89.0f) * 0.0174533f)});
        }
        for (uint32_t c = 0; c < cuts && (first + c) * 5 + 4 < cuts_.size(); c++) {
            const float* q = &cuts_[(first + c) * 5]; float s = 1 / std::max(q[4], 0.02f);
            texels.insert(texels.end(), {q[0] * s, q[1] * s, q[2] * s, q[3] * s});
        }
        float* t = &texels[k * 16]; float cs = 0, co = 1, part = 1;
        if (l.type == 2 || l.type == 32) {
            float o = cosf(std::min(l.outer, 180.0f) * 0.0174533f), i = cosf(std::min(l.inner, l.outer) * 0.0174533f);
            cs = 1 / std::max(i - o, 1e-3f); co = -o * cs; part = (1 - o) * 0.5f;
        }
        const float s = v.scale * p.level;
        for (int a = 0; a < 3; a++) { t[a] = l.pos[a]; t[4 + a] = l.dir[a]; t[8 + a] = l.col[a] * s * (l.inside >= 0 ? v.tint[a] : 1); }
        t[3] = 1 / (l.falloff * l.falloff); t[7] = cs; t[11] = co;
        t[12] = l.type == 4 ? l.length * 0.5f : 0; t[13] = l.inside >= 0 ? 1.0f : 0.0f; t[14] = (float)(own * 16 + many); t[15] = part;
        // the cells it reaches, slice by slice
        auto slice = [&](float z) { return std::clamp((int)(log2f(std::max(z, 1.0f)) * grid[2]), 0, kZ - 1); };
        for (int z = slice(p.c[2] - p.r), last = slice(p.c[2] + p.r); z <= last; z++) {
            float za = z ? exp2f(z / grid[2]) : 0, zb = z == kZ - 1 ? 1e6f : exp2f((z + 1) / grid[2]);
            float dz = std::max({za - p.c[2], p.c[2] - zb, 0.0f}), r = sqrtf(std::max(p.r * p.r - dz * dz, 0.0f));
            za = std::max({za, p.c[2] - p.r, 0.05f}); zb = std::max(std::min(zb, p.c[2] + p.r), za);
            auto span = [&](float c, float tn, int cells, int& lo, int& hi) {
                float a = std::min((c - r) / za, (c - r) / zb) / tn, b = std::max((c + r) / za, (c + r) / zb) / tn;
                lo = (int)std::clamp((a * 0.5f + 0.5f) * cells, 0.0f, (float)cells); hi = (int)std::clamp((b * 0.5f + 0.5f) * cells, -1.0f, cells - 1.0f);
                if (b < -1) hi = -1;
            };
            int x0, x1, y0, y1; span(p.c[0], v.tanX, kX, x0, x1); span(-p.c[1], v.tanY, kY, y0, y1);
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                uint32_t c = (z * kY + y) * kX + x;
                if (at[c] < 64 && put.size() < 1u << 20) { at[c]++; put.push_back({c, (uint16_t)k}); }
            }
        }
    }
    uint32_t sum = 0;
    static std::vector<uint32_t> next; next.resize(at.size());
    for (size_t c = 0; c < at.size(); c++) { next[c] = sum; uint32_t m = at[c]; at[c] = sum << 8 | m; sum += m; }
    list.assign(std::max<size_t>(sum, 1), 0);
    for (auto& [c, k] : put) list[next[c]++] = k;
    if (texels.empty()) texels.assign(16, 0);
    const void* data[3] = {texels.data(), at.data(), list.data()}; const size_t size[3] = {texels.size() * 4, at.size() * 4, list.size() * 2};
    const int format[3] = {DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R16_UINT};
    for (int k = 0; k < 3; k++) {
        D3D11_MAPPED_SUBRESOURCE mp;
        if (!Room(dev, k, size[k], format[k]) || FAILED(ctx->Map((ID3D11Buffer*)buf_[k], 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) { grid[3] = 0; return; }
        memcpy(mp.pData, data[k], size[k]); ctx->Unmap((ID3D11Buffer*)buf_[k], 0);
    }
    ctx->PSSetShaderResources(29, 3, (ID3D11ShaderResourceView**)srv_);
    QueryPerformanceCounter(&q1);
    ms = ms * 0.9f + 0.1f * (float)((q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
}

void Lamps::Meter(ID3D11Device* dev, ID3D11DeviceContext* ctx, void* vs, void* ps, void* srv, float exposure) {
    if (!vs || !ps || !srv) return;
    if (!mTex_) {
        D3D11_TEXTURE2D_DESC td = {}; td.Width = kMW; td.Height = kMH; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32_FLOAT;
        td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, (ID3D11Texture2D**)&mTex_))) return;
        dev->CreateRenderTargetView((ID3D11Texture2D*)mTex_, nullptr, (ID3D11RenderTargetView**)&mRtv_);
        td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto& s : mStage_) dev->CreateTexture2D(&td, nullptr, (ID3D11Texture2D**)&s);
    }
    const int k = mAt_ % kRing;
    if (!mRtv_ || !mStage_[k] || mExp_[k] > 0) return;             // its last picture has not been read yet
    D3D11_VIEWPORT vp = {0, 0, (float)kMW, (float)kMH, 0, 1};
    ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&mRtv_, nullptr); ctx->RSSetViewports(1, &vp);
    float blend[4] = {}; ctx->OMSetBlendState(nullptr, blend, 0xffffffff);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader((ID3D11VertexShader*)vs, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, (ID3D11ShaderResourceView**)&srv);
    ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none);
    ctx->CopyResource((ID3D11Texture2D*)mStage_[k], (ID3D11Texture2D*)mTex_);
    mExp_[k] = exposure; mAt_++;
}

float Lamps::Exposure(ID3D11DeviceContext* ctx, float seed, float least, float seconds) {
    if (now_ <= 0) now_ = seed;
    for (int j = 0; j < kRing; j++) {
        const int k = (mAt_ + j) % kRing;                          // oldest first
        if (mExp_[k] <= 0) continue;
        D3D11_MAPPED_SUBRESOURCE mp;
        if (FAILED(ctx->Map((ID3D11Texture2D*)mStage_[k], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mp))) break;
        std::vector<float> v;
        for (int y = 0; y < kMH; y++) { const float* p = (const float*)((const uint8_t*)mp.pData + y * mp.RowPitch); v.insert(v.end(), p, p + kMW); }
        ctx->Unmap((ID3D11Texture2D*)mStage_[k], 0);
        // the darkest 30 % and the brightest 20 % do not count (postfx_exposure_lowlights_percent, .._highlights_percent)
        std::sort(v.begin(), v.end());
        size_t a = v.size() * 3 / 10, b = v.size() * 8 / 10; double sum = 0;
        for (size_t i = a; i < b; i++) sum += v[i];
        luminance = (float)(sum / (b - a)) / mExp_[k] * 1000;      // cd/m2
        mExp_[k] = 0;
    }
    if (luminance > 0) {
        // PS_CalculateExposure: 6.9 - 10 - 1.15 ln(luminance) stops, not below postfx_exposure_min
        float ev = std::max(-3.1f - 1.15f * logf(std::max(luminance, 1e-4f)), least), want = exp2f(ev) * 1000;
        now_ = expf(logf(now_) + (logf(want) - logf(now_)) * (1 - expf(-std::min(seconds, 0.1f) * 3)));
    }
    return now_;
}

void Lamps::Release() {
    for (int k = 0; k < 3; k++) { Drop<ID3D11Buffer>(buf_[k]); Drop<ID3D11ShaderResourceView>(srv_[k]); cap_[k] = 0; }
    Drop<ID3D11Texture2D>(mTex_); Drop<ID3D11RenderTargetView>(mRtv_);
    for (int k = 0; k < kRing; k++) { Drop<ID3D11Texture2D>(mStage_[k]); mExp_[k] = 0; }
}
