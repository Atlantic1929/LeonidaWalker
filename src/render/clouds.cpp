#define NOMINMAX
#include "shaders.h"
#include "clouds.h"
#include "grade.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "texdict.h"

bool CompileShader(const char* src, const char* entry, const char* target, ID3DBlob** out);      // world_view.cpp

namespace {
struct Consts {
    float layers[4][28]; float shell[4], cam[4], fwd[4], right[4], up[4], pcam[4], pfwd[4], pright[4], pup[4], light[4], e[4], fog[4], ray[4], sun[4], amb[4], noise[4], bend[4], at01[4], at2b[4], drift[4], size[4], cir[4], cirL[4], cirAt[4], cirMore[4], city[4], cityShape[4], cityBox[4];
};
static_assert(sizeof(Clouds::Layer) == 112 && sizeof(Consts) % 16 == 0);
template <class T> void Drop(T*& p) { if (p) p->Release(); p = nullptr; }
const int kSlices = 32, kRows = 16;      // of the light inside; of the shadow (64 rows each)

std::string Text(rpf9::Archives& f, const char* path) { const auto d = f.Read(path); return std::string(d.begin(), d.end()); }
// the numbers of <name x= y= .../> or <name value=/> between two places
void Numbers(const std::string& t, size_t from, size_t to, const char* name, float* out, int n) {
    size_t p = t.find(std::string("<") + name + " ", from); if (p == std::string::npos || p >= to) throw std::runtime_error(std::string("clouds: no ") + name);
    const size_t end = t.find('>', p); for (int i = 0; i < n; i++) { p = t.find('"', p); if (p == std::string::npos || p > end) throw std::runtime_error(std::string("clouds: ") + name); out[i] = strtof(t.c_str() + p + 1, nullptr); p = t.find('"', p + 1) + 1; }
}
std::string Between(const std::string& t, const char* a, size_t from, size_t to) { const size_t p = t.find(a, from); if (p == std::string::npos || p >= to) return ""; const size_t b = p + strlen(a); return t.substr(b, t.find('<', b) - b); }
std::string Lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string Plain(std::string s) { s = Lower(s); for (char& c : s) if (c == '_') c = ' '; return s; }      // as the weathers are shown
}  // namespace

