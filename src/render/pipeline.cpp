// What the world is drawn with: shaders, states, targets
#include "shot.h"
#include <d3dcompiler.h>
#include "grade.h"
#include "shaders.h"
#include "rt_shadow.h"

// compiled when first needed, then kept next to the program
bool CompileShader(const char* src, const char* entry, const char* target, ID3DBlob** out) {
    ID3DBlob* err = nullptr;
    // compiled once (seconds in all) and kept next to the program, under a hash of the source
    uint64_t h = 1469598103934665603ull;
    for (const char* s : {src, entry, target}) { for (; *s; s++) h = (h ^ (uint8_t)*s) * 1099511628211ull; h = (h ^ 1) * 1099511628211ull; }
    wchar_t dir[MAX_PATH]; GetModuleFileNameW(nullptr, dir, MAX_PATH);
    if (wchar_t* e = wcsrchr(dir, L'\\')) *e = 0;
    wcscat_s(dir, L"\\shader_cache");
    wchar_t file[MAX_PATH]; swprintf_s(file, L"%s\\%016llx.cso", dir, (unsigned long long)h);
    if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES && SUCCEEDED(D3DReadFileToBlob(file, out))) return true;
    HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
    if (SUCCEEDED(hr)) { CreateDirectoryW(dir, nullptr); D3DWriteBlobToFile(*out, file, TRUE); }
    if (FAILED(hr) && err) {                 // a shader that does not compile must not go unnoticed: %TEMP%\\ttpf_shader_errors.txt
        char p[MAX_PATH]; GetTempPathA(MAX_PATH, p); strcat_s(p, "ttpf_shader_errors.txt");
        if (FILE* f = nullptr; !fopen_s(&f, p, "a")) { fprintf(f, "%s (%s):\n%s\n", entry, target, (const char*)err->GetBufferPointer()); fclose(f); }
    }
    if (err) { OutputDebugStringA((const char*)err->GetBufferPointer()); err->Release(); }
    return SUCCEEDED(hr);
}

void WorldView::Init(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    dev_ = dev; ctx_ = ctx;
    UINT q = 0;
    if (FAILED(dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q)) || q == 0) samples_ = 1;
    CreatePipeline();
}

