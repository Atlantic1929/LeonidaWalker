#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "d3d12_layer.h"
#include <d3d11shader.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>
#include <vector>

#ifdef DX12_DEBUG_COPY                                // testing aid: Microsoft's Direct3D 12 with its checks, from the folder D3D12dbg next to the program
extern "C" { __declspec(dllexport) extern const UINT D3D12SDKVersion = DX12_DEBUG_COPY; __declspec(dllexport) extern const char* D3D12SDKPath = ".\\D3D12dbg\\"; }
#endif

namespace dx12 {
Count g_count;
namespace {

// ============================================================ the card
constexpr int kBuffers = 3, kAhead = 2;              // pictures of the window; frames the program may be ahead of the card
constexpr int kCb = 11, kSrv = 64, kSmp = 8, kUav = 8, kGroups = kSrv / 8;
constexpr UINT kRing = 1000000, kSamplerRoom = 2048;
constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

ID3D12Device* dev = nullptr; ID3D12CommandQueue* queue = nullptr; ID3D12Fence* fence = nullptr; HANDLE event = nullptr; IDXGIAdapter* adapter = nullptr;
ID3D12InfoQueue* debugLog = nullptr;
ID3D12GraphicsCommandList *list = nullptr, *early = nullptr;      // the drawing; what has to be on the card before it (new textures and models)
uint64_t now = 1, seen = 0;                                      // what the lists being written will signal; what the card has done
std::atomic<uint64_t> born{0};                                             // numbers for shaders, states ...
Count count;
// Models and textures are made by the loading threads too: what they share with the drawing (memory, descriptors, the early list) is
// under this lock; what only the drawing touches is not
struct Lock { static CRITICAL_SECTION* At() { static CRITICAL_SECTION c; static bool made = [] { InitializeCriticalSectionAndSpinCount(&c, 4000); return true; }(); (void)made; return &c; } Lock() { EnterCriticalSection(At()); } ~Lock() { LeaveCriticalSection(At()); } };

void Note(const char* what, HRESULT hr = S_OK) {
    Lock one; static int said = 0; if (said++ > 200) return;
    static FILE* f = [] { char p[MAX_PATH]; const char* t = getenv("LOCALAPPDATA"); snprintf(p, sizeof p, "%s\\Temp\\leonidawalker_dx12.txt", t ? t : "."); return fopen(p, "w"); }();
    if (f) { fprintf(f, "%s (0x%08x)\n", what, (unsigned)hr); fflush(f); }
}
bool Fine(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return true;
    Note(what, hr == DXGI_ERROR_DEVICE_REMOVED && dev ? dev->GetDeviceRemovedReason() : hr); return false;
}
void Unused(const char* what) { Lock one; static std::map<std::string, int> once; if (!once[what]++) Note(what); }
template <class T> void Drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
struct Span { const char* what; uint64_t at, size; }; std::vector<Span> spans;      // (testing aid: where buffers lie)
// testing aid (TTPF_DX12_DRED): what the card was at when it gave up, and what memory it asked for
void LastWords() {
    ID3D12DeviceRemovedExtendedData1* x = nullptr; if (!getenv("TTPF_DX12_DRED") || FAILED(dev->QueryInterface(IID_PPV_ARGS(&x)))) return;
    char b[300]; D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 c = {}; D3D12_DRED_PAGE_FAULT_OUTPUT1 f = {};
    if (SUCCEEDED(x->GetAutoBreadcrumbsOutput1(&c))) for (auto* n = c.pHeadAutoBreadcrumbNode; n; n = n->pNext) {
        const UINT at = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0; if (at >= n->BreadcrumbCount) continue;
        snprintf(b, sizeof b, "list %s: %u of %u done", n->pCommandListDebugNameA ? n->pCommandListDebugNameA : "?", at, n->BreadcrumbCount); Note(b);
        for (UINT i = at > 12 ? at - 12 : 0; i < n->BreadcrumbCount && i < at + 6; i++) { snprintf(b, sizeof b, "  %s%u op %d", i == at ? "> " : "", i, (int)n->pCommandHistory[i]); Note(b); }
    }
    if (SUCCEEDED(x->GetPageFaultAllocationOutput1(&f))) {
        snprintf(b, sizeof b, "address %llx", (unsigned long long)f.PageFaultVA); Note(b); int k = 0;
        for (auto& s : spans) if (f.PageFaultVA + (64 << 20) >= s.at && f.PageFaultVA < s.at + s.size + (64 << 20)) { snprintf(b, sizeof b, "  %s %llx to %llx", s.what, (unsigned long long)s.at, (unsigned long long)(s.at + s.size)); Note(b); }
        for (auto* n = f.pHeadExistingAllocationNode; n && k++ < 12; n = n->pNext) { snprintf(b, sizeof b, "  there: type %d %s", (int)n->AllocationType, n->ObjectNameA ? n->ObjectNameA : ""); Note(b); }
        k = 0; for (auto* n = f.pHeadRecentFreedAllocationNode; n && k++ < 12; n = n->pNext) { snprintf(b, sizeof b, "  freed: type %d %s", (int)n->AllocationType, n->ObjectNameA ? n->ObjectNameA : ""); Note(b); }
    }
    x->Release();
}
uint64_t Done() {
    Lock one;    const uint64_t v = fence->GetCompletedValue(); if (v != UINT64_MAX) return seen = std::max(seen, v);
    static bool said = false; if (!said) { said = true; Note("the card gave up", dev->GetDeviceRemovedReason()); LastWords(); } return seen = now;      // nothing runs any more
}
void WaitFor(uint64_t v) {
    if (seen >= v || Done() >= v) return;
    LARGE_INTEGER a, b, hz; QueryPerformanceCounter(&a);
    fence->SetEventOnCompletion(v, event); WaitForSingleObject(event, 10000); Done();
    QueryPerformanceCounter(&b); QueryPerformanceFrequency(&hz); count.waited += (b.QuadPart - a.QuadPart) * 1000.0f / hz.QuadPart;
}

// ------------------------------------------------------------ memory: pieces of large blocks, given back when the card is done with them
struct Mem { int kind = -1, block = 0; uint64_t at = 0, size = 0, gpu = 0; uint8_t* cpu = nullptr; ID3D12Resource* buffer = nullptr; ID3D12Heap* heap = nullptr; };
enum { Local, Shared, Pictures, Large, Small };    // the card's, the computer's (both seen as buffers), the card's for textures (up to 64 KB; larger); constants (see below)
// A constant buffer is given to the card by its address alone: a shader that declares a larger one than is bound (vehicles: 53 KB, mostly 320 bytes
// bound) lets the card read on behind it. At the end of a block there was nothing, and the card gave up. Hence this much more after each block
constexpr uint64_t kBehind = 65536;                  // (no constant buffer is larger)
struct Room {
    D3D12_HEAP_TYPE type; bool pictures; uint64_t step, blockSize, alone;      // alone: from this size on a block of its own, so that what comes and goes leaves no holes
    struct Block { ID3D12Resource* buffer = nullptr; ID3D12Heap* heap = nullptr; uint8_t* cpu = nullptr; uint64_t gpu = 0, size = 0, most = 0; bool own = false; std::map<uint64_t, uint64_t> free; };
    std::vector<Block> blocks;
    bool Take(uint64_t size, int kind, Mem& m) {
        size = (size + step - 1) & ~(step - 1);
        if (size < alone) for (int i = 0; i < (int)blocks.size(); i++) {
            Block& b = blocks[i]; if (b.most < size) continue;
            uint64_t most = 0; auto best = b.free.end();
            for (auto it = b.free.begin(); it != b.free.end(); ++it) { most = std::max(most, it->second); if (it->second >= size && (best == b.free.end() || it->second < best->second)) { best = it; if (it->second == size) break; } }
            if (best == b.free.end()) { b.most = most; continue; }
            const uint64_t at = best->first, left = best->second - size; b.free.erase(best); if (left) b.free[at + size] = left;
            Fill(m, i, at, size, kind); return true;
        }
        Block b; b.size = size < alone ? std::max(blockSize, size) : size; b.own = size >= alone; D3D12_HEAP_PROPERTIES hp = {}; hp.Type = type;
        if (pictures) {
            D3D12_HEAP_DESC d = {}; d.SizeInBytes = b.size; d.Properties = hp; d.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
            if (!Fine(dev->CreateHeap(&d, IID_PPV_ARGS(&b.heap)), "a block for textures")) return false;
        } else {
            D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = b.size + kBehind; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (!Fine(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&b.buffer)), "a block for buffers")) return false;
            b.gpu = b.buffer->GetGPUVirtualAddress(); spans.push_back({type == D3D12_HEAP_TYPE_UPLOAD ? "shared" : "local", b.gpu, b.size}); if (type == D3D12_HEAP_TYPE_UPLOAD) { D3D12_RANGE none = {}; b.buffer->Map(0, &none, (void**)&b.cpu); }
        }
        if (b.size > size) b.free[size] = b.size - size; b.most = b.size - size;
        int i = 0; while (i < (int)blocks.size() && blocks[i].size) i++; if (i == (int)blocks.size()) blocks.emplace_back(); blocks[i] = std::move(b);
        Fill(m, i, 0, size, kind); return true;
    }
    void Fill(Mem& m, int i, uint64_t at, uint64_t size, int kind) { Block& b = blocks[i]; m = {kind, i, at, size, b.gpu + at, b.cpu ? b.cpu + at : nullptr, b.buffer, b.heap}; }
    void Give(const Mem& m) {
        Block& b = blocks[m.block]; auto it = b.free.emplace(m.at, m.size).first;
        if (auto n = std::next(it); n != b.free.end() && it->first + it->second == n->first) { it->second += n->second; b.free.erase(n); }
        if (it != b.free.begin()) if (auto p = std::prev(it); p->first + p->second == it->first) { p->second += it->second; b.free.erase(it); it = p; }
        b.most = std::max(b.most, it->second);
        if (it->second == b.size) { int empty = 0; for (auto& o : blocks) empty += o.size && o.free.size() == 1 && o.free.begin()->second == o.size; if (empty > 1 || b.own) Free(b); }      // one is kept
    }
    void Free(Block& b) { Drop(b.buffer); Drop(b.heap); b = Block(); }
};
Room rooms[4] = {{D3D12_HEAP_TYPE_DEFAULT, false, 256, 16 << 20, 4 << 20}, {D3D12_HEAP_TYPE_UPLOAD, false, 256, 16 << 20, 16 << 20}, {D3D12_HEAP_TYPE_DEFAULT, true, 4096, 4 << 20, 4 << 20}, {D3D12_HEAP_TYPE_DEFAULT, true, 65536, 32 << 20, 4 << 20}};
// Constants change with every other draw: 256 bytes times a power of two, from lists of free ones
struct { std::vector<Mem> free[8]; std::vector<Mem> slabs; } bits;
Mem TakeShared(uint64_t size) {
    Lock one;
    int k = 0; while (k < 8 && (256ull << k) < size) k++;
    Mem m; if (k == 8) { rooms[Shared].Take(size, Shared, m); return m; }
    auto& f = bits.free[k];
    if (f.empty()) {
        Mem slab; const uint64_t one = 256ull << k; if (!rooms[Shared].Take(std::max<uint64_t>(256 << 10, one * 16), Shared, slab)) return m;
        bits.slabs.push_back(slab); for (uint64_t at = slab.size; at >= one; at -= one) { Mem p = slab; p.kind = Small + k; p.at += at - one; p.gpu += at - one; p.cpu += at - one; p.size = one; f.push_back(p); }
    }
    m = f.back(); f.pop_back(); return m;
}
const bool debugLogs = getenv("TTPF_DX12_DEBUG") != nullptr;      // testing aid
void RoomNote() {
    char b[400]; int n = 0; for (auto& r : rooms) { uint64_t all = 0, free = 0, k = 0, pieces = 0; for (auto& x : r.blocks) if (x.size) { all += x.size; k++; for (auto& f : x.free) { free += f.second; pieces++; } } n += snprintf(b + n, sizeof b - n, "%llu MB in %llu blocks, free %llu in %llu | ", all >> 20, k, free >> 20, pieces); }
    Note(b);
}
std::deque<std::pair<uint64_t, Mem>> given; std::deque<std::pair<uint64_t, IUnknown*>> dropped;
void Later(Mem& m) { Lock one; if (m.kind >= 0) given.push_back({now, m}); m = Mem(); }
void Later(IUnknown* p) { Lock one; if (p) dropped.push_back({now, p}); }
void Collect() {
    Lock one; Done();
    while (!dropped.empty() && dropped.front().first <= seen) { dropped.front().second->Release(); dropped.pop_front(); }      // (first: a block goes after what lies in it)
    while (!given.empty() && given.front().first <= seen) { Mem& m = given.front().second; if (m.kind >= Small) bits.free[m.kind - Small].push_back(m); else rooms[m.kind].Give(m); given.pop_front(); }
}

