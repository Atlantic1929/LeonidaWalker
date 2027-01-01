// Waves that break on the shore: their files, the maps around the camera, the grid of raised water (shore.h)
#include "shore.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "shore_tiles.h"
#include "shot.h"
#include "texdict.h"

static constexpr int kMap = 768; static constexpr float kWest = -13312, kNorth = 24576;      // the maps near the camera: 3 x 3 tiles of 512 m

static std::vector<float> Values(const std::string& t, const std::string& tag) {
    std::vector<float> out; const std::string k = "<" + tag + " value=\""; for (size_t p = 0; (p = t.find(k, p)) != std::string::npos; p += k.size()) out.push_back((float)atof(t.c_str() + p + k.size())); return out;
}

std::shared_ptr<Shore::Data> Shore::Read(rpf9::Archives& files) {
    auto out = std::make_shared<Data>(); rpf9::Entry e; const std::string dir = "levels/levels/americas/water/shorewave/shorewave/";
    { const auto d = files.Read(dir + "shore_wave_placement_set1_gfb", &e); const auto l = texdict::List(d, e.system); if (l.empty() || l[0].width != 1024 || l[0].height != 2112 || l[0].dxgi != 98) throw std::runtime_error("shore: map"); out->far_ = texdict::Read(d, l[0], 0, 0); }
    {
        const auto d = files.Read("textures/textures/water/water", &e);
        for (auto& x : texdict::List(d, e.system)) {
            if (x.hash == 0x13D694B0 || x.hash == 0x75990658) { if (x.width != 256 || x.height != 128 || x.depth != 4 || x.dxgi != 28) throw std::runtime_error("shore: waves"); for (int k = 0; k < 4; k++) out->wave[k + (x.hash == 0x75990658) * 4] = texdict::Read(d, x, k, 0); }
            if (x.hash == 0x9EAEFCC6 && x.width == 512 && x.height == 8 && x.dxgi == 28) out->dice = texdict::Read(d, x, 0, 0);
        }
        for (auto& w : out->wave) if (w.size() < 256 * 128 * 4) throw std::runtime_error("shore: waves"); if (out->dice.size() < 512 * 8 * 4) throw std::runtime_error("shore: waves");
    }
    {
        const auto d = files.Read("common/data/levels/americas/water/shorewavepatchconstants.xml"); const std::string t((const char*)d.data(), d.size());
        const char* frames[3] = {"BreakFrame", "CrashFrame", "WashFrame"}; for (int f = 0; f < 3; f++) { const auto v = Values(t, frames[f]); if (v.size() != 4) throw std::runtime_error("shore: constants"); std::copy(v.begin(), v.end(), out->frames[f]); }
        const auto size = Values(t, "PatchSize"), period = Values(t, "PeriodInSeconds"), still = Values(t, "NoWashDistanceOffset"), a = Values(t, "MinDistanceBetweenWaves"), b = Values(t, "MaxDistanceBetweenWaves"), k = Values(t, "SupportedProfiles"), c = Values(t, "PersistentFoamMinBeaufort"), g = Values(t, "PersistentFoamMaxBeaufort");
        const size_t y = t.find("y=\"", t.find("<ScaleOffset"));
        if (size.empty() || period.size() != 1 || still.size() != 1 || a.size() != 4 || b.size() != 4 || k.size() != 4 || c.size() != 4 || g.size() != 4 || y == std::string::npos) throw std::runtime_error("shore: constants");
        out->size = size[0]; out->period = std::max(period[0], 0.1f); out->still = still[0]; out->high = (float)atof(t.c_str() + y + 3);
        for (int i = 0; i < 4; i++) { out->apart[i][0] = a[i]; out->apart[i][1] = b[i]; out->kinds[i] = (int)k[i]; out->stays[i][0] = c[i]; out->stays[i][1] = g[i]; }
    }
    for (auto& s : kShoreTiles) {
        char n[24]; snprintf(n, sizeof n, "#%016llx", (unsigned long long)s.name); const auto d = files.Read(dir + n, &e); const auto l = texdict::List(d, e.system); if (l.empty() || l[0].width != 256 || l[0].height != 256 || l[0].dxgi != 87) continue;
        const auto px = texdict::Read(d, l[0], 0, 0); if (px.size() < 256 * 256 * 4) continue;
        Tile t; t.from.resize(256); t.to.resize(256);
        for (int y = 0; y < 256; y++) {
            const uint8_t* p = px.data() + y * 1024; auto flat = [&](int x) { const uint8_t* q = p + x * 4; return q[0] == 0 && q[1] == 128 && q[2] == 0 && q[3] == 128; };
            int a = 0, b = 256; while (a < 256 && flat(a)) a++; while (b > a && flat(b - 1)) b--; t.from[y] = (uint16_t)a; t.to[y] = (uint16_t)b;
            for (int x = a; x < b; x++) { const uint8_t* q = p + x * 4; t.px.push_back(q[2] | q[1] << 8 | q[0] << 16 | (uint32_t)q[3] << 24); }      // BGRA -> RGBA
        }
        out->tiles[s.row * 32 + s.column] = std::move(t);
    }
    if (out->tiles.empty()) throw std::runtime_error("shore: no tiles"); return out;
}