std::shared_ptr<Clouds::Data> Clouds::Read(rpf9::Archives& files) {
    // the first start compiles the shaders: here, on this thread and some more, so that the window does not stand still (they are kept on the disk)
    std::vector<std::thread> crew; for (const char* s : {"FieldCs", "MultiCs", "ShadowCs", "MarchCs", "JoinCs", "PanoCs"}) crew.emplace_back([s] { ID3DBlob* b = nullptr; if (CompileShader(shaders::clouds, s, "cs_5_0", &b)) b->Release(); });
    for (const char* s : {"Vs", "Ps"}) { ID3DBlob* b = nullptr; if (CompileShader(shaders::clouds, s, s[0] == 'V' ? "vs_5_0" : "ps_5_0", &b)) b->Release(); }
    for (auto& x : crew) x.join();
    auto out = std::make_shared<Data>(); const std::string t = Text(files, "common/#62dea639e835bf6a");      // common:/data/sts_config.xml
    const char* const names[4] = {"Nimbus", "Cumulus", "Stratus", "Alto"};
    for (int k = 0; k < 4; k++) {
        const size_t a = t.find(std::string("<") + names[k] + ">"), b = t.find(std::string("</") + names[k] + ">"); if (a == std::string::npos || b == std::string::npos) throw std::runtime_error("clouds: settings"); Layer& l = out->layers[k];
        Numbers(t, a, b, "NoiseWeightsLow", l.low, 3); Numbers(t, a, b, "NoiseWeightsHigh", l.high, 3); Numbers(t, a, b, "ErosionArea", l.erosion, 2); Numbers(t, a, b, "Density", l.density, 2);
        Numbers(t, a, b, "NoiseBlend0", l.blend0, 3); Numbers(t, a, b, "NoiseBlend1", l.blend1, 3); Numbers(t, a, b, "AltitudeBlendMinMax", l.alt, 2); Numbers(t, a, b, "LightingDensityScale", &l.light, 1);
        Numbers(t, a, b, "MultiScatteringDensityScale", &l.multi, 1); Numbers(t, a, b, "ShapeFade", &l.fade, 1); Numbers(t, a, b, "DilationWeight", &l.dilation, 1); Numbers(t, a, b, "NoiseDisplacement", &l.shift, 1);
    }
    const size_t c = t.find("<Clouds>"), e = t.find("</Clouds>"), all = t.size(); if (c == std::string::npos) throw std::runtime_error("clouds: settings");
    Numbers(t, c, e, "Scattering", out->scatter, 3); Numbers(t, c, e, "Absorption", out->absorb, 3); Numbers(t, 0, all, "CloudNoiseScale", out->scale, 3); Numbers(t, 0, all, "CloudNoiseVelocityScale", out->speed, 3);
    Numbers(t, 0, all, "CloudNoiseDisplacementScale", &out->bend[0], 1); Numbers(t, 0, all, "CloudNoiseDisplacementDistanceMin", &out->bend[1], 1); Numbers(t, 0, all, "CloudNoiseDisplacementDistanceMax", &out->bend[2], 1);
    Numbers(t, 0, all, "CloudNoiseDisplacementVelocityScale", &out->bend[3], 1); Numbers(t, 0, all, "MultiScatterSkyRadianceScale", &out->skyShare, 1); Numbers(t, 0, all, "MultiScatterRadianceTransmittanceBias", &out->bias, 1);

    rpf9::Entry en; const auto d = files.Read("textures/textures/graphics/graphics", &en); const auto list = texdict::List(d, en.system);
    std::vector<std::pair<uint32_t, int>> have;
    auto picture = [&](uint32_t hash, bool deep = false) {
        for (auto& h : have) if (h.first == hash) return h.second;
        int at = -1; for (auto& x : list) if (x.hash == hash) {
            Picture p{x.width, x.height, x.kind == "3d" ? x.depth : 1, x.dxgi, {}}; const int n = x.kind == "3d" || deep ? std::max(1, x.levels - 2) : 1;      // (blocks of 4 x 4 have to fit)
            for (int l = 0; l < n; l++) p.levels.push_back(texdict::Read(d, x, 0, l)); at = (int)out->pictures.size(); out->pictures.push_back(std::move(p)); break;
        }
        have.push_back({hash, at}); return at;
    };
    out->profile = picture(0x0e5628eb); out->noise = picture(0x8c026145); if (out->profile < 0 || out->noise < 0) throw std::runtime_error("clouds: textures");
    out->cirrus = picture(0x9c2b9948, true); out->city = picture(0x3884dde1, true); out->dot = picture(0xb660425c); out->twinkle = picture(0xdfe89cd3, true); out->blink[0] = picture(0x9c2fad0e); out->blink[1] = picture(0x3a1fbda0); out->rooms = picture(0x275af488, true);
    const std::string vs = Text(files, "common/data/visualsettings.dat"); auto set = [&](const char* k, float& to) { const size_t p = vs.find(k); if (p != std::string::npos && strchr(" \t", vs[p + strlen(k)])) to = strtof(vs.c_str() + p + strlen(k), nullptr); };
    set("misc.fog.cirrus_control_scale", out->cirrusTile[0]); set("misc.fog.cirrus_scale", out->cirrusTile[1]); const char* const box[4] = {"min_x", "min_y", "max_x", "max_y"};
    for (int k = 0; k < 4; k++) set((std::string("misc.fog.light_pollution.bounds_") + box[k]).c_str(), out->cityBox[k]);
    const std::string w = Text(files, "common/data/levels/americas/weather.xml");
    for (size_t p = 0; (p = w.find("<Name>", p)) != std::string::npos;) {
        size_t next = w.find("<Name>", p + 6); if (next == std::string::npos) next = w.size();
        const std::string a = Between(w, "<CloudMapA>", p, next), b = Between(w, "<CloudMapB>", p, next), name = Plain(Between(w, "<TimeCycleName>", p, next));
        if (!a.empty() && !name.empty()) {
            Map m; m.weather = name; m.a = picture(rpf9::Joaat(a)); m.b = picture(rpf9::Joaat(b)); float lo, hi, angle; Numbers(w, p, next, "WindMin", &lo, 1); Numbers(w, p, next, "WindMax", &hi, 1); Numbers(w, p, next, "WindAngle", &angle, 1);
            m.wind[0] = sinf(angle * 0.01745329f) * (lo + hi) / 2; m.wind[1] = cosf(angle * 0.01745329f) * (lo + hi) / 2; bool known = false; for (auto& x : out->maps) known |= x.weather == m.weather; if (!known) out->maps.push_back(m);
        }
        p = next;
    }
    return out;
}