// ------------------------------------------------------------ descriptors
struct Shelf {                                       // for views, not seen by shaders
    D3D12_DESCRIPTOR_HEAP_TYPE type; UINT step = 0; std::vector<ID3D12DescriptorHeap*> heaps; std::vector<SIZE_T> free;
    D3D12_CPU_DESCRIPTOR_HANDLE Take() {
        Lock one;
        if (free.empty()) {
            D3D12_DESCRIPTOR_HEAP_DESC d = {type, type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ? 4096u : 256u}; ID3D12DescriptorHeap* h = nullptr; if (!Fine(dev->CreateDescriptorHeap(&d, IID_PPV_ARGS(&h)), "descriptors")) return {};
            heaps.push_back(h); step = dev->GetDescriptorHandleIncrementSize(type); const SIZE_T p = h->GetCPUDescriptorHandleForHeapStart().ptr; for (UINT i = d.NumDescriptors; i-- > 0;) free.push_back(p + (SIZE_T)i * step);
        }
        const SIZE_T p = free.back(); free.pop_back(); return {p};
    }
    void Give(D3D12_CPU_DESCRIPTOR_HANDLE h) { Lock one; if (h.ptr) free.push_back(h.ptr); }
};
Shelf views = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV}, colours = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV}, depths = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV};
ID3D12DescriptorHeap *ring = nullptr, *samplers = nullptr; UINT ringStep = 0, samplerStep = 0, samplerUsed = 0; uint64_t ringAt = 0, ringDone = 0; std::deque<std::pair<uint64_t, uint64_t>> ringMarks;
D3D12_CPU_DESCRIPTOR_HANDLE ringCpu; D3D12_GPU_DESCRIPTOR_HANDLE ringGpu;
UINT TakeRing(UINT n) {                              // n in a row
    if (ringAt % kRing + n > kRing) ringAt += kRing - ringAt % kRing;
    while (ringAt + n - ringDone > kRing) {
        if (ringMarks.empty()) break;                // (a frame would have to use a million)
        WaitFor(ringMarks.front().first); ringDone = ringMarks.front().second; ringMarks.pop_front();
    }
    const UINT at = (UINT)(ringAt % kRing); ringAt += n; return at;
}
D3D12_CPU_DESCRIPTOR_HANDLE CpuAt(UINT i) { return {ringCpu.ptr + (SIZE_T)i * ringStep}; }
D3D12_GPU_DESCRIPTOR_HANDLE GpuAt(UINT i) { return {ringGpu.ptr + (UINT64)i * ringStep}; }

// ============================================================ things made by the device
struct Context; Context* ctx = nullptr; struct Maker; Maker* device = nullptr;
template <class I, class Up = ID3D11DeviceChild> struct Child : I {
    LONG refs = 1; virtual ~Child() {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** p) override {
        if (id == __uuidof(I) || id == __uuidof(Up) || id == __uuidof(ID3D11DeviceChild) || id == __uuidof(IUnknown)) { *p = this; InterlockedIncrement(&refs); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { const LONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** d) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
};
template <class I, D3D11_RESOURCE_DIMENSION kDim> struct Thing : Child<I, ID3D11Resource> {
    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* d) override { *d = kDim; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; }
};
ID3D12Resource* ReadBack(uint64_t size) {
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = std::max<uint64_t>(size, 256); d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* r = nullptr; Fine(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&r)), "a buffer to read back"); return r;
}

// A buffer gets a new place whenever it is written: what was drawn with the old contents keeps them
struct Buf final : Thing<ID3D11Buffer, D3D11_RESOURCE_DIMENSION_BUFFER> {
    D3D11_BUFFER_DESC d = {}; Mem mem; uint64_t shift = 0, version = 1; ID3D12Resource* back = nullptr; uint64_t written = 0;
    ~Buf() { Later(mem); Later(back); }
    void STDMETHODCALLTYPE GetDesc(D3D11_BUFFER_DESC* o) override { *o = d; }
    uint64_t Gpu() const { return mem.kind < 0 ? 0 : mem.gpu + shift; }
    bool Place(bool shared) {
        const uint64_t stride = d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED ? std::max(d.StructureByteStride, 1u) : 1, room = ((uint64_t)d.ByteWidth + (stride > 1 ? stride : 0) + 255) & ~255ull;      // a structure's place is a multiple of its size
        Lock one; Later(mem); if (shared) mem = TakeShared(room); else rooms[Local].Take(room, Local, mem);
        shift = mem.kind < 0 ? 0 : (stride - mem.at % stride) % stride; version++; return mem.kind >= 0;
    }
    void Fill(const void* data, bool shared);
};
struct Image {
    ID3D12Resource* res = nullptr; ID3D12Resource* more[kBuffers] = {}; Mem mem; D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    bool still = false, cube = false, volume = false;      // still: only ever read by shaders (and filled); its state is kRead whenever a draw is written
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; UINT w = 0, h = 0, deep = 1, mips = 1, layers = 1, samples = 1; uint64_t used = 0;      // used: the last lists that draw with it
    ID3D12Resource* back = nullptr; uint64_t written = 0; std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> feet;      // to be read by the program
    ~Image() { if (!more[0]) Later(res); Later(mem); Later(back); }
};
struct Tex2 final : Thing<ID3D11Texture2D, D3D11_RESOURCE_DIMENSION_TEXTURE2D> { D3D11_TEXTURE2D_DESC d = {}; Image img; void STDMETHODCALLTYPE GetDesc(D3D11_TEXTURE2D_DESC* o) override { *o = d; } };
struct Tex3 final : Thing<ID3D11Texture3D, D3D11_RESOURCE_DIMENSION_TEXTURE3D> { D3D11_TEXTURE3D_DESC d = {}; Image img; void STDMETHODCALLTYPE GetDesc(D3D11_TEXTURE3D_DESC* o) override { *o = d; } };
Image* ImageOf(ID3D11Resource* r) { D3D11_RESOURCE_DIMENSION k; r->GetType(&k); return k == D3D11_RESOURCE_DIMENSION_TEXTURE2D ? &static_cast<Tex2*>(r)->img : k == D3D11_RESOURCE_DIMENSION_TEXTURE3D ? &static_cast<Tex3*>(r)->img : nullptr; }
Buf* BufOf(ID3D11Resource* r) { D3D11_RESOURCE_DIMENSION k; r->GetType(&k); return k == D3D11_RESOURCE_DIMENSION_BUFFER ? static_cast<Buf*>(r) : nullptr; }

template <class I> struct View : Child<I, ID3D11View> { ID3D11Resource* of = nullptr; Image* img = nullptr; ~View() { if (of) of->Release(); } void STDMETHODCALLTYPE GetResource(ID3D11Resource** r) override { *r = of; of->AddRef(); } };
struct Srv final : View<ID3D11ShaderResourceView> {
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {}; Buf* buf = nullptr; uint64_t version = 0; D3D12_CPU_DESCRIPTOR_HANDLE at = {};
    ~Srv() { views.Give(at); }
    void STDMETHODCALLTYPE GetDesc(D3D11_SHADER_RESOURCE_VIEW_DESC* o) override { *o = d; }
    bool Ready();                                    // describes the buffer where it lies now
};
struct Uav final : View<ID3D11UnorderedAccessView> { D3D12_CPU_DESCRIPTOR_HANDLE at = {}; ~Uav() { views.Give(at); } void STDMETHODCALLTYPE GetDesc(D3D11_UNORDERED_ACCESS_VIEW_DESC* o) override { *o = {}; } };
struct Rtv final : View<ID3D11RenderTargetView> { D3D12_CPU_DESCRIPTOR_HANDLE at[kBuffers] = {}; DXGI_FORMAT format; ~Rtv() { for (auto& a : at) colours.Give(a); } void STDMETHODCALLTYPE GetDesc(D3D11_RENDER_TARGET_VIEW_DESC* o) override { *o = {}; } };
struct Dsv final : View<ID3D11DepthStencilView> { D3D12_CPU_DESCRIPTOR_HANDLE at = {}; DXGI_FORMAT format; ~Dsv() { depths.Give(at); } void STDMETHODCALLTYPE GetDesc(D3D11_DEPTH_STENCIL_VIEW_DESC* o) override { *o = {}; } };
struct Code {
    std::vector<uint8_t> code; uint64_t id = ++born, srvs = 0; uint32_t cbs = 0, smps = 0; uint8_t kind[kSrv] = {};      // which slots it reads; what lies there
    Code(const void* p, SIZE_T n) : code((const uint8_t*)p, (const uint8_t*)p + n) {
        ID3D11ShaderReflection* r = nullptr; D3D11_SHADER_DESC d = {};
        if (!Fine(D3DReflect(p, n, __uuidof(ID3D11ShaderReflection), (void**)&r), "a shader's slots")) { srvs = ~0ull; cbs = (1 << kCb) - 1; smps = 1; memset(kind, D3D_SRV_DIMENSION_TEXTURE2D, sizeof kind); return; }
        r->GetDesc(&d);
        for (UINT i = 0; i < d.BoundResources; i++) {
            D3D11_SHADER_INPUT_BIND_DESC b; if (FAILED(r->GetResourceBindingDesc(i, &b))) continue;
            for (UINT k = b.BindPoint; k < b.BindPoint + b.BindCount; k++) switch (b.Type) {
                case D3D_SIT_CBUFFER: if (k < kCb) cbs |= 1u << k; else Note("a constant buffer beyond the slots"); break;
                case D3D_SIT_SAMPLER: if (k < kSmp) smps |= 1u << k; break;
                case D3D_SIT_TBUFFER: case D3D_SIT_TEXTURE: if (k < kSrv) { srvs |= 1ull << k; kind[k] = (uint8_t)b.Dimension; } break;
                case D3D_SIT_STRUCTURED: case D3D_SIT_BYTEADDRESS: if (k < kSrv) { srvs |= 1ull << k; kind[k] = 100; } break;
                default: break;
            }
        }
        r->Release();
    }
};
struct Vs final : Child<ID3D11VertexShader> { Code c; Vs(const void* p, SIZE_T n) : c(p, n) {} };
struct Ps final : Child<ID3D11PixelShader> { Code c; Ps(const void* p, SIZE_T n) : c(p, n) {} };
struct Hs final : Child<ID3D11HullShader> { Code c; Hs(const void* p, SIZE_T n) : c(p, n) {} };
struct Ds final : Child<ID3D11DomainShader> { Code c; Ds(const void* p, SIZE_T n) : c(p, n) {} };
struct Cs final : Child<ID3D11ComputeShader> { Code c; ID3D12PipelineState* pso = nullptr; Cs(const void* p, SIZE_T n) : c(p, n) {} ~Cs() { Later(pso); } };
struct Layout final : Child<ID3D11InputLayout> { std::vector<D3D12_INPUT_ELEMENT_DESC> e; std::deque<std::string> names; uint64_t id = ++born; };
template <class I, class D> struct State : Child<I> { D d; uint64_t id = ++born; State(const D& x) : d(x) {} void STDMETHODCALLTYPE GetDesc(D* o) override { *o = d; } };
using Blend = State<ID3D11BlendState, D3D11_BLEND_DESC>; using Raster = State<ID3D11RasterizerState, D3D11_RASTERIZER_DESC>; using Depth = State<ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC>; using Sampler = State<ID3D11SamplerState, D3D11_SAMPLER_DESC>;
constexpr UINT kStamps = 1024, kStats = 64;
ID3D12QueryHeap *stampHeap = nullptr, *statHeap = nullptr; ID3D12Resource *stampBack = nullptr, *statBack = nullptr; uint64_t* stampAt = nullptr; uint8_t* statAt = nullptr; UINT stampNext = 0, statNext = 0;
struct Query final : Child<ID3D11Query, ID3D11Asynchronous> {
    D3D11_QUERY_DESC d; UINT at = 0; uint64_t when = 0;
    UINT STDMETHODCALLTYPE GetDataSize() override { return 0; }
    void STDMETHODCALLTYPE GetDesc(D3D11_QUERY_DESC* o) override { *o = d; }
};

