// Ray traced sun shadows (see rt_shadow.h).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <iterator>
#include <map>
#include "perf.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include "rt_shadow.h"
#include "d3d12_layer.h"
#include "rt_shadow_cs.h"      // g_rtShadowCS: rt_shadow.hlsl compiled by dxc at build time

namespace rt {
namespace {

ID3D12Device5* dev = nullptr;
ID3D12CommandQueue* queue = nullptr;
ID3D11Device* dev11 = nullptr;      // the program's (d3d12_layer.h): the same card, the same queue
ID3D12RootSignature* rootSig = nullptr;
ID3D12PipelineState* pso = nullptr;
ID3D12CommandAllocator* alloc[2] = {};
ID3D12GraphicsCommandList4* list = nullptr;
ID3D12Fence* fence = nullptr;
HANDLE fenceEvent = nullptr;
uint64_t fenceValue = 0, slotFence[2] = {};
int slot = 0;
ID3D12DescriptorHeap* heap = nullptr;
UINT descSize = 0;
std::string status = "not started";
bool ok = false;

// targets
ID3D12Resource *color12 = nullptr, *depth12 = nullptr, *direct12 = nullptr;
ID3D11Texture2D *color11 = nullptr, *depth11 = nullptr, *direct11 = nullptr;

// Structures live side by side in blocks of 32 MB. A resource of its own for each (and two more to build it) made Windows' memory
// manager the bottleneck: frames of 100 ms, at times 2 s, whenever turning the camera brought new models
struct Piece { int block = 0; uint64_t at = 0, size = 0; };
struct Block { ID3D12Resource* r = nullptr; uint64_t size = 0; std::map<uint64_t, uint64_t> free; };      // free: offset, size
std::vector<Block> blocks;
ID3D12Resource *up[2] = {}, *work[2] = {}; uint8_t* upAt[2] = {}; uint64_t upCap[2] = {}, workCap[2] = {};
// structures
struct Model {
    uint64_t blas = 0; size_t bytes = 0; Piece place;     // blas: its address on the card
    std::vector<float> pos; std::vector<uint32_t> idx;    // until built
    uint32_t solid = 0;                                   // so many of idx have no holes
    std::vector<uint32_t> tris; Piece cut; bool cuts = false;      // of the others four numbers each: three texture coordinates, mask + how dense it lies; where they are on the card
    std::vector<int> masks;
    int plant = -1; uint32_t look = 0; float ball[4] = {};      // a plant far away: its pictures, what the shader needs to know, middle and radius
};
// what has holes: the numbers of its triangles in one buffer, the alphas in one array of pictures
const uint64_t kTris = 96ull << 20; const int kMasks = 640, kMaskSide = 256, kMaskMips = 9;
ID3D12Resource *trisBuf = nullptr, *maskTex = nullptr; std::map<uint64_t, uint64_t> trisFree;
struct MaskSlot { uint64_t skin = 0; int users = 0; uint64_t after = 0; };
std::vector<MaskSlot> maskSlots; std::unordered_map<uint64_t, int> maskAt; struct NewMask { int slot; std::vector<uint8_t> a; }; std::vector<NewMask> newMasks;
ID3D12Resource* maskUp[2] = {}; const int kMasksAFrame = 16; const uint64_t kMaskBytes = 256 * 512;
// plants far away: one box for all, their pictures in one array
const int kPlants = 200, kPlantMips = 4; const uint64_t kPlantBytes = 1024 * 512 + 512 * 256 + 256 * 128 + 256 * 64;
struct PlantSlot { uint64_t skin = 0; int users = 0; uint64_t after = 0; };
std::vector<PlantSlot> plantSlots; std::unordered_map<uint64_t, int> plantAt; std::vector<NewMask> newPlants; ID3D12Resource *plantTex = nullptr, *plantUp[2] = {}, *box = nullptr, *boxWork = nullptr, *boxFrom = nullptr;
std::vector<Model> models(1);          // by handle (0 unused); removed ones are empty
Model* Find(uint64_t h) { return h && h < models.size() && (models[h].blas || models[h].plant >= 0 || !models[h].idx.empty()) ? &models[h] : nullptr; }
std::vector<uint64_t> pending;
size_t blasBytes = 0;
ID3D12Resource *tlas = nullptr, *tlasScratch = nullptr, *instBuf[2] = {};
uint64_t tlasSize = 0, scratchSize = 0, instCap[2] = {};
int lastInstances = 0;
uint64_t lastHash = 0;
ID3D12QueryHeap* qheap = nullptr; ID3D12Resource* qread = nullptr; double tickMs = 0;
float gpuBuild = 0, gpuRays = 0;      // GPU milliseconds (smoothed): structures, shadow rays

struct Garbage { uint64_t after; ID3D12Resource* r; };
std::vector<Garbage> garbage;
// a structure is built at the size it could need at most; the card then says what it does need (about half), and two frames later it
// is copied to a place of that size
struct Sized { uint64_t model, blas; };
std::vector<Sized> sized[2];
ID3D12Resource *sizes[2] = {}, *sizesRead[2] = {};
struct Freed { uint64_t after; Piece p; };
std::vector<Freed> freed;

bool TakeTris(uint64_t size, Piece& p) {
    for (auto it = trisFree.begin(); it != trisFree.end(); ++it) if (it->second >= size) {
        p = {-1, it->first, size}; const uint64_t left = it->second - size; trisFree.erase(it); if (left) trisFree[p.at + size] = left; return true;
    }
    return false;
}
ID3D12Resource* Buffer(uint64_t size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = type;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = std::max<uint64_t>(size, 256);
    d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = flags;
    ID3D12Resource* r = nullptr;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    dx12::Lies(type == D3D12_HEAP_TYPE_UPLOAD ? "rt upload" : type == D3D12_HEAP_TYPE_READBACK ? "rt readback" : state == D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE ? "rt structure" : "rt buffer", r);
    return r;
}
Piece Take(uint64_t size) {
    size = (size + 255) & ~255ull;
    for (int b = 0; b < (int)blocks.size(); b++) for (auto it = blocks[b].free.begin(); it != blocks[b].free.end(); ++it) if (it->second >= size) {
        Piece p{b, it->first, size}; const uint64_t left = it->second - size;
        blocks[b].free.erase(it);
        if (left) blocks[b].free[p.at + size] = left;
        return p;
    }
    Block n; n.size = std::max<uint64_t>(32 << 20, size);
    n.r = Buffer(n.size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    if (!n.r) return {};
    if (n.size > size) n.free[size] = n.size - size;
    int b = 0; while (b < (int)blocks.size() && blocks[b].r) b++;
    if (b == (int)blocks.size()) blocks.emplace_back();
    blocks[b] = std::move(n);
    return {b, 0, size};
}
void Give(const Piece& p) {                    // back into its block, joined with its free neighbours
    auto& f = p.block < 0 ? trisFree : blocks[p.block].free;
    auto it = f.emplace(p.at, p.size).first;
    if (auto n = std::next(it); n != f.end() && it->first + it->second == n->first) { it->second += n->second; f.erase(n); }
    if (it != f.begin()) if (auto q = std::prev(it); q->first + q->second == it->first) { q->second += it->second; f.erase(it); }
}
void Drop(ID3D12Resource*& r) { if (r) { garbage.push_back({fenceValue, r}); r = nullptr; } }   // after the last submitted work
void Collect() {
    if (!fence) return;
    uint64_t done = fence->GetCompletedValue();
    size_t k = 0;
    for (auto& g : garbage) { if (g.after <= done) g.r->Release(); else garbage[k++] = g; }
    garbage.resize(k); k = 0;
    for (auto& g : freed) { if (g.after <= done) Give(g.p); else freed[k++] = g; }
    freed.resize(k);
    int empty = 0;                             // one empty block is kept for the next models
    for (auto& b : blocks) if (b.r && b.free.size() == 1 && b.free.begin()->second == b.size && empty++) { b.r->Release(); b = Block(); }
}
void WaitFor(uint64_t v) {
    if (fence->GetCompletedValue() >= v) return;
    fence->SetEventOnCompletion(v, fenceEvent);
    WaitForSingleObject(fenceEvent, INFINITE);
}
void WaitIdle() {
    if (!queue || !fence || !fenceEvent) return;         // Init gave up before anything was sent
    queue->Signal(fence, ++fenceValue);
    WaitFor(fenceValue);
}
template <class T> void Rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

} // namespace

bool Init(ID3D11Device* d11, const wchar_t* adapterName) {
    char name[256] = "GPU";
    if (adapterName) WideCharToMultiByte(CP_UTF8, 0, adapterName, -1, name, sizeof name, nullptr, nullptr);
    if (FAILED(dx12::Device()->QueryInterface(IID_PPV_ARGS(&dev)))) { status = std::string("no Direct3D 12 (ID3D12Device5) on ") + name; return false; }
    dev11 = d11; queue = dx12::Queue(); queue->AddRef();
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5)) || o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 || getenv("TTPF_NO_DXR")) {      // (testing aid)
        status = std::string("no DXR 1.1 on ") + name; return false;
    }
    D3D12_FEATURE_DATA_FORMAT_SUPPORT fs = {DXGI_FORMAT_R16G16B16A16_FLOAT};
    if (FAILED(dev->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof fs)) || !(fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD)) {
        status = std::string("no typed UAV loads on ") + name; return false;
    }
    // root: 28 constants (b0), the top level (t0), a table of depth + direct (t1, t2), colour (u0) and the alphas (t4) and plants (t5), the triangles with holes (t3)
    D3D12_DESCRIPTOR_RANGE ranges[3] = {};
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[2].NumDescriptors = 2; ranges[2].BaseShaderRegister = 4; ranges[2].OffsetInDescriptorsFromTableStart = 3;
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[0].NumDescriptors = 2; ranges[0].BaseShaderRegister = 1;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; ranges[1].NumDescriptors = 1; ranges[1].OffsetInDescriptorsFromTableStart = 2;
    D3D12_ROOT_PARAMETER rp[4] = {}; rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; rp[3].Descriptor.ShaderRegister = 3;
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[0].Constants.Num32BitValues = 28;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[2].DescriptorTable.NumDescriptorRanges = 3; rp[2].DescriptorTable.pDescriptorRanges = ranges;
    D3D12_STATIC_SAMPLER_DESC sm = {}; sm.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; sm.AddressU = sm.AddressV = sm.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP; sm.MaxLOD = 99;
    D3D12_ROOT_SIGNATURE_DESC rs = {4, rp, 1, &sm, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob *blob = nullptr, *err = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) ||
        FAILED(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&rootSig)))) {
        status = "root signature failed"; if (blob) blob->Release(); if (err) err->Release(); return false;
    }
    blob->Release(); if (err) err->Release();
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rootSig; pd.CS = {g_rtShadowCS, sizeof g_rtShadowCS};
    if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)))) { status = "shadow shader rejected"; return false; }
    for (auto& a : alloc) if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)))) { status = "allocator failed"; return false; }
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0], nullptr, IID_PPV_ARGS(&list)))) { status = "command list failed"; return false; }
    list->Close();
    dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 5, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap)))) { status = "descriptor heap failed"; return false; }
    descSize = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_QUERY_HEAP_DESC qd = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 6, 0};
    dev->CreateQueryHeap(&qd, IID_PPV_ARGS(&qheap));
    qread = Buffer(6 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 freq = 0; queue->GetTimestampFrequency(&freq); tickMs = freq ? 1000.0 / freq : 0;
    trisBuf = Buffer(kTris, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON); trisFree = {{0, kTris}}; maskSlots.assign(kMasks, MaskSlot());
    {
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC t = {}; t.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; t.Width = t.Height = kMaskSide; t.DepthOrArraySize = kMasks;
        t.MipLevels = kMaskMips; t.Format = DXGI_FORMAT_R8_UNORM; t.SampleDesc.Count = 1; dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &t, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&maskTex));
        if (!trisBuf || !maskTex) { status = "no memory for the shadows of what has holes"; return false; }
        D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Format = t.Format; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY; v.Texture2DArray.MipLevels = kMaskMips; v.Texture2DArray.ArraySize = kMasks;
        D3D12_CPU_DESCRIPTOR_HANDLE hc = heap->GetCPUDescriptorHandleForHeapStart(); hc.ptr += descSize * 3; dev->CreateShaderResourceView(maskTex, &v, hc);
        t.Width = t.Height = kPlantSide; t.DepthOrArraySize = kPlants; t.MipLevels = kPlantMips; t.Format = DXGI_FORMAT_R8G8_UNORM; plantSlots.assign(kPlants, PlantSlot());
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &t, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&plantTex)); if (!plantTex) { status = "no memory for the shadows of plants"; return false; }
        v.Format = t.Format; v.Texture2DArray.MipLevels = kPlantMips; v.Texture2DArray.ArraySize = kPlants; hc.ptr += descSize; dev->CreateShaderResourceView(plantTex, &v, hc);
    }
    status = std::string("DXR 1.1 on ") + name;
    ok = true;
    return true;
}

