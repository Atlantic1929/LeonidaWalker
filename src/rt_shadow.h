// Ray traced sun shadows for the world view, in Direct3D 12 (DXR 1.1 inline ray queries).
// The program draws with Direct3D 11 (the driver is much quicker there than through D3D11On12); this module has a Direct3D 12
// device of its own on the same card. Colour, depth and direct sunlight are textures both know, a shared fence keeps the order.
// Each loaded model gets a bottom-level structure (built here from its
// positions); every frame a top-level structure is built from the entities near the camera, and a compute
// pass traces one ray per pixel towards the sun and removes the direct sunlight where it is blocked.
#pragma once
#include <cstdint>
#include <vector>

struct ID3D11Texture2D; struct ID3D11Device; struct ID3D11DeviceContext;

namespace rt {

// main.cpp, after creating the device (adapter = its IDXGIAdapter).
// Returns false (and Status() says why) when the GPU has no DXR 1.1 or the shader cannot be set up.
bool Init(ID3D11Device* dev11, ID3D11DeviceContext* ctx11, void* adapter, const wchar_t* adapterName);
void Shutdown();
bool Available();
const char* Status();             // "DXR 1.1 on <GPU>" or the reason ray tracing is off

// Shared with Direct3D 11, 1 sample each: color (RGBA8: the resolved image), depth (R32F, a render target: the first sample's),
// direct (RGBA16F: resolved direct sunlight). Recreating them waits for the GPU.
struct Targets { ID3D11Texture2D *color = nullptr, *depth = nullptr, *direct = nullptr; };
bool CreateTargets(int w, int h, Targets& t);
void ReleaseTargets();

// Geometry: positions (x, y, z floats) and 32-bit triangle indices; built at the next Trace (a few per frame).
uint64_t AddModel(const float* pos, uint32_t vertexCount, const uint32_t* idx, uint32_t indexCount);
void RemoveModel(uint64_t handle);
bool Built(uint64_t handle);
size_t Bytes();                   // GPU memory of the built structures
int Pending();                    // models waiting to be built
size_t Waiting();                  // bytes of the models whose structure is not built yet

struct Instance { float m[12]; uint64_t model; };    // m: 3x4 rows, world = m * (x, y, z, 1)
// Waits (on the card) for Direct3D 11's drawing, builds pending models and the top level from inst, traces the shadow rays,
// and lets Direct3D 11 go on when they are done. invViewProj: row vectors, clip -> world.
void Trace(const std::vector<Instance>& inst, const float invViewProj[16], const float sun[3], const float cam[3],
           float maxDistance, int w, int h);
int LastInstances();
void GpuTimes(float& buildMs, float& raysMs);   // GPU time of the structures and of the shadow rays (smoothed)

} // namespace rt