// ============================================================ writing the lists
std::vector<D3D12_RESOURCE_BARRIER> walls;           // barriers not written yet
uint64_t epoch = 1;                                  // moves on when something that is drawn to changes its use
void Wall(std::vector<D3D12_RESOURCE_BARRIER>& to, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b, UINT sub = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER w = {}; w.Transition = {r, sub, a, b}; to.push_back(w);
}
void Need(Image& m, D3D12_RESOURCE_STATES s) {
    m.used = now; if (m.state == s) return;
    Wall(walls, m.res, m.state, s); m.state = s; if (!m.still) epoch++;
}
void Build() { if (walls.empty()) return; list->ResourceBarrier((UINT)walls.size(), walls.data()); count.barriers += (int)walls.size(); walls.clear(); }
bool earlyUsed = false;
void Buf::Fill(const void* data, bool shared) {
    if (!Place(shared)) return;
    if (shared) { memcpy(mem.cpu + shift, data, d.ByteWidth); return; }
    Mem t = TakeShared(d.ByteWidth); if (t.kind < 0) return; memcpy(t.cpu, data, d.ByteWidth);
    Lock one; early->CopyBufferRegion(mem.buffer, mem.at + shift, t.buffer, t.at, d.ByteWidth); earlyUsed = true; Later(t);
}
UINT BlockOf(DXGI_FORMAT f) { return (f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM) || (f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB) ? 4 : 1; }
// Texels into a texture. When the lists being written have not used it yet they get there before all drawing
void Put(Image& m, UINT first, UINT n, const D3D11_SUBRESOURCE_DATA* s, const D3D11_BOX* box) {
    D3D12_RESOURCE_DESC rd = m.res->GetDesc(); const bool before = m.used != now; ID3D12GraphicsCommandList* to = before ? early : list;
    struct Part { Mem t; D3D12_PLACED_SUBRESOURCE_FOOTPRINT f; UINT sub; }; std::vector<Part> parts;
    for (UINT i = 0; i < n; i++) {
        const UINT sub = first + i; if (box) { rd.Width = box->right - box->left; rd.Height = box->bottom - box->top; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Alignment = 0; }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT f; UINT rows; UINT64 row, size; dev->GetCopyableFootprints(&rd, box ? 0 : sub, 1, 0, &f, &rows, &row, &size);
        Mem t = TakeShared(size + 512); if (t.kind < 0) break; const uint64_t shift = (512 - t.at % 512) % 512;
        for (UINT z = 0; z < f.Footprint.Depth; z++) for (UINT y = 0; y < rows; y++)
            memcpy(t.cpu + shift + ((size_t)z * rows + y) * f.Footprint.RowPitch, (const uint8_t*)s[i].pSysMem + (size_t)z * s[i].SysMemSlicePitch + (size_t)y * s[i].SysMemPitch, (size_t)row);
        f.Offset = t.at + shift; parts.push_back({t, f, sub});
    }
    Lock one; std::vector<D3D12_RESOURCE_BARRIER> w;
    if (before) { if (m.state != D3D12_RESOURCE_STATE_COPY_DEST) { Wall(w, m.res, m.state, D3D12_RESOURCE_STATE_COPY_DEST); early->ResourceBarrier(1, w.data()); } earlyUsed = true; } else { Need(m, D3D12_RESOURCE_STATE_COPY_DEST); Build(); }
    for (Part& p : parts) {
        D3D12_TEXTURE_COPY_LOCATION a = {m.res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, b = {p.t.buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}; a.SubresourceIndex = p.sub; b.PlacedFootprint = p.f;
        to->CopyTextureRegion(&a, box ? box->left : 0, box ? box->top : 0, 0, &b, nullptr); Later(p.t);
    }
    if (before) { w.clear(); Wall(w, m.res, D3D12_RESOURCE_STATE_COPY_DEST, kRead); early->ResourceBarrier(1, w.data()); m.state = kRead; } else if (m.still) Need(m, kRead);
}

ID3D12RootSignature *splitRoot = nullptr, *drawRoot = nullptr, *workRoot = nullptr, *mipRoot = nullptr; ID3D12PipelineState* mipPso = nullptr; Mem nothing;      // nothing: zeros, for constant buffers that are not there
// the slots of the root signature for drawing
enum { rPsCb = 0, rVsCb = kCb, rPsSrv = 2 * kCb, rVsSrv = rPsSrv + kGroups, rPsSmp = rVsSrv + kGroups, rVsSmp, rHsCb, rCount };      // with triangles split (splitRoot) the vertex shader's places are the domain shader's, and the hull shader has one buffer, kHsCb
ID3D12RootSignature* MakeRoot(const std::vector<D3D12_ROOT_PARAMETER>& p, D3D12_ROOT_SIGNATURE_FLAGS flags, const D3D12_STATIC_SAMPLER_DESC* s = nullptr) {
    D3D12_ROOT_SIGNATURE_DESC d = {(UINT)p.size(), p.data(), s ? 1u : 0u, s, flags}; ID3DBlob *b = nullptr, *e = nullptr; ID3D12RootSignature* r = nullptr;
    if (Fine(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e), "a root signature")) Fine(dev->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&r)), "a root signature (2)");
    else if (e) Note((const char*)e->GetBufferPointer());
    Drop(b); Drop(e); return r;
}
struct Pair { ID3D12CommandAllocator *a = nullptr, *b = nullptr; uint64_t after = 0; }; std::deque<Pair> pairs; Pair pair;
void Open() {
    if (!pairs.empty() && pairs.front().after <= Done()) { pair = pairs.front(); pairs.pop_front(); pair.a->Reset(); pair.b->Reset(); }
    else { dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&pair.a)); dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&pair.b)); }
    ID3D12DescriptorHeap* h[2] = {ring, samplers};
    if (!list) { dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, pair.a, nullptr, IID_PPV_ARGS(&list)); dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, pair.b, nullptr, IID_PPV_ARGS(&early)); }
    else { list->Reset(pair.a, nullptr); early->Reset(pair.b, nullptr); }
    list->SetDescriptorHeaps(2, h); early->SetDescriptorHeaps(2, h); list->SetGraphicsRootSignature(drawRoot); list->SetComputeRootSignature(workRoot); earlyUsed = false;
}
void Listen() {                                      // what the debug layer says
    if (!debugLog) return; const UINT64 n = debugLog->GetNumStoredMessages();
    for (UINT64 i = 0; i < n; i++) { SIZE_T len = 0; debugLog->GetMessage(i, nullptr, &len); std::vector<char> b(len); auto* m = (D3D12_MESSAGE*)b.data(); if (SUCCEEDED(debugLog->GetMessage(i, m, &len))) Note(m->pDescription, (HRESULT)m->ID); }
    debugLog->ClearStoredMessages();
}
void AllAgain();
void Submit() {
    Lock one;
    Build();
    if (earlyUsed) { early->Close(); ID3D12CommandList* l = early; queue->ExecuteCommandLists(1, &l); } else early->Close();
    if (!Fine(list->Close(), "closing the list")) Listen(); ID3D12CommandList* l = list; queue->ExecuteCommandLists(1, &l);
    Fine(queue->Signal(fence, now), "signal"); pair.after = now; pairs.push_back(pair); ringMarks.push_back({now, ringAt}); now++; count.submits++;
    while (!ringMarks.empty() && ringMarks.front().first <= seen) { ringDone = ringMarks.front().second; ringMarks.pop_front(); }
    Listen(); Collect(); Open(); AllAgain();
}

bool Srv::Ready() {
    if (!buf) return true;
    if (version == buf->version) return buf->mem.kind >= 0;
    if (buf->mem.kind < 0) return false;
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.ViewDimension = D3D12_SRV_DIMENSION_BUFFER; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; const uint64_t at0 = buf->mem.at + buf->shift;
    if (buf->d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) { const UINT st = buf->d.StructureByteStride; v.Buffer = {at0 / st, buf->d.ByteWidth / st, st}; if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER && d.Buffer.NumElements) { v.Buffer.FirstElement += d.Buffer.FirstElement; v.Buffer.NumElements = d.Buffer.NumElements; } }
    else {
        const UINT size = d.Format == DXGI_FORMAT_R32G32B32A32_FLOAT || d.Format == DXGI_FORMAT_R32G32B32A32_UINT ? 16 : d.Format == DXGI_FORMAT_R32G32_FLOAT || d.Format == DXGI_FORMAT_R32G32_UINT || d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : d.Format == DXGI_FORMAT_R16_UINT || d.Format == DXGI_FORMAT_R16_FLOAT ? 2 : 4;
        v.Format = d.Format; v.Buffer = {at0 / size + d.Buffer.FirstElement, d.Buffer.NumElements};
    }
    dev->CreateShaderResourceView(buf->mem.buffer, &v, at); version = buf->version; return true;
}

// ============================================================ the context
constexpr UINT kHsCb = 9;
struct PipeKey { uint64_t vs, hs, ds5, ps, layout, blend, raster, depth; DXGI_FORMAT rt[8], ds; UINT n, samples, mask, topology; bool operator==(const PipeKey& o) const { return !memcmp(this, &o, sizeof o); } };
struct PipeHash { size_t operator()(const PipeKey& k) const { const uint64_t* p = (const uint64_t*)&k; uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < sizeof k / 8; i++) { h = (h ^ p[i]) * 1099511628211ull; h ^= h >> 32; } return (size_t)h; } };
static_assert(sizeof(PipeKey) % 8 == 0);
struct Bound { Buf* cb[14] = {}; Srv* srv[kSrv] = {}; Sampler* smp[kSmp] = {}; Code* code = nullptr; uint32_t cbNew = ~0u; uint64_t srvNew = ~0ull; bool smpNew = true; uint64_t epoch = 0; };

