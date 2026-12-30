// The window's Direct3D: made, resized, copied to a picture
#pragma once
#include "app_common.h"
#include <dxgi1_6.h>
#include <string>


extern IDXGISwapChain* g_swap; extern ID3D11RenderTargetView* g_rtv;
extern UINT g_resizeW, g_resizeH;          // the window's new size, until the next frame has taken it
extern bool g_occluded;
extern std::string g_gpuName, g_apiName;
void CreateRT(); void CleanupRT();
bool CreateDevice(HWND h, bool allow12); void CleanupDevice();
void CaptureBackbuffer(const std::wstring& path);      // testing aid (--capture)