bool Shore::Make(ID3D11Device* dev) {
    if (cb_) return true; if (!data_ || failed_) return false; failed_ = true;
    auto picture = [&](UINT w, UINT h, UINT n, DXGI_FORMAT f, const D3D11_SUBRESOURCE_DATA* s, void** tex, void** view) {
        D3D11_TEXTURE2D_DESC t = {}; t.Width = w; t.Height = h; t.MipLevels = 1; t.ArraySize = n; t.Format = f; t.SampleDesc.Count = 1; t.Usage = s ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* x = nullptr; if (FAILED(dev->CreateTexture2D(&t, s, &x))) return false; const bool ok = SUCCEEDED(dev->CreateShaderResourceView(x, nullptr, (ID3D11ShaderResourceView**)view)); if (tex && ok) *tex = x; else x->Release(); return ok;
    };
    D3D11_SUBRESOURCE_DATA coarse = {data_->far_.data(), 1024 / 4 * 16, 0}, dice = {data_->dice.data(), 512 * 4, 0}, wave[8]; for (int i = 0; i < 8; i++) wave[i] = {data_->wave[i].data(), 256 * 4, 0};
    if (data_->far_.size() < 1024 * 2112 || !picture(kMap, kMap, 1, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, &near_, &views_[0]) || !picture(1024, 2112, 1, DXGI_FORMAT_BC7_UNORM, &coarse, nullptr, &views_[1]) ||
        !picture(256, 128, 8, DXGI_FORMAT_R8G8B8A8_UNORM, wave, nullptr, &views_[2]) || !picture(512, 8, 1, DXGI_FORMAT_R8G8B8A8_UNORM, &dice, nullptr, &views_[3])) return false;
    std::vector<float> v((kSide + 1) * (kSide + 1) * kVF, 0.0f); std::vector<uint32_t> ix; ix.reserve(kSide * kSide * 6);
    for (int y = 0; y <= kSide; y++) for (int x = 0; x <= kSide; x++) { float* p = &v[(y * (kSide + 1) + x) * kVF]; p[0] = (float)(x - kSide / 2); p[1] = (float)(y - kSide / 2); p[5] = 1; }
    for (int y = 0; y < kSide; y++) for (int x = 0; x < kSide; x++) { const uint32_t a = y * (kSide + 1) + x, b = a + 1, c = a + kSide + 1, d = c + 1; ix.insert(ix.end(), {a, b, d, a, d, c}); }
    auto buffer = [&](UINT size, UINT bind, const void* p, void** to) { D3D11_BUFFER_DESC b = {}; b.ByteWidth = size; b.Usage = p ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT; b.BindFlags = bind; D3D11_SUBRESOURCE_DATA s = {p, 0, 0}; return SUCCEEDED(dev->CreateBuffer(&b, p ? &s : nullptr, (ID3D11Buffer**)to)); };
    if (!buffer((UINT)(v.size() * 4), D3D11_BIND_VERTEX_BUFFER, v.data(), &vb_) || !buffer((UINT)(ix.size() * 4), D3D11_BIND_INDEX_BUFFER, ix.data(), &ib_) || !buffer(sizeof(Inst) * kLevels, D3D11_BIND_VERTEX_BUFFER, nullptr, &inst_) || !buffer(16 * 12, D3D11_BIND_CONSTANT_BUFFER, nullptr, &cb_)) return false;
    failed_ = false; return true;
}