struct Context final : ID3D11DeviceContext {
    LONG refs = 1;
    Bound v, p, c, h, d; Hs* hs = nullptr; Ds* dom = nullptr; ID3D12RootSignature* root = nullptr; Vs* vs = nullptr; Ps* ps = nullptr; Cs* cs = nullptr; Uav* uav[kUav] = {};
    Layout* layout = nullptr; Blend* blend = nullptr; Raster* raster = nullptr; Depth* depth = nullptr; float factor[4] = {1, 1, 1, 1}; UINT mask = ~0u, stencil = 0;
    Rtv* rt[8] = {}; UINT rtN = 0; Dsv* ds = nullptr;
    Buf* vb[8] = {}; UINT vbStride[8] = {}, vbAt[8] = {}; Buf* ib = nullptr; DXGI_FORMAT ibFormat = DXGI_FORMAT_R16_UINT; UINT ibAt = 0; D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    D3D11_VIEWPORT port[8] = {}; UINT ports = 0; D3D11_RECT cut[8] = {}; UINT cuts = 0;
    bool pipeNew = true, rtNew = true, vbNew = true, ibNew = true, topoNew = true, portNew = true, cutNew = true, factorNew = true; uint64_t rtEpoch = 0;
    std::unordered_map<PipeKey, ID3D12PipelineState*, PipeHash> pipes; ID3D12PipelineState* pipe = nullptr; std::unordered_map<uint64_t, UINT> samplerSets;
    D3D12_CPU_DESCRIPTOR_HANDLE none[16] = {};       // empty views, by what the shader expects

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** o) override { if (id == __uuidof(ID3D11DeviceContext) || id == __uuidof(ID3D11DeviceChild) || id == __uuidof(IUnknown)) { *o = this; refs++; return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }      // (goes with Shutdown)
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** d) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
#define UNUSED_CONTEXT
#include "d3d12_unused.inl"
#undef UNUSED_CONTEXT

    template <class T> static bool Swap(T*& at, T* to) { if (at == to) return false; if (to) to->AddRef(); if (at) at->Release(); at = to; return true; }
    static void SetCb(Bound& b, UINT s, UINT n, ID3D11Buffer* const* x) { for (UINT i = 0; i < n && s + i < 14; i++) if (Swap(b.cb[s + i], static_cast<Buf*>(x ? x[i] : nullptr))) b.cbNew |= 1u << (s + i); }
    static void SetSrv(Bound& b, UINT s, UINT n, ID3D11ShaderResourceView* const* x) { for (UINT i = 0; i < n && s + i < kSrv; i++) if (Swap(b.srv[s + i], static_cast<Srv*>(x ? x[i] : nullptr))) b.srvNew |= 1ull << (s + i); }
    static void SetSmp(Bound& b, UINT s, UINT n, ID3D11SamplerState* const* x) { for (UINT i = 0; i < n && s + i < kSmp; i++) if (Swap(b.smp[s + i], static_cast<Sampler*>(x ? x[i] : nullptr))) b.smpNew = true; }
    template <class S, class I> static void SetCode(Bound& b, S*& at, I* to) { if (!Swap(at, static_cast<S*>(to))) return; b.code = at ? &at->c : nullptr; b.cbNew = ~0u; b.srvNew = ~0ull; b.smpNew = true; }
    void STDMETHODCALLTYPE VSSetConstantBuffers(UINT s, UINT n, ID3D11Buffer* const* x) override { SetCb(v, s, n, x); }
    void STDMETHODCALLTYPE PSSetConstantBuffers(UINT s, UINT n, ID3D11Buffer* const* x) override { SetCb(p, s, n, x); }
    void STDMETHODCALLTYPE CSSetConstantBuffers(UINT s, UINT n, ID3D11Buffer* const* x) override { SetCb(c, s, n, x); }
    void STDMETHODCALLTYPE VSSetShaderResources(UINT s, UINT n, ID3D11ShaderResourceView* const* x) override { SetSrv(v, s, n, x); }
    void STDMETHODCALLTYPE PSSetShaderResources(UINT s, UINT n, ID3D11ShaderResourceView* const* x) override { SetSrv(p, s, n, x); }
    void STDMETHODCALLTYPE CSSetShaderResources(UINT s, UINT n, ID3D11ShaderResourceView* const* x) override { SetSrv(c, s, n, x); }
    void STDMETHODCALLTYPE VSSetSamplers(UINT s, UINT n, ID3D11SamplerState* const* x) override { SetSmp(v, s, n, x); }
    void STDMETHODCALLTYPE PSSetSamplers(UINT s, UINT n, ID3D11SamplerState* const* x) override { SetSmp(p, s, n, x); }
    void STDMETHODCALLTYPE CSSetSamplers(UINT s, UINT n, ID3D11SamplerState* const* x) override { SetSmp(c, s, n, x); }
    void STDMETHODCALLTYPE VSSetShader(ID3D11VertexShader* x, ID3D11ClassInstance* const*, UINT) override { SetCode(v, vs, x); pipeNew = true; }
    void STDMETHODCALLTYPE PSSetShader(ID3D11PixelShader* x, ID3D11ClassInstance* const*, UINT) override { SetCode(p, ps, x); pipeNew = true; }
    void STDMETHODCALLTYPE CSSetShader(ID3D11ComputeShader* x, ID3D11ClassInstance* const*, UINT) override { SetCode(c, cs, x); }
    void STDMETHODCALLTYPE GSSetShader(ID3D11GeometryShader* x, ID3D11ClassInstance* const*, UINT) override { if (x) Unused("GSSetShader"); }
    void STDMETHODCALLTYPE HSSetShader(ID3D11HullShader* x, ID3D11ClassInstance* const*, UINT) override { if (x == hs) return; SetCode(h, hs, x); pipeNew = true; }
    void STDMETHODCALLTYPE DSSetShader(ID3D11DomainShader* x, ID3D11ClassInstance* const*, UINT) override { if (x == dom) return; SetCode(d, dom, x); pipeNew = true; }
    void STDMETHODCALLTYPE HSSetConstantBuffers(UINT s, UINT n, ID3D11Buffer* const* x) override { SetCb(h, s, n, x); }
    void STDMETHODCALLTYPE DSSetConstantBuffers(UINT s, UINT n, ID3D11Buffer* const* x) override { SetCb(d, s, n, x); }
    void STDMETHODCALLTYPE DSSetShaderResources(UINT s, UINT n, ID3D11ShaderResourceView* const* x) override { SetSrv(d, s, n, x); }
    void STDMETHODCALLTYPE DSSetSamplers(UINT s, UINT n, ID3D11SamplerState* const* x) override { SetSmp(d, s, n, x); }
    void STDMETHODCALLTYPE CSSetUnorderedAccessViews(UINT s, UINT n, ID3D11UnorderedAccessView* const* x, const UINT*) override { for (UINT i = 0; i < n && s + i < kUav; i++) Swap(uav[s + i], static_cast<Uav*>(x ? x[i] : nullptr)); }
    void STDMETHODCALLTYPE IASetInputLayout(ID3D11InputLayout* x) override { if (Swap(layout, static_cast<Layout*>(x))) pipeNew = true; }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT s, UINT n, ID3D11Buffer* const* x, const UINT* st, const UINT* of) override {
        for (UINT i = 0; i < n && s + i < 8; i++) { const UINT a = st ? st[i] : 0, b = of ? of[i] : 0; if (Swap(vb[s + i], static_cast<Buf*>(x ? x[i] : nullptr)) || vbStride[s + i] != a || vbAt[s + i] != b) { vbStride[s + i] = a; vbAt[s + i] = b; vbNew = true; } }
    }
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D11Buffer* x, DXGI_FORMAT f, UINT at) override { if (Swap(ib, static_cast<Buf*>(x)) || f != ibFormat || at != ibAt) { ibFormat = f; ibAt = at; ibNew = true; } }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY t) override { if (t != topology) { topology = t; topoNew = pipeNew = true; } }
    void STDMETHODCALLTYPE OMSetBlendState(ID3D11BlendState* x, const FLOAT f[4], UINT m) override {
        const float one[4] = {1, 1, 1, 1}; if (!f) f = one; if (memcmp(f, factor, 16)) { memcpy(factor, f, 16); factorNew = true; }
        if (Swap(blend, static_cast<Blend*>(x)) || m != mask) { mask = m; pipeNew = true; }
    }
    void STDMETHODCALLTYPE OMSetDepthStencilState(ID3D11DepthStencilState* x, UINT r) override { if (r != stencil) { stencil = r; factorNew = true; } if (Swap(depth, static_cast<Depth*>(x))) pipeNew = true; }
    void STDMETHODCALLTYPE RSSetState(ID3D11RasterizerState* x) override { if (Swap(raster, static_cast<Raster*>(x))) pipeNew = cutNew = true; }
    void STDMETHODCALLTYPE RSSetViewports(UINT n, const D3D11_VIEWPORT* x) override { ports = std::min(n, 8u); if (n) memcpy(port, x, ports * sizeof *x); portNew = true; }
    void STDMETHODCALLTYPE RSSetScissorRects(UINT n, const D3D11_RECT* x) override { cuts = std::min(n, 8u); if (n) memcpy(cut, x, cuts * sizeof *x); cutNew = true; }
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT n, ID3D11RenderTargetView* const* x, ID3D11DepthStencilView* z) override {
        bool other = false; for (UINT i = 0; i < 8; i++) other |= Swap(rt[i], static_cast<Rtv*>(i < n && x ? x[i] : nullptr)); other |= Swap(ds, static_cast<Dsv*>(z)); rtN = 0; for (UINT i = 0; i < 8; i++) if (rt[i]) rtN = i + 1;
        if (other) { rtNew = pipeNew = true; epoch++; }
    }

    template <class T, class I> static void Give(T* const* from, I** to, UINT n) { if (to) for (UINT i = 0; i < n; i++) { to[i] = from[i]; if (from[i]) from[i]->AddRef(); } }
    void STDMETHODCALLTYPE VSGetConstantBuffers(UINT s, UINT n, ID3D11Buffer** o) override { Give(v.cb + s, o, n); }
    void STDMETHODCALLTYPE PSGetConstantBuffers(UINT s, UINT n, ID3D11Buffer** o) override { Give(p.cb + s, o, n); }
    void STDMETHODCALLTYPE PSGetShaderResources(UINT s, UINT n, ID3D11ShaderResourceView** o) override { Give(p.srv + s, o, n); }
    void STDMETHODCALLTYPE PSGetSamplers(UINT s, UINT n, ID3D11SamplerState** o) override { Give(p.smp + s, o, n); }
    void STDMETHODCALLTYPE PSGetShader(ID3D11PixelShader** o, ID3D11ClassInstance**, UINT* n) override { Give(&ps, o, 1); if (n) *n = 0; }
    void STDMETHODCALLTYPE VSGetShader(ID3D11VertexShader** o, ID3D11ClassInstance**, UINT* n) override { Give(&vs, o, 1); if (n) *n = 0; }
    void STDMETHODCALLTYPE GSGetShader(ID3D11GeometryShader** o, ID3D11ClassInstance**, UINT* n) override { *o = nullptr; if (n) *n = 0; }
    void STDMETHODCALLTYPE IAGetInputLayout(ID3D11InputLayout** o) override { Give(&layout, o, 1); }
    void STDMETHODCALLTYPE IAGetVertexBuffers(UINT s, UINT n, ID3D11Buffer** o, UINT* st, UINT* of) override { Give(vb + s, o, n); for (UINT i = 0; i < n; i++) { if (st) st[i] = vbStride[s + i]; if (of) of[i] = vbAt[s + i]; } }
    void STDMETHODCALLTYPE IAGetIndexBuffer(ID3D11Buffer** o, DXGI_FORMAT* f, UINT* at) override { Give(&ib, o, 1); if (f) *f = ibFormat; if (at) *at = ibAt; }
    void STDMETHODCALLTYPE IAGetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY* o) override { *o = topology; }
    void STDMETHODCALLTYPE OMGetRenderTargets(UINT n, ID3D11RenderTargetView** o, ID3D11DepthStencilView** z) override { Give(rt, o, n); Give(&ds, z, 1); }
    void STDMETHODCALLTYPE OMGetBlendState(ID3D11BlendState** o, FLOAT f[4], UINT* m) override { Give(&blend, o, 1); if (f) memcpy(f, factor, 16); if (m) *m = mask; }
    void STDMETHODCALLTYPE OMGetDepthStencilState(ID3D11DepthStencilState** o, UINT* r) override { Give(&depth, o, 1); if (r) *r = stencil; }
    void STDMETHODCALLTYPE RSGetState(ID3D11RasterizerState** o) override { Give(&raster, o, 1); }
    void STDMETHODCALLTYPE RSGetViewports(UINT* n, D3D11_VIEWPORT* o) override { if (o) { const UINT k = std::min(*n, ports); memcpy(o, port, k * sizeof *o); for (UINT i = k; i < *n; i++) o[i] = {}; } *n = ports; }
    void STDMETHODCALLTYPE RSGetScissorRects(UINT* n, D3D11_RECT* o) override { if (o) { const UINT k = std::min(*n, cuts); memcpy(o, cut, k * sizeof *o); for (UINT i = k; i < *n; i++) o[i] = {}; } *n = cuts; }
    D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE GetType() override { return D3D11_DEVICE_CONTEXT_IMMEDIATE; }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }
    void STDMETHODCALLTYPE Flush() override { Submit(); }
    void STDMETHODCALLTYPE ClearState() override {
        for (Bound* b : {&v, &p, &c}) { for (auto& x : b->cb) Swap(x, (Buf*)nullptr); for (auto& x : b->srv) Swap(x, (Srv*)nullptr); for (auto& x : b->smp) Swap(x, (Sampler*)nullptr); b->code = nullptr; }
        Swap(vs, (Vs*)nullptr); Swap(ps, (Ps*)nullptr); Swap(cs, (Cs*)nullptr); for (auto& x : uav) Swap(x, (Uav*)nullptr); Swap(layout, (Layout*)nullptr); Swap(blend, (Blend*)nullptr); Swap(raster, (Raster*)nullptr); Swap(depth, (Depth*)nullptr);
        for (auto& x : rt) Swap(x, (Rtv*)nullptr); rtN = 0; Swap(ds, (Dsv*)nullptr); for (auto& x : vb) Swap(x, (Buf*)nullptr); Swap(ib, (Buf*)nullptr); ports = cuts = 0; mask = ~0u; Again();
    }
    void Again() { root = drawRoot; for (Bound* b : {&v, &p, &c, &h, &d}) { b->cbNew = ~0u; b->srvNew = ~0ull; b->smpNew = true; } pipeNew = rtNew = vbNew = ibNew = topoNew = portNew = cutNew = factorNew = true; pipe = nullptr; }
    void Moved(Buf* b) {                             // a buffer lies somewhere else now
        for (Bound* s : {&v, &p, &c, &h, &d}) for (int i = 0; i < 14; i++) if (s->cb[i] == b) s->cbNew |= 1u << i;
        if (b->d.BindFlags & D3D11_BIND_SHADER_RESOURCE) for (Bound* s : {&v, &p, &c, &h, &d}) for (int i = 0; i < kSrv; i++) if (s->srv[i] && s->srv[i]->buf == b) s->srvNew |= 1ull << i;
        if (b->d.BindFlags & D3D11_BIND_VERTEX_BUFFER) vbNew = true; if (b == ib) ibNew = true;
    }

    // ---- before a draw
    bool Drawn(const Image* m) const { if (ds && ds->img == m) return true; for (UINT i = 0; i < rtN; i++) if (rt[i] && rt[i]->img == m) return true; return false; }
    D3D12_CPU_DESCRIPTOR_HANDLE Empty(uint8_t kind) {
        const int k = kind == 100 ? 15 : std::min<int>(kind, 11); if (none[k].ptr) return none[k];
        D3D12_SHADER_RESOURCE_VIEW_DESC d = {}; d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; d.Format = DXGI_FORMAT_R32_FLOAT; d.ViewDimension = (D3D12_SRV_DIMENSION)(k == 0 ? 4 : k);
        if (k == 15) { d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER; d.Format = DXGI_FORMAT_UNKNOWN; d.Buffer.StructureByteStride = 16; d.Buffer.NumElements = 1; } else if (k == D3D_SRV_DIMENSION_BUFFER) d.Buffer.NumElements = 1; else if (k == D3D_SRV_DIMENSION_TEXTURE2DARRAY) { d.Texture2DArray.MipLevels = 1; d.Texture2DArray.ArraySize = 1; }
        else if (k != D3D_SRV_DIMENSION_TEXTURE2DMS) d.Texture2D.MipLevels = 1;
        none[k] = views.Take(); dev->CreateShaderResourceView(nullptr, &d, none[k]); return none[k];
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Source(Bound& b, int i, bool drawing) {
        Srv* s = b.srv[i]; if (!s || (drawing && s->img && !s->img->still && Drawn(s->img)) || !s->Ready()) return Empty(b.code->kind[i]);
        if (s->img) { if (s->img->still) s->img->used = now; else Need(*s->img, kRead); }
        return s->at;
    }
    void Sources(Bound& b, UINT root) {
        if (!b.code) return; const uint64_t used = b.code->srvs;
        if (b.epoch != epoch) { for (uint64_t m = used; m; m &= m - 1) { unsigned long i; _BitScanForward64(&i, m); if (b.srv[i] && b.srv[i]->img && !b.srv[i]->img->still) b.srvNew |= 1ull << i; } }
        uint64_t todo = b.srvNew & used; b.srvNew = 0;
        while (todo) {
            unsigned long first; _BitScanForward64(&first, todo); const int g = first / 8; todo &= ~(0xffull << (g * 8)); const UINT at = TakeRing(8); count.tables++;
            for (uint32_t m = (uint32_t)(used >> (g * 8)) & 0xff; m; m &= m - 1) { unsigned long k; _BitScanForward(&k, m); dev->CopyDescriptorsSimple(1, CpuAt(at + k), Source(b, g * 8 + k, true), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); }
            list->SetGraphicsRootDescriptorTable(root + g, GpuAt(at));
        }
        b.epoch = epoch;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE SamplerSet(Bound& b) {
        uint64_t h = 14695981039346656037ull; for (Sampler* s : b.smp) { h = (h ^ (s ? s->id : 0)) * 1099511628211ull; h ^= h >> 29; }
        auto it = samplerSets.find(h);
        if (it == samplerSets.end()) {
            if (samplerUsed + kSmp > kSamplerRoom) { Note("too many samplers"); samplerUsed = 0; samplerSets.clear(); }
            for (int i = 0; i < kSmp; i++) {
                D3D12_SAMPLER_DESC d = {}; d.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; d.AddressU = d.AddressV = d.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; d.MaxLOD = FLT_MAX; d.MaxAnisotropy = 1; d.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
                if (Sampler* s = b.smp[i]) { const auto& q = s->d; d = {(D3D12_FILTER)q.Filter, (D3D12_TEXTURE_ADDRESS_MODE)q.AddressU, (D3D12_TEXTURE_ADDRESS_MODE)q.AddressV, (D3D12_TEXTURE_ADDRESS_MODE)q.AddressW, q.MipLODBias, std::max(q.MaxAnisotropy, 1u), q.ComparisonFunc ? (D3D12_COMPARISON_FUNC)q.ComparisonFunc : D3D12_COMPARISON_FUNC_NEVER, {q.BorderColor[0], q.BorderColor[1], q.BorderColor[2], q.BorderColor[3]}, q.MinLOD, q.MaxLOD}; }
                dev->CreateSampler(&d, {samplers->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)(samplerUsed + i) * samplerStep});
            }
            it = samplerSets.emplace(h, samplerUsed).first; samplerUsed += kSmp;
        }
        return {samplers->GetGPUDescriptorHandleForHeapStart().ptr + (UINT64)it->second * samplerStep};
    }
    void Constants(Bound& b, UINT root) {
        if (!b.code) return;
        for (uint32_t m = b.cbNew & b.code->cbs; m; m &= m - 1) { unsigned long i; _BitScanForward(&i, m); const uint64_t at = b.cb[i] ? b.cb[i]->Gpu() : 0; list->SetGraphicsRootConstantBufferView(root + i, at ? at : nothing.gpu); }
        b.cbNew = 0;
    }
    static D3D12_PRIMITIVE_TOPOLOGY_TYPE Kind(D3D11_PRIMITIVE_TOPOLOGY t) { return t >= D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : t == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT : t == D3D11_PRIMITIVE_TOPOLOGY_LINELIST || t == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; }
    ID3D12PipelineState* Pipe() {
        PipeKey k; memset(&k, 0, sizeof k); k.vs = vs->c.id; k.hs = hs ? hs->c.id : 0; k.ds5 = dom ? dom->c.id : 0; k.ps = ps ? ps->c.id : 0; k.layout = layout ? layout->id : 0; k.blend = blend ? blend->id : 0; k.raster = raster ? raster->id : 0; k.depth = depth ? depth->id : 0;
        k.n = rtN; k.samples = 1; for (UINT i = 0; i < rtN; i++) if (rt[i]) { k.rt[i] = rt[i]->format; k.samples = rt[i]->img->samples; } if (ds) { k.ds = ds->format; k.samples = ds->img->samples; } k.mask = mask; k.topology = Kind(topology);
        auto it = pipes.find(k); if (it != pipes.end()) return it->second;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {}; d.pRootSignature = hs && dom ? splitRoot : drawRoot; d.VS = {vs->c.code.data(), vs->c.code.size()}; if (hs && dom) { d.HS = {hs->c.code.data(), hs->c.code.size()}; d.DS = {dom->c.code.data(), dom->c.code.size()}; } if (ps) d.PS = {ps->c.code.data(), ps->c.code.size()};
        for (int i = 0; i < 8; i++) {
            auto& o = d.BlendState.RenderTarget[i]; o = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, 15}; if (!blend) continue;
            const auto& q = blend->d.RenderTarget[blend->d.IndependentBlendEnable ? i : 0]; o.RenderTargetWriteMask = q.RenderTargetWriteMask;
            if (q.BlendEnable) { o.BlendEnable = TRUE; o.SrcBlend = (D3D12_BLEND)q.SrcBlend; o.DestBlend = (D3D12_BLEND)q.DestBlend; o.BlendOp = (D3D12_BLEND_OP)q.BlendOp; o.SrcBlendAlpha = (D3D12_BLEND)q.SrcBlendAlpha; o.DestBlendAlpha = (D3D12_BLEND)q.DestBlendAlpha; o.BlendOpAlpha = (D3D12_BLEND_OP)q.BlendOpAlpha; }
        }
        if (blend) { d.BlendState.AlphaToCoverageEnable = blend->d.AlphaToCoverageEnable; d.BlendState.IndependentBlendEnable = blend->d.IndependentBlendEnable; }
        d.SampleMask = mask; auto& r = d.RasterizerState; r.FillMode = D3D12_FILL_MODE_SOLID; r.CullMode = D3D12_CULL_MODE_BACK; r.DepthClipEnable = TRUE;
        if (raster) { const auto& q = raster->d; r = {(D3D12_FILL_MODE)q.FillMode, (D3D12_CULL_MODE)q.CullMode, q.FrontCounterClockwise, q.DepthBias, q.DepthBiasClamp, q.SlopeScaledDepthBias, q.DepthClipEnable, q.MultisampleEnable, q.AntialiasedLineEnable}; }
        auto& z = d.DepthStencilState; z = {TRUE, D3D12_DEPTH_WRITE_MASK_ALL, D3D12_COMPARISON_FUNC_LESS};
        if (depth) {
            const auto& q = depth->d; auto side = [](const D3D11_DEPTH_STENCILOP_DESC& f) { D3D12_DEPTH_STENCILOP_DESC o = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS}; if (f.StencilFunc) o = {(D3D12_STENCIL_OP)f.StencilFailOp, (D3D12_STENCIL_OP)f.StencilDepthFailOp, (D3D12_STENCIL_OP)f.StencilPassOp, (D3D12_COMPARISON_FUNC)f.StencilFunc}; return o; };
            z = {q.DepthEnable, (D3D12_DEPTH_WRITE_MASK)q.DepthWriteMask, q.DepthFunc ? (D3D12_COMPARISON_FUNC)q.DepthFunc : D3D12_COMPARISON_FUNC_ALWAYS, q.StencilEnable, q.StencilReadMask, q.StencilWriteMask, side(q.FrontFace), side(q.BackFace)};
        } else { z.FrontFace = z.BackFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS}; }
        if (!ds) { z.DepthEnable = FALSE; z.StencilEnable = FALSE; }
        if (layout) d.InputLayout = {layout->e.data(), (UINT)layout->e.size()};
        d.PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)k.topology; d.NumRenderTargets = rtN; memcpy(d.RTVFormats, k.rt, sizeof k.rt); d.DSVFormat = k.ds; d.SampleDesc.Count = k.samples;
        ID3D12PipelineState* s = nullptr; if (!Fine(dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&s)), "a pipeline")) Listen(); count.pipelines++; pipes.emplace(k, s); return s;
    }
    bool Ready(bool indexed) {
        if (!vs || topology == D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED) return false;
        if (rtNew || rtEpoch != epoch) {
            for (UINT i = 0; i < rtN; i++) if (rt[i]) Need(*rt[i]->img, D3D12_RESOURCE_STATE_RENDER_TARGET); if (ds) Need(*ds->img, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            if (rtNew) { D3D12_CPU_DESCRIPTOR_HANDLE h[8]; for (UINT i = 0; i < rtN; i++) h[i] = rt[i] ? Colour(rt[i]) : NoColour(); list->OMSetRenderTargets(rtN, h, FALSE, ds ? &ds->at : nullptr); rtNew = false; }
            rtEpoch = epoch;
        }
        const bool split = hs && dom; Bound& g = split ? d : v;      // what lies in the vertex shader's places
        if (ID3D12RootSignature* want = split ? splitRoot : drawRoot; want != root) { list->SetGraphicsRootSignature(root = want); for (Bound* b : {&v, &p, &h, &d}) { b->cbNew = ~0u; b->srvNew = ~0ull; b->smpNew = true; } }
        Sources(p, rPsSrv); Sources(g, rVsSrv); rtEpoch = p.epoch = g.epoch = epoch;      // (their own changes)
        Build();
        if (pipeNew) { ID3D12PipelineState* s = Pipe(); if (!s) return false; if (s != pipe) list->SetPipelineState(pipe = s); pipeNew = false; }
        Constants(p, rPsCb); Constants(g, rVsCb); if (split) { const uint64_t at = h.cb[kHsCb] ? h.cb[kHsCb]->Gpu() : 0; list->SetGraphicsRootConstantBufferView(rHsCb, at ? at : nothing.gpu); }
        if (p.smpNew && p.code && p.code->smps) { list->SetGraphicsRootDescriptorTable(rPsSmp, SamplerSet(p)); p.smpNew = false; }
        if (g.smpNew && g.code && g.code->smps) { list->SetGraphicsRootDescriptorTable(rVsSmp, SamplerSet(g)); g.smpNew = false; }
        if (vbNew) {
            D3D12_VERTEX_BUFFER_VIEW w[8] = {}; UINT n = 0; for (UINT i = 0; i < 8; i++) if (vb[i] && vb[i]->Gpu() && vbAt[i] < vb[i]->d.ByteWidth) { w[i] = {vb[i]->Gpu() + vbAt[i], vb[i]->d.ByteWidth - vbAt[i], vbStride[i]}; n = i + 1; }
            if (n) list->IASetVertexBuffers(0, n, w); vbNew = false;
        }
        if (indexed && ibNew) { if (!ib || !ib->Gpu()) return false; D3D12_INDEX_BUFFER_VIEW w = {ib->Gpu() + ibAt, ib->d.ByteWidth - ibAt, ibFormat}; list->IASetIndexBuffer(&w); ibNew = false; }
        if (topoNew) { list->IASetPrimitiveTopology((D3D12_PRIMITIVE_TOPOLOGY)topology); topoNew = false; }
        if (portNew) { list->RSSetViewports(ports, (const D3D12_VIEWPORT*)port); portNew = false; cutNew = true; }
        if (cutNew) { if (raster && raster->d.ScissorEnable && cuts) list->RSSetScissorRects(cuts, cut); else { D3D12_RECT all[8]; for (auto& a : all) a = {0, 0, 16384, 16384}; list->RSSetScissorRects(std::max(ports, 1u), all); } cutNew = false; }
        if (factorNew) { list->OMSetBlendFactor(factor); list->OMSetStencilRef(stencil); factorNew = false; }
        count.draws++; return true;
    }
    static D3D12_CPU_DESCRIPTOR_HANDLE NoColour() {      // for a slot left out between others
        static D3D12_CPU_DESCRIPTOR_HANDLE h = {}; if (!h.ptr) { D3D12_RENDER_TARGET_VIEW_DESC d = {}; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D; h = colours.Take(); dev->CreateRenderTargetView(nullptr, &d, h); } return h;
    }
    static D3D12_CPU_DESCRIPTOR_HANDLE Colour(Rtv* r) { for (int i = 1; i < kBuffers; i++) if (r->img->more[i] && r->img->res == r->img->more[i]) return r->at[i]; return r->at[0]; }
    void STDMETHODCALLTYPE Draw(UINT n, UINT at) override { if (Ready(false)) list->DrawInstanced(n, 1, at, 0); }
    void STDMETHODCALLTYPE DrawInstanced(UINT n, UINT k, UINT at, UINT i) override { if (Ready(false)) list->DrawInstanced(n, k, at, i); }
    void STDMETHODCALLTYPE DrawIndexed(UINT n, UINT at, INT base) override { if (Ready(true)) list->DrawIndexedInstanced(n, 1, at, base, 0); }
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT n, UINT k, UINT at, INT base, UINT i) override { if (Ready(true)) list->DrawIndexedInstanced(n, k, at, base, i); }
    void STDMETHODCALLTYPE Dispatch(UINT x, UINT y, UINT z) override {
        if (!cs) return;
        if (!cs->pso) { D3D12_COMPUTE_PIPELINE_STATE_DESC d = {}; d.pRootSignature = workRoot; d.CS = {cs->c.code.data(), cs->c.code.size()}; if (!Fine(dev->CreateComputePipelineState(&d, IID_PPV_ARGS(&cs->pso)), "a compute pipeline")) { Listen(); return; } count.pipelines++; }
        const UINT at = TakeRing(24); for (uint32_t m = (uint32_t)cs->c.srvs & 0xffff; m; m &= m - 1) { unsigned long k; _BitScanForward(&k, m); dev->CopyDescriptorsSimple(1, CpuAt(at + k), Source(c, k, false), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); }
        for (int i = 0; i < kUav; i++) if (uav[i]) { Need(*uav[i]->img, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); dev->CopyDescriptorsSimple(1, CpuAt(at + 16 + i), uav[i]->at, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); }
        D3D12_RESOURCE_BARRIER w = {}; w.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; walls.push_back(w); Build();
        list->SetPipelineState(cs->pso); pipe = nullptr; pipeNew = true;
        for (int i = 0; i < 4; i++) { const uint64_t g = c.cb[i] ? c.cb[i]->Gpu() : 0; list->SetComputeRootConstantBufferView(i, g ? g : nothing.gpu); }
        list->SetComputeRootDescriptorTable(4, GpuAt(at)); list->SetComputeRootDescriptorTable(5, GpuAt(at + 16)); list->SetComputeRootDescriptorTable(6, SamplerSet(c)); list->Dispatch(x, y, z);
    }

    // ---- contents
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D11RenderTargetView* r, const FLOAT col[4]) override { Rtv* t = static_cast<Rtv*>(r); if (!t) return; Need(*t->img, D3D12_RESOURCE_STATE_RENDER_TARGET); Build(); list->ClearRenderTargetView(Colour(t), col, 0, nullptr); }
    void STDMETHODCALLTYPE ClearDepthStencilView(ID3D11DepthStencilView* r, UINT f, FLOAT z, UINT8 s) override { Dsv* t = static_cast<Dsv*>(r); if (!t) return; Need(*t->img, D3D12_RESOURCE_STATE_DEPTH_WRITE); Build(); list->ClearDepthStencilView(t->at, (D3D12_CLEAR_FLAGS)f, z, s, 0, nullptr); }
    HRESULT STDMETHODCALLTYPE Map(ID3D11Resource* r, UINT sub, D3D11_MAP how, UINT flags, D3D11_MAPPED_SUBRESOURCE* o) override {
        Buf* b = BufOf(r); Image* m = b ? nullptr : ImageOf(r);
        if (b && !b->back) {
            if (how == D3D11_MAP_WRITE_DISCARD || b->mem.kind < 0) { if (!b->Place(true)) return E_OUTOFMEMORY; Moved(b); } else if (how != D3D11_MAP_WRITE_NO_OVERWRITE) return E_INVALIDARG;
            *o = {b->mem.cpu + b->shift, b->d.ByteWidth, b->d.ByteWidth}; return S_OK;
        }
        ID3D12Resource* back = b ? b->back : m->back; if (!back || how != D3D11_MAP_READ) return E_INVALIDARG; const uint64_t when = b ? b->written : m->written;
        if (when > seen && when > Done()) { if (flags & D3D11_MAP_FLAG_DO_NOT_WAIT) return DXGI_ERROR_WAS_STILL_DRAWING; if (when == now) Submit(); WaitFor(when); }
        uint8_t* at = nullptr; const HRESULT hr = back->Map(0, nullptr, (void**)&at); if (FAILED(hr)) return hr;
        if (b) *o = {at, b->d.ByteWidth, b->d.ByteWidth}; else { const auto& f = m->feet[sub]; *o = {at + f.Offset, f.Footprint.RowPitch, f.Footprint.RowPitch * f.Footprint.Height}; } return S_OK;
    }
    void STDMETHODCALLTYPE Unmap(ID3D11Resource* r, UINT) override { Buf* b = BufOf(r); ID3D12Resource* back = b ? b->back : ImageOf(r)->back; if (back) { D3D12_RANGE none = {}; back->Unmap(0, &none); } }
    void STDMETHODCALLTYPE UpdateSubresource(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* data, UINT row, UINT slice) override {
        if (Buf* b = BufOf(r)) { if (box) { Unused("part of a buffer"); return; } b->Fill(data, (b->d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0); Moved(b); return; }
        D3D11_SUBRESOURCE_DATA s = {data, row, slice}; Put(*ImageOf(r), sub, 1, &s, box);
    }
    void STDMETHODCALLTYPE CopyResource(ID3D11Resource* to, ID3D11Resource* from) override {
        if (Buf* a = BufOf(to)) { Buf* b = BufOf(from); if (!a->back || !b || b->mem.kind < 0) { Unused("copy between buffers"); return; } list->CopyBufferRegion(a->back, 0, b->mem.buffer, b->mem.at + b->shift, a->d.ByteWidth); a->written = now; return; }
        Image &a = *ImageOf(to), &b = *ImageOf(from); Need(b, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (a.back) {
            Build(); for (UINT i = 0; i < (UINT)a.feet.size(); i++) { D3D12_TEXTURE_COPY_LOCATION x = {a.back, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, y = {b.res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}; x.PlacedFootprint = a.feet[i]; y.SubresourceIndex = i; list->CopyTextureRegion(&x, 0, 0, 0, &y, nullptr); }
            a.written = now;
        } else { Need(a, D3D12_RESOURCE_STATE_COPY_DEST); Build(); list->CopyResource(a.res, b.res); if (a.still) Need(a, kRead); }
        if (b.still) Need(b, kRead);
    }
    void STDMETHODCALLTYPE ResolveSubresource(ID3D11Resource* to, UINT i, ID3D11Resource* from, UINT j, DXGI_FORMAT f) override {
        Image &a = *ImageOf(to), &b = *ImageOf(from); Need(b, D3D12_RESOURCE_STATE_RESOLVE_SOURCE); Need(a, D3D12_RESOURCE_STATE_RESOLVE_DEST); Build(); list->ResolveSubresource(a.res, i, b.res, j, f); if (a.still) Need(a, kRead);
    }
    void STDMETHODCALLTYPE GenerateMips(ID3D11ShaderResourceView* r) override {
        Lock one; Image& m = *static_cast<Srv*>(r)->img; if (m.mips < 2) return; const bool before = m.used != now; ID3D12GraphicsCommandList* to = before ? early : list; if (before) earlyUsed = true; else Build();
        to->SetComputeRootSignature(mipRoot); to->SetPipelineState(mipPso);
        std::vector<D3D12_RESOURCE_BARRIER> w; const auto was = m.state;
        for (UINT l = 1; l < m.mips; l++) {
            w.clear(); for (UINT a = 0; a < m.layers; a++) Wall(w, m.res, l == 1 && was != kRead ? was : kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, l + a * m.mips); to->ResourceBarrier((UINT)w.size(), w.data());
            const UINT at = TakeRing(2); D3D12_SHADER_RESOURCE_VIEW_DESC s = {}; s.Format = m.format; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY; s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; s.Texture2DArray = {l - 1, 1, 0, m.layers}; dev->CreateShaderResourceView(m.res, &s, CpuAt(at));
            D3D12_UNORDERED_ACCESS_VIEW_DESC u = {}; u.Format = m.format; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY; u.Texture2DArray = {l, 0, m.layers}; dev->CreateUnorderedAccessView(m.res, nullptr, &u, CpuAt(at + 1));
            const UINT W = std::max(m.w >> l, 1u), H = std::max(m.h >> l, 1u); const float k[2] = {1.0f / W, 1.0f / H}; to->SetComputeRoot32BitConstants(0, 2, k, 0); to->SetComputeRootDescriptorTable(1, GpuAt(at)); to->Dispatch((W + 7) / 8, (H + 7) / 8, m.layers);
            for (auto& x : w) { x.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; x.Transition.StateAfter = kRead; } to->ResourceBarrier((UINT)w.size(), w.data());
        }
        if (!before) { list->SetComputeRootSignature(workRoot); pipe = nullptr; pipeNew = true; }
    }
    // ---- measuring
    void STDMETHODCALLTYPE Begin(ID3D11Asynchronous* a) override { Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a)); if (q->d.Query == D3D11_QUERY_PIPELINE_STATISTICS) { q->at = statNext++ % kStats; list->BeginQuery(statHeap, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, q->at); } }
    void STDMETHODCALLTYPE End(ID3D11Asynchronous* a) override {
        Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a)); q->when = now;
        if (q->d.Query == D3D11_QUERY_TIMESTAMP) { Build(); q->at = stampNext++ % kStamps; list->EndQuery(stampHeap, D3D12_QUERY_TYPE_TIMESTAMP, q->at); list->ResolveQueryData(stampHeap, D3D12_QUERY_TYPE_TIMESTAMP, q->at, 1, stampBack, q->at * 8); }
        else if (q->d.Query == D3D11_QUERY_PIPELINE_STATISTICS) { list->EndQuery(statHeap, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, q->at); list->ResolveQueryData(statHeap, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, q->at, 1, statBack, q->at * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)); }
    }
    HRESULT STDMETHODCALLTYPE GetData(ID3D11Asynchronous* a, void* o, UINT n, UINT) override {
        Query* q = static_cast<Query*>(static_cast<ID3D11Query*>(a)); if (q->when > Done()) return S_FALSE; if (!o) return S_OK;
        if (q->d.Query == D3D11_QUERY_TIMESTAMP) memcpy(o, stampAt + q->at, std::min(n, 8u)); else if (q->d.Query == D3D11_QUERY_TIMESTAMP_DISJOINT) { D3D11_QUERY_DATA_TIMESTAMP_DISJOINT j = {}; queue->GetTimestampFrequency(&j.Frequency); memcpy(o, &j, std::min<UINT>(n, sizeof j)); }
        else if (q->d.Query == D3D11_QUERY_PIPELINE_STATISTICS) memcpy(o, statAt + q->at * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS), std::min<UINT>(n, sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS)));
        return S_OK;
    }
};
void AllAgain() { if (ctx) ctx->Again(); }

