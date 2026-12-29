#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <algorithm>

#include "imgui.h"
#include "mesh_view.h"

template <class T> static void SafeRelease(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
#define REL(T, p) SafeRelease<T>(*(void**)&(p))

namespace {
struct M4 { float m[4][4]; };
M4 Mul(const M4& a, const M4& b) {
    M4 r{};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        float s = 0; for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j]; r.m[i][j] = s;
    }
    return r;
}
void Cross(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
void Norm(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
M4 LookAtRH(const float* eye, const float* at, const float* up, float* xo = nullptr, float* yo = nullptr) {
    float z[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]}; Norm(z);
    float x[3]; Cross(up, z, x); Norm(x);
    float y[3]; Cross(z, x, y);
    if (xo) memcpy(xo, x, 12); if (yo) memcpy(yo, y, 12);
    M4 r = {{{x[0], y[0], z[0], 0}, {x[1], y[1], z[1], 0}, {x[2], y[2], z[2], 0}, {-Dot(x, eye), -Dot(y, eye), -Dot(z, eye), 1}}};
    return r;
}
M4 PerspectiveRH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / tanf(fovY / 2), xs = ys / aspect;
    M4 r = {{{xs, 0, 0, 0}, {0, ys, 0, 0}, {0, 0, zf / (zn - zf), -1}, {0, 0, zn * zf / (zn - zf), 0}}};
    return r;
}
const float kFov = 0.8f;

struct CB {
    M4 viewProj;
    float color[4];
    float lightDir[4];
    float params[4];   // x: mode (0 gray, 1 part color, 2 normals, 3 UV checker, 4 textured), y: wire pass, z: highlight, w: texture bound
};
struct LineVert { float p[3]; uint32_t c; };

const char* kMeshHlsl = R"(
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 color; float4 lightDir; float4 params; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD; };
struct VO { float4 p : SV_POSITION; float3 n : NORMAL; float2 uv : TEXCOORD; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.n = i.n; o.uv = i.uv; return o; }
float4 ps(VO i, bool front : SV_IsFrontFace) : SV_TARGET {
    if (params.y > 0.5) return float4(0.05, 0.06, 0.07, 1) * (1 - params.z) + float4(1, 0.75, 0.2, 1) * params.z;
    float3 n = normalize(i.n);
    float3 base = color.rgb;
    int mode = (int)params.x;
    if (mode == 2) return float4(n * 0.5 + 0.5, 1);
    if (mode == 4 && params.w > 0.5) {
        float4 t = tex.Sample(smp, i.uv);
        if (color.a > 0.5) clip(t.a - 0.3);
        base = t.rgb;
    }
    if (mode == 3) {
        float2 c = floor(frac(i.uv) * 8);
        float k = fmod(c.x + c.y, 2);
        base = lerp(float3(0.25, 0.27, 0.3), float3(0.85, 0.87, 0.9), k);
        base *= float3(0.6 + 0.4 * frac(i.uv.x), 0.6 + 0.4 * frac(i.uv.y), 1);
    }
    float d = abs(dot(n, lightDir.xyz));
    float hemi = lerp(0.16, 0.30, n.z * 0.5 + 0.5);
    float3 c = base * (hemi + 0.75 * d) + pow(d, 24) * 0.12;
    c = lerp(c, float3(1, 0.7, 0.2), params.z * 0.45);
    return float4(c, 1);
}
)";
const char* kLineHlsl = R"(
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 color; float4 lightDir; float4 params; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 p : SV_POSITION; float4 c : COLOR; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.c = i.c; return o; }
float4 ps(VO i) : SV_TARGET { return i.c; }
)";

bool Compile(const char* src, const char* entry, const char* target, ID3DBlob** out) {
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
    if (err) { OutputDebugStringA((const char*)err->GetBufferPointer()); err->Release(); }
    return SUCCEEDED(hr);
}
const int kLineCap = 16384;
} // namespace

