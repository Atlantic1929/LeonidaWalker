// Direct3D 12 under the drawing code. The code speaks to ID3D11Device and ID3D11DeviceContext; here these two are written on top of
// Direct3D 12, as far as the program uses them (what it does not use is in d3d12_unused.inl and says so once). Unlike Microsoft's
// D3D11On12 it knows the program: textures that are only read are never checked, constants go straight into the root signature.
// --dx11 draws with the system's Direct3D 11 instead, to compare.
#pragma once
#include <d3d11.h>
#include <d3d12.h>
#include <string>

namespace dx12 {
bool Create(HWND window, IDXGIAdapter* card, ID3D11Device** dev, ID3D11DeviceContext** ctx, IDXGISwapChain** swap, std::string& why);      // card: null: the software one
void Shutdown();                 // after everything made with it was released
bool On();
ID3D12Device* Device(); ID3D12CommandQueue* Queue();
void Lies(const char* what, ID3D12Resource* r);      // testing aid: a buffer made by others, for the note when the card gives up
ID3D12Resource* Of(ID3D11Texture2D* t);
void HandOver(ID3D11Texture2D* const* t, int n);      // what was drawn so far goes to the card, and these are free (state COMMON) for work of others on Queue()
struct Count { int draws, pipelines, barriers, tables, submits; float waited; };      // of the last frame; pipelines: made in it; waited: for the card, ms
extern Count g_count;
}
