#include "device.h"

#include <wincodec.h>
#include <filesystem>
#include <vector>

#include "d3d12_layer.h"
#include "perf.h"
#include "rt_shadow.h"
#include "ttpf.h"
#include "world_view.h"

// ============================================================ D3D
// The program draws with Direct3D 12 through a layer of its own (d3d12_layer.h); --dx11, or a card without it: the system's
// Direct3D 11 and no ray traced shadows. (Microsoft's D3D11On12 cost some 11 ms a frame.)
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_resizeW = 0, g_resizeH = 0;
bool g_occluded = false;
HWND g_hwnd = nullptr;
std::string g_gpuName, g_apiName;
// on laptops with two GPUs, ask for the fast one
extern "C" { __declspec(dllexport) DWORD NvOptimusEnablement = 1; __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1; }
Made g_made;
void CreateRT() {
    ID3D11Texture2D* bb; g_swap->GetBuffer(0, IID_PPV_ARGS(&bb)); g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release();
}
void CleanupRT() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }
bool CreateDevice(HWND h, bool allow12) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferDesc.RefreshRate = {60, 1};
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = h; sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl; const D3D_FEATURE_LEVEL fls[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    IDXGIFactory6* fac = nullptr; IDXGIAdapter1* fast = nullptr;          // of a laptop's two cards the fast one
    if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fac)))) { fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&fast)); fac->Release(); }
    HRESULT r = E_FAIL; static const bool software = getenv("TTPF_WARP") != nullptr;      // testing aid: as on a computer without a graphics card
    if (fast && software) { fast->Release(); fast = nullptr; }
    std::string why; g_apiName = "Direct3D 11";
    if (allow12 && (fast || software) && dx12::Create(h, fast, &g_dev, &g_ctx, &g_swap, why)) { g_apiName = "Direct3D 12"; if (fast) fast->Release(); fast = nullptr; r = S_OK; }
    if (fast) { r = D3D11CreateDeviceAndSwapChain(fast, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx); fast->Release(); }
    if (r != S_OK && !software) r = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (r == DXGI_ERROR_UNSUPPORTED || (software && r != S_OK)) r = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (r != S_OK) return false;
    IDXGIDevice* dd = nullptr; IDXGIAdapter* ad = nullptr;
    if (SUCCEEDED(g_dev->QueryInterface(IID_PPV_ARGS(&dd))) && SUCCEEDED(dd->GetAdapter(&ad))) {
        DXGI_ADAPTER_DESC desc; ad->GetDesc(&desc);
        char nm[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nm, sizeof nm, nullptr, nullptr); g_gpuName = nm;
        if (dx12::On()) rt::Init(g_dev, desc.Description);
    }
    if (ad) ad->Release(); if (dd) dd->Release();
    CreateRT(); return true;
}

void CleanupDevice() {
    rt::Shutdown();
    CleanupRT();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release(); if (g_dev) g_dev->Release();
    dx12::Shutdown();
}

// ============================================================ WIC (PNG kaydetme)
bool SavePNG(const std::wstring& path, int w, int h, const uint8_t* rgba) {
    IWICImagingFactory* f = nullptr; IWICStream* st = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppRGBA;
        if (SUCCEEDED(fr->SetPixelFormat(&pf))) {
            std::vector<uint8_t> conv;
            const uint8_t* data = rgba;
            if (!IsEqualGUID(pf, GUID_WICPixelFormat32bppRGBA)) { // usually falls back to BGRA
                conv.assign(rgba, rgba + (size_t)w * h * 4);
                for (size_t i = 0; i < conv.size(); i += 4) std::swap(conv[i], conv[i + 2]);
                data = conv.data();
            }
            ok = SUCCEEDED(fr->WritePixels(h, w * 4, w * h * 4, (BYTE*)data)) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
        }
    }
    if (fr) fr->Release(); if (enc) enc->Release(); if (st) st->Release(); if (f) f->Release();
    return ok;
}

// ============================================================ test: a picture of the window (--capture)
void CaptureBackbuffer(const std::wstring& path) {
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr; g_dev->CreateTexture2D(&d, nullptr, &st);
    if (!st) { bb->Release(); return; }              // no memory, or the card gave up
    g_ctx->CopyResource(st, bb);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
        std::vector<uint8_t> px((size_t)d.Width * d.Height * 4);
        for (UINT y = 0; y < d.Height; y++) memcpy(&px[(size_t)y * d.Width * 4], (uint8_t*)m.pData + (size_t)y * m.RowPitch, d.Width * 4);
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
        g_ctx->Unmap(st, 0);
        SavePNG(path, d.Width, d.Height, px.data());
    }
    st->Release(); bb->Release();
}