void MeshView::Init(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    dev_ = dev; ctx_ = ctx;
    UINT q = 0;
    if (FAILED(dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q)) || q == 0) samples_ = 1;
    CreatePipeline();
}

bool MeshView::CreatePipeline() {
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (!Compile(kMeshHlsl, "vs", "vs_4_0", &vsb) || !Compile(kMeshHlsl, "ps", "ps_4_0", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_);
    D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev_->CreateInputLayout(il, 3, vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&layout_);
    vsb->Release(); psb->Release();

    if (!Compile(kLineHlsl, "vs", "vs_4_0", &vsb) || !Compile(kLineHlsl, "ps", "ps_4_0", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&lineVs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&linePs_);
    D3D11_INPUT_ELEMENT_DESC ll[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev_->CreateInputLayout(ll, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&lineLayout_);
    vsb->Release(); psb->Release();

    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&cb_);
    bd.ByteWidth = sizeof(LineVert) * kLineCap; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&gridVb_);

    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; rd.MultisampleEnable = TRUE; rd.AntialiasedLineEnable = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsSolid_);
    rd.CullMode = D3D11_CULL_BACK; rd.FrontCounterClockwise = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsSolidCull_);
    rd.CullMode = D3D11_CULL_NONE; rd.FillMode = D3D11_FILL_WIREFRAME; rd.DepthBias = -60; rd.SlopeScaledDepthBias = -1.0f; rd.DepthBiasClamp = 0;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsWire_);
    D3D11_DEPTH_STENCIL_DESC dd = {}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsState_);
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsLine_);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&sd, (ID3D11SamplerState**)&sampler_);
    return true;
}

void MeshView::Release() {
    REL(ID3D11Texture2D, msaaTex_); REL(ID3D11RenderTargetView, msaaRtv_); REL(ID3D11Texture2D, depthTex_);
    REL(ID3D11DepthStencilView, dsv_); REL(ID3D11Texture2D, resolveTex_);
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    tw_ = th_ = 0;
}

void MeshView::Shutdown() {
    Clear(); Release();
    REL(ID3D11VertexShader, vs_); REL(ID3D11PixelShader, ps_); REL(ID3D11InputLayout, layout_); REL(ID3D11Buffer, cb_);
    REL(ID3D11VertexShader, lineVs_); REL(ID3D11PixelShader, linePs_); REL(ID3D11InputLayout, lineLayout_); REL(ID3D11Buffer, gridVb_);
    REL(ID3D11RasterizerState, rsSolid_); REL(ID3D11RasterizerState, rsSolidCull_); REL(ID3D11RasterizerState, rsWire_);
    REL(ID3D11DepthStencilState, dsState_); REL(ID3D11DepthStencilState, dsLine_); REL(ID3D11SamplerState, sampler_);
}

void MeshView::Clear() {
    for (auto& p : parts_) { REL(ID3D11Buffer, p.vb); REL(ID3D11Buffer, p.ib); }
    parts_.clear(); highlight = -1;
}

static void PartColor(int i, float* c) {
    // altın oran ile dağılan, yumuşak tonlar
    float h = fmodf(0.12f + i * 0.618034f, 1.0f), s = 0.42f, v = 0.86f;
    float r = fabsf(h * 6 - 3) - 1, g = 2 - fabsf(h * 6 - 2), b = 2 - fabsf(h * 6 - 4);
    r = std::clamp(r, 0.f, 1.f); g = std::clamp(g, 0.f, 1.f); b = std::clamp(b, 0.f, 1.f);
    c[0] = v * (1 - s + s * r); c[1] = v * (1 - s + s * g); c[2] = v * (1 - s + s * b);
}

