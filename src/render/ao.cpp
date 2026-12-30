#include "shaders.h"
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
            HRESULT hr = D3DCompile(shaders::ao, strlen(shaders::ao), "ao", nullptr, nullptr, names[i], i ? "ps_5_0" : "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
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
    const float bf[4] = {}; ID3D11ShaderResourceView* in[7] = {v.depth, v.light, v.normal, v.scene, nullptr, nullptr, nullptr}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
    for (int k = 0; k < 3; k++) {
        ID3D11RenderTargetView* t = k < 2 ? (ID3D11RenderTargetView*)rtv_[k] : v.target;
        ctx->PSSetShaderResources(0, 7, none); ctx->OMSetRenderTargets(1, &t, nullptr); if (k) in[4 + k] = (ID3D11ShaderResourceView*)srv_[k - 1]; ctx->PSSetShaderResources(0, 7, in);
        if (k == 2) ctx->OMSetBlendState((ID3D11BlendState*)blend_, bf, 0xffffffff);
        ctx->PSSetShader((ID3D11PixelShader*)ps_[k], nullptr, 0); ctx->Draw(3, 0);
    }
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(0, 7, was); for (auto* s : was) if (s) s->Release();
    ctx->PSSetConstantBuffers(0, 1, &old); if (old) old->Release();
}