bool Available() { return ok; }
const char* Status() { return status.c_str(); }
size_t Bytes() { return blasBytes; }
int Pending() { return (int)pending.size(); }
size_t Waiting() { size_t n = 0; for (auto& m : models) n += (m.pos.capacity() + m.idx.capacity()) * 4; return n; }
int LastInstances() { return lastInstances; }
void GpuTimes(float& build, float& rays) { build = gpuBuild; rays = gpuRays; }

void ReleaseTargets() {
    if (!dev) return;
    Rel(color11); Rel(depth11); Rel(direct11);
    WaitIdle(); color12 = depth12 = direct12 = nullptr;          // (theirs)
}

bool CreateTargets(int w, int h, Targets& t) {
    if (!ok) return false;
    ReleaseTargets();
    auto make = [&](DXGI_FORMAT f, UINT bind, ID3D11Texture2D*& a, ID3D12Resource*& b) {
        D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | bind;
        const bool good = SUCCEEDED(dev11->CreateTexture2D(&d, nullptr, &a)); b = good ? dx12::Of(a) : nullptr; return good;
    };
    if (!make(DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET, color11, color12) ||
        !make(DXGI_FORMAT_R32G32_FLOAT, D3D11_BIND_RENDER_TARGET, depth11, depth12) ||
        !make(DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET, direct11, direct12)) { ReleaseTargets(); return false; }
    // shader views: depth, direct, colour (UAV)
    D3D12_CPU_DESCRIPTOR_HANDLE hc = heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Format = DXGI_FORMAT_R32G32_FLOAT; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(depth12, &sv, hc); hc.ptr += descSize;
    sv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    dev->CreateShaderResourceView(direct12, &sv, hc); hc.ptr += descSize;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uv = {}; uv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; uv.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    dev->CreateUnorderedAccessView(color12, nullptr, &uv, hc);
    t.color = color11; t.depth = depth11; t.direct = direct11;
    return true;
}