void MeshView::SetParts(std::vector<MeshPart>&& parts) {
    Clear();
    parts_ = std::move(parts);
    for (int i = 0; i < 3; i++) { sceneMin_[i] = FLT_MAX; sceneMax_[i] = -FLT_MAX; }
    int k = 0;
    for (auto& p : parts_) {
        PartColor(k++, p.color);
        size_t n = p.pos.size() / 3;
        for (int a = 0; a < 3; a++) { p.bmin[a] = FLT_MAX; p.bmax[a] = -FLT_MAX; }
        std::vector<float> inter(n * 8, 0.0f);
        for (size_t v = 0; v < n; v++) {
            for (int a = 0; a < 3; a++) {
                float x = p.pos[v * 3 + a];
                if (!std::isfinite(x)) x = 0;
                inter[v * 8 + a] = x;
                p.bmin[a] = std::min(p.bmin[a], x); p.bmax[a] = std::max(p.bmax[a], x);
                inter[v * 8 + 3 + a] = v * 3 + a < p.nrm.size() ? p.nrm[v * 3 + a] : 0;
            }
            if (p.hasUV) { inter[v * 8 + 6] = p.uv[v * 2]; inter[v * 8 + 7] = p.uv[v * 2 + 1]; }
        }
        if (n) for (int a = 0; a < 3; a++) { sceneMin_[a] = std::min(sceneMin_[a], p.bmin[a]); sceneMax_[a] = std::max(sceneMax_[a], p.bmax[a]); }
        if (!n) continue;
        D3D11_BUFFER_DESC bd = {}; bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.ByteWidth = (UINT)(inter.size() * 4);
        D3D11_SUBRESOURCE_DATA sd = {inter.data()};
        dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&p.vb);
        if (!p.idx.empty()) {
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER; bd.ByteWidth = (UINT)(p.idx.size() * 4); sd.pSysMem = p.idx.data();
            dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&p.ib);
        }
    }
    if (sceneMin_[0] > sceneMax_[0]) for (int a = 0; a < 3; a++) { sceneMin_[a] = -1; sceneMax_[a] = 1; }
    Fit();
}

void MeshView::Fit() {
    for (int a = 0; a < 3; a++) target_[a] = (sceneMin_[a] + sceneMax_[a]) / 2;
    float dx = sceneMax_[0] - sceneMin_[0], dy = sceneMax_[1] - sceneMin_[1], dz = sceneMax_[2] - sceneMin_[2];
    radius_ = std::max(0.01f, 0.5f * sqrtf(dx * dx + dy * dy + dz * dz));
    dist_ = radius_ / sinf(kFov / 2) * 1.05f;
}

size_t MeshView::totalVerts() const { size_t n = 0; for (auto& p : parts_) if (p.visible) n += p.pos.size() / 3; return n; }
size_t MeshView::totalTris() const { size_t n = 0; for (auto& p : parts_) if (p.visible) n += p.idx.size() / 3; return n; }

void MeshView::EnsureTarget(int w, int h) {
    if (w == tw_ && h == th_ && srv_) return;
    Release();
    D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = samples_; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&msaaTex_);
    dev_->CreateRenderTargetView((ID3D11Texture2D*)msaaTex_, nullptr, (ID3D11RenderTargetView**)&msaaRtv_);
    d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&depthTex_);
    dev_->CreateDepthStencilView((ID3D11Texture2D*)depthTex_, nullptr, (ID3D11DepthStencilView**)&dsv_);
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&resolveTex_);
    dev_->CreateShaderResourceView((ID3D11Texture2D*)resolveTex_, nullptr, &srv_);
    tw_ = w; th_ = h;
}

static void AddBox(std::vector<LineVert>& v, const float* mn, const float* mx, uint32_t c) {
    float p[8][3];
    for (int i = 0; i < 8; i++) { p[i][0] = (i & 1) ? mx[0] : mn[0]; p[i][1] = (i & 2) ? mx[1] : mn[1]; p[i][2] = (i & 4) ? mx[2] : mn[2]; }
    const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& k : e) for (int j = 0; j < 2; j++) { LineVert lv; memcpy(lv.p, p[k[j]], 12); lv.c = c; v.push_back(lv); }
}

