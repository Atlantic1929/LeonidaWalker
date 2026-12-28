#include "bloom.h"
#include "grade.h"
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
namespace {
const char* kHlsl = GRADE_HLSL R"(
cbuffer B : register(b0) { float4 k, k2; };         // 1 / size of the source, strength; last: the exposure in stops, its least, strength, how much of the surroundings'
Texture2D t0 : register(t0); Texture2D t1 : register(t1); Texture2D t2 : register(t2); SamplerState smp : register(s0);
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };
VO vs(uint id : SV_VertexID) { VO o; o.uv = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0); o.p = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1); return o; }
Texture2DMS<float4> many : register(t0); Texture2DMS<float4> manyDirect : register(t1);
// The samples of a pixel become one. A sample counts less the brighter it is: else one lamp in a corner of it is the whole pixel
// (the game's frames average out here, how is not known). The direct sunlight goes by the same shares
struct JO { float4 c : SV_Target0; float4 d : SV_Target1; };
JO join(VO i) {
    uint W, H, n; many.GetDimensions(W, H, n); JO o; o.c = o.d = 0; float sum = 0; int2 at = int2(i.p.xy);
    for (uint s = 0; s < n; s++) { float3 c = min(max(many.Load(at, s).rgb, 0), 60000); float w = 1 / (1 + max(c.r, max(c.g, c.b))); o.c.rgb += c * w; o.d.rgb += manyDirect.Load(at, s).rgb * w; sum += w; }
    o.c.rgb /= sum; o.d.rgb /= sum; o.c.a = o.d.a = 1; return o;
}
float3 T(float2 uv, float x, float y) { return t0.SampleLevel(smp, uv + float2(x, y) * k.xy, 0).rgb; }
float4 down(VO i) : SV_Target {
    float2 u = i.uv; float3 c = T(u, 0, 0) * 0.125;
    c += (T(u, -1, -1) + T(u, 1, -1) + T(u, -1, 1) + T(u, 1, 1)) * 0.125;
    c += (T(u, 0, -2) + T(u, -2, 0) + T(u, 2, 0) + T(u, 0, 2)) * 0.0625;
    c += (T(u, -2, -2) + T(u, 2, -2) + T(u, -2, 2) + T(u, 2, 2)) * 0.03125;
    return float4(c, 1);
}
float4 up(VO i) : SV_Target {
    float2 u = i.uv;
    float3 c = T(u, 0, 0) * 0.25 + (T(u, 1, 0) + T(u, -1, 0) + T(u, 0, 1) + T(u, 0, -1)) * 0.125 + (T(u, 1, 1) + T(u, -1, 1) + T(u, 1, -1) + T(u, -1, -1)) * 0.0625;
    return float4(c, k.z);
}
float4 last(VO i) : SV_Target {      // PS_Composite: gradient, bloom, tone curve; and a noise of one step of the screen's 256
    GradeAt(i.uv.y); float3 x = max(t0.Load(int3(i.p.xy, 0)).rgb, 0) * grade; float n = frac(52.9829189 * frac(dot(i.p.xy, float2(0.0671106, 0.00583715)))) - 0.5;
    // The exposure moves a part of the way to the one the surroundings would get by themselves (Exposure.curve.perPixel.*:
    // 6.9 - 10 - 1.15 ln(cd/m2) stops), so what glows is held back and what is in the dark comes up
    float L = dot(t1.SampleLevel(smp, i.uv, 0).rgb, float3(0.2125, 0.7154, 0.0721)) * exp2(-k.x) * k2.x, own = clamp(-3.1 - 1.15 * log(clamp(L, 1e-6, 1e5)), k.y, 32);
    x = (x + t2.SampleLevel(smp, i.uv, 0).rgb * k.z) * exp2((own - k.x) * k.w);
    return float4(saturate(FinishLit(x) + n / 255), 1);
}
float4 copy(VO i) : SV_Target { return float4(saturate(t0.Load(int3(i.p.xy, 0)).rgb), 1); }
)";
template <class T> void Rel(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
const float kWeight[8] = {0.712f, 0.588f, 0.449f, 0.384f, 0.345f, 0.325f, 0.319f, 0.317f};      // bloom.airy.weight2 ... weight256
}