bool WorldView::CreatePipeline() {
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (!CompileShader(shaders::world, "vs", "vs_4_0", &vsb) || !CompileShader(shaders::world, "ps", "ps_4_1", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_);
    D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32G32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 2, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 6, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 52, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
    dev_->CreateInputLayout(il, (UINT)(sizeof il / sizeof il[0]), vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&layout_);
    vsb->Release(); psb->Release();
    {   // a version for each common kind of part: on threads, as the first start compiles them
        static const bool one = getenv("TTPF_ONE_SHADER") != nullptr;      // testing aid
        ID3DBlob* made[10] = {}; std::vector<std::thread> t;
        for (int k = 1; k <= 4 && !one; k++) for (int solid = 0; solid < 2; solid++) t.emplace_back([&, k, solid] {
            CompileShader((std::string("#define KIND ") + char('0' + k) + "\n#define SOLID " + char('0' + solid) + "\n" + shaders::world).c_str(), "ps", "ps_4_1", &made[k * 2 + solid]); });
        if (!one) t.emplace_back([&] { CompileShader((std::string("#define KIND 1\n#define SOLID 0\n") + shaders::world + shaders::foliage).c_str(), "psf", "ps_4_1", &made[0]); });
        for (auto& x : t) x.join();
        for (int k = 0; k < 10; k++) if (made[k]) {
            dev_->CreatePixelShader(made[k]->GetBufferPointer(), made[k]->GetBufferSize(), nullptr, (ID3D11PixelShader**)&kindPs_[k]);
            made[k]->Release();
        }
    }
    {   // the same with a room behind the glass
        ID3DBlob* made[4] = {}; std::vector<std::thread> t;
        for (int k = 0; k < 4; k++) t.emplace_back([&, k] { CompileShader((std::string("#define ROOM 1\n#define SOLID 0\n#define KIND ") + char(k < 3 ? '0' + k : '0') + "\n" + shaders::world).c_str(), k < 3 ? "ps" : "vs", k < 3 ? "ps_5_0" : "vs_5_0", &made[k]); });
        for (auto& x : t) x.join();
        for (int k = 0; k < 3; k++) if (made[k]) { dev_->CreatePixelShader(made[k]->GetBufferPointer(), made[k]->GetBufferSize(), nullptr, (ID3D11PixelShader**)&roomPs_[k]); made[k]->Release(); }
        if (made[3]) {
            std::vector<D3D11_INPUT_ELEMENT_DESC> rl(il, il + sizeof il / sizeof il[0]);
            rl.push_back({"TANGENT", 1, DXGI_FORMAT_R8G8B8A8_SNORM, 2, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}); rl.push_back({"COLOR", 3, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 4, D3D11_INPUT_PER_VERTEX_DATA, 0}); rl.push_back({"TEXCOORD", 9, DXGI_FORMAT_R32G32_FLOAT, 2, 8, D3D11_INPUT_PER_VERTEX_DATA, 0});
            dev_->CreateVertexShader(made[3]->GetBufferPointer(), made[3]->GetBufferSize(), nullptr, (ID3D11VertexShader**)&roomVs_); dev_->CreateInputLayout(rl.data(), (UINT)rl.size(), made[3]->GetBufferPointer(), made[3]->GetBufferSize(), (ID3D11InputLayout**)&roomLayout_); made[3]->Release();
        }
    }
    {   // plants in the wind
        ID3DBlob* b = nullptr; if (CompileShader((std::string(shaders::world) + shaders::wind).c_str(), "windvs", "vs_5_0", &b)) { dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&windVs_); b->Release(); }
    }
    {   // cloth
        ID3DBlob* b = nullptr; if (CompileShader((std::string(shaders::world) + shaders::cloth).c_str(), "clothvs", "vs_5_0", &b)) { dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&clothVs_); b->Release(); }
    }
    {   // ground raised near the camera
        const std::string t = std::string("#define KIND 3\n") + "#define SOLID 0\n" + shaders::world + shaders::raised; ID3DBlob* b = nullptr;
        if (CompileShader(t.c_str(), "raisedvs", "vs_5_0", &b)) { dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11VertexShader**)&raisedVs_); b->Release(); }
        if (CompileShader(t.c_str(), "raisedhs", "hs_5_0", &b)) { dev_->CreateHullShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11HullShader**)&raisedHs_); b->Release(); }
        if (CompileShader(t.c_str(), "raisedds", "ds_5_0", &b)) { dev_->CreateDomainShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, (ID3D11DomainShader**)&raisedDs_); b->Release(); }
    }
    if (CompileShader((std::string(shaders::world) + shaders::foliage).c_str(), "psf", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&foliagePs_);
        psb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::sky).c_str(), "skyvs", "vs_4_0", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&skyVs_);
        vsb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::sky).c_str(), "skyps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&skyPs_);
        psb->Release();
    }
    if (CompileShader("Texture2DMS<float> depth : register(t16); Texture2DMS<float4> normal : register(t17); float2 main(float4 p : SV_Position) : SV_Target {"
                      " float3 n = normal.Load(int2(p.xy), 0).xyz * 2 - 1; if (dot(n, n) < 0.01) return float2(depth.Load(int2(p.xy), 0), -1); n /= abs(n.x) + abs(n.y) + abs(n.z);"
                      " float2 e = n.z >= 0 ? n.xy : (1 - abs(n.yx)) * float2(n.x < 0 ? -1 : 1, n.y < 0 ? -1 : 1); uint2 q = uint2(saturate(e * 0.5 + 0.5) * 2047 + 0.5); return float2(depth.Load(int2(p.xy), 0), q.x + q.y * 2048); }", "main", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&rtDepthPs_);
        psb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::sky).c_str(), "mps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&meterPs_);
        psb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::cable).c_str(), "cvs", "vs_4_0", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&cableVs_);
        vsb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::cable).c_str(), "cps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&cablePs_);
        psb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::imposter).c_str(), "ivs", "vs_4_1", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&imposterVs_);
        vsb->Release();
    }
    if (CompileShader((std::string(shaders::world) + shaders::imposter).c_str(), "ips", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&imposterPs_);
        psb->Release();
    }
    if (samples_ > 1) {
        std::string ws = std::string(shaders::world) + shaders::shore + shaders::water;
        if (CompileShader((std::string(shaders::world) + shaders::shore).c_str(), "shvs", "vs_5_0", &vsb)) { dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&shoreVs_); vsb->Release(); }
        if (CompileShader(ws.c_str(), "wps", "ps_5_0", &psb)) {
            dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&waterPs_);
            psb->Release();
        }
        if (CompileShader((ws + shaders::flow).c_str(), "fps", "ps_5_0", &psb)) {
            dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&flowPs_);
            psb->Release();
        }
        if (CompileShader((ws + shaders::lens).c_str(), "gps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&lensPs_); psb->Release(); }
        if (CompileShader((ws + shaders::scum).c_str(), "sps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&scumPs_); psb->Release(); }
        if (CompileShader((ws + shaders::particle).c_str(), "pps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&partPs_); psb->Release(); }
        if (CompileShader((ws + shaders::particle).c_str(), "pvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&partVs_); psb->Release(); }
        if (CompileShader((std::string(shaders::world) + shaders::rain).c_str(), "rps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&rainPs_); psb->Release(); }
        if (CompileShader((std::string(shaders::world) + shaders::rain).c_str(), "rvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&rainVs_); psb->Release(); }
        const std::string fs = std::string(shaders::world) + shaders::far_lights;
        if (CompileShader(fs.c_str(), "farvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&farVs_); psb->Release(); }
        if (CompileShader(fs.c_str(), "farps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&farPs_); psb->Release(); }
        if (CompileShader(fs.c_str(), "winvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&winVs_); psb->Release(); }
        if (CompileShader(fs.c_str(), "winps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&winPs_); psb->Release(); }
        if (CompileShader(fs.c_str(), "farjoin", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&farJoinPs_); psb->Release(); }
        if (CompileShader((std::string(shaders::world) + shaders::roof).c_str(), "roofvs", "vs_4_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&roofVs_); psb->Release(); }
        if (CompileShader((ws + shaders::flow).c_str(), "fvs", "vs_4_0", &psb)) {
            dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&flowVs_);
            psb->Release();
        }
    }
    if (!CompileShader(shaders::line, "vs", "vs_4_0", &vsb) || !CompileShader(shaders::line, "ps", "ps_4_0", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&lineVs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&linePs_);
    D3D11_INPUT_ELEMENT_DESC ll[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev_->CreateInputLayout(ll, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&lineLayout_);
    vsb->Release(); psb->Release();
    {   // sea quad: 60 km square around the origin, moved under the camera by its instance row
        const float R = 30000.0f;
        float v[4][kVF] = {{-R, -R, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}, {R, -R, 0, 0, 0, 1, 1, 0, 0, 0, 1, 0}, {R, R, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1}, {-R, R, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1}};
        uint32_t ix[6] = {0, 1, 2, 0, 2, 3};
        D3D11_BUFFER_DESC bd = {}; D3D11_SUBRESOURCE_DATA sd = {};
        bd.ByteWidth = sizeof(v); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; sd.pSysMem = v;
        dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&waterVb_);
        bd.ByteWidth = sizeof(ix); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; sd.pSysMem = ix;
        dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&waterIb_);
        bd = {}; bd.ByteWidth = sizeof(Inst); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&waterInst_);
    }

    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&cb_);
    bd.ByteWidth = sizeof(Sky::Consts);
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&skyCb_);
    bd.ByteWidth = sizeof(LineVert) * kLineCap; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&lineVb_);

    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; rd.MultisampleEnable = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsSolid_);
    rd.FillMode = D3D11_FILL_WIREFRAME; rd.AntialiasedLineEnable = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsWire_);
    D3D11_DEPTH_STENCIL_DESC dd = {}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsState_);
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsLine_);
    { D3D11_DEPTH_STENCIL_DESC no = dd; no.DepthEnable = FALSE; dev_->CreateDepthStencilState(&no, (ID3D11DepthStencilState**)&dsOff_); }
    rd.FillMode = D3D11_FILL_SOLID; rd.AntialiasedLineEnable = FALSE;
    rd.DepthBias = 64; rd.SlopeScaledDepthBias = 2.0f; rd.DepthBiasClamp = 0;      // reversed Z: + pulls toward the camera
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsDecal_);
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendAlpha_);
    {   // lenses: what the shader adds, and how much of each colour it lets through
        D3D11_BLEND_DESC g = bl; g.IndependentBlendEnable = TRUE; g.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; g.RenderTarget[0].DestBlend = D3D11_BLEND_SRC1_COLOR; dev_->CreateBlendState(&g, (ID3D11BlendState**)&blendLens_);
    }
    {   // glass: what is behind it keeps its corners (ao.cpp), its own light has none
        D3D11_BLEND_DESC g = bl; g.IndependentBlendEnable = TRUE; g.RenderTarget[1] = g.RenderTarget[2] = g.RenderTarget[3] = bl.RenderTarget[0];
        g.RenderTarget[2].SrcBlend = D3D11_BLEND_ZERO; g.RenderTarget[3].RenderTargetWriteMask = 0; dev_->CreateBlendState(&g, (ID3D11BlendState**)&blendGlass_);
    }
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR; bl.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;       // 2 x source x picture
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendRelief_);
    bl = {}; bl.AlphaToCoverageEnable = TRUE; bl.IndependentBlendEnable = TRUE; for (int k = 1; k < 8; k++) bl.RenderTarget[k].RenderTargetWriteMask = k == 4 ? D3D11_COLOR_WRITE_ENABLE_ALL : 7;             // sign lettering: smooth edges without sorting
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendCover_);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&sd, (ID3D11SamplerState**)&sampler_);
    return true;
}

void WorldView::EnsureTarget(int w, int h) {
    if (w == tw_ && h == th_ && srv_) return;
    Release();
    D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;       // lights keep how bright they are (bloom.cpp)
    d.SampleDesc.Count = samples_; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | (samples_ > 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&msaaTex_); if (msaaTex_ && samples_ > 1) dev_->CreateShaderResourceView((ID3D11Texture2D*)msaaTex_, nullptr, (ID3D11ShaderResourceView**)&msaaSrv_);
    dev_->CreateRenderTargetView((ID3D11Texture2D*)msaaTex_, nullptr, (ID3D11RenderTargetView**)&msaaRtv_);
    rt::Targets t;
    if (allowRt && rt::Available() && samples_ > 1 && rtDepthPs_ && rt::CreateTargets(w, h, t)) {
        // ray tracing changes the picture, one sample a pixel, before the tone curve; it reads the first sample's depth and the direct sunlight
        rtTargets_ = true;
        sceneTex_ = t.color; directRes_ = t.direct; dev_->CreateRenderTargetView(t.direct, nullptr, (ID3D11RenderTargetView**)&directResRtv_);
        dev_->CreateRenderTargetView(t.depth, nullptr, (ID3D11RenderTargetView**)&rtDepthRtv_);
        dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&directMsaa_); if (directMsaa_) dev_->CreateShaderResourceView((ID3D11Texture2D*)directMsaa_, nullptr, (ID3D11ShaderResourceView**)&directMsaaSrv_);
        dev_->CreateRenderTargetView((ID3D11Texture2D*)directMsaa_, nullptr, (ID3D11RenderTargetView**)&directRtv_);
    }
    d.Format = DXGI_FORMAT_R32_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | (samples_ > 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&depthTex_);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {}; dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = samples_ > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    dev_->CreateDepthStencilView((ID3D11Texture2D*)depthTex_, &dv, (ID3D11DepthStencilView**)&dsv_);
    if (rtTargets_) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        dev_->CreateShaderResourceView((ID3D11Texture2D*)depthTex_, &sv, (ID3D11ShaderResourceView**)&rtDepthSrv_);
    }
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&resolveTex_);
    dev_->CreateShaderResourceView((ID3D11Texture2D*)resolveTex_, nullptr, &srv_);
    dev_->CreateRenderTargetView((ID3D11Texture2D*)resolveTex_, nullptr, (ID3D11RenderTargetView**)&outRtv_);
    if (waterPs_ && depthTex_ && samples_ > 1) {      // the water pass reads copies of depth and picture as they were without water
        D3D11_TEXTURE2D_DESC z = {}; z.Width = w; z.Height = h; z.MipLevels = z.ArraySize = 1; z.Format = DXGI_FORMAT_R32_TYPELESS;
        z.SampleDesc.Count = samples_; z.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        dev_->CreateTexture2D(&z, nullptr, (ID3D11Texture2D**)&depthCopy_);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        if (depthCopy_) dev_->CreateShaderResourceView((ID3D11Texture2D*)depthCopy_, &sv, (ID3D11ShaderResourceView**)&depthSrv_);
        for (int k = 0; k < 2; k++) {                 // the sky's light in the picture, normals (ao.cpp)
            z.Format = k ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R11G11B10_FLOAT; z.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev_->CreateTexture2D(&z, nullptr, (ID3D11Texture2D**)&wideTex_[k]))) break;
            dev_->CreateRenderTargetView((ID3D11Texture2D*)wideTex_[k], nullptr, (ID3D11RenderTargetView**)&wideRtv_[k]); dev_->CreateShaderResourceView((ID3D11Texture2D*)wideTex_[k], nullptr, (ID3D11ShaderResourceView**)&wideSrv_[k]);
        }
    }
    if (samples_ > 1) {                               // what surfaces mirror, for the decals on them
        D3D11_TEXTURE2D_DESC z = {}; z.Width = w; z.Height = h; z.MipLevels = z.ArraySize = 1; z.Format = DXGI_FORMAT_R8G8B8A8_UNORM; z.SampleDesc.Count = samples_; z.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(dev_->CreateTexture2D(&z, nullptr, (ID3D11Texture2D**)&glossTex_))) {
            dev_->CreateRenderTargetView((ID3D11Texture2D*)glossTex_, nullptr, (ID3D11RenderTargetView**)&glossRtv_); dev_->CreateShaderResourceView((ID3D11Texture2D*)glossTex_, nullptr, (ID3D11ShaderResourceView**)&glossSrv_);
        }
    }
    D3D11_TEXTURE2D_DESC c = {}; c.Width = w; c.Height = h; c.MipLevels = c.ArraySize = 1; c.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    c.SampleDesc.Count = 1; c.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (!sceneTex_) dev_->CreateTexture2D(&c, nullptr, (ID3D11Texture2D**)&sceneTex_);
    if (sceneTex_) dev_->CreateRenderTargetView((ID3D11Texture2D*)sceneTex_, nullptr, (ID3D11RenderTargetView**)&sceneRtv_);
    if (sceneTex_) dev_->CreateShaderResourceView((ID3D11Texture2D*)sceneTex_, nullptr, (ID3D11ShaderResourceView**)&sceneSrv_);
    tw_ = w; th_ = h;
}