bool HasMask(uint64_t skin) { return maskAt.count(skin) != 0; }
void AddMask(uint64_t skin, const std::vector<uint8_t>& alpha) {
    if (!ok || alpha.size() != kMaskSide * kMaskSide || maskAt.count(skin)) return;
    int at = -1; for (int k = 0; k < kMasks && at < 0; k++) if (!maskSlots[k].skin) at = k;      // a free one, else the one unused for longest
    if (at < 0) { for (int k = 0; k < kMasks; k++) if (!maskSlots[k].users && fence->GetCompletedValue() >= maskSlots[k].after && (at < 0 || maskSlots[k].after < maskSlots[at].after)) at = k; if (at < 0) return; maskAt.erase(maskSlots[at].skin); }
    maskSlots[at] = {skin, 0, 0}; maskAt[skin] = at; for (size_t k = 0; k < newMasks.size(); k++) if (newMasks[k].slot == at) { newMasks[k] = std::move(newMasks.back()); newMasks.pop_back(); break; }
    newMasks.push_back({at, alpha});
}
static uint16_t Half(float f) {                 // (small numbers only: too small ones become 0)
    uint32_t b; memcpy(&b, &f, 4); const int e = (int)(b >> 23 & 255) - 112; const uint32_t s = b >> 16 & 0x8000;
    return (uint16_t)(e <= 0 ? s : e >= 31 ? s | 0x7BFF : s | (uint32_t)e << 10 | (b >> 13 & 0x3FF));
}

