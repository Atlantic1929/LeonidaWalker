#include "wind.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>

#include "texdict.h"

namespace {
template <class T> T At(const std::vector<uint8_t>& d, size_t at) { T v; if (at + sizeof v > d.size()) throw std::runtime_error("wind: short file"); memcpy(&v, &d[at], sizeof v); return v; }
float Half(const std::vector<uint8_t>& d, size_t at) {
    const uint16_t h = At<uint16_t>(d, at); const int e = h >> 10 & 31, m = h & 1023; const float v = !e ? ldexpf((float)m, -24) : ldexpf((float)(m + 1024), e - 25); return h >> 15 ? -v : v;
}
float Random() { static std::mt19937 r{std::random_device{}()}; return std::uniform_real_distribution<float>(0, 1)(r); }
template <class T> void Drop(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
}  // namespace

std::shared_ptr<Wind::Data> Wind::Read(rpf9::Archives& files) {
    auto out = std::make_shared<Data>();
    // keys of 32 bytes: where, 1 / how far to the next, 0, 0, then the values; the first curve is the one of trees
    const auto f = files.Read("data/data/vegetationwindresponse"); std::vector<std::pair<float, std::array<float, 3>>> keys;
    for (size_t at = 0xA0; keys.size() < 64; at += 32) { keys.push_back({At<float>(f, at), {At<float>(f, at + 16), At<float>(f, at + 20), At<float>(f, at + 24)}}); if (keys.back().first >= 1) break; }
    if (keys.size() < 2 || keys[0].first != 0 || keys.back().first != 1) throw std::runtime_error("wind: response curve");
    for (int i = 0; i < 128; i++) {
        const float t = i / 127.0f; size_t k = 0; while (k + 2 < keys.size() && keys[k + 1].first < t) k++;
        const float a = std::clamp((t - keys[k].first) / std::max(keys[k + 1].first - keys[k].first, 1e-6f), 0.0f, 1.0f);
        for (int c = 0; c < 3; c++) out->curve.push_back(keys[k].second[c] + (keys[k + 1].second[c] - keys[k].second[c]) * a); out->curve.push_back(0);
    }
    rpf9::Entry e; const auto d = files.Read("textures/textures/graphics/graphics", &e);
    for (auto& x : texdict::List(d, e.system)) if (x.hash == 0xA361E466) { out->width = x.width; out->height = x.height; out->dxgi = x.dxgi; out->noise = texdict::Read(d, x, 0, 0); }
    if (out->noise.size() < (size_t)out->width * out->height * 4 || !out->width) throw std::runtime_error("wind: noise");
    return out;
}

std::vector<float> Wind::Bones(rpf9::Archives& files, const std::string& model) {
    std::vector<uint8_t> d; try { d = files.Read("data/data/treewinddata/" + model); } catch (std::exception&) { return {}; }
    const uint32_t n = At<uint32_t>(d, 0x30); if (!n || n > 256) return {};
    std::vector<float> out((n + 1) * kBone);
    for (uint32_t i = 0; i <= n; i++) {
        const size_t a = 0x40 + (size_t)i * 0x70; float* o = &out[(size_t)i * kBone]; uint32_t head[3] = {std::min(At<uint32_t>(d, a), 7u) | (At<uint32_t>(d, a + 0x14) & 7) << 8, At<uint32_t>(d, a + 4), At<uint32_t>(d, a + 8)};
        for (uint32_t k = 0; k < (head[0] & 255); k++) if (i && d[a + 4 + k] >= n) return {};
        memcpy(o, head, 12); o[3] = Half(d, a + 0xC); o[4] = Half(d, a + 0xE); o[5] = At<float>(d, a + 0x10); o[6] = Half(d, a + 0x24); o[7] = (float)n;
        for (int k = 0; k < 6; k++) o[8 + k] = Half(d, a + 0x18 + 2 * k);                                                         // wind it feels, how often, how far
        for (int k = 0; k < 3; k++) { o[16 + k] = At<float>(d, a + 0x28 + 4 * k); o[20 + k] = At<float>(d, a + 0x34 + 4 * k); }     // across it, in the frame of what it grows on
        for (int k = 0; k < 4; k++) o[24 + k] = At<float>(d, a + 0x60 + 4 * k);                                                    // along it, from where it grows
    }
    return out;
}

// The speed wanders between the weather's two numbers (visualsettings: weather.windInterpChangeChance 0.3, weather.windInterpChangeStep 0.01), and gusts come on top
void Wind::Step(float dt, const Weather& w, bool still) {
    static const float fixed = [] { const char* v = getenv("TTPF_WIND"); return v ? (float)atof(v) : -1.0f; }();      // testing aid: metres a second
    dt = std::clamp(dt, 0.0f, 0.1f); float speed = (w.least + w.most) / 2;
    if (!still) {
        for (tick_ += dt; tick_ > 1 / 30.0f; tick_ -= 1 / 30.0f) if (Random() < 0.3f) walk_ = std::clamp(walk_ + (Random() < 0.5f ? -0.01f : 0.01f), 0.0f, 1.0f);
        speed = w.least + (w.most - w.least) * walk_;
        auto one = [](const float* r) { return r[0] + (r[1] - r[0]) * Random(); };
        if (gustAt_ < 0 && (wait_ -= dt) <= 0) { wait_ = 10; if (Random() * 100 < w.chance) { gustAt_ = 0; gustSpeed_ = one(w.speed); gustTime_ = std::max(one(w.time), 0.1f); gustUp_ = one(w.up); gustDown_ = one(w.down); } }
        if (gustAt_ >= 0) {
            const float t = (gustAt_ += dt) / gustTime_; auto smooth = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3 - 2 * x); };
            if (t >= 1) gustAt_ = -1; else speed += gustSpeed_ * smooth(t / std::max(gustUp_, 1e-3f)) * (1 - smooth((t - gustDown_) / std::max(1 - gustDown_, 1e-3f)));
        }
    }
    if (fixed >= 0) speed = fixed;
    const float a = w.angle * 0.01745329f, to[3] = {sinf(a) * speed, cosf(a) * speed, speed}, k = still || !started_ ? 1 : 1 - expf(-dt * 2);      // (a change of weather is not a jerk)
    for (int i = 0; i < 2; i++) now_[i] += (to[i] - now_[i]) * k; now_[2] = sqrtf(now_[0] * now_[0] + now_[1] * now_[1]); started_ = true;
    static FILE* log = [] { const char* v = getenv("TTPF_WIND_LOG"); return v ? fopen(v, "w") : nullptr; }(); if (log) { fprintf(log, "%.3f %.2f %.2f %.2f\n", dt, now_[0], now_[1], now_[2]); fflush(log); }      // testing aid
}

