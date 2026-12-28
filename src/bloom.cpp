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
cbuffer B : register(b0) { float4 k; };         // 1 / size of the source, strength
Texture2D t0 : register(t0); Texture2D t1 : register(t1); Texture2D t2 : register(t2); SamplerState smp : register(s0);
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };
VO vs(uint id : SV_VertexID) { VO o; o.uv = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0); o.p = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1); return o; }
float4 lin(VO i) : SV_Target { GradeAt(i.uv.y); return float4(min(UnFinish(t0.Load(int3(i.p.xy, 0)).rgb), 65000), 1); }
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
// what the bloom adds goes on top of the picture's own value: where there is none the picture stays as it was
float4 last(VO i) : SV_Target {
    float3 c = min(t0.Load(int3(i.p.xy, 0)).rgb, 1), x; GradeAt(i.uv.y); x = t1.Load(int3(i.p.xy, 0)).rgb * grade;
    return float4(saturate(c + FinishLit(x + t2.SampleLevel(smp, i.uv, 0).rgb * k.z) - FinishLit(x)), 1);
}
float4 copy(VO i) : SV_Target { return float4(saturate(t0.Load(int3(i.p.xy, 0)).rgb), 1); }
)";
template <class T> void Rel(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
const float kWeight[8] = {0.712f, 0.588f, 0.449f, 0.384f, 0.345f, 0.325f, 0.319f, 0.317f};      // bloom.airy.weight2 ... weight256
}

void Bloom::Release() {
    Rel<ID3D11Texture2D>(linTex_); Rel<ID3D11RenderTargetView>(linRtv_); if (linSrv_) { linSrv_->Release(); linSrv_ = nullptr; }
    for (int i = 0; i < kLevels; i++) { Rel<ID3D11Texture2D>(tex_[i]); Rel<ID3D11RenderTargetView>(rtv_[i]); Rel<ID3D11ShaderResourceView>(srv_[i]); }
    w_ = h_ = 0;
}
void Bloom::Shutdown() {
    Release(); Rel<ID3D11VertexShader>(vs_); for (auto& p : ps_) Rel<ID3D11PixelShader>(p);
    Rel<ID3D11Buffer>(cb_); Rel<ID3D11SamplerState>(smp_); Rel<ID3D11BlendState>(blend_); failed_ = false;
}
bool Bloom::Size(ID3D11Device* dev, int w, int h) {
    if (w == w_ && h == h_ && linSrv_) return true;
    Release();
    auto make = [&](int x, int y, DXGI_FORMAT f, void** t, void** r, void** s) {
        D3D11_TEXTURE2D_DESC d = {}; d.Width = std::max(x, 1); d.Height = std::max(y, 1); d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)t)) && SUCCEEDED(dev->CreateRenderTargetView((ID3D11Texture2D*)*t, nullptr, (ID3D11RenderTargetView**)r)) &&
               SUCCEEDED(dev->CreateShaderResourceView((ID3D11Texture2D*)*t, nullptr, (ID3D11ShaderResourceView**)s));
    };
    bool ok = make(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, &linTex_, &linRtv_, (void**)&linSrv_);
    for (int i = 0; ok && i < kLevels; i++) ok = make(w >> (i + 1), h >> (i + 1), DXGI_FORMAT_R11G11B10_FLOAT, &tex_[i], &rtv_[i], &srv_[i]);
    if (!ok) { Release(); return false; }
    w_ = w; h_ = h; return true;
}
bool Bloom::Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, ID3D11RenderTargetView* target, int w, int h, float share) {
    if (failed_ || !scene || !target) return false;
    if (!vs_) {
        const char* names[6] = {"vs", "lin", "down", "up", "last", "copy"};
        for (int i = 0; i < 6; i++) {
            ID3DBlob *b = nullptr, *e = nullptr;
            HRESULT hr = D3DCompile(kHlsl, strlen(kHlsl), "bloom", nullptr, nullptr, names[i], i ? "ps_4_1" : "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
            if (SUCCEEDED(hr)) hr = i ? dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_[i - 1]) : dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
            if (FAILED(hr)) { failed_ = true; char p[260]; size_t n = 0; getenv_s(&n, p, "TEMP"); if (FILE* f = fopen((std::string(p) + "/ttpf_shader_errors.txt").c_str(), "a")) { fprintf(f, "bloom %s: %s\n", names[i], e ? (const char*)e->GetBufferPointer() : "?"); fclose(f); } }
            if (b) b->Release(); if (e) e->Release();
        }
        D3D11_BUFFER_DESC d = {}; d.ByteWidth = 16; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&cb_);
        D3D11_SAMPLER_DESC s = {}; s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&s, (ID3D11SamplerState**)&smp_);
        D3D11_BLEND_DESC a = {}; auto& r = a.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_SRC_ALPHA; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; dev->CreateBlendState(&a, (ID3D11BlendState**)&blend_);
        if (!cb_ || !smp_ || !blend_) failed_ = true;
        if (failed_) return false;
    }
    if (share > 0 && !Size(dev, w, h)) share = 0;
    ID3D11Buffer* old = nullptr; ID3D11SamplerState* oldS = nullptr; ctx->PSGetConstantBuffers(0, 1, &old); ctx->PSGetSamplers(0, 1, &oldS);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&cb_); ctx->PSSetSamplers(0, 1, (ID3D11SamplerState**)&smp_);
    const float bf[4] = {}; ID3D11ShaderResourceView* none[3] = {};
    auto pass = [&](int ps, void* rtv, ID3D11ShaderResourceView* a, int sw, int sh, int tw, int th, float z, bool blend = false) {
        const float c[4] = {1.0f / std::max(sw, 1), 1.0f / std::max(sh, 1), z, 0}; ctx->UpdateSubresource((ID3D11Buffer*)cb_, 0, nullptr, c, 0, 0);
        ctx->PSSetShaderResources(0, 1, none); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&rtv, nullptr); ctx->PSSetShaderResources(0, 1, &a);
        D3D11_VIEWPORT v = {0, 0, (float)std::max(tw, 1), (float)std::max(th, 1), 0, 1}; ctx->RSSetViewports(1, &v);
        ctx->OMSetBlendState(blend ? (ID3D11BlendState*)blend_ : nullptr, bf, 0xffffffff); ctx->PSSetShader((ID3D11PixelShader*)ps_[ps], nullptr, 0); ctx->Draw(3, 0);
    };
    if (share > 0) {
        pass(0, linRtv_, scene, w, h, w, h, 0);
        for (int i = 0; i < kLevels; i++) pass(1, rtv_[i], i ? (ID3D11ShaderResourceView*)srv_[i - 1] : linSrv_, w >> i, h >> i, w >> (i + 1), h >> (i + 1), 0);
        float sum = kWeight[kLevels - 1];                   // all the levels from here down
        for (int i = kLevels - 2; i >= 0; i--) {
            const float all = sum + kWeight[i]; pass(2, rtv_[i], (ID3D11ShaderResourceView*)srv_[i + 1], w >> (i + 2), h >> (i + 2), w >> (i + 1), h >> (i + 1), sum / all, true); sum = all;
        }
        ID3D11ShaderResourceView* two[2] = {linSrv_, (ID3D11ShaderResourceView*)srv_[0]}; ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(1, 2, two);
        pass(3, target, scene, w, h, w, h, share);
    } else pass(4, target, scene, w, h, w, h, 0);
    ctx->PSSetShaderResources(0, 3, none); ctx->PSSetConstantBuffers(0, 1, &old); ctx->PSSetSamplers(0, 1, &oldS); if (old) old->Release(); if (oldS) oldS->Release();
    return true;
}