uint64_t AddModel(const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni, const float* uv, const uint32_t* all, const std::vector<Cut>& cuts) {
    size_t holes = 0; for (auto& c : cuts) if (maskAt.count(c.skin)) holes += c.count / 3;
    if (!ok || !nv || (ni < 3 && !holes)) return 0;
    uint64_t h = models.size();
    models.emplace_back();
    Model& m = models[h];
    m.pos.assign(pos, pos + (size_t)nv * 3);
    m.idx.assign(idx, idx + ni / 3 * 3); m.solid = (uint32_t)m.idx.size(); m.tris.reserve(holes * 4);
    for (auto& c : cuts) {
        auto it = maskAt.find(c.skin); if (it == maskAt.end()) continue;
        maskSlots[it->second].users++; m.masks.push_back(it->second);
        for (uint32_t k = 0; k + 2 < c.count; k += 3) {
            const uint32_t* t = all + c.first + k; const float *u[3] = {uv + t[0] * 2, uv + t[1] * 2, uv + t[2] * 2}, *p[3] = {pos + t[0] * 3, pos + t[1] * 3, pos + t[2] * 3};
            const float bu = floorf(u[0][0]), bv = floorf(u[0][1]); for (int q = 0; q < 3; q++) m.tris.push_back(Half(u[q][0] - bu) | (uint32_t)Half(u[q][1] - bv) << 16);
            float a[3], b[3]; for (int q = 0; q < 3; q++) { a[q] = p[1][q] - p[0][q]; b[q] = p[2][q] - p[0][q]; }
            const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0], area = sqrtf(x * x + y * y + z * z);
            const float flat = fabsf((u[1][0] - u[0][0]) * (u[2][1] - u[0][1]) - (u[2][0] - u[0][0]) * (u[1][1] - u[0][1]));
            m.tris.push_back((uint32_t)it->second | (uint32_t)Half(std::min(sqrtf(flat / std::max(area, 1e-9f)) * kMaskSide, 60000.0f)) << 16);      // texels a metre
            m.idx.insert(m.idx.end(), t, t + 3);
        }
    }
    pending.push_back(h);
    return h;
}

bool HasPlant(uint64_t skin) { return plantAt.count(skin) != 0; }
uint64_t AddPlant(uint64_t skin, const std::vector<uint8_t>* pictures, float wide, const float middle[3], float radius, int up) {
    if (!ok || radius <= 0) return 0;
    auto it = plantAt.find(skin); int at = it != plantAt.end() ? it->second : -1;
    if (at < 0) {
        if (!pictures || pictures->size() != (size_t)kPlantSide * kPlantSide * 2) return 0;
        for (int k = 0; k < kPlants && at < 0; k++) if (!plantSlots[k].skin) at = k;      // a free one, else the one unused for longest
        if (at < 0) { for (int k = 0; k < kPlants; k++) if (!plantSlots[k].users && fence->GetCompletedValue() >= plantSlots[k].after && (at < 0 || plantSlots[k].after < plantSlots[at].after)) at = k; if (at < 0) return 0; plantAt.erase(plantSlots[at].skin); }
        plantSlots[at] = {skin, 0, 0}; plantAt[skin] = at; for (size_t k = 0; k < newPlants.size(); k++) if (newPlants[k].slot == at) { newPlants[k] = std::move(newPlants.back()); newPlants.pop_back(); break; }
        newPlants.push_back({at, *pictures});
    }
    const uint64_t h = models.size(); models.emplace_back(); Model& m = models[h]; plantSlots[at].users++; m.plant = at;
    m.look = (uint32_t)at | (uint32_t)up << 9 | (uint32_t)std::clamp((int)(wide * 128 + 0.5f), 1, 255) << 11; memcpy(m.ball, middle, 12); m.ball[3] = radius;
    return h;
}

void RemoveModel(uint64_t h) {
    Model* m = Find(h);
    if (!m) return;
    if (m->plant >= 0) { plantSlots[m->plant].users--; plantSlots[m->plant].after = fenceValue + 1; *m = Model(); return; }
    for (int k : m->masks) { maskSlots[k].users--; maskSlots[k].after = fenceValue + 1; }
    if (m->cuts) freed.push_back({fenceValue, m->cut});
    if (m->blas) { blasBytes -= m->bytes; freed.push_back({fenceValue, m->place}); }
    *m = Model();
}

bool Built(uint64_t h) { Model* m = Find(h); return m && m->blas; }