// ============================================================ the device
struct Maker final : ID3D11Device {
    LONG refs = 1;
    struct Dxgi final : IDXGIDevice {                // to ask for the card
        LONG refs = 1;
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** o) override { if (id == __uuidof(IDXGIDevice) || id == __uuidof(IDXGIObject) || id == __uuidof(IUnknown)) { *o = this; refs++; return S_OK; } *o = nullptr; return E_NOINTERFACE; }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override { return --refs; }
        HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE GetParent(REFIID id, void** o) override { return adapter->QueryInterface(id, o); }
        HRESULT STDMETHODCALLTYPE GetAdapter(IDXGIAdapter** o) override { *o = adapter; adapter->AddRef(); return S_OK; }
        HRESULT STDMETHODCALLTYPE CreateSurface(const DXGI_SURFACE_DESC*, UINT, DXGI_USAGE, const DXGI_SHARED_RESOURCE*, IDXGISurface**) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE QueryResourceResidency(IUnknown* const*, DXGI_RESIDENCY*, UINT) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT* o) override { *o = 0; return S_OK; }
    } dxgi;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** o) override {
        if (id == __uuidof(ID3D11Device) || id == __uuidof(IUnknown)) { *o = this; refs++; return S_OK; } if (id == __uuidof(IDXGIDevice)) return dxgi.QueryInterface(id, o); *o = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
#define UNUSED_DEVICE
#include "d3d12_unused.inl"
#undef UNUSED_DEVICE
    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override { return D3D_FEATURE_LEVEL_11_0; }
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return dev->GetDeviceRemovedReason(); }
    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext** o) override { *o = ctx; ctx->AddRef(); }
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT f, UINT n, UINT* o) override { D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q = {f, n}; const HRESULT hr = dev->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof q); *o = SUCCEEDED(hr) ? q.NumQualityLevels : 0; return hr; }

    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC* d, const D3D11_SUBRESOURCE_DATA* s, ID3D11Buffer** o) override {
        *o = nullptr; if (!d->ByteWidth) return E_INVALIDARG; Buf* b = new Buf; b->d = *d; const bool constants = d->BindFlags & D3D11_BIND_CONSTANT_BUFFER;
        if (d->Usage == D3D11_USAGE_STAGING) b->back = ReadBack(d->ByteWidth);
        else if (s) b->Fill(s->pSysMem, d->Usage == D3D11_USAGE_DYNAMIC || (constants && d->Usage != D3D11_USAGE_IMMUTABLE));
        else if (d->Usage == D3D11_USAGE_DEFAULT) { if (constants) { if (b->Place(true)) memset(b->mem.cpu, 0, (size_t)b->mem.size); } else b->Place(false); }
        if (d->Usage == D3D11_USAGE_STAGING ? !b->back : b->mem.kind < 0 && d->Usage != D3D11_USAGE_DYNAMIC) { b->Release(); return E_OUTOFMEMORY; }
        *o = b; return S_OK;
    }
    bool MakeImage(Image& m, D3D12_RESOURCE_DESC& r, UINT bind, UINT misc, D3D11_USAGE usage) {
        m.format = r.Format; m.w = (UINT)r.Width; m.h = r.Height; m.volume = r.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D; m.layers = m.volume ? 1 : r.DepthOrArraySize; m.deep = m.volume ? r.DepthOrArraySize : 1; m.samples = r.SampleDesc.Count; m.cube = misc & D3D11_RESOURCE_MISC_TEXTURECUBE;
        if (!r.MipLevels) { UINT n = 1; for (UINT k = std::max({m.w, m.h, m.deep}); k > 1; k >>= 1) n++; r.MipLevels = (UINT16)n; } m.mips = r.MipLevels;
        if (usage == D3D11_USAGE_STAGING) { m.feet.resize(m.mips * m.layers); UINT64 size = 0; dev->GetCopyableFootprints(&r, 0, (UINT)m.feet.size(), 0, m.feet.data(), nullptr, nullptr, &size); m.back = ReadBack(size); return m.back; }
        const bool mips = misc & D3D11_RESOURCE_MISC_GENERATE_MIPS;      // (made by a compute shader here, so it is no render target)
        if (mips || bind & D3D11_BIND_UNORDERED_ACCESS) r.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; if (!mips && bind & D3D11_BIND_RENDER_TARGET) r.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (bind & D3D11_BIND_DEPTH_STENCIL) r.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL; m.still = mips || !(bind & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS));
        if (m.still) {
            m.state = D3D12_RESOURCE_STATE_COPY_DEST; if (!mips) r.Alignment = 4096; auto a = dev->GetResourceAllocationInfo(0, 1, &r); if (r.Alignment && a.Alignment != 4096) { r.Alignment = 0; a = dev->GetResourceAllocationInfo(0, 1, &r); }
            const int kind = a.Alignment > 4096 ? Large : Pictures; Lock one; if (a.SizeInBytes == UINT64_MAX || !rooms[kind].Take(a.SizeInBytes, kind, m.mem)) return false;
            return Fine(dev->CreatePlacedResource(m.mem.heap, m.mem.at, &r, m.state, nullptr, IID_PPV_ARGS(&m.res)), "a texture");
        }
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_CLEAR_VALUE cv = {}; const D3D12_CLEAR_VALUE* use = nullptr;
        if (bind & D3D11_BIND_DEPTH_STENCIL) { cv.Format = r.Format == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_D32_FLOAT : r.Format; cv.DepthStencil.Depth = r.Format == DXGI_FORMAT_R32_TYPELESS ? 0.0f : 1.0f; use = &cv; }
        else if (r.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET && r.Format != DXGI_FORMAT_R32_TYPELESS) { cv.Format = r.Format; use = &cv; }
        m.state = D3D12_RESOURCE_STATE_COMMON; return Fine(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &r, m.state, use, IID_PPV_ARGS(&m.res)), "a picture to draw on");
    }
    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* s, ID3D11Texture2D** o) override {
        Tex2* t = new Tex2; t->d = *d; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; r.Width = d->Width; r.Height = d->Height; r.DepthOrArraySize = (UINT16)d->ArraySize; r.MipLevels = (UINT16)d->MipLevels; r.Format = d->Format; r.SampleDesc = d->SampleDesc;
        if (!MakeImage(t->img, r, d->BindFlags, d->MiscFlags, d->Usage)) { t->Release(); *o = nullptr; return E_OUTOFMEMORY; }
        t->d.MipLevels = t->img.mips; if (s) Put(t->img, 0, t->img.mips * t->img.layers, s, nullptr); else if (t->img.still) Rest(t->img); *o = t; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC* d, const D3D11_SUBRESOURCE_DATA* s, ID3D11Texture3D** o) override {
        Tex3* t = new Tex3; t->d = *d; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D; r.Width = d->Width; r.Height = d->Height; r.DepthOrArraySize = (UINT16)d->Depth; r.MipLevels = (UINT16)d->MipLevels; r.Format = d->Format; r.SampleDesc.Count = 1;
        if (!MakeImage(t->img, r, d->BindFlags, d->MiscFlags, d->Usage)) { t->Release(); *o = nullptr; return E_OUTOFMEMORY; }
        t->d.MipLevels = t->img.mips; if (s) Put(t->img, 0, t->img.mips, s, nullptr); else if (t->img.still) Rest(t->img); *o = t; return S_OK;
    }
    static void Rest(Image& m) { Lock one; std::vector<D3D12_RESOURCE_BARRIER> w; Wall(w, m.res, m.state, kRead); early->ResourceBarrier(1, w.data()); earlyUsed = true; m.state = kRead; }
    static DXGI_FORMAT Seen(DXGI_FORMAT f) { return f == DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_R32_FLOAT : f; }
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D11Resource* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* d, ID3D11ShaderResourceView** o) override {
        *o = nullptr; if (!r) return E_INVALIDARG; Srv* v = new Srv; v->of = r; r->AddRef(); if (d) v->d = *d; v->at = views.Take(); v->buf = BufOf(r); *o = v; if (v->buf) return S_OK;
        Image& m = *(v->img = ImageOf(r)); D3D12_SHADER_RESOURCE_VIEW_DESC w = {}; w.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; w.Format = d && d->Format ? d->Format : Seen(m.format);
        D3D11_SRV_DIMENSION k = d ? d->ViewDimension : m.volume ? D3D11_SRV_DIMENSION_TEXTURE3D : m.samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : m.cube ? D3D11_SRV_DIMENSION_TEXTURECUBE : m.layers > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY : D3D11_SRV_DIMENSION_TEXTURE2D; w.ViewDimension = (D3D12_SRV_DIMENSION)k; if (!d) { v->d.Format = w.Format; v->d.ViewDimension = k; }
        const UINT first = d && k != D3D11_SRV_DIMENSION_TEXTURE2DMS ? d->Texture2D.MostDetailedMip : 0, n = d && k != D3D11_SRV_DIMENSION_TEXTURE2DMS ? d->Texture2D.MipLevels : ~0u;      // (the first two numbers of every kind)
        if (k == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) w.Texture2DArray = {first, n, d ? d->Texture2DArray.FirstArraySlice : 0, d ? d->Texture2DArray.ArraySize : m.layers}; else if (k != D3D11_SRV_DIMENSION_TEXTURE2DMS) { w.Texture2D.MostDetailedMip = first; w.Texture2D.MipLevels = n; }
        dev->CreateShaderResourceView(m.res, &w, v->at); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D11Resource* r, const D3D11_UNORDERED_ACCESS_VIEW_DESC* d, ID3D11UnorderedAccessView** o) override {
        *o = nullptr; if (!r || !ImageOf(r)) { Unused("writing to buffers"); return E_NOTIMPL; } Uav* v = new Uav; v->of = r; r->AddRef(); Image& m = *(v->img = ImageOf(r)); v->at = views.Take();
        D3D12_UNORDERED_ACCESS_VIEW_DESC w = {}; w.Format = d && d->Format ? d->Format : m.format; if (m.volume) { w.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D; w.Texture3D.WSize = m.deep; } else if (m.layers > 1) { w.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY; w.Texture2DArray.ArraySize = m.layers; } else w.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev->CreateUnorderedAccessView(m.res, nullptr, &w, v->at); *o = v; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource* r, const D3D11_RENDER_TARGET_VIEW_DESC* d, ID3D11RenderTargetView** o) override {
        *o = nullptr; if (!r || !ImageOf(r)) return E_INVALIDARG; Rtv* v = new Rtv; v->of = r; r->AddRef(); Image& m = *(v->img = ImageOf(r)); v->format = d && d->Format ? d->Format : m.format;
        D3D12_RENDER_TARGET_VIEW_DESC w = {}; w.Format = v->format; w.ViewDimension = m.samples > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : D3D12_RTV_DIMENSION_TEXTURE2D;
        for (int i = 0; i < kBuffers; i++) if (!i || m.more[i]) { v->at[i] = colours.Take(); dev->CreateRenderTargetView(m.more[i] ? m.more[i] : m.res, &w, v->at[i]); } *o = v; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource* r, const D3D11_DEPTH_STENCIL_VIEW_DESC* d, ID3D11DepthStencilView** o) override {
        *o = nullptr; if (!r || !ImageOf(r)) return E_INVALIDARG; Dsv* v = new Dsv; v->of = r; r->AddRef(); Image& m = *(v->img = ImageOf(r)); v->format = d && d->Format ? d->Format : m.format; v->at = depths.Take();
        D3D12_DEPTH_STENCIL_VIEW_DESC w = {}; w.Format = v->format; w.ViewDimension = m.samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D; dev->CreateDepthStencilView(m.res, &w, v->at); *o = v; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* e, UINT n, const void*, SIZE_T, ID3D11InputLayout** o) override {
        Layout* l = new Layout; for (UINT i = 0; i < n; i++) { l->names.push_back(e[i].SemanticName); l->e.push_back({l->names.back().c_str(), e[i].SemanticIndex, e[i].Format, e[i].InputSlot, e[i].AlignedByteOffset, (D3D12_INPUT_CLASSIFICATION)e[i].InputSlotClass, e[i].InstanceDataStepRate}); } *o = l; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void* p, SIZE_T n, ID3D11ClassLinkage*, ID3D11VertexShader** o) override { *o = new Vs(p, n); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateHullShader(const void* p, SIZE_T n, ID3D11ClassLinkage*, ID3D11HullShader** o) override { *o = new Hs(p, n); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateDomainShader(const void* p, SIZE_T n, ID3D11ClassLinkage*, ID3D11DomainShader** o) override { *o = new Ds(p, n); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void* p, SIZE_T n, ID3D11ClassLinkage*, ID3D11PixelShader** o) override { *o = new Ps(p, n); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateComputeShader(const void* p, SIZE_T n, ID3D11ClassLinkage*, ID3D11ComputeShader** o) override { *o = new Cs(p, n); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC* d, ID3D11BlendState** o) override { *o = new Blend(*d); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* d, ID3D11DepthStencilState** o) override { *o = new Depth(*d); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC* d, ID3D11RasterizerState** o) override { *o = new Raster(*d); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC* d, ID3D11SamplerState** o) override { *o = new Sampler(*d); return S_OK; }
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC* d, ID3D11Query** o) override { Query* q = new Query; q->d = *d; *o = q; return S_OK; }
};
template <class I, class Up> void STDMETHODCALLTYPE Child<I, Up>::GetDevice(ID3D11Device** d) { *d = device; device->AddRef(); }
void STDMETHODCALLTYPE Context::GetDevice(ID3D11Device** d) { *d = device; device->AddRef(); }

// ============================================================ the window
struct Window final : IDXGISwapChain {
    LONG refs = 1; IDXGISwapChain3* sc = nullptr; Tex2* face = nullptr; uint64_t past[kAhead] = {}; int turn = 0;
    bool Faces() {
        face = new Tex2; Image& m = face->img; for (UINT i = 0; i < kBuffers; i++) if (!Fine(sc->GetBuffer(i, IID_PPV_ARGS(&m.more[i])), "the window's pictures")) return false;
        const D3D12_RESOURCE_DESC d = m.more[0]->GetDesc(); m.res = m.more[sc->GetCurrentBackBufferIndex()]; m.w = (UINT)d.Width; m.h = d.Height; m.format = d.Format; m.state = D3D12_RESOURCE_STATE_PRESENT;
        face->d.Width = m.w; face->d.Height = m.h; face->d.MipLevels = face->d.ArraySize = 1; face->d.Format = d.Format; face->d.SampleDesc.Count = 1; face->d.BindFlags = D3D11_BIND_RENDER_TARGET; return true;
    }
    void Away() { for (auto& r : face->img.more) Drop(r); face->img.res = nullptr; face->Release(); face = nullptr; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** o) override { if (id == __uuidof(IDXGISwapChain) || id == __uuidof(IUnknown)) { *o = this; refs++; return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID id, void** o) override { return sc->GetParent(id, o); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID id, void** o) override { return device->QueryInterface(id, o); }
    HRESULT STDMETHODCALLTYPE Present(UINT sync, UINT flags) override {
        if (flags & DXGI_PRESENT_TEST) return sc->Present(sync, flags);
        Need(face->img, D3D12_RESOURCE_STATE_PRESENT); Submit(); const HRESULT hr = sc->Present(sync, flags); Fine(hr, "present"); face->img.res = face->img.more[sc->GetCurrentBackBufferIndex()];
        WaitFor(past[turn]); past[turn] = now - 1; turn = (turn + 1) % kAhead; Collect(); g_count = count; count = {}; if (debugLogs && now % 300 == 0) RoomNote(); return hr;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT, REFIID, void** o) override { *o = static_cast<ID3D11Texture2D*>(face); face->AddRef(); return S_OK; }
    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL f, IDXGIOutput* o) override { return sc->SetFullscreenState(f, o); }
    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* f, IDXGIOutput** o) override { return sc->GetFullscreenState(f, o); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* d) override { return sc->GetDesc(d); }
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT, UINT w, UINT h, DXGI_FORMAT f, UINT) override {
        ctx->OMSetRenderTargets(0, nullptr, nullptr); Submit(); WaitFor(now - 1); Collect(); Away(); const HRESULT hr = sc->ResizeBuffers(kBuffers, w, h, f, 0); Fine(hr, "a new window size"); Faces(); return hr;
    }
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* m) override { return sc->ResizeTarget(m); }
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** o) override { return sc->GetContainingOutput(o); }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* s) override { return sc->GetFrameStatistics(s); }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* n) override { return sc->GetLastPresentCount(n); }
}* window = nullptr;

