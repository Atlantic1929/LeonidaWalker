#include "ao.h"
#include "grade.h"
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
namespace {
const char* kHlsl = GRADE_HLSL R"(
cbuffer B : register(b0) { float4 kRight, kUp, kFwd, kAmb[4], kSize, kCone; };       // size: W, H, radius in pixels, thickness; cone: share, exponent near 0, near 1, height of 5 cm at 1 m
Texture2DMS<float> depth : register(t0); Texture2DMS<float4> light : register(t1); Texture2DMS<float4> normal : register(t2);
Texture2D scene : register(t3); Texture2D direct : register(t4); Texture2D<float> ahead : register(t5); Texture2D bent : register(t6);
struct VO { float4 p : SV_Position; };
VO vs(uint id : SV_VertexID) { VO o; o.p = float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); return o; }
float far(VO i) : SV_Target { const float a = 0.4 / 39999.6; return 0.4 * 40000.0 / 39999.6 / max(depth.Load(int2(i.p.xy), 0) + a, 1e-9); }
float3 At(float2 px) {                                // x to the right, y down, z ahead
    px = clamp(px, 0.5, kSize.xy - 0.5); float z = ahead.Load(int3(px, 0));
    return float3((px / kSize.xy * 2 - 1) * float2(kRight.w, kUp.w) * z, z);
}
float ACos(float x) { return (-0.698131 * x * x - 0.872664) * x + 1.5707963; }
// the cosine to a sample's direction; one much nearer or farther than the pixel counts less (it is thin, or something else)
float Rise(float3 P, float3 V, float2 px, float low) {
    float3 d = At(px) - P; float w = d.z * kSize.w / P.z; return lerp(dot(d, V) * rsqrt(max(dot(d, d), 1e-12)), low, saturate(w * w));
}
float3 Slice(float3 P, float3 V, float3 N, float2 at, float angle, float u, float radius, inout float open) {
    float2 o; sincos(angle, o.y, o.x); float3 dir = float3(o, 0), side = dir - V * dot(dir, V), ax = cross(dir, V);
    float3 n = N - ax * dot(N, ax) / max(dot(ax, ax), 1e-6); float len = max(length(n), 1e-5), c = saturate(dot(n, V) / len);
    float g = sign(dot(side, n)) * acos(c), s = sin(g), lowA = cos(g + 1.5707963), lowB = cos(g - 1.5707963);
    float r0 = u * 0.5, r1 = u * 0.5 + 0.5; float2 a = round(o * (r0 * r0 * radius + 1.3)), b = round(o * (r1 * r1 * radius + 1.3));
    float h1 = min(ACos(max(max(Rise(P, V, at + a, lowA), Rise(P, V, at + b, lowA)), -1)) - g, 1.5707963);
    float h0 = max(-ACos(max(max(Rise(P, V, at - a, lowB), Rise(P, V, at - b, lowB)), -1)) - g, -1.5707963);
    float A = g + h0, B = g + h1, weight = lerp(len, 1, 0.15);
    open += weight * (2 * c - cos(2 * A - g) - cos(2 * B - g) + 2 * (A + B) * s);
    float t0 = (6 * (sin(h0) + sin(h1)) - sin(3 * A - g) - sin(3 * B - g) + 16 * s - 3 * (sin(A + g) + sin(B + g))) / 12;
    float t1 = (8 * c - cos(3 * A - g) - cos(3 * B - g) - 3 * (cos(A + g) + cos(B + g))) / 12;
    // from "towards the viewer = -z" to this pixel's direction
    float3 f = float3(0, 0, -1), v = cross(f, V), q = float3(o * t0, -t1); float e = dot(f, V);
    return weight * (e < -0.999 ? -q : q * e + cross(v, q) + v * dot(v, q) / (1 + e));
}
float4 cones(VO i) : SV_Target {
    float2 at = i.p.xy; float3 P = At(at); if (P.z > 20000) return float4(0, 0, 0, 1);
    float3 w = normal.Load(int2(at), 0).rgb * 2 - 1; if (dot(w, w) < 0.01) return float4(0, 0, 0, 1);
    w = normalize(w); float3 N = float3(dot(w, kRight.xyz), -dot(w, kUp.xyz), dot(w, kFwd.xyz)), V = -normalize(P);
    // the same part of the screen at any distance, at most 64 pixels; far away it may grow past that
    float r = clamp(kSize.z, 1, 64), t = tanh(min(0.02 * P.z, 10)); r += t * t * (kSize.z - r);
    // the game takes two lines a frame and lets the frames average out; here the lines of eight of its frames at once
    float n0 = frac(52.9829189 * frac(dot(at, float2(0.0671106, 0.00583715)))), n1 = frac(52.9829189 * frac(dot(at.yx + 47, float2(0.0671106, 0.00583715)))); float3 sum = 0;
    for (int k = 0; k < 8; k++) {
        float a = (k + n0) / 8 * 1.5707963, u = frac(n1 + k * 0.618034), open = 0;
        float3 b = Slice(P, V, N, at, a, u, r, open) + Slice(P, V, N, at, a + 1.5707963, u, r, open);
        sum += b * rsqrt(max(dot(b, b), 1e-12)) * max(open * 0.125, 0.01);
    }
    sum /= 8; return float4(kRight.xyz * sum.x - kUp.xyz * sum.y + kFwd.xyz * sum.z, 1);
}
struct TO { float4 c : SV_Target0; float4 d : SV_Target1; };
TO use(VO i) {
    TO o; o.c = o.d = 1; int3 at = int3(i.p.xy, 0);
    float3 A = 0; for (int s = 0; s < 4; s++) A += light.Load(at.xy, s).rgb * 0.25;
    if (max(A.r, max(A.g, A.b)) <= 0) return o;
    float3 N = normalize(normal.Load(at.xy, 0).rgb * 2 - 1), b = bent.Load(at).rgb, sum = b; if (dot(b, b) < 1e-6) return o;
    float len = length(b), all = 1; const int2 near[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    for (int k = 0; k < 4; k++) { float3 q = bent.Load(at + int3(near[k], 0)).rgb; float w = dot(N, q) > 0 ? 0.8 : 0; sum += q * w; len += length(q) * w; all += w; }
    len /= all; if (len >= 1) return o;
    float z = ahead.Load(at), e = lerp(kCone.y, kCone.z, saturate(kCone.w / z)), p = pow(max(len, 1e-3), e), open = 1 + kCone.x * (p - 1);
    float3 dir = normalize(sum) * len, n = normalize(lerp(dir / p, N, open)); float c = saturate(1 - open);
    float3 before = max(kAmb[0].rgb + kAmb[1].rgb * N.x + kAmb[2].rgb * N.y + kAmb[3].rgb * N.z, 1e-9);
    float3 after = max(kAmb[0].rgb * (1 - c * c) + (kAmb[1].rgb * n.x + kAmb[2].rgb * n.y + kAmb[3].rgb * n.z) * (1 - c * c * c), 0);
    if (kFwd.w > 0) before = 1, after = 1 - c * c;                                  // in a room
    GradeAt(i.p.y / kSize.y); float3 lost = A * (1 - clamp(after / before, 0, 2)), y = scene.Load(at).rgb, x = UnFinish(y), now = Finish(x - lost);
    o.c.rgb = y > 1 ? 1 : min(now / max(y, 1e-4), 4);
    float3 d = direct.Load(at).rgb;
    [branch] if (any(d > 1e-3)) { float3 rest = Finish(UnFinish(saturate(y - d)) - lost); o.d.rgb = d > 1e-3 ? clamp((min(now, 1) - rest) / max(d, 1e-3), 0, 4) : 1; }
    return o;
}
)";
template <class T> void Rel(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
// gi.bent_cones in visualsettings.dat
const float kFalloff = 0.03f, kRadius = 1, kThin = 0.005f, kShare = 0.97f, kLengthMin = 3, kLengthRoom = 2, kLengthOut = 3;
}