void Shutdown() {
    if (!dev) return;
    ReleaseTargets();
    WaitIdle();
    for (auto& b : blocks) Rel(b.r);
    blocks.clear(); freed.clear();
    for (int i = 0; i < 2; i++) { Rel(up[i]); Rel(work[i]); Rel(sizes[i]); Rel(sizesRead[i]); sized[i].clear(); upAt[i] = nullptr; upCap[i] = workCap[i] = 0; }
    models.assign(1, Model()); pending.clear(); blasBytes = 0;
    Rel(trisBuf); Rel(maskTex); Rel(maskUp[0]); Rel(maskUp[1]); trisFree.clear(); maskSlots.clear(); maskAt.clear(); newMasks.clear();
    Rel(plantTex); Rel(plantUp[0]); Rel(plantUp[1]); Rel(box); Rel(boxWork); Rel(boxFrom); plantSlots.clear(); plantAt.clear(); newPlants.clear();
    Rel(tlas); Rel(tlasScratch); Rel(instBuf[0]); Rel(instBuf[1]);
    Collect();
    for (auto& g : garbage) g.r->Release();
    garbage.clear();
    Rel(qheap); Rel(qread);
    Rel(heap); Rel(pso); Rel(rootSig); Rel(list); Rel(alloc[0]); Rel(alloc[1]); Rel(fence);
    if (fenceEvent) CloseHandle(fenceEvent);
    dev11 = nullptr; Rel(queue); Rel(dev);
    ok = false;
}