const char* kMips = R"(Texture2DArray<float4> from : register(t0); RWTexture2DArray<float4> to : register(u0); SamplerState smp : register(s0); cbuffer C : register(b0) { float2 one; };
[numthreads(8, 8, 1)] void main(uint3 i : SV_DispatchThreadID) { to[i] = from.SampleLevel(smp, float3((i.xy + 0.5) * one, i.z), 0); })";

bool MakeAll(std::string& why) {
    auto no = [&](const char* w) { why = w; return false; };
    D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; if (!Fine(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)), "a queue")) return no("no queue");
    if (!Fine(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "a fence")) return no("no fence"); event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC h = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kRing, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE}; if (!Fine(dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&ring)), "the descriptors")) return no("no descriptors");
    h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER; h.NumDescriptors = kSamplerRoom; if (!Fine(dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&samplers)), "the samplers")) return no("no samplers");
    ringCpu = ring->GetCPUDescriptorHandleForHeapStart(); ringGpu = ring->GetGPUDescriptorHandleForHeapStart(); ringStep = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); samplerStep = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    // root signatures: constants by their address, textures eight slots a table
    static D3D12_DESCRIPTOR_RANGE srv[kGroups], smp = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, kSmp, 0, 0, 0}, wide = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 16, 0, 0, 0}, uavs = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, kUav, 0, 0, 0}, mip[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    auto cbv = [](UINT i, D3D12_SHADER_VISIBILITY v) { D3D12_ROOT_PARAMETER p = {}; p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p.Descriptor.ShaderRegister = i; p.ShaderVisibility = v; return p; };
    auto table = [](const D3D12_DESCRIPTOR_RANGE* r, UINT n, D3D12_SHADER_VISIBILITY v) { D3D12_ROOT_PARAMETER p = {}; p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p.DescriptorTable = {n, r}; p.ShaderVisibility = v; return p; };
    std::vector<D3D12_ROOT_PARAMETER> r; const auto V = D3D12_SHADER_VISIBILITY_VERTEX, P = D3D12_SHADER_VISIBILITY_PIXEL, A = D3D12_SHADER_VISIBILITY_ALL;
    for (int i = 0; i < kCb; i++) r.push_back(cbv(i, P)); for (int i = 0; i < kCb; i++) r.push_back(cbv(i, V));
    for (int i = 0; i < kGroups; i++) { srv[i] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, (UINT)i * 8, 0, 0}; r.push_back(table(&srv[i], 1, P)); } for (int i = 0; i < kGroups; i++) r.push_back(table(&srv[i], 1, V)); r.push_back(table(&smp, 1, P)); r.push_back(table(&smp, 1, V));
    drawRoot = MakeRoot(r, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
    for (auto& x : r) if (x.ShaderVisibility == V) x.ShaderVisibility = D3D12_SHADER_VISIBILITY_DOMAIN; r.push_back(cbv(kHsCb, D3D12_SHADER_VISIBILITY_HULL)); splitRoot = MakeRoot(r, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT); r.clear();
    for (int i = 0; i < 4; i++) r.push_back(cbv(i, A)); r.push_back(table(&wide, 1, A)); r.push_back(table(&uavs, 1, A)); r.push_back(table(&smp, 1, A)); workRoot = MakeRoot(r, D3D12_ROOT_SIGNATURE_FLAG_NONE); r.clear();
    D3D12_ROOT_PARAMETER k = {}; k.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; k.Constants.Num32BitValues = 2; r.push_back(k); r.push_back(table(mip, 2, A));
    D3D12_STATIC_SAMPLER_DESC s = {}; s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; s.MaxLOD = FLT_MAX; mipRoot = MakeRoot(r, D3D12_ROOT_SIGNATURE_FLAG_NONE, &s);
    if (!drawRoot || !splitRoot || !workRoot || !mipRoot) return no("no root signature");
    ID3DBlob *b = nullptr, *e = nullptr; if (FAILED(D3DCompile(kMips, strlen(kMips), "mips", nullptr, nullptr, "main", "cs_5_0", 0, 0, &b, &e))) return no("the shader for bits pictures");
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {}; cd.pRootSignature = mipRoot; cd.CS = {b->GetBufferPointer(), b->GetBufferSize()}; const bool good = Fine(dev->CreateComputePipelineState(&cd, IID_PPV_ARGS(&mipPso)), "the pipeline for bits pictures"); Drop(b); Drop(e); if (!good) return no("no compute pipeline");
    if (!rooms[Shared].Take(65536, Shared, nothing)) return no("no memory"); memset(nothing.cpu, 0, 65536);
    D3D12_QUERY_HEAP_DESC q = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kStamps}; dev->CreateQueryHeap(&q, IID_PPV_ARGS(&stampHeap)); q = {D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, kStats}; dev->CreateQueryHeap(&q, IID_PPV_ARGS(&statHeap));
    stampBack = ReadBack(kStamps * 8); statBack = ReadBack(kStats * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)); if (stampBack) stampBack->Map(0, nullptr, (void**)&stampAt); if (statBack) statBack->Map(0, nullptr, (void**)&statAt);
    Open(); return list && early;
}

} // namespace