void MeshView::Render(int w, int h) {
    auto* ctx = ctx_;
    // eski durumu sakla (ImGui arka ucu kendi durumunu her karede kurar, yine de hedefleri geri koyarız)
    ID3D11RenderTargetView* oldRtv = nullptr; ID3D11DepthStencilView* oldDsv = nullptr;
    ctx->OMGetRenderTargets(1, &oldRtv, &oldDsv);
    UINT nvp = 1; D3D11_VIEWPORT oldVp; ctx->RSGetViewports(&nvp, &oldVp);

    float clear[4] = {bg[0], bg[1], bg[2], 1};
    ctx->ClearRenderTargetView((ID3D11RenderTargetView*)msaaRtv_, clear);
    ctx->ClearDepthStencilView((ID3D11DepthStencilView*)dsv_, D3D11_CLEAR_DEPTH, 1, 0);
    ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&msaaRtv_, (ID3D11DepthStencilView*)dsv_);
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    ctx->RSSetViewports(1, &vp);
    float blend[4] = {0, 0, 0, 0};
    ctx->OMSetBlendState(nullptr, blend, 0xffffffff);

    float eye[3] = {target_[0] + dist_ * cosf(pitch_) * cosf(yaw_), target_[1] + dist_ * cosf(pitch_) * sinf(yaw_), target_[2] + dist_ * sinf(pitch_)};
    float up[3] = {0, 0, 1};
    M4 view = LookAtRH(eye, target_, up);
    float zn = std::max(0.001f, dist_ - radius_ * 4) * 0.25f, zf = dist_ + radius_ * 12;
    zn = std::max(zn, zf / 100000.0f);
    M4 vpm = Mul(view, PerspectiveRH(kFov, (float)w / h, zn, zf));
    float L[3] = {eye[0] - target_[0], eye[1] - target_[1], eye[2] - target_[2] + radius_ * 0.6f}; Norm(L);

    auto setCB = [&](const float* col, float mode, float wirePass, float hl, float texBound = 0) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map((ID3D11Buffer*)cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        CB* c = (CB*)m.pData; c->viewProj = vpm;
        c->color[0] = col[0]; c->color[1] = col[1]; c->color[2] = col[2]; c->color[3] = alphaTest ? 1.0f : 0.0f;
        c->lightDir[0] = L[0]; c->lightDir[1] = L[1]; c->lightDir[2] = L[2]; c->lightDir[3] = 0;
        c->params[0] = mode; c->params[1] = wirePass; c->params[2] = hl; c->params[3] = texBound;
        ctx->Unmap((ID3D11Buffer*)cb_, 0);
    };
    ctx->VSSetConstantBuffers(0, 1, (ID3D11Buffer**)&cb_);
    ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&cb_);

    // çizgiler: zemin ızgarası + kutular
    std::vector<LineVert> lines;
    if (grid) {
        float span = std::max(sceneMax_[0] - sceneMin_[0], sceneMax_[1] - sceneMin_[1]) * 0.75f + radius_ * 0.5f;
        float step = powf(10.0f, floorf(log10f(std::max(span / 10.0f, 1e-3f))));
        int n = std::min(60, (int)ceilf(span / step));
        float cx = roundf(target_[0] / step) * step, cy = roundf(target_[1] / step) * step, z = sceneMin_[2];
        for (int i = -n; i <= n; i++) {
            uint32_t c = i == 0 ? 0xA0705040u : (i % 10 == 0 ? 0x60605850u : 0x38383430u);
            LineVert a{{cx + i * step, cy - n * step, z}, c}, b{{cx + i * step, cy + n * step, z}, c};
            LineVert d{{cx - n * step, cy + i * step, z}, i == 0 ? 0xA0507050u : c}, e{{cx + n * step, cy + i * step, z}, i == 0 ? 0xA0507050u : c};
            lines.push_back(a); lines.push_back(b); lines.push_back(d); lines.push_back(e);
        }
    }
    if (showBounds) AddBox(lines, sceneMin_, sceneMax_, 0xC0FFC040u);
    if (highlight >= 0 && highlight < (int)parts_.size()) AddBox(lines, parts_[highlight].bmin, parts_[highlight].bmax, 0xFF30B0FFu);
    if ((int)lines.size() > kLineCap) lines.resize(kLineCap);

    // modeller
    ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
    ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0); ctx->HSSetShader(nullptr, nullptr, 0); ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
    static const float gray[3] = {0.72f, 0.73f, 0.75f};
    ctx->PSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_);
    const int modeOf[SHADE_COUNT] = {4, 0, 1, 2, 3};
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && !wire) break;
        ctx->RSSetState((ID3D11RasterizerState*)(pass ? rsWire_ : (backfaceCull ? rsSolidCull_ : rsSolid_)));
        for (int i = 0; i < (int)parts_.size(); i++) {
            auto& p = parts_[i];
            if (!p.visible || !p.vb) continue;
            float hl = i == highlight ? 1.0f : 0.0f;
            bool textured = shade == SHADE_TEXTURED && p.tex && p.hasUV;
            ID3D11ShaderResourceView* srv = textured ? p.tex : nullptr;
            ctx->PSSetShaderResources(0, 1, &srv);
            setCB(shade == SHADE_PARTS ? p.color : gray, (float)modeOf[shade], (float)pass, hl, textured ? 1.0f : 0.0f);
            UINT stride = 32, off = 0;
            ctx->IASetVertexBuffers(0, 1, (ID3D11Buffer**)&p.vb, &stride, &off);
            if (p.ib) {
                ctx->IASetIndexBuffer((ID3D11Buffer*)p.ib, DXGI_FORMAT_R32_UINT, 0);
                ctx->DrawIndexed((UINT)p.idx.size(), 0, 0);
            } else {                         // üçgensiz köşe kümeleri: nokta olarak
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
                ctx->Draw((UINT)(p.pos.size() / 3), 0);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            }
        }
    }
    if (!lines.empty()) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)gridVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, lines.data(), lines.size() * sizeof(LineVert));
            ctx->Unmap((ID3D11Buffer*)gridVb_, 0);
            setCB(gray, 0, 0, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
            ctx->IASetInputLayout((ID3D11InputLayout*)lineLayout_);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            ctx->VSSetShader((ID3D11VertexShader*)lineVs_, nullptr, 0);
            ctx->PSSetShader((ID3D11PixelShader*)linePs_, nullptr, 0);
            UINT stride = sizeof(LineVert), off = 0;
            ctx->IASetVertexBuffers(0, 1, (ID3D11Buffer**)&gridVb_, &stride, &off);
            ctx->Draw((UINT)lines.size(), 0);
        }
    }
    ID3D11ShaderResourceView* none = nullptr;
    ctx->PSSetShaderResources(0, 1, &none);
    if (samples_ > 1) ctx->ResolveSubresource((ID3D11Texture2D*)resolveTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    else ctx->CopyResource((ID3D11Texture2D*)resolveTex_, (ID3D11Texture2D*)msaaTex_);

    ctx->OMSetRenderTargets(1, &oldRtv, oldDsv);
    if (nvp) ctx->RSSetViewports(1, &oldVp);
    if (oldRtv) oldRtv->Release(); if (oldDsv) oldDsv->Release();
}