bool Clouds::Has(const std::string& weather) const { const std::string n = Plain(weather); if (data_) for (auto& m : data_->maps) if (m.weather == n) return m.a >= 0 && m.b >= 0; return false; }

bool Clouds::Make(ID3D11Device* dev) {
    bool ok = true; ID3DBlob* b = nullptr;
    auto cs = [&](const char* entry, ID3D11ComputeShader** out) { if (!CompileShader(shaders::clouds, entry, "cs_5_0", &b)) { ok = false; return; } ok &= SUCCEEDED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out)); b->Release(); };
    cs("FieldCs", &fieldCs_); cs("MultiCs", &multiCs_); cs("ShadowCs", &shadowCs_); cs("MarchCs", &marchCs_); cs("JoinCs", &joinCs_); cs("PanoCs", &panoCs_);
    if (CompileShader(shaders::clouds, "Vs", "vs_5_0", &b)) { dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs_); b->Release(); }
    if (CompileShader(shaders::clouds, "Ps", "ps_5_0", &b)) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps_); b->Release(); }
    if (CompileShader(shaders::clouds, "PsEdge", "ps_5_0", &b)) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &edgePs_); b->Release(); }
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(Consts); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; dev->CreateBuffer(&bd, nullptr, &cb_);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = 99; dev->CreateSamplerState(&sd, &wrap_);
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &clamp_);
    D3D11_BLEND_DESC bl = {}; bl.IndependentBlendEnable = TRUE; for (auto& r : bl.RenderTarget) r.RenderTargetWriteMask = 15;
    auto& r1 = bl.RenderTarget[1]; r1.BlendEnable = TRUE; r1.SrcBlend = r1.SrcBlendAlpha = D3D11_BLEND_ZERO; r1.DestBlend = r1.DestBlendAlpha = D3D11_BLEND_SRC_ALPHA; r1.BlendOp = r1.BlendOpAlpha = D3D11_BLEND_OP_ADD; dev->CreateBlendState(&bl, &blend_);
    auto& r0 = bl.RenderTarget[0]; r0.BlendEnable = TRUE; r0.SrcBlend = D3D11_BLEND_ONE; r0.DestBlend = D3D11_BLEND_SRC_ALPHA; r0.SrcBlendAlpha = D3D11_BLEND_ZERO; r0.DestBlendAlpha = D3D11_BLEND_ONE; r0.BlendOp = r0.BlendOpAlpha = D3D11_BLEND_OP_ADD; dev->CreateBlendState(&bl, &edgeBlend_);
    D3D11_DEPTH_STENCIL_DESC ds = {}; dev->CreateDepthStencilState(&ds, &off_); D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; dev->CreateRasterizerState(&rd, &raster_);
    for (auto& p : data_->pictures) {
        const int unit = p.dxgi >= 70 ? 4 : 1; std::vector<D3D11_SUBRESOURCE_DATA> init; ID3D11ShaderResourceView* v = nullptr;
        for (size_t l = 0; l < p.levels.size(); l++) { const int w = std::max(1, (std::max(1, p.width >> l) + unit - 1) / unit), h = std::max(1, (std::max(1, p.height >> l) + unit - 1) / unit), dd = std::max(1, p.depth >> l); const UINT slice = (UINT)(p.levels[l].size() / dd); init.push_back({p.levels[l].data(), slice / h, slice}); (void)w; }
        if (p.depth > 1) { D3D11_TEXTURE3D_DESC t = {(UINT)p.width, (UINT)p.height, (UINT)p.depth, (UINT)init.size(), (DXGI_FORMAT)p.dxgi, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0}; ID3D11Texture3D* x = nullptr; if (SUCCEEDED(dev->CreateTexture3D(&t, init.data(), &x))) { dev->CreateShaderResourceView(x, nullptr, &v); x->Release(); } }
        else { D3D11_TEXTURE2D_DESC t = {}; t.Width = p.width; t.Height = p.height; t.MipLevels = (UINT)init.size(); t.ArraySize = 1; t.Format = (DXGI_FORMAT)p.dxgi; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE; ID3D11Texture2D* x = nullptr; if (SUCCEEDED(dev->CreateTexture2D(&t, init.data(), &x))) { dev->CreateShaderResourceView(x, nullptr, &v); x->Release(); } }
        pic_.push_back(v); ok &= v != nullptr; p.levels.clear(); p.levels.shrink_to_fit();
    }
    auto volume = [&](int w, int d, DXGI_FORMAT f, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
        D3D11_TEXTURE3D_DESC t = {(UINT)w, (UINT)w, (UINT)d, 1, f, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0}; ID3D11Texture3D* x = nullptr;
        ok &= SUCCEEDED(dev->CreateTexture3D(&t, nullptr, &x)); if (x) { dev->CreateShaderResourceView(x, nullptr, s); dev->CreateUnorderedAccessView(x, nullptr, u); x->Release(); }
    };
    volume(256, 64, DXGI_FORMAT_R8G8B8A8_UNORM, &fieldSrv_, &fieldUav_); volume(128, 32, DXGI_FORMAT_R16G16B16A16_FLOAT, &multiSrv_, &multiUav_);
    D3D11_TEXTURE2D_DESC t = {}; t.Width = t.Height = 1024; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* x = nullptr; ok &= SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &x)); if (x) { dev->CreateShaderResourceView(x, nullptr, &shadowSrv_); dev->CreateUnorderedAccessView(x, nullptr, &shadowUav_); x->Release(); }
    t.Width = 256; t.Height = 108; t.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; ok &= SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &panoTex_)); if (panoTex_) { dev->CreateShaderResourceView(panoTex_, nullptr, &panoSrv_); dev->CreateUnorderedAccessView(panoTex_, nullptr, &panoUav_); }
    t.BindFlags = 0; t.Usage = D3D11_USAGE_STAGING; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ; dev->CreateTexture2D(&t, nullptr, &panoRead_);
    return ok && vs_ && ps_ && cb_ && wrap_ && clamp_ && blend_ && off_ && raster_ && panoRead_;
}