bool On() { return device != nullptr; }
ID3D12Device* Device() { return dev; }
void Lies(const char* what, ID3D12Resource* r) { if (!r) return; Lock one; spans.push_back({what, r->GetGPUVirtualAddress(), r->GetDesc().Width}); }
ID3D12CommandQueue* Queue() { return queue; }
ID3D12Resource* Of(ID3D11Texture2D* t) { return t ? static_cast<Tex2*>(t)->img.res : nullptr; }
void HandOver(ID3D11Texture2D* const* t, int n) { for (int i = 0; i < n; i++) Need(static_cast<Tex2*>(t[i])->img, D3D12_RESOURCE_STATE_COMMON); Submit(); }

// testing aid: where the program broke, as distances from its start (link with /MAP to read them)
LONG WINAPI Broke(EXCEPTION_POINTERS* e) {
    const uint64_t base = (uint64_t)GetModuleHandleW(nullptr); char b[600]; int n = snprintf(b, sizeof b, "broke with %08x at", (unsigned)e->ExceptionRecord->ExceptionCode); void* p[24]; const int k = CaptureStackBackTrace(0, 24, p, nullptr);
    n += snprintf(b + n, sizeof b - n, " %llx;", (unsigned long long)((uint64_t)e->ExceptionRecord->ExceptionAddress - base)); for (int i = 0; i < k && n < 560; i++) n += snprintf(b + n, sizeof b - n, " %llx", (unsigned long long)((uint64_t)p[i] - base));
    Note(b); return EXCEPTION_CONTINUE_SEARCH;
}