void Trace(const std::vector<Instance>& inst, const float ivp[16], const float sun[3], const float cam[3], float maxDist, int w, int h, float pixel) {
    if (!ok || !color11) return;
    ID3D11Texture2D* all[3] = {color11, depth11, direct11}; dx12::HandOver(all, 3);      // the drawing so far goes to the card first

    slot ^= 1;
    Perf::Get().Mark("rt-submit", false);
    WaitFor(slotFence[slot]);
    Perf::Get().Mark("rt-wait", false);
    Collect();
    if (qheap && qread && slotFence[slot]) {
        uint64_t* t = nullptr; D3D12_RANGE rr = {slot * 24, slot * 24 + 24};
        if (SUCCEEDED(qread->Map(0, &rr, (void**)&t))) {
            uint64_t* q = t + slot * 3;
            if (q[1] >= q[0] && q[2] >= q[1]) {
                gpuBuild = gpuBuild * 0.9f + 0.1f * (float)((q[1] - q[0]) * tickMs);
                gpuRays = gpuRays * 0.9f + 0.1f * (float)((q[2] - q[1]) * tickMs);
            }
            D3D12_RANGE none = {0, 0}; qread->Unmap(0, &none);
        }
    }
    alloc[slot]->Reset();
    list->Reset(alloc[slot], nullptr);
    if (qheap) list->EndQuery(qheap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 3);

    // bottom levels of new models, a limited number of triangles per frame
    uint64_t budget = 300000;            // triangles a frame: building more makes the frames while loading stutter
    size_t done = 0;
    bool moved = false;
    if (!sized[slot].empty()) {
        uint64_t* s = nullptr; D3D12_RANGE all = {0, sized[slot].size() * 8}, none = {0, 0};
        if (sizesRead[slot] && SUCCEEDED(sizesRead[slot]->Map(0, &all, (void**)&s))) {
            for (size_t k = 0; k < sized[slot].size(); k++) {
                Model* m = Find(sized[slot][k].model);
                if (!m || m->blas != sized[slot][k].blas || !s[k] || s[k] >= m->place.size) continue;      // removed meanwhile
                Piece place = Take(s[k]);
                if (!place.size) continue;
                const uint64_t to = blocks[place.block].r->GetGPUVirtualAddress() + place.at;
                list->CopyRaytracingAccelerationStructure(to, m->blas, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
                freed.push_back({fenceValue + 1, m->place});               // after this submission
                blasBytes -= m->bytes; m->blas = to; m->place = place; m->bytes = place.size; blasBytes += m->bytes;
                moved = true;
            }
            sizesRead[slot]->Unmap(0, &none);
        }
        sized[slot].clear();
    }
    struct Build { uint64_t handle; Model* m; uint64_t up, ib, tri, scratch; D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info; };
    std::vector<Build> builds;
    uint64_t upNeed = 0, scratchNeed = 0;
    auto describe = [&](const Model& m, uint64_t at, uint64_t ib, D3D12_RAYTRACING_GEOMETRY_DESC* two) {
        // two parts: what is solid, what has holes
        int n = 0; for (int part = 0; part < 2; part++) {
        const uint32_t from = part ? m.solid : 0, count = part ? (uint32_t)m.idx.size() - m.solid : m.solid; if (!count) continue;
        D3D12_RAYTRACING_GEOMETRY_DESC& g = two[n++]; g = {};
        g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; g.Flags = part ? D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        g.Triangles.VertexBuffer = {at, 12}; g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        g.Triangles.VertexCount = (UINT)(m.pos.size() / 3);
        g.Triangles.IndexBuffer = at + ib + from * 4; g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        g.Triangles.IndexCount = count;
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
        in.NumDescs = n; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.pGeometryDescs = two;
        return in;
    };
    for (; done < pending.size() && budget > 0 && builds.size() < 64; done++) {
        Model* mp = Find(pending[done]);
        if (!mp || mp->blas) continue;
        Build b = {pending[done], mp};
        if (!mp->tris.empty() && !mp->cuts) {
            if (TakeTris(mp->tris.size() * 4, mp->cut)) mp->cuts = true;
            else { mp->idx.resize(mp->solid); mp->tris.clear(); if (mp->idx.empty()) { mp->pos.clear(); continue; } }      // no room: without its holes' shadows
        }
        D3D12_RAYTRACING_GEOMETRY_DESC g[2];
        b.up = upNeed; b.ib = (mp->pos.size() * 4 + 255) & ~255ull;
        auto in = describe(*mp, 0, b.ib, g);
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &b.info);
        b.tri = b.ib + mp->idx.size() * 4; upNeed += (b.tri + mp->tris.size() * 4 + 255) & ~255ull;
        b.scratch = scratchNeed; scratchNeed += (b.info.ScratchDataSizeInBytes + 255) & ~255ull;
        budget -= std::min<uint64_t>(budget, mp->idx.size() / 3);
        builds.push_back(b);
    }
    // what a build reads and works in: one buffer each per frame in flight, kept
    if (upNeed > upCap[slot]) {
        Drop(up[slot]); upCap[slot] = std::max<uint64_t>(16 << 20, upNeed * 3 / 2); upAt[slot] = nullptr;
        up[slot] = Buffer(upCap[slot], D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (up[slot]) up[slot]->Map(0, nullptr, (void**)&upAt[slot]); else upCap[slot] = 0;
    }
    if (scratchNeed > workCap[slot]) {
        Drop(work[slot]); workCap[slot] = std::max<uint64_t>(16 << 20, scratchNeed * 3 / 2);
        work[slot] = Buffer(workCap[slot], D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        if (!work[slot]) workCap[slot] = 0;
    }
    bool moreTris = false;      // (the buffer is in its common state before each list: the first copy makes it a target)
    if (!builds.empty() && up[slot] && work[slot] && upAt[slot]) for (Build& b : builds) {
        Model& m = *b.m;
        Piece place = Take(b.info.ResultDataMaxSizeInBytes);
        if (!place.size) continue;
        memcpy(upAt[slot] + b.up, m.pos.data(), m.pos.size() * 4); memcpy(upAt[slot] + b.up + b.ib, m.idx.data(), m.idx.size() * 4);
        if (m.cuts) { memcpy(upAt[slot] + b.up + b.tri, m.tris.data(), m.tris.size() * 4); list->CopyBufferRegion(trisBuf, m.cut.at, up[slot], b.up + b.tri, m.tris.size() * 4); moreTris = true; std::vector<uint32_t>().swap(m.tris); }
        D3D12_RAYTRACING_GEOMETRY_DESC g[2];
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd = {};
        bd.Inputs = describe(m, up[slot]->GetGPUVirtualAddress() + b.up, b.ib, g);
        bd.DestAccelerationStructureData = blocks[place.block].r->GetGPUVirtualAddress() + place.at;
        bd.ScratchAccelerationStructureData = work[slot]->GetGPUVirtualAddress() + b.scratch;
        list->BuildRaytracingAccelerationStructure(&bd, 0, nullptr);
        m.blas = bd.DestAccelerationStructureData; m.place = place; m.bytes = place.size; blasBytes += m.bytes;
        sized[slot].push_back({b.handle, m.blas});
        m.pos.clear(); m.pos.shrink_to_fit(); m.idx.clear(); m.idx.shrink_to_fit();
    }
    if (moreTris) { D3D12_RESOURCE_BARRIER b = {}; b.Transition = {trisBuf, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}; list->ResourceBarrier(1, &b); }
    if (!newMasks.empty()) {
        if (!maskUp[slot]) maskUp[slot] = Buffer(kMaskBytes * kMasksAFrame, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        uint8_t* to = nullptr; const int most = std::min((int)newMasks.size(), kMasksAFrame);
        if (maskUp[slot] && SUCCEEDED(maskUp[slot]->Map(0, nullptr, (void**)&to))) {
            for (int k = 0; k < most; k++) {
                std::vector<uint8_t> a = std::move(newMasks[k].a); uint64_t at = k * kMaskBytes;
                for (int l = 0, side = kMaskSide; l < kMaskMips; l++, side /= 2) {
                    for (int y = 0; y < side; y++) memcpy(to + at + y * 256, &a[(size_t)y * side], side);
                    D3D12_TEXTURE_COPY_LOCATION s = {maskUp[slot], D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, d = {maskTex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
                    s.PlacedFootprint = {at, {DXGI_FORMAT_R8_UNORM, (UINT)side, (UINT)side, 1, 256}}; d.SubresourceIndex = l + newMasks[k].slot * kMaskMips; list->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
                    at += (std::max(side * 256, 512) + 511) & ~511; std::vector<uint8_t> half((size_t)(side / 2) * (side / 2));
                    for (int y = 0; y < side / 2; y++) for (int x = 0; x < side / 2; x++) half[(size_t)y * (side / 2) + x] = (uint8_t)((a[(size_t)y * 2 * side + x * 2] + a[(size_t)y * 2 * side + x * 2 + 1] + a[((size_t)y * 2 + 1) * side + x * 2] + a[((size_t)y * 2 + 1) * side + x * 2 + 1] + 2) / 4);
                    a.swap(half);
                }
            }
            maskUp[slot]->Unmap(0, nullptr); newMasks.erase(newMasks.begin(), newMasks.begin() + most);
            D3D12_RESOURCE_BARRIER b = {}; b.Transition = {maskTex, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}; list->ResourceBarrier(1, &b);
        }
    }
    if (!newPlants.empty()) {      // two a frame
        if (!plantUp[slot]) plantUp[slot] = Buffer(kPlantBytes * 2, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        uint8_t* to = nullptr; const int most = std::min((int)newPlants.size(), 2);
        if (plantUp[slot] && SUCCEEDED(plantUp[slot]->Map(0, nullptr, (void**)&to))) {
            for (int k = 0; k < most; k++) {
                std::vector<uint8_t> a = std::move(newPlants[k].a); uint64_t at = k * kPlantBytes;
                for (int l = 0, side = kPlantSide; l < kPlantMips; l++, side /= 2) {
                    const int row = std::max(side * 2, 256); for (int y = 0; y < side; y++) memcpy(to + at + (size_t)y * row, &a[(size_t)y * side * 2], side * 2);
                    D3D12_TEXTURE_COPY_LOCATION s = {plantUp[slot], D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, d = {plantTex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
                    s.PlacedFootprint = {at, {DXGI_FORMAT_R8G8_UNORM, (UINT)side, (UINT)side, 1, (UINT)row}}; d.SubresourceIndex = l + newPlants[k].slot * kPlantMips; list->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
                    at += (uint64_t)row * side; const int h2 = side / 2; std::vector<uint8_t> half((size_t)h2 * h2 * 2);
                    for (int y = 0; y < h2; y++) for (int x = 0; x < h2; x++) for (int c = 0; c < 2; c++) { const uint8_t *p = &a[((size_t)y * 2 * side + x * 2) * 2 + c], *q = p + side * 2; half[((size_t)y * h2 + x) * 2 + c] = (uint8_t)((p[0] + p[2] + q[0] + q[2] + 2) / 4); }
                    a.swap(half);
                }
            }
            plantUp[slot]->Unmap(0, nullptr); newPlants.erase(newPlants.begin(), newPlants.begin() + most);
            D3D12_RESOURCE_BARRIER b = {}; b.Transition = {plantTex, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}; list->ResourceBarrier(1, &b);
        }
    }
    if (!box && !plantAt.empty()) {      // the box all plants share: -1 to 1
        const D3D12_RAYTRACING_AABB one = {-1, -1, -1, 1, 1, 1}; void* to = nullptr; boxFrom = Buffer(sizeof one, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (boxFrom && SUCCEEDED(boxFrom->Map(0, nullptr, &to))) {
            memcpy(to, &one, sizeof one); boxFrom->Unmap(0, nullptr);
            D3D12_RAYTRACING_GEOMETRY_DESC g = {}; g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_PROCEDURAL_PRIMITIVE_AABBS; g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION; g.AABBs.AABBCount = 1; g.AABBs.AABBs = {boxFrom->GetGPUVirtualAddress(), sizeof one};
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd = {}; bd.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; bd.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE; bd.Inputs.NumDescs = 1; bd.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; bd.Inputs.pGeometryDescs = &g;
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pi = {}; dev->GetRaytracingAccelerationStructurePrebuildInfo(&bd.Inputs, &pi);
            box = Buffer(pi.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE); boxWork = Buffer(pi.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
            if (box && boxWork) { bd.DestAccelerationStructureData = box->GetGPUVirtualAddress(); bd.ScratchAccelerationStructureData = boxWork->GetGPUVirtualAddress(); list->BuildRaytracingAccelerationStructure(&bd, 0, nullptr); moved = true; }
        }
    }
    if (box) for (Model& m : models) if (m.plant >= 0) m.blas = box->GetGPUVirtualAddress();
    Perf::Get().Mark("rt-build", false);
    pending.erase(pending.begin(), pending.begin() + done);
    if (done || moved) {
        D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list->ResourceBarrier(1, &b);
    }
    if (!sized[slot].empty()) {
        if (!sizes[slot]) sizes[slot] = Buffer(64 * 8, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        if (!sizesRead[slot]) sizesRead[slot] = Buffer(64 * 8, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
        if (sizes[slot] && sizesRead[slot]) {
            std::vector<D3D12_GPU_VIRTUAL_ADDRESS> of;
            for (auto& s : sized[slot]) of.push_back(s.blas);
            D3D12_RESOURCE_BARRIER b = {}; b.Transition = {sizes[slot], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
            list->ResourceBarrier(1, &b);
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC pi = {sizes[slot]->GetGPUVirtualAddress(), D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE};
            list->EmitRaytracingAccelerationStructurePostbuildInfo(&pi, (UINT)of.size(), of.data());
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            list->ResourceBarrier(1, &b);
            list->CopyBufferRegion(sizesRead[slot], 0, sizes[slot], 0, of.size() * 8);
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
            list->ResourceBarrier(1, &b);
        } else sized[slot].clear();
    }

    // top level: one instance per entity whose model is built
    // the world does not move: the top level is rebuilt only when the set of casters changes
    uint64_t n = 0, hash = 1469598103934665603ull;
    for (auto& i : inst) {
        Model* m = Find(i.model);
        if (!m || !m->blas) continue;
        n++;
        hash = (hash ^ i.model) * 1099511628211ull;
        uint32_t t; memcpy(&t, &i.m[3], 4); hash = (hash ^ t) * 1099511628211ull;
        memcpy(&t, &i.m[7], 4); hash = (hash ^ t) * 1099511628211ull;
        memcpy(&t, &i.m[11], 4); hash = (hash ^ t) * 1099511628211ull;
    }
    bool rebuild = !tlas || moved || hash != lastHash;
    if (rebuild) {
    if (n + 1 > instCap[slot]) {
        Drop(instBuf[slot]);
        instCap[slot] = std::max<uint64_t>(4096, (n + 1) * 3 / 2);
        instBuf[slot] = Buffer(instCap[slot] * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    }
    D3D12_RAYTRACING_INSTANCE_DESC* id = nullptr;
    if (instBuf[slot] && SUCCEEDED(instBuf[slot]->Map(0, nullptr, (void**)&id))) {
    uint64_t k = 0;
    for (auto& i : inst) {
        Model* m = Find(i.model);
        if (!m || !m->blas) continue;
        D3D12_RAYTRACING_INSTANCE_DESC& d = id[k++];
        memcpy(d.Transform, i.m, 48);
        d.InstanceID = (UINT)(&i - inst.data()) & 0xFFFFFF; d.InstanceMask = 0xFF; d.InstanceContributionToHitGroupIndex = m->cuts ? (UINT)(m->cut.at / 16) : 0;      // (where its triangles with holes are)
        d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        d.AccelerationStructure = m->blas;
        if (m->plant >= 0) {      // the box around it: middle and radius
            const float* b = m->ball; d.InstanceContributionToHitGroupIndex = m->look;
            for (int r = 0; r < 3; r++) { const float* w = i.m + r * 4; d.Transform[r][3] = w[0] * b[0] + w[1] * b[1] + w[2] * b[2] + w[3]; for (int c = 0; c < 3; c++) d.Transform[r][c] = w[c] * b[3]; }
        }
    }
    instBuf[slot]->Unmap(0, nullptr);
    }
    }
    lastInstances = (int)n;
    g_card.tracedBlocks = 0; for (auto& b : blocks) g_card.tracedBlocks += b.size;
    g_card.tracedBlocks += upCap[0] + upCap[1] + workCap[0] + workCap[1];
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in = {};
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
    if (rebuild && instBuf[slot]) {
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        in.NumDescs = (UINT)n; in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; in.InstanceDescs = instBuf[slot]->GetGPUVirtualAddress();
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
    } else rebuild = false;
    if (info.ResultDataMaxSizeInBytes > tlasSize) {
        Drop(tlas); tlasSize = info.ResultDataMaxSizeInBytes * 3 / 2;
        tlas = Buffer(tlasSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    }
    if (info.ScratchDataSizeInBytes > scratchSize) {
        Drop(tlasScratch); scratchSize = info.ScratchDataSizeInBytes * 3 / 2;
        tlasScratch = Buffer(scratchSize, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    }
    if (tlas && tlasScratch) {
        if (rebuild) {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd = {};
            bd.Inputs = in; bd.DestAccelerationStructureData = tlas->GetGPUVirtualAddress(); bd.ScratchAccelerationStructureData = tlasScratch->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&bd, 0, nullptr);
            D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = tlas;
            list->ResourceBarrier(1, &b);
            lastHash = hash;
        }

        // shadow rays
        struct { float ivp[16]; float sun[4]; float cam[4]; uint32_t size[2]; uint32_t who; float pixel; } c = {}; c.pixel = pixel;
        static const bool who = getenv("TTPF_RT_WHO") != nullptr;
        c.who = who;
        memcpy(c.ivp, ivp, 64);
        memcpy(c.sun, sun, 12); memcpy(c.cam, cam, 12); c.cam[3] = maxDist;
        c.size[0] = w; c.size[1] = h;
        if (qheap) list->EndQuery(qheap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 3 + 1);
        list->SetComputeRootSignature(rootSig);
        list->SetDescriptorHeaps(1, &heap);
        list->SetPipelineState(pso);
        list->SetComputeRoot32BitConstants(0, 28, &c, 0);
        list->SetComputeRootShaderResourceView(1, tlas->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(3, trisBuf->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(2, heap->GetGPUDescriptorHandleForHeapStart());
        ID3D12Resource* t3[3] = {color12, depth12, direct12};
        D3D12_RESOURCE_BARRIER u[3] = {};
        for (int i = 0; i < 3; i++) u[i].Transition = {t3[i], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON, i ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
        list->ResourceBarrier(3, u);
        list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
        for (auto& b : u) std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(3, u);
        if (qheap) {
            list->EndQuery(qheap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 3 + 2);
            list->ResolveQueryData(qheap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 3, 3, qread, slot * 24);
        }
    }
    list->Close();
    ID3D12CommandList* lists[1] = {list};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence, ++fenceValue);
    slotFence[slot] = fenceValue;
}

} // namespace rt