void Clouds::Constants(ID3D11DeviceContext* ctx, const View& v, int slice) {
    Consts c = {}; const Data& d = *data_; memcpy(c.layers, d.layers, sizeof c.layers);
    auto put = [](float* o, const float* a, float w) { o[0] = a[0]; o[1] = a[1]; o[2] = a[2]; o[3] = w; };
    c.shell[0] = v.radius; c.shell[1] = v.base; c.shell[2] = v.top; c.shell[3] = d.skyShare;
    put(c.cam, v.cam, v.time); put(c.fwd, v.fwd, 0); put(c.right, v.right, 0); put(c.up, v.up, 0); put(c.pcam, pcam_, history_ ? 1.0f : 0.0f); put(c.pfwd, pf_, 0); put(c.pright, pr_, 0); put(c.pup, pu_, 0);
    put(c.light, v.light, d.bias); put(c.e, v.energy, v.multi); memcpy(c.fog, v.haze, 16); memcpy(c.ray, v.ray, 16); put(c.sun, v.sun, v.skyGain); put(c.amb, v.amb, 0);
    for (int k = 0; k < 3; k++) c.noise[k] = 1 / d.scale[k]; c.bend[0] = 1 / d.bend[0]; c.bend[1] = d.bend[1]; c.bend[2] = 1 / std::max(d.bend[2] - d.bend[1], 1.0f);
    memcpy(c.at01, noiseAt_[0], 16); memcpy(c.at2b, noiseAt_[2], 8); memcpy(c.at2b + 2, bendAt_, 8); memcpy(c.drift, drift_, 8);
    const float s = (d.scatter[0] + d.scatter[1] + d.scatter[2]) / 3, a = (d.absorb[0] + d.absorb[1] + d.absorb[2]) / 3; c.drift[2] = s + a; c.drift[3] = s / std::max(s + a, 1e-6f);
    c.size[0] = (float)w_; c.size[1] = (float)h_; c.size[2] = (float)(frame_ % 1024); c.size[3] = (float)slice;
    static const bool noCirrus = [] { const char* e = getenv("TTPF_CIRRUS"); return e && *e == '0'; }(), noCity = [] { const char* e = getenv("TTPF_CITY"); return e && *e == '0'; }();      // testing aids
    memcpy(c.cir, v.cirrus, 16); memcpy(c.cirL, v.cirrusLight, 16); c.cirAt[0] = cirrusAt_[0]; c.cirAt[1] = cirrusAt_[1]; c.cirAt[2] = d.cirrusTile[0] * 2e-5f; c.cirAt[3] = d.cirrusTile[1] * 2e-5f;
    c.cirMore[0] = v.cirrusHeight; c.cirMore[1] = v.cirrusLeast; c.cirMore[2] = !noCirrus && d.cirrus >= 0 && v.cirrus[0] + v.cirrus[1] + v.cirrus[2] > 0 ? 1.0f : 0.0f;
    const bool city = !noCity && d.city >= 0 && v.cityLight[0] + v.cityLight[1] + v.cityLight[2] > 0; put(c.city, v.cityLight, city ? 1.0f : 0.0f); const float tall = 1 / std::max(v.cityShape[1] - v.cityShape[0], 0.001f), *b = d.cityBox;
    c.cityShape[0] = tall; c.cityShape[1] = -v.cityShape[0] * tall; c.cityShape[2] = v.cityShape[2]; c.cityShape[3] = 1 / std::max(v.cityShape[3], 1.0f);
    c.cityBox[0] = 1 / (b[2] - b[0]); c.cityBox[1] = -1 / (b[3] - b[1]); c.cityBox[2] = -b[0] * c.cityBox[0]; c.cityBox[3] = b[3] / (b[3] - b[1]); c.bend[3] = v.cityGain;
    D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(ctx->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof c); ctx->Unmap(cb_, 0); }
}

