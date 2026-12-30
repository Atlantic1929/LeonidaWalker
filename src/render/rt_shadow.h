// Ray traced sun shadows for the world view, in Direct3D 12 (DXR 1.1 inline ray queries).
// It works on the card and the queue of the program's Direct3D 12 layer (d3d12_layer.h), between two parts of the drawing.
// Each loaded model gets a bottom-level structure (built here from its
// positions); every frame a top-level structure is built from the entities near the camera, and a compute
// pass traces one ray per pixel towards the sun and removes the direct sunlight where it is blocked.
#pragma once
#include <cstdint>
#include <vector>

struct ID3D11Texture2D; struct ID3D11Device; struct ID3D11DeviceContext;

namespace rt {

// main.cpp, after creating the device.
// Returns false (and Status() says why) when the GPU has no DXR 1.1 or the shader cannot be set up.
bool Init(ID3D11Device* dev11, const wchar_t* adapterName);
void Shutdown();
bool Available();
const char* Status();             // "DXR 1.1 on <GPU>" or the reason ray tracing is off

// Drawn to by the program, 1 sample each: color (RGBA16F: the picture as light), depth (R32F, a render target: the first sample's),
// direct (RGBA16F: resolved direct sunlight). Recreating them waits for the GPU.
struct Targets { ID3D11Texture2D *color = nullptr, *depth = nullptr, *direct = nullptr; };
bool CreateTargets(int w, int h, Targets& t);
void ReleaseTargets();

// Geometry: positions (x, y, z floats) and 32-bit triangle indices; built at the next Trace (a few per frame).
// cuts: parts with holes, ranges of all (whose texture coordinates are uv); the ray looks into the alpha of skin, given before by AddMask (256 x 256)
struct Cut { uint64_t skin; uint32_t first, count; };
bool HasMask(uint64_t skin);
void AddMask(uint64_t skin, const std::vector<uint8_t>& alpha);
uint64_t AddModel(const float* pos, uint32_t vertexCount, const uint32_t* idx, uint32_t indexCount, const float* uv, const uint32_t* all, const std::vector<Cut>& cuts);
// a plant far away: no triangles but a box, in which the ray looks at its 8 x 8 pictures (coverage, coverage x depth: kPlantSide x kPlantSide x 2 bytes)
const int kPlantSide = 512;
bool HasPlant(uint64_t skin);
uint64_t AddPlant(uint64_t skin, const std::vector<uint8_t>* pictures, float wide, const float middle[3], float radius, int up);      // wide: width by height; pictures: if not there yet. 0: no room
void RemoveModel(uint64_t handle);
bool Built(uint64_t handle);
size_t Bytes();                   // GPU memory of the built structures
int Pending();                    // models waiting to be built
size_t Waiting();                  // bytes of the models whose structure is not built yet

struct Instance { float m[12]; uint64_t model; };    // m: 3x4 rows, world = m * (x, y, z, 1)
// After the program's drawing so far: builds pending models and the top level from inst, traces the shadow rays;
// what is drawn later comes after them. invViewProj: row vectors, clip -> world.
void Trace(const std::vector<Instance>& inst, const float invViewProj[16], const float sun[3], const float cam[3],
           float maxDistance, int w, int h, float pixel);      // pixel: its width a metre away
int LastInstances();
void GpuTimes(float& buildMs, float& raysMs);   // GPU time of the structures and of the shadow rays (smoothed)

} // namespace rt