bool Wind::Make(ID3D11Device* dev) {
    if (cb_) return true; if (!data_ || failed_) return false; failed_ = true;
    auto picture = [&](int w, int h, DXGI_FORMAT f, const void* p, UINT row, void** out) {
        D3D11_TEXTURE2D_DESC t = {}; t.Width = w; t.Height = h; t.MipLevels = t.ArraySize = 1; t.Format = f; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA s = {p, row}; ID3D11Texture2D* x = nullptr; if (FAILED(dev->CreateTexture2D(&t, &s, &x))) return false;
        const bool ok = SUCCEEDED(dev->CreateShaderResourceView(x, nullptr, (ID3D11ShaderResourceView**)out)); x->Release(); return ok;
    };
    if (!noise_ && !picture(data_->width, data_->height, (DXGI_FORMAT)data_->dxgi, data_->noise.data(), data_->width * 4, &noise_)) return false;
    if (!curve_ && !picture(128, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, data_->curve.data(), 128 * 16, &curve_)) return false;
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (!wrap_ && FAILED(dev->CreateSamplerState(&sd, (ID3D11SamplerState**)&wrap_))) return false;
    D3D11_BUFFER_DESC b = {}; b.ByteWidth = 32; b.Usage = D3D11_USAGE_DYNAMIC; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&cb_))) return false;
    std::fill(last_, last_ + 8, -1e30f); failed_ = false; return true;
}

void Wind::Blow(float x, float y, float time, float* out) const {
    auto read = [&](float u, float v, int c) {
        u = (u - floorf(u)) * data_->width; v = (v - floorf(v)) * data_->height; const int a = (int)u, b = (int)v; const float s = u - a, t = v - b;
        auto one = [&](int i, int j) { return data_->noise[((size_t)(j % data_->height) * data_->width + i % data_->width) * 4 + c] / 255.0f; };
        return (one(a, b) * (1 - s) + one(a + 1, b) * s) * (1 - t) + (one(a, b + 1) * (1 - s) + one(a + 1, b + 1) * s) * t;
    };
    const float speed = now_[2], l = std::max(speed, 1e-3f), u = (x - now_[0] * time) / 120, v = (y - now_[1] * time) / 120, r = read(u, v, 0), g = read(u, v, 1) * 2 - 1, turn = g * 0.6f, blow = std::max(0.3f + 1.4f * r, 0.0f);
    out[0] = (now_[0] * cosf(turn) - now_[1] * sinf(turn)) * blow; out[1] = (now_[0] * sinf(turn) + now_[1] * cosf(turn)) * blow; out[2] = l * 0.15f * g;
}

bool Wind::Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float until, bool on) {
    if (!Make(dev)) return false;
    const float c[8] = {now_[0], now_[1], 0, now_[2], time * 0.15915494f, until, on ? 1.0f : 0.0f, 0};
    if (memcmp(c, last_, sizeof c)) {
        D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return false;
        memcpy(mp.pData, c, sizeof c); memcpy(last_, c, sizeof c); ctx->Unmap((ID3D11Buffer*)cb_, 0);
    }
    if (!bound_) {
        bound_ = true; ID3D11ShaderResourceView* t[2] = {(ID3D11ShaderResourceView*)noise_, (ID3D11ShaderResourceView*)curve_}; ctx->VSSetShaderResources(58, 2, t);
        ctx->VSSetSamplers(1, 1, (ID3D11SamplerState**)&wrap_); ctx->VSSetConstantBuffers(7, 1, (ID3D11Buffer**)&cb_);
    }
    return true;
}

void Wind::Release() { Drop<ID3D11Buffer>(cb_); Drop<ID3D11ShaderResourceView>(noise_); Drop<ID3D11ShaderResourceView>(curve_); Drop<ID3D11SamplerState>(wrap_); failed_ = bound_ = false; }