void Clouds::Prepare(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& weather, const View& v) {
    if (!data_ || failed_) return;
    if (!fieldCs_ && !Make(dev)) { failed_ = true; Release(true); return; }
    if (w_ != (v.width + 1) / 2 || h_ != (v.height + 1) / 2) {
        Release(false); w_ = (v.width + 1) / 2; h_ = (v.height + 1) / 2;
        auto make = [&](DXGI_FORMAT f, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
            D3D11_TEXTURE2D_DESC t = {}; t.Width = w_; t.Height = h_; t.MipLevels = t.ArraySize = 1; t.Format = f; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ID3D11Texture2D* x = nullptr; if (SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &x))) { dev->CreateShaderResourceView(x, nullptr, s); dev->CreateUnorderedAccessView(x, nullptr, u); x->Release(); }
        };
        make(DXGI_FORMAT_R16G16B16A16_FLOAT, &nowSrv_[0], &nowUav_[0]); for (int k = 0; k < 2; k++) { make(DXGI_FORMAT_R16G16B16A16_FLOAT, &oldSrv_[k], &oldUav_[k]); make(DXGI_FORMAT_R32G32_FLOAT, &farSrv_[k], &farUav_[k]); }
    }
    const std::string n = Plain(weather); int at = -1; for (size_t i = 0; i < data_->maps.size(); i++) if (data_->maps[i].weather == n) at = (int)i; if (at < 0) return; const Map& map = data_->maps[at];
    // the wind: the clouds and each size of noise go at speeds of their own
    static const float age = getenv("TTPF_CLOUD_AGE") ? (float)atof(getenv("TTPF_CLOUD_AGE")) : 0;      // testing aid: seconds the wind has blown already
    const float dt = last_ < 0 ? age : v.still ? 0 : std::clamp(v.time - last_, 0.0f, 0.25f); last_ = v.time;
    for (int a = 0; a < 2; a++) {
        drift_[a] = fmodf(drift_[a] - map.wind[a] * dt, 32000); for (int k = 0; k < 3; k++) noiseAt_[k][a] = fmodf(noiseAt_[k][a] - map.wind[a] * data_->speed[k] * dt, data_->scale[k]); bendAt_[a] = fmodf(bendAt_[a] - map.wind[a] * data_->bend[3] * dt, data_->bend[0]);
    }
    for (int a = 0; a < 2; a++) cirrusAt_[a] = fmodf(cirrusAt_[a] - map.wind[a] * dt, 1 / (data_->cirrusTile[0] * 2e-5f));
    ID3D11SamplerState* smp[2] = {wrap_, clamp_}; ctx->CSSetSamplers(0, 2, smp); ctx->CSSetConstantBuffers(0, 1, &cb_); ID3D11ShaderResourceView *none2[2] = {}, *high[2] = {data_->cirrus < 0 ? nullptr : pic_[data_->cirrus], data_->city < 0 ? nullptr : pic_[data_->city]}; ctx->CSSetShaderResources(13, 2, high);
    ID3D11ShaderResourceView* in[7] = {pic_[map.a], pic_[map.b], pic_[data_->profile], pic_[data_->noise], nullptr, nullptr, v.sky}, *none[13] = {}; ID3D11UnorderedAccessView* no[2] = {};
    auto run = [&](ID3D11ComputeShader* cs, ID3D11UnorderedAccessView* out, int slice, int x, int y, int z) {
        Constants(ctx, v, slice); ctx->CSSetShader(cs, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 1, &out, nullptr); ctx->Dispatch(x, y, z); ctx->CSSetUnorderedAccessViews(0, 1, no, nullptr);
    };
    ctx->CSSetShaderResources(0, 7, in); bool all = false;
    if (at != map_) { map_ = at; run(fieldCs_, fieldUav_, 0, 32, 32, 16); all = true; history_ = false; }
    ctx->CSSetShaderResources(4, 1, &fieldSrv_);
    uint64_t h = 14695981039346656037ull; auto mix = [&](const float* f, int c) { for (int i = 0; i < c; i++) { uint32_t u; memcpy(&u, f + i, 4); h = (h ^ u) * 1099511628211ull; h ^= h >> 29; } }; mix(v.light, 3); mix(&v.base, 4); 
    if (h != light_) { light_ = h; all = true; passes_ = 0; }
    // light (or weather) changed: the shadow at once, the light inside over the next frames; the wind: a little each frame
    if (all) for (int k = 0; k < kRows; k++) run(shadowCs_, shadowUav_, k, 128, 8, 1); else run(shadowCs_, shadowUav_, frame_ % kRows, 128, 8, 1);
    for (int k = 0, c = all ? kSlices : passes_ < kSlices ? 4 : 1; k < c; k++, passes_++) { run(multiCs_, multiUav_, slice_, 16, 16, 1); slice_ = (slice_ + 1) % kSlices; }
    ctx->CSSetShaderResources(5, 1, &multiSrv_);
    // the sky with them in it, for what mirrors it and for its light
    if (asked_) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(panoRead_, 0, D3D11_MAP_READ, all ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            double s[4][3] = {}, open = 0, full = 0; const float pi = 3.14159265f;
            for (int y = 0; y < 108; y++) {
                const float* p = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch); float k = 1 - (y + 0.5f) / 108, el = k * k * pi / 2, k0 = 1 - y / 108.0f, k1 = 1 - (y + 1) / 108.0f, dw = (sinf(k0 * k0 * pi / 2) - sinf(k1 * k1 * pi / 2)) * 2 * pi / 256;
                for (int i = 0; i < 256; i++, p += 4) { const float az = (i + 0.5f) / 256 * 2 * pi, d[4] = {1, cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)}; for (int a = 0; a < 4; a++) for (int q = 0; q < 3; q++) s[a][q] += p[q] * dw * d[a]; const float c = std::max(d[1] * v.light[0] + d[2] * v.light[1] + d[3] * v.light[2], 0.0f), w = dw * c * c * c * c; open += p[3] * w; full += w; }
            }
            ctx->Unmap(panoRead_, 0); asked_ = false; const float go = haveAmb_ && !all ? 0.1f : 1; auto to = [&](float& x, double y) { if (std::isfinite(y)) x += ((float)y - x) * go; };
            for (int a = 0; a < 4; a++) for (int q = 0; q < 3; q++) to(amb_[a][q], s[a][q]); to(through_, open / std::max(full, 1e-9)); haveAmb_ = true;
        }
    }
    if (all || (frame_ & 3) == 0) { run(panoCs_, panoUav_, 0, 32, 14, 1); if (!asked_) { ctx->CopyResource(panoRead_, panoTex_); asked_ = true; } }
    ctx->CSSetShaderResources(0, 13, none); ctx->CSSetShaderResources(13, 2, none2); frame_++;
}