void Bloom::Release() {
    for (int i = 0; i < kLevels; i++) { Rel<ID3D11Texture2D>(tex_[i]); Rel<ID3D11RenderTargetView>(rtv_[i]); Rel<ID3D11ShaderResourceView>(srv_[i]); }
    w_ = h_ = 0;
}
void Bloom::Shutdown() {
    Release(); Rel<ID3D11VertexShader>(vs_); for (auto& p : ps_) Rel<ID3D11PixelShader>(p);
    Rel<ID3D11Buffer>(cb_); Rel<ID3D11SamplerState>(smp_); Rel<ID3D11BlendState>(blend_); failed_ = false;
}
bool Bloom::Size(ID3D11Device* dev, int w, int h) {
    if (w == w_ && h == h_ && srv_[0]) return true;
    Release();
    auto make = [&](int x, int y, DXGI_FORMAT f, void** t, void** r, void** s) {
        D3D11_TEXTURE2D_DESC d = {}; d.Width = std::max(x, 1); d.Height = std::max(y, 1); d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)t)) && SUCCEEDED(dev->CreateRenderTargetView((ID3D11Texture2D*)*t, nullptr, (ID3D11RenderTargetView**)r)) &&
               SUCCEEDED(dev->CreateShaderResourceView((ID3D11Texture2D*)*t, nullptr, (ID3D11ShaderResourceView**)s));
    };
    bool ok = true;
    for (int i = 0; ok && i < kLevels; i++) ok = make(w >> (i + 1), h >> (i + 1), DXGI_FORMAT_R11G11B10_FLOAT, &tex_[i], &rtv_[i], &srv_[i]);
    if (!ok) { Release(); return false; }
    w_ = w; h_ = h; return true;
}
bool Bloom::Make(ID3D11Device* dev) {
    if (!vs_ && !failed_) {
        const char* names[6] = {"vs", "join", "down", "up", "last", "copy"};
        for (int i = 0; i < 6; i++) {
            ID3DBlob *b = nullptr, *e = nullptr;
            HRESULT hr = D3DCompile(kHlsl, strlen(kHlsl), "bloom", nullptr, nullptr, names[i], i ? "ps_4_1" : "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
            if (SUCCEEDED(hr)) hr = i ? dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_[i - 1]) : dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
            if (FAILED(hr)) { failed_ = true; char p[260]; size_t n = 0; getenv_s(&n, p, "TEMP"); if (FILE* f = fopen((std::string(p) + "/ttpf_shader_errors.txt").c_str(), "a")) { fprintf(f, "bloom %s: %s\n", names[i], e ? (const char*)e->GetBufferPointer() : "?"); fclose(f); } }
            if (b) b->Release(); if (e) e->Release();
        }
        D3D11_BUFFER_DESC d = {}; d.ByteWidth = 32; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&cb_);
        D3D11_SAMPLER_DESC s = {}; s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&s, (ID3D11SamplerState**)&smp_);
        D3D11_BLEND_DESC a = {}; auto& r = a.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_SRC_ALPHA; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; dev->CreateBlendState(&a, (ID3D11BlendState**)&blend_);
        if (!cb_ || !smp_ || !blend_) failed_ = true;
    }
    return !failed_;
}
bool Bloom::Join(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* many, ID3D11ShaderResourceView* direct, ID3D11RenderTargetView* one, ID3D11RenderTargetView* directOne, int w, int h) {
    if (!many || !one || !Make(dev)) return false;
    ID3D11RenderTargetView* t[2] = {one, directOne}; ID3D11ShaderResourceView *in[2] = {many, direct}, *none[2] = {}; const float bf[4] = {}; D3D11_VIEWPORT v = {0, 0, (float)w, (float)h, 0, 1};
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_[0], nullptr, 0);
    ctx->OMSetRenderTargets(directOne ? 2 : 1, t, nullptr); ctx->RSSetViewports(1, &v); ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->PSSetShaderResources(0, 2, in); ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 2, none); ctx->OMSetRenderTargets(0, nullptr, nullptr); return true;
}
bool Bloom::Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, ID3D11RenderTargetView* target, int w, int h, float share, float stops, float least, float around, float gain) {
    if (!scene || !target || !Make(dev)) return false;
    if (share > 0 && !Size(dev, w, h)) share = 0;
    ID3D11Buffer* old = nullptr; ID3D11SamplerState* oldS = nullptr; ctx->PSGetConstantBuffers(0, 1, &old); ctx->PSGetSamplers(0, 1, &oldS);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&cb_); ctx->PSSetSamplers(0, 1, (ID3D11SamplerState**)&smp_);
    const float bf[4] = {}; ID3D11ShaderResourceView* none[3] = {};
    auto pass = [&](int ps, void* rtv, ID3D11ShaderResourceView* a, int sw, int sh, int tw, int th, float z, bool blend = false) {
        const float c[8] = {ps == 3 ? stops : 1.0f / std::max(sw, 1), ps == 3 ? least : 1.0f / std::max(sh, 1), z, around, gain}; ctx->UpdateSubresource((ID3D11Buffer*)cb_, 0, nullptr, c, 0, 0);
        ctx->PSSetShaderResources(0, 1, none); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&rtv, nullptr); ctx->PSSetShaderResources(0, 1, &a);
        D3D11_VIEWPORT v = {0, 0, (float)std::max(tw, 1), (float)std::max(th, 1), 0, 1}; ctx->RSSetViewports(1, &v);
        ctx->OMSetBlendState(blend ? (ID3D11BlendState*)blend_ : nullptr, bf, 0xffffffff); ctx->PSSetShader((ID3D11PixelShader*)ps_[ps], nullptr, 0); ctx->Draw(3, 0);
    };
    if (share > 0) {
        for (int i = 0; i < kLevels; i++) pass(1, rtv_[i], i ? (ID3D11ShaderResourceView*)srv_[i - 1] : scene, w >> i, h >> i, w >> (i + 1), h >> (i + 1), 0);
        float sum = kWeight[kLevels - 1];                   // all the levels from here down
        for (int i = kLevels - 2; i >= 0; i--) {
            const float all = sum + kWeight[i]; pass(2, rtv_[i], (ID3D11ShaderResourceView*)srv_[i + 1], w >> (i + 2), h >> (i + 2), w >> (i + 1), h >> (i + 1), sum / all, true); sum = all;
        }
        ID3D11ShaderResourceView* two[2] = {(ID3D11ShaderResourceView*)srv_[2], (ID3D11ShaderResourceView*)srv_[0]}; ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(1, 2, two);
        pass(3, target, scene, w, h, w, h, share);
    } else pass(4, target, scene, w, h, w, h, 0);
    ctx->PSSetShaderResources(0, 3, none); ctx->PSSetConstantBuffers(0, 1, &old); ctx->PSSetSamplers(0, 1, &oldS); if (old) old->Release(); if (oldS) oldS->Release();
    return true;
}
