#include "collision_gpu.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include "d3d12_layer.h"
#include <map>
#include <array>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>

namespace collision_gpu {
namespace {
template<class T> void Drop(T*& p) { if(p) { p->Release(); p=nullptr; } }
struct Vertex { float p[3], color[3], shade; };
struct Transform { float row[3][4], tint[4]; };
struct Mesh {
    std::shared_ptr<const editor::CollisionGeometry> source;
    ID3D12Resource *vb=nullptr,*ib=nullptr;
    D3D12_VERTEX_BUFFER_VIEW v{}; D3D12_INDEX_BUFFER_VIEW i{};
    uint64_t bytes=0,last=0, fence=0;
    bool ready=false;
    void Release() { Drop(vb); Drop(ib); }
};
struct Frame {
    ID3D12CommandAllocator* alloc=nullptr;
    ID3D12GraphicsCommandList* list=nullptr;
    ID3D12Resource* upload=nullptr;
    uint64_t fence=0;
    std::vector<ID3D12Resource*> staging;
    void Clear() { for(auto* p:staging) p->Release(); staging.clear(); Drop(upload); }
};
struct State {
    std::vector<Instance> instances; Options opt; Stats stats;
    std::map<const editor::CollisionGeometry*,Mesh> meshes;
    std::vector<Frame> frames;
    ID3D12Fence* fence=nullptr; uint64_t serial=0, used=0;
    ID3D12RootSignature* root=nullptr;
    std::map<unsigned,ID3D12PipelineState*> pipelines;
    ID3D12DescriptorHeap *rtv=nullptr,*dsv=nullptr;
    ID3D12Resource* color=nullptr; ID3D12Resource* depth=nullptr;
    unsigned samples=0;
    bool failed=false;
} s;
const char* shader=R"(
cbuffer Camera : register(b0) { row_major float4x4 vp; };
struct V { float3 p:POSITION; float3 color:COLOR0; float shade:TEXCOORD0;
 float4 a:INSTANCE0; float4 b:INSTANCE1; float4 c:INSTANCE2; float4 tint:INSTANCE3; };
struct P { float4 p:SV_Position; float4 color:COLOR0; };
P vs(V v) { P o; float4 p=float4(v.p,1); float4 w=float4(dot(v.a,p),dot(v.b,p),dot(v.c,p),1);
 o.p=mul(w,vp); o.color=float4(lerp(v.color,v.tint.rgb,v.tint.a)*v.shade,0.78); return o; }
float4 ps(P p):SV_Target { return p.color; }
)";
bool Good(HRESULT h) { return SUCCEEDED(h); }
bool Resource(uint64_t size,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,ID3D12Resource** out) {
    D3D12_HEAP_PROPERTIES hp={}; hp.Type=heap;
    D3D12_RESOURCE_DESC d={}; d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; d.Width=std::max<uint64_t>(size,1);
    d.Height=1; d.DepthOrArraySize=1; d.MipLevels=1; d.SampleDesc.Count=1; d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return Good(dx12::Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,state,nullptr,IID_PPV_ARGS(out)));
}
bool Upload(const void* data,uint64_t size,ID3D12Resource** out,Frame& f) {
    ID3D12Resource* tmp=nullptr;
    if(!Resource(size,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,out) ||
       !Resource(size,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,&tmp)) { Drop(*out); Drop(tmp); return false; }
    void* p=nullptr; D3D12_RANGE none={};
    if(!Good(tmp->Map(0,&none,&p))) { Drop(*out); Drop(tmp); return false; }
    memcpy(p,data,(size_t)size); tmp->Unmap(0,nullptr); f.staging.push_back(tmp);
    f.list->CopyBufferRegion(*out,0,tmp,0,size);
    D3D12_RESOURCE_BARRIER b={}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource=*out; b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_INDEX_BUFFER;
    f.list->ResourceBarrier(1,&b); return true;
}
bool Init() {
    if(s.root) return true;
    auto* d=dx12::Device(); if(!d || s.failed) return false;
    D3D12_ROOT_PARAMETER p={}; p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p.Constants.Num32BitValues=16; p.ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_ROOT_SIGNATURE_DESC r={}; r.NumParameters=1; r.pParameters=&p;
    r.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob *blob=nullptr,*err=nullptr;
    bool ok=Good(D3D12SerializeRootSignature(&r,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&err));
    if(ok) ok=Good(d->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&s.root)));
    Drop(blob); Drop(err);
    D3D12_DESCRIPTOR_HEAP_DESC h={}; h.NumDescriptors=1; h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if(ok) ok=Good(d->CreateDescriptorHeap(&h,IID_PPV_ARGS(&s.rtv)));
    h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    if(ok) ok=Good(d->CreateDescriptorHeap(&h,IID_PPV_ARGS(&s.dsv)));
    if(ok) ok=Good(d->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&s.fence)));
    s.failed=!ok; return ok;
}
ID3D12PipelineState* Pipeline(unsigned samples,bool xray,bool wire) {
    unsigned key=samples*4+unsigned(xray)*2+unsigned(wire);
    auto it=s.pipelines.find(key); if(it!=s.pipelines.end()) return it->second;
    ID3DBlob *vs=nullptr,*ps=nullptr,*err=nullptr;
    bool ok=Good(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"vs","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&err)); Drop(err);
    if(ok) ok=Good(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"ps","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,&err)); Drop(err);
    ID3D12PipelineState* out=nullptr;
    if(ok) {
        D3D12_INPUT_ELEMENT_DESC e[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32_FLOAT,0,24,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"INSTANCE",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
            {"INSTANCE",1,DXGI_FORMAT_R32G32B32A32_FLOAT,1,16,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
            {"INSTANCE",2,DXGI_FORMAT_R32G32B32A32_FLOAT,1,32,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1},
            {"INSTANCE",3,DXGI_FORMAT_R32G32B32A32_FLOAT,1,48,D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA,1}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p={}; p.pRootSignature=s.root;
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()}; p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        p.InputLayout={e,7}; p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.RasterizerState.FillMode=wire?D3D12_FILL_MODE_WIREFRAME:D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE; p.RasterizerState.DepthClipEnable=TRUE;
        p.RasterizerState.MultisampleEnable=samples>1; p.RasterizerState.DepthBias=0;
        p.BlendState.RenderTarget[0].BlendEnable=TRUE;
        auto& b=p.BlendState.RenderTarget[0]; b.SrcBlend=D3D12_BLEND_SRC_ALPHA; b.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
        b.BlendOp=D3D12_BLEND_OP_ADD; b.SrcBlendAlpha=D3D12_BLEND_ONE; b.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
        b.BlendOpAlpha=D3D12_BLEND_OP_ADD; b.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        p.SampleMask=UINT_MAX; p.DepthStencilState.DepthEnable=!xray; p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        p.DepthStencilState.StencilReadMask=D3D12_DEFAULT_STENCIL_READ_MASK; p.DepthStencilState.StencilWriteMask=D3D12_DEFAULT_STENCIL_WRITE_MASK;
        p.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        p.DepthStencilState.BackFace=p.DepthStencilState.FrontFace;
        p.NumRenderTargets=1; p.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT; p.DSVFormat=DXGI_FORMAT_D32_FLOAT; p.SampleDesc.Count=samples;
        Good(dx12::Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&out)));
    }
    Drop(vs); Drop(ps); s.pipelines[key]=out; return out;
}
void Color(uint64_t id,float* c) {
    const unsigned char palette[][3]={{220,75,205},{90,205,130},{90,180,220},{235,190,80},{160,135,225}};
    uint64_t h=(id^(id>>32))*11400714819323198485ull;
    for(int k=0;k<3;k++) c[k]=palette[(h>>32)%5][k]/255.f;
}
bool Build(Mesh& m,Frame& frame) {
    const auto& g=*m.source; std::vector<Vertex> v; std::vector<uint32_t> idx;
    v.reserve(g.indices.size()); idx.reserve(g.indices.size());
    for(size_t j=0;j+2<g.indices.size();j+=3) {
        auto a=g.vertices[g.indices[j]],b=g.vertices[g.indices[j+1]],c=g.vertices[g.indices[j+2]];
        float x[3],y[3]; for(int k=0;k<3;k++) { x[k]=b[k]-a[k]; y[k]=c[k]-a[k]; }
        float nz=x[0]*y[1]-x[1]*y[0],nx=x[1]*y[2]-x[2]*y[1],ny=x[2]*y[0]-x[0]*y[2];
        float len=sqrtf(nx*nx+ny*ny+nz*nz),shade=len>1e-8f?.55f+.45f*fabsf(nz)/len:.55f;
        float col[3]={.23f,.86f,.94f}; if(!g.triangleMaterials.empty()) Color(g.triangleMaterials[j/3],col);
        for(auto p:{a,b,c}) { Vertex t={}; memcpy(t.p,p.data(),12); memcpy(t.color,col,12); t.shade=shade; idx.push_back((uint32_t)v.size()); v.push_back(t); }
    }
    if(v.empty() || v.size()>UINT_MAX/sizeof(Vertex)) return false;
    uint64_t vb=v.size()*sizeof(Vertex),ib=idx.size()*4;
    if(!Upload(v.data(),vb,&m.vb,frame) || !Upload(idx.data(),ib,&m.ib,frame)) { Drop(m.vb); Drop(m.ib); return false; }
    m.v={m.vb->GetGPUVirtualAddress(),(UINT)vb,sizeof(Vertex)};
    m.i={m.ib->GetGPUVirtualAddress(),(UINT)ib,DXGI_FORMAT_R32_UINT};
    m.bytes=vb+ib; m.ready=true; s.used+=m.bytes; return true;
}
void Barrier(ID3D12GraphicsCommandList* l,ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER v={}; v.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; v.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b}; l->ResourceBarrier(1,&v);
}
}
void SetFrame(std::vector<Instance> instances,Options options) { s.instances=std::move(instances); s.opt=options; }
bool Active() { return s.opt.enabled && dx12::On() && !s.failed; }
bool Only() { return Active() && s.opt.only; }
Stats GetStats() { return s.stats; }
double LocalUsage() {
    static IDXGIAdapter3* adapter=[]() -> IDXGIAdapter3* {
        if(!dx12::Device()) return nullptr;
        IDXGIFactory4* f=nullptr; IDXGIAdapter3* a=nullptr;
        if(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) {
            f->EnumAdapterByLuid(dx12::Device()->GetAdapterLuid(),IID_PPV_ARGS(&a)); f->Release();
        } return a;
    }();
    DXGI_QUERY_VIDEO_MEMORY_INFO info={};
    return adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) ? info.CurrentUsage/1048576. : -1;
}