bool Shore::Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float beaufort, const float cam[3], float level, bool on) {
    float k[12][4] = {}; const bool ok = on && Make(dev);
    if (ok) {
        const int c = (int)floorf((cam[0] - kWest) / 512) - 1, r = (int)floorf((kNorth - cam[1]) / 512) - 1;
        if (c != at_[0] || r != at_[1]) {
            at_[0] = c; at_[1] = r; memset(have_, 0, sizeof have_); std::vector<uint32_t> px(kMap * kMap, 0x80008000u);
            for (int y = 0; y < 3; y++) for (int x = 0; x < 3; x++) {
                const auto t = c + x >= 0 && c + x < 32 && r + y >= 0 ? data_->tiles.find((r + y) * 32 + c + x) : data_->tiles.end(); if (t == data_->tiles.end()) continue;
                have_[y * 4 + x] = 1; size_t at = 0; for (int l = 0; l < 256; l++) { const int a = t->second.from[l], n = t->second.to[l] - a; if (n > 0) memcpy(&px[((size_t)y * 256 + l) * kMap + x * 256 + a], &t->second.px[at], (size_t)n * 4); at += n; }
            }
            ctx->UpdateSubresource((ID3D11Texture2D*)near_, 0, nullptr, px.data(), kMap * 4, 0);
        }
        // rings of squares, each twice as wide as the one inside it; a ring moves by two of its squares, so that its corners stay where they are
        Inst in[kLevels] = {}; float cx[kLevels + 1], cy[kLevels + 1];
        for (int l = 0; l < kLevels; l++) { const float s = kCell * (float)(1 << l) * 2; cx[l] = floorf(cam[0] / s + 0.5f) * s; cy[l] = floorf(cam[1] / s + 0.5f) * s; }
        for (int l = 0; l < kLevels; l++) {
            const float s = kCell * (float)(1 << l); const float m[12] = {s, 0, 0, cx[l], 0, s, 0, cy[l], l ? cx[l - 1] : 1e9f, l ? cy[l - 1] : 1e9f, 1, level}; memcpy(in[l].r, m, sizeof m);
        }
        ctx->UpdateSubresource((ID3D11Buffer*)inst_, 0, nullptr, in, 0, 0);
        k[0][0] = kWest + c * 512.0f; k[0][1] = kNorth - r * 512.0f; k[0][2] = 1 / 1536.0f; k[0][3] = 1;
        k[1][0] = cx[kLevels - 1]; k[1][1] = cy[kLevels - 1]; k[1][2] = kCell * (float)(1 << (kLevels - 1)) * (kSide / 2); k[1][3] = level;
        const float w = std::clamp(beaufort / 12, 0.0f, 1.0f);
        for (int i = 0; i < 4; i++) {
            const auto& a = data_->apart[i]; k[2][i] = data_->size / std::max(a[0] + (a[1] - a[0]) * w, 0.5f); k[3][i] = (float)data_->kinds[i]; for (int f = 0; f < 3; f++) k[4 + f][i] = data_->frames[f][i];
            const auto& s = data_->stays[i]; k[7][i] = std::clamp((beaufort - s[0]) / std::max(s[1] - s[0], 0.1f), 0.0f, 1.0f);
        }
        k[8][0] = 16 + fmodf(time / data_->period, 2048); k[8][1] = data_->still; k[8][2] = data_->high; memcpy(k[9], have_, sizeof have_);
    }
    if (!cb_) { ID3D11Buffer* none = nullptr; ctx->PSSetConstantBuffers(8, 1, &none); return false; }
    ctx->UpdateSubresource((ID3D11Buffer*)cb_, 0, nullptr, k, 0, 0); ctx->PSSetConstantBuffers(8, 1, (ID3D11Buffer**)&cb_); ctx->PSSetShaderResources(62, 2, (ID3D11ShaderResourceView**)&views_[0]); ctx->PSSetShaderResources(10, 2, (ID3D11ShaderResourceView**)&views_[2]); return ok;
}

void Shore::DrawGrid(ID3D11DeviceContext* ctx) {
    ID3D11Buffer* b[2] = {(ID3D11Buffer*)vb_, (ID3D11Buffer*)inst_}; const UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {}; ctx->IASetVertexBuffers(0, 2, b, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)ib_, DXGI_FORMAT_R32_UINT, 0);
    ctx->VSSetConstantBuffers(8, 1, (ID3D11Buffer**)&cb_); ctx->VSSetShaderResources(62, 2, (ID3D11ShaderResourceView**)&views_[0]); ctx->VSSetShaderResources(10, 2, (ID3D11ShaderResourceView**)&views_[2]);
    ctx->DrawIndexedInstanced(kSide * kSide * 6, kLevels, 0, 0, 0);
}

void Shore::Unbind(ID3D11DeviceContext* ctx) { ID3D11ShaderResourceView* none[2] = {}; ctx->PSSetShaderResources(10, 2, none); }

void Shore::Release() {
    failed_ = false; at_[0] = at_[1] = -99;
    for (void** p : {&cb_, &near_, &views_[0], &views_[1], &views_[2], &views_[3], &vb_, &ib_, &inst_}) if (*p) { ((IUnknown*)*p)->Release(); *p = nullptr; }
}