void MeshView::Draw(float w, float h) {
    int W = std::max(16, (int)w), H = std::max(16, (int)h);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##mesh3d", ImVec2((float)W, (float)H), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();
    if (active) {
        ImVec2 d = io.MouseDelta;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !io.KeyShift) {
            yaw_ -= d.x * 0.008f; pitch_ = std::clamp(pitch_ + d.y * 0.008f, -1.55f, 1.55f);
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle) || (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyShift)) {
            float eye[3] = {target_[0] + cosf(pitch_) * cosf(yaw_), target_[1] + cosf(pitch_) * sinf(yaw_), target_[2] + sinf(pitch_)};
            float up[3] = {0, 0, 1}, x[3], y[3];
            LookAtRH(eye, target_, up, x, y);
            float s = dist_ * 2 * tanf(kFov / 2) / H;
            for (int a = 0; a < 3; a++) target_[a] += (-x[a] * d.x + y[a] * d.y) * s;
        }
    }
    if (hovered && io.MouseWheel != 0) dist_ = std::clamp(dist_ * powf(0.87f, io.MouseWheel), radius_ * 0.02f, radius_ * 200);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) Fit();
    if (hovered && ImGui::IsKeyPressed(ImGuiKey_F)) Fit();

    EnsureTarget(W, H);
    if (srv_) {
        Render(W, H);
        ImGui::GetWindowDrawList()->AddImage(ImTextureRef((ImTextureID)(intptr_t)srv_), p0, ImVec2(p0.x + W, p0.y + H));
    }
}