bool Clouds::Ambient(float amb[4][4], float& through) const { if (!haveAmb_) return false; memcpy(amb, amb_, sizeof amb_); through = through_; return true; }

void Clouds::Draw(ID3D11DeviceContext* ctx, const View& v) {
    if (!data_ || failed_ || map_ < 0 || !nowUav_[0]) return; const Map& map = data_->maps[map_]; const int cur = frame_ & 1, prev = cur ^ 1; ID3D11UnorderedAccessView* no[2] = {}; ID3D11ShaderResourceView* none[13] = {};
    ID3D11SamplerState* smp[2] = {wrap_, clamp_}; ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CSSetSamplers(0, 2, smp); ctx->CSSetConstantBuffers(0, 1, &cb_); Constants(ctx, v, 0);
    ID3D11ShaderResourceView* in[8] = {pic_[map.a], pic_[map.b], pic_[data_->profile], pic_[data_->noise], fieldSrv_, multiSrv_, v.sky, v.depth}; ctx->CSSetShaderResources(0, 8, in); ID3D11ShaderResourceView *none2[2] = {}, *high[2] = {data_->cirrus < 0 ? nullptr : pic_[data_->cirrus], data_->city < 0 ? nullptr : pic_[data_->city]}; ctx->CSSetShaderResources(13, 2, high);
    ID3D11UnorderedAccessView* out[2] = {nowUav_[0], farUav_[cur]}; ctx->CSSetShader(marchCs_, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr); ctx->Dispatch((w_ + 7) / 8, (h_ + 7) / 8, 1); ctx->CSSetUnorderedAccessViews(0, 2, no, nullptr);
    ID3D11ShaderResourceView* j[4] = {nowSrv_[0], oldSrv_[prev], farSrv_[cur], farSrv_[prev]}; ctx->CSSetShaderResources(8, 4, j); out[0] = oldUav_[cur]; out[1] = nullptr; ctx->CSSetShader(joinCs_, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
    ctx->Dispatch((w_ + 7) / 8, (h_ + 7) / 8, 1); ctx->CSSetUnorderedAccessViews(0, 2, no, nullptr); ctx->CSSetShaderResources(0, 13, none); ctx->CSSetShaderResources(13, 2, none2); ctx->CSSetShader(nullptr, nullptr, 0);
    history_ = true; memcpy(pcam_, v.cam, 12); memcpy(pf_, v.fwd, 12); memcpy(pr_, v.right, 12); memcpy(pu_, v.up, 12);
    ID3D11RenderTargetView* rt[2] = {v.target, v.direct}; ctx->OMSetRenderTargets(v.direct ? 2 : 1, rt, nullptr); const float bf[4] = {}; ctx->OMSetBlendState(blend_, bf, 0xffffffff); ctx->OMSetDepthStencilState(off_, 0); ctx->RSSetState(raster_);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(vs_, nullptr, 0); ctx->PSSetShader(ps_, nullptr, 0);
    ID3D11Buffer* was = nullptr; ctx->PSGetConstantBuffers(0, 1, &was); ctx->PSSetConstantBuffers(0, 1, &cb_);
    ID3D11ShaderResourceView *p7[2] = {v.depth, oldSrv_[cur]}, *p10 = farSrv_[cur], *p12 = v.scene; ctx->PSSetShaderResources(7, 2, p7); ctx->PSSetShaderResources(10, 1, &p10); ctx->PSSetShaderResources(12, 1, &p12);
    ID3D11SamplerState* had[2] = {}; ctx->PSGetSamplers(0, 2, had); ctx->PSSetSamplers(0, 2, smp); ID3D11ShaderResourceView* was13 = nullptr; ctx->PSGetShaderResources(13, 1, &was13); ctx->PSSetShaderResources(13, 1, high); ctx->Draw(3, 0);
    if (v.samples == 4 && edgePs_ && edgeBlend_) { ctx->PSSetShader(edgePs_, nullptr, 0); ctx->OMSetBlendState(edgeBlend_, bf, 0xffffffff); ctx->Draw(3, 0); }
    ctx->PSSetSamplers(0, 2, had); for (auto* x : had) if (x) x->Release(); ctx->PSSetShaderResources(13, 1, &was13); if (was13) was13->Release();
    ctx->PSSetShaderResources(7, 6, none); ctx->PSSetConstantBuffers(0, 1, &was); if (was) was->Release(); ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
}

void Clouds::Release(bool all) {
    for (int k = 0; k < 2; k++) { Drop(nowSrv_[k]); Drop(nowUav_[k]); Drop(oldSrv_[k]); Drop(oldUav_[k]); Drop(farSrv_[k]); Drop(farUav_[k]); } w_ = h_ = 0; history_ = false; if (!all) return;
    for (auto& p : pic_) Drop(p); pic_.clear(); Drop(fieldCs_); Drop(multiCs_); Drop(shadowCs_); Drop(marchCs_); Drop(joinCs_); Drop(panoCs_); Drop(vs_); Drop(ps_); Drop(edgePs_); Drop(edgeBlend_); Drop(cb_); Drop(wrap_); Drop(clamp_); Drop(blend_); Drop(off_); Drop(raster_); Drop(panoTex_); Drop(panoRead_);
    Drop(fieldSrv_); Drop(multiSrv_); Drop(shadowSrv_); Drop(panoSrv_); Drop(fieldUav_); Drop(multiUav_); Drop(shadowUav_); Drop(panoUav_); map_ = -2;
}