void Draw(void* color11,void* depth11,const float* vp,unsigned width,unsigned height) {
    if(!Active() || !color11 || !depth11 || !width || !height || !Init()) return;
    auto start=std::chrono::steady_clock::now();
    auto* color=dx12::Of((ID3D11Texture2D*)color11); auto* depth=dx12::Of((ID3D11Texture2D*)depth11);
    if(!color || !depth) return;
    auto desc=color->GetDesc(); unsigned samples=desc.SampleDesc.Count;
    auto* pipe=Pipeline(samples,s.opt.xray,s.opt.wire); if(!pipe) { s.failed=true; return; }
    uint64_t done=s.fence->GetCompletedValue();
    Frame* f=nullptr;
    for(auto& frame:s.frames) if(frame.fence<=done) { f=&frame; break; }
    if(!f) {
        if(s.frames.size()>=6) return;
        s.frames.emplace_back(); f=&s.frames.back();
        auto* dev=dx12::Device();
        if(!Good(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&f->alloc))) ||
           !Good(dev->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,f->alloc,pipe,IID_PPV_ARGS(&f->list)))) { s.failed=true; return; }
        f->list->Close();
    }
    f->Clear(); if(!Good(f->alloc->Reset()) || !Good(f->list->Reset(f->alloc,pipe))) return;
    // Budget is bounded by both a local cap and the adapter's available memory.
    uint64_t budget=512ull<<20;
    static IDXGIAdapter3* adapter=[]() -> IDXGIAdapter3* {
        IDXGIFactory4* factory=nullptr; IDXGIAdapter3* a=nullptr;
        if(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            factory->EnumAdapterByLuid(dx12::Device()->GetAdapterLuid(),IID_PPV_ARGS(&a)); factory->Release();
        } return a;
    }();
    if(adapter) { DXGI_QUERY_VIDEO_MEMORY_INFO info={}; if(SUCCEEDED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))) {
        uint64_t free=info.Budget>info.CurrentUsage?info.Budget-info.CurrentUsage:0;
        budget=std::clamp<uint64_t>(free/3+s.used,32ull<<20,1024ull<<20);
    } }
    Stats stats={}; stats.available=true; stats.budget=budget;
    uint64_t serial=s.serial+1;
    std::map<const editor::CollisionGeometry*,std::vector<Transform>> groups;
    std::map<const editor::CollisionGeometry*,std::shared_ptr<const editor::CollisionGeometry>> sources;
    for(auto& i:s.instances) if(i.geometry) {
        Transform t={}; memcpy(t.row,i.transform.data(),48);
        if(i.selected) { t.tint[0]=1; t.tint[1]=.82f; t.tint[2]=.25f; t.tint[3]=1; }
        groups[i.geometry.get()].push_back(t); sources[i.geometry.get()]=i.geometry;
    }
    // Never release a resource until all submissions referencing it have completed.
    for(auto it=s.meshes.begin();it!=s.meshes.end();) {
        auto& m=it->second;
        if(m.fence<=done && (!groups.count(it->first) && (serial>m.last+120 || s.used>budget))) {
            s.used-=m.bytes; m.Release(); it=s.meshes.erase(it);
        } else ++it;
    }
    static uint64_t uploadAllowance=16ull<<20;
    uint64_t uploaded=0; std::vector<Transform> transforms;
    struct Batch { Mesh* mesh; UINT first,count; }; std::vector<Batch> batches;
    for(auto& [key,ts]:groups) {
        auto it=s.meshes.find(key);
        if(it==s.meshes.end()) {
            uint64_t estimate=sources[key]->indices.size()*(sizeof(Vertex)+sizeof(uint32_t));
            if(s.used>=budget || estimate>budget-s.used || (uploaded && (uploaded>=uploadAllowance || estimate>uploadAllowance-uploaded))) { stats.pending++; continue; }
            Mesh m; m.source=sources[key];
            if(!Build(m,*f)) { m.Release(); stats.pending++; continue; }
            uploaded+=m.bytes; it=s.meshes.emplace(key,std::move(m)).first;
        }
        Mesh& m=it->second; m.last=serial; m.fence=serial;
        if(transforms.size()+ts.size()>UINT_MAX/sizeof(Transform)) continue;
        batches.push_back({&m,(UINT)transforms.size(),(UINT)ts.size()});
        transforms.insert(transforms.end(),ts.begin(),ts.end());
    }
    if(!transforms.empty()) {
        uint64_t bytes=transforms.size()*sizeof(Transform);
        if(!Resource(bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,&f->upload)) { f->list->Close(); return; }
        void* p=nullptr; D3D12_RANGE none={};
        if(!Good(f->upload->Map(0,&none,&p))) { f->list->Close(); return; }
        memcpy(p,transforms.data(),(size_t)bytes); f->upload->Unmap(0,nullptr);
    }
    ID3D11Texture2D* textures[]={(ID3D11Texture2D*)color11,(ID3D11Texture2D*)depth11};
    dx12::HandOver(textures,2);
    auto* dev=dx12::Device();
    D3D12_RENDER_TARGET_VIEW_DESC rv={}; rv.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
    rv.ViewDimension=samples>1?D3D12_RTV_DIMENSION_TEXTURE2DMS:D3D12_RTV_DIMENSION_TEXTURE2D;
    D3D12_DEPTH_STENCIL_VIEW_DESC dv={}; dv.Format=DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension=samples>1?D3D12_DSV_DIMENSION_TEXTURE2DMS:D3D12_DSV_DIMENSION_TEXTURE2D;
    auto rt=s.rtv->GetCPUDescriptorHandleForHeapStart(),ds=s.dsv->GetCPUDescriptorHandleForHeapStart();
    dev->CreateRenderTargetView(color,&rv,rt); dev->CreateDepthStencilView(depth,&dv,ds);
    auto* l=f->list;
    Barrier(l,color,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_RENDER_TARGET);
    Barrier(l,depth,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_DEPTH_WRITE);
    l->OMSetRenderTargets(1,&rt,FALSE,&ds);
    if(s.opt.only) { const float bg[]={.012f,.017f,.025f,1}; l->ClearRenderTargetView(rt,bg,0,nullptr); l->ClearDepthStencilView(ds,D3D12_CLEAR_FLAG_DEPTH,0,0,0,nullptr); }
    D3D12_VIEWPORT view={0,0,(float)width,(float)height,0,1}; D3D12_RECT rect={0,0,(LONG)width,(LONG)height};
    l->RSSetViewports(1,&view); l->RSSetScissorRects(1,&rect);
    l->SetGraphicsRootSignature(s.root); l->SetGraphicsRoot32BitConstants(0,16,vp,0);
    l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if(f->upload) for(auto& b:batches) {
        D3D12_VERTEX_BUFFER_VIEW views[]={b.mesh->v,{f->upload->GetGPUVirtualAddress()+uint64_t(b.first)*sizeof(Transform),
            b.count*(UINT)sizeof(Transform),sizeof(Transform)}};
        l->IASetVertexBuffers(0,2,views); l->IASetIndexBuffer(&b.mesh->i);
        l->DrawIndexedInstanced(b.mesh->i.SizeInBytes/4,b.count,0,0,0);
        stats.draws++; stats.instances+=b.count; stats.triangles+=uint64_t(b.mesh->i.SizeInBytes/12)*b.count;
    }
    Barrier(l,depth,D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COMMON);
    Barrier(l,color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COMMON);
    if(!Good(l->Close())) { s.failed=true; return; }
    ID3D12CommandList* list=l; dx12::Queue()->ExecuteCommandLists(1,&list);
    s.serial=serial; f->fence=serial;
    if(!Good(dx12::Queue()->Signal(s.fence,serial))) { s.failed=true; return; }
    stats.bytes=s.used; stats.cpuMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(stats.cpuMs>4) uploadAllowance=std::max<uint64_t>(2ull<<20,uploadAllowance*3/4);
    else if(stats.cpuMs<2) uploadAllowance=std::min<uint64_t>(64ull<<20,uploadAllowance+(1ull<<20));
    s.stats=stats;
}
void Shutdown() {
    if(s.fence && dx12::Queue()) {
        HANDLE ev=CreateEvent(nullptr,FALSE,FALSE,nullptr);
        if(ev) { uint64_t n=++s.serial; if(SUCCEEDED(dx12::Queue()->Signal(s.fence,n)) && SUCCEEDED(s.fence->SetEventOnCompletion(n,ev))) WaitForSingleObject(ev,INFINITE); CloseHandle(ev); }
    }
    for(auto& [k,m]:s.meshes) m.Release();
    for(auto& f:s.frames) { f.Clear(); Drop(f.list); Drop(f.alloc); }
    for(auto& [k,p]:s.pipelines) Drop(p);
    Drop(s.root); Drop(s.rtv); Drop(s.dsv); Drop(s.fence); s=State{};
}
}