void Occlusion::Release() { for (int k = 0; k < 2; k++) { Rel<ID3D11Texture2D>(tex_[k]); Rel<ID3D11RenderTargetView>(rtv_[k]); Rel<ID3D11ShaderResourceView>(srv_[k]); } w_ = h_ = 0; }
void Occlusion::Shutdown() { Release(); Rel<ID3D11VertexShader>(vs_); for (auto& p : ps_) Rel<ID3D11PixelShader>(p); Rel<ID3D11Buffer>(cb_); Rel<ID3D11BlendState>(blend_); failed_ = false; }
bool Occlusion::Size(ID3D11Device* dev, int w, int h) {
    if (w == w_ && h == h_ && srv_[1]) return true;
    Release(); bool ok = true;
    for (int k = 0; k < 2 && ok; k++) {
        D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = k ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R32_FLOAT; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ok = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&tex_[k])) && SUCCEEDED(dev->CreateRenderTargetView((ID3D11Texture2D*)tex_[k], nullptr, (ID3D11RenderTargetView**)&rtv_[k])) &&
             SUCCEEDED(dev->CreateShaderResourceView((ID3D11Texture2D*)tex_[k], nullptr, (ID3D11ShaderResourceView**)&srv_[k]));
    }
    if (!ok) { Release(); return false; }
    w_ = w; h_ = h; return true;
}
void Occlusion::Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const View& v) {
    if (failed_ || !v.depth || !v.light || !v.normal || !v.scene || !v.target) return;
    struct CB { float right[4], up[4], fwd[4], amb[4][4], size[4], cone[4]; };
    if (!vs_) {
        const char* names[4] = {"vs", "far", "cones", "use"};
        for (int i = 0; i < 4; i++) {
            ID3DBlob *b = nullptr, *e = nullptr;
            HRESULT hr = D3DCompile(kHlsl, strlen(kHlsl), "ao", nullptr, nullptr, names[i], i ? "ps_5_0" : "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
            if (SUCCEEDED(hr)) hr = i ? dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_[i - 1]) : dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
            if (FAILED(hr)) { failed_ = true; char p[260]; size_t n = 0; getenv_s(&n, p, "TEMP"); if (FILE* f = fopen((std::string(p) + "/ttpf_shader_errors.txt").c_str(), "a")) { fprintf(f, "ao %s: %s\n", names[i], e ? (const char*)e->GetBufferPointer() : "?"); fclose(f); } }
            if (b) b->Release(); if (e) e->Release();
        }
        D3D11_BUFFER_DESC d = {}; d.ByteWidth = sizeof(CB); d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&cb_);
        D3D11_BLEND_DESC a = {}; auto& r = a.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = D3D11_BLEND_ZERO; r.DestBlend = D3D11_BLEND_SRC_COLOR; r.BlendOp = D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = D3D11_BLEND_ZERO; r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; dev->CreateBlendState(&a, (ID3D11BlendState**)&blend_);
        if (!cb_ || !blend_) failed_ = true;
        if (failed_) return;
    }
    if (!Size(dev, v.W, v.H)) return;
    CB c = {}; const float tx = sqrtf(v.right[0] * v.right[0] + v.right[1] * v.right[1] + v.right[2] * v.right[2]), ty = sqrtf(v.up[0] * v.up[0] + v.up[1] * v.up[1] + v.up[2] * v.up[2]);
    for (int a = 0; a < 3; a++) { c.right[a] = v.right[a] / tx; c.up[a] = v.up[a] / ty; c.fwd[a] = v.fwd[a]; }
    c.right[3] = tx; c.up[3] = ty; c.fwd[3] = v.room ? 1.0f : 0.0f; memcpy(c.amb, v.amb, sizeof c.amb);
    c.size[0] = (float)v.W; c.size[1] = (float)v.H; c.size[2] = v.H * kFalloff * kRadius; c.size[3] = v.H * 0.5f * kThin / ty;
    c.cone[0] = kShare; c.cone[1] = kLengthMin; c.cone[2] = v.room ? kLengthRoom : kLengthOut; c.cone[3] = 0.05f / ty * v.H;
    ctx->UpdateSubresource((ID3D11Buffer*)cb_, 0, nullptr, &c, 0, 0);
    ID3D11Buffer* old = nullptr; ctx->PSGetConstantBuffers(0, 1, &old); ID3D11ShaderResourceView *was[7] = {}, *none[7] = {}; ctx->PSGetShaderResources(0, 7, was);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&cb_);
    const float bf[4] = {}; ID3D11ShaderResourceView* in[7] = {v.depth, v.light, v.normal, v.scene, v.direct, nullptr, nullptr}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
    for (int k = 0; k < 3; k++) {
        ID3D11RenderTargetView* t[2] = {k < 2 ? (ID3D11RenderTargetView*)rtv_[k] : v.target, k < 2 ? nullptr : v.directTarget};
        ctx->PSSetShaderResources(0, 7, none); ctx->OMSetRenderTargets(t[1] ? 2 : 1, t, nullptr); if (k) in[4 + k] = (ID3D11ShaderResourceView*)srv_[k - 1]; ctx->PSSetShaderResources(0, 7, in);
        if (k == 2) ctx->OMSetBlendState((ID3D11BlendState*)blend_, bf, 0xffffffff);
        ctx->PSSetShader((ID3D11PixelShader*)ps_[k], nullptr, 0); ctx->Draw(3, 0);
    }
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(0, 7, was); for (auto* s : was) if (s) s->Release();
    ctx->PSSetConstantBuffers(0, 1, &old); if (old) old->Release();
}