void WorldView::Release() {
    REL(ID3D11Texture2D, glossTex_); REL(ID3D11RenderTargetView, glossRtv_); REL(ID3D11ShaderResourceView, glossSrv_);
    REL(ID3D11Texture2D, depthCopy_); REL(ID3D11ShaderResourceView, depthSrv_);
    REL(ID3D11ShaderResourceView, sceneSrv_); REL(ID3D11RenderTargetView, sceneRtv_); REL(ID3D11RenderTargetView, directResRtv_); REL(ID3D11ShaderResourceView, msaaSrv_); REL(ID3D11ShaderResourceView, directMsaaSrv_);
    REL(ID3D11Texture2D, msaaTex_); REL(ID3D11RenderTargetView, msaaRtv_); REL(ID3D11DepthStencilView, dsv_);
    REL(ID3D11Texture2D, directMsaa_); REL(ID3D11RenderTargetView, directRtv_);
    bloom.Release(); ao.Release(); REL(ID3D11RenderTargetView, outRtv_);
    for (int k = 0; k < 2; k++) { REL(ID3D11Texture2D, wideTex_[k]); REL(ID3D11RenderTargetView, wideRtv_[k]); REL(ID3D11ShaderResourceView, wideSrv_[k]); }
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    REL(ID3D11RenderTargetView, rtDepthRtv_); REL(ID3D11ShaderResourceView, rtDepthSrv_);
    if (rtTargets_) { sceneTex_ = directRes_ = nullptr; rt::ReleaseTargets(); rtTargets_ = false; }   // owned by rt_shadow
    REL(ID3D11Texture2D, depthTex_); REL(ID3D11Texture2D, resolveTex_); REL(ID3D11Texture2D, sceneTex_);
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    tw_ = th_ = 0;
}

