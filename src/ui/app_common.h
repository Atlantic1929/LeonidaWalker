// What the main window (main.cpp) and the modes behind it share
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <cstdint>
#include <string>

#include "imgui.h"

extern ID3D11Device* g_dev;
extern ID3D11DeviceContext* g_ctx;
extern HWND g_hwnd;
std::wstring PickFolderDialog(const wchar_t* title = L"Choose a folder containing .ttpf files");

struct GpuTex {
    ID3D11ShaderResourceView* srv = nullptr; int w = 0, h = 0;
    void Release() { if (srv) { srv->Release(); srv = nullptr; } w = h = 0; }
    void Upload(const uint8_t* rgba, int W, int H) {
        Release();
        D3D11_TEXTURE2D_DESC d = {}; d.Width = W; d.Height = H; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA s = {rgba, (UINT)W * 4, 0};
        ID3D11Texture2D* t = nullptr;
        if (FAILED(g_dev->CreateTexture2D(&d, &s, &t))) return;
        g_dev->CreateShaderResourceView(t, nullptr, &srv); t->Release(); w = W; h = H;
    }
    ImTextureRef Ref() const { return ImTextureRef((ImTextureID)(intptr_t)srv); }
};

bool SavePNG(const std::wstring& path, int w, int h, const uint8_t* rgba);
ImFont* MonoFont();

// The modes that read the game's archives (app.cpp)
void Rpf9Init(const std::wstring& exeDir);
int Rpf9Screen();                          // the settings' screen to open on: 0, 1: the main one
void Rpf9Draw(float height);            // left + middle + right panels
void Rpf9StatusBar();
void Rpf9MenuItems();                   // what the "RPF9" menu holds
void Rpf9Shutdown();
std::wstring Rpf9Lapse();
bool Rpf9Busy();                        // for the test pictures: is something still being read
void Rpf9CommandLine(const std::wstring& openPath, const std::wstring& tab, int lod);
void Rpf9WorldDraw(float height);         // World mode: streaming map viewer
void Rpf9WorldMoveTo(const std::wstring& cam);
void Rpf9WorldCommandLine(const std::wstring& tile, const std::wstring& cam);
void Rpf9ModelDraw(float height);         // Model mode: one model with the world's materials
void Rpf9ModelCommandLine(const std::wstring& name, int lod, const std::wstring& cam, const std::wstring& sign, bool standins);
void Rpf9VehiclesDraw(float height);      // Vehicles mode: one vehicle, its looks and parts
void Rpf9VehicleCommandLine(const std::wstring& name, const std::wstring& parts, const std::wstring& cam, const std::wstring& save, const std::wstring& lamps, const std::wstring& dirt, bool turning, float studio);
void Rpf9ClothesDraw(float height);       // Clothes mode: a character and what there is to wear
std::wstring SaveFileDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext);
extern bool g_modelRequest;               // the archive browser asked for the Model mode