bool MeshView::SaveObj(const std::wstring& path, const std::vector<uint64_t>& exportedTextures) const {
    std::filesystem::path obj(path), mtl=obj; mtl.replace_extension(L".mtl");
    FILE* m=_wfopen(mtl.c_str(),L"wb"); if(!m) return false;
    size_t material=0;
    for(const auto& p:parts_) {
        if(!p.visible) continue;
        bool textured=p.hasUV && p.diffuse && std::find(exportedTextures.begin(),exportedTextures.end(),p.diffuse)!=exportedTextures.end();
        fprintf(m,"newmtl material_%zu\nKd %.6f %.6f %.6f\nKa 0 0 0\nKs 0 0 0\nd 1\n",
            material++,textured?1.f:p.color[0],textured?1.f:p.color[1],textured?1.f:p.color[2]);
        if(textured) fprintf(m,"map_Kd %s\n",ObjTextureName(p.diffuse,p.exportTint).c_str());
        fprintf(m,"\n");
    }
    bool materialOk=!ferror(m); if(fclose(m)!=0) materialOk=false;
    if(!materialOk) return false;
    FILE* f=_wfopen(path.c_str(),L"wb"); if(!f) return false;
    fprintf(f,"# LeonidaWalker - Z up\nmtllib %s\n",mtl.filename().u8string().c_str());
    material=0;
    size_t base = 1;
    for (auto& p : parts_) {
        if (!p.visible) continue;
        std::string name = p.name; for (auto& c : name) if (c == ' ') c = '_';
        fprintf(f, "o %s\nusemtl material_%zu\n", name.c_str(),material++);
        size_t n = p.pos.size() / 3;
        for (size_t v = 0; v < n; v++) fprintf(f, "v %.6f %.6f %.6f\n", p.pos[v * 3], p.pos[v * 3 + 1], p.pos[v * 3 + 2]);
        for (size_t v = 0; v < n; v++) fprintf(f, "vn %.4f %.4f %.4f\n", p.nrm[v * 3], p.nrm[v * 3 + 1], p.nrm[v * 3 + 2]);
        if (p.hasUV) for (size_t v = 0; v < n; v++) fprintf(f, "vt %.6f %.6f\n", p.uv[v * 2], 1 - p.uv[v * 2 + 1]);
        for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
            size_t a = p.idx[t] + base, b = p.idx[t + 1] + base, c = p.idx[t + 2] + base;
            if (p.hasUV) fprintf(f, "f %zu/%zu/%zu %zu/%zu/%zu %zu/%zu/%zu\n", a, a, a, b, b, b, c, c, c);
            else fprintf(f, "f %zu//%zu %zu//%zu %zu//%zu\n", a, a, b, b, c, c);
        }
        base += n;
    }
    bool ok=!ferror(f); if(fclose(f)!=0) ok=false;
    return ok;
}