bool Create(HWND w, IDXGIAdapter* card, ID3D11Device** d, ID3D11DeviceContext** c, IDXGISwapChain** s, std::string& why) {
    if (getenv("TTPF_DX12_DEBUG")) { ID3D12Debug* g = nullptr; const HRESULT hr = D3D12GetDebugInterface(IID_PPV_ARGS(&g)); if (SUCCEEDED(hr)) { g->EnableDebugLayer(); g->Release(); } else { Note("no debug layer on this computer", hr); char p[MAX_PATH] = "none"; GetModuleFileNameA(GetModuleHandleA("D3D12Core.dll"), p, MAX_PATH); Note(p); } }      // testing aid
    if (getenv("TTPF_DX12_DEBUG")) SetUnhandledExceptionFilter(Broke);
    if (getenv("TTPF_DX12_DRED")) { ID3D12DeviceRemovedExtendedDataSettings* x = nullptr; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&x)))) { x->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); x->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); x->Release(); } }
    IDXGIFactory4* f = nullptr; if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&f)))) { why = "no DXGI"; return false; }
    if (card) { adapter = card; adapter->AddRef(); } else f->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
    bool ok = adapter && Fine(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)), "Direct3D 12"); if (!ok) why = "no Direct3D 12 on this card";
    if (ok) { if (getenv("TTPF_DX12_DEBUG")) dev->QueryInterface(IID_PPV_ARGS(&debugLog)); ok = MakeAll(why); }
    if (ok) {
        DXGI_SWAP_CHAIN_DESC1 sd = {}; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = kBuffers; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.Scaling = DXGI_SCALING_NONE;
        IDXGISwapChain1* one = nullptr; window = new Window; ok = Fine(f->CreateSwapChainForHwnd(queue, w, &sd, nullptr, nullptr, &one), "the window") && SUCCEEDED(one->QueryInterface(IID_PPV_ARGS(&window->sc))) && window->Faces(); Drop(one); if (!ok) why = "no picture for the window";
    }
    f->Release(); if (!ok) { Shutdown(); return false; }
    device = new Maker; ctx = new Context; *d = device; *c = ctx; *s = window; return true;
}
void Shutdown() {
    if (!queue || !fence) return;
    if (list) { Submit(); WaitFor(now - 1); Collect(); } if (window) { if (window->face) window->Away(); Drop(window->sc); }
    device = nullptr;                                // the rest goes with the program
}
}