void WorldView::Shutdown() {
    Clear(); Release(); clouds.Release(true); rain.Clear(); wind.Release(); ocean.Release(); shore.Release(); REL(ID3D11VertexShader, shoreVs_); REL(ID3D11VertexShader, windVs_); REL(ID3D11VertexShader, clothVs_);
    for (int k = 0; k < 2; k++) { REL(ID3D11DepthStencilView, roofDsv_[k]); REL(ID3D11ShaderResourceView, roofSrv_[k]); REL(ID3D11Texture2D, roofTex_[k]); }
    REL(ID3D11Texture2D, roofRead_); REL(ID3D11VertexShader, roofVs_); REL(ID3D11Buffer, roofCb_); REL(ID3D11Buffer, roofInst_); roofInstCap_ = 0; REL(ID3D11VertexShader, farVs_); REL(ID3D11PixelShader, farPs_); REL(ID3D11PixelShader, farJoinPs_); REL(ID3D11ShaderResourceView, farSrv_); REL(ID3D11Buffer, farBuf_); REL(ID3D11Buffer, farCb_); REL(ID3D11ShaderResourceView, farTexSrv_); REL(ID3D11RenderTargetView, farRtv_); REL(ID3D11Texture2D, farTex_); REL(ID3D11BlendState, farAdd_); farCount_ = 0;
    for (void*& p : roomPs_) REL(ID3D11PixelShader, p); REL(ID3D11VertexShader, roomVs_); REL(ID3D11InputLayout, roomLayout_);
    for (int k = 0; k < 5; k++) { REL(ID3D11ShaderResourceView, winSrv_[k]); REL(ID3D11Buffer, winBuf_[k]); } REL(ID3D11VertexShader, winVs_); REL(ID3D11PixelShader, winPs_); REL(ID3D11Buffer, winCb_); winGroups_.clear(); winTypes_.clear(); winStates_.clear(); winNow_.clear(); farW_ = farH_ = 0; REL(ID3D11VertexShader, rainVs_); REL(ID3D11PixelShader, rainPs_); REL(ID3D11ShaderResourceView, rainSrv_); REL(ID3D11Buffer, rainBuf_); rainCap_ = 0; REL(ID3D11Buffer, rainCb_);
    bloom.Shutdown(); ao.Shutdown(); lamps.Release(); REL(ID3D11PixelShader, meterPs_); REL(ID3D11PixelShader, rtDepthPs_);
    REL(ID3D11VertexShader, raisedVs_); REL(ID3D11HullShader, raisedHs_); REL(ID3D11DomainShader, raisedDs_); REL(ID3D11Buffer, raisedCb_);
    REL(ID3D11PixelShader, imposterPs_); REL(ID3D11VertexShader, imposterVs_);
    REL(ID3D11PixelShader, waterPs_); REL(ID3D11PixelShader, flowPs_); REL(ID3D11PixelShader, lensPs_); REL(ID3D11BlendState, blendLens_); REL(ID3D11PixelShader, scumPs_); REL(ID3D11PixelShader, partPs_); REL(ID3D11VertexShader, partVs_); REL(ID3D11Buffer, partCb_); REL(ID3D11ShaderResourceView, partSrv_); REL(ID3D11Buffer, partBuf_); partCap_ = 0; REL(ID3D11VertexShader, flowVs_); REL(ID3D11PixelShader, cablePs_); REL(ID3D11VertexShader, cableVs_); REL(ID3D11VertexShader, skyVs_); REL(ID3D11PixelShader, skyPs_); REL(ID3D11Buffer, skyCb_); REL(ID3D11Buffer, gradeCb_); REL(ID3D11ShaderResourceView, skySrv_); REL(ID3D11Texture2D, skyTex_); for (auto& n : noise_) REL(ID3D11ShaderResourceView, n); REL(ID3D11PixelShader, foliagePs_); for (auto& k : kindPs_) REL(ID3D11PixelShader, k); for (auto& w : waterMap_) REL(ID3D11ShaderResourceView, w);
    REL(ID3D11VertexShader, vs_); REL(ID3D11PixelShader, ps_); REL(ID3D11InputLayout, layout_); REL(ID3D11Buffer, cb_); REL(ID3D11Buffer, instVb_);
    REL(ID3D11Buffer, waterVb_); REL(ID3D11Buffer, waterIb_); REL(ID3D11Buffer, waterInst_);
    REL(ID3D11VertexShader, lineVs_); REL(ID3D11PixelShader, linePs_); REL(ID3D11InputLayout, lineLayout_); REL(ID3D11Buffer, lineVb_);
    REL(ID3D11SamplerState, sampler_); REL(ID3D11RasterizerState, rsSolid_); REL(ID3D11RasterizerState, rsWire_);
    REL(ID3D11DepthStencilState, dsState_); REL(ID3D11DepthStencilState, dsLine_); REL(ID3D11DepthStencilState, dsOff_);
    REL(ID3D11BlendState, blendAlpha_); REL(ID3D11BlendState, blendGlass_); REL(ID3D11BlendState, blendCover_); REL(ID3D11BlendState, blendRelief_); REL(ID3D11RasterizerState, rsDecal_);
    for (auto& c : cbs_) REL(ID3D11Buffer, c.buf);
    cbs_.clear(); cbAt_.clear();
    for (auto& t : detailCbs_) REL(ID3D11Buffer, t.second);
    detailCbs_.clear(); REL(ID3D11Buffer, noDetailCb_); REL(ID3D11ShaderResourceView, detailNoise_);
    for (auto& t : terrainCbs_) REL(ID3D11Buffer, t.second);
    terrainCbs_.clear();
    for (auto& t : vehicleCbs_) REL(ID3D11Buffer, t.second);
    vehicleCbs_.clear(); REL(ID3D11ShaderResourceView, neutral_);
}
