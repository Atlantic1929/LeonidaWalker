#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "project_textures.h"
#include "image_uri.h"
#include <d3d11.h>
#include <wincodec.h>
#include <algorithm>
#include <chrono>
#include <future>
#include <map>
#include <vector>
#include <string>

namespace project_tex {
namespace {
struct Image { UINT w=0,h=0; std::vector<uint8_t> pixels; };
template<class T> void Drop(T*& p) { if(p) {p->Release(); p=nullptr;} }
Image Decode(std::filesystem::path path, const std::string& uri) {
    Image out;
    HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    IWICImagingFactory* f=nullptr; IWICBitmapDecoder* d=nullptr;
    IWICStream* stream=nullptr; auto bytes=editor::DecodeImageUri(uri);
    IWICBitmapFrameDecode* frame=nullptr; IWICFormatConverter* cv=nullptr; IWICBitmapScaler* sc=nullptr;
    if(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&f))) &&
       (uri.empty() ? SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&d)) :
        (!bytes.empty() && SUCCEEDED(f->CreateStream(&stream)) &&
         SUCCEEDED(stream->InitializeFromMemory(bytes.data(),(DWORD)bytes.size())) &&
         SUCCEEDED(f->CreateDecoderFromStream(stream,nullptr,WICDecodeMetadataCacheOnDemand,&d)))) &&
       SUCCEEDED(d->GetFrame(0,&frame))) {
        UINT w=0,h=0; frame->GetSize(&w,&h);
        if(w && h) {
            double scale=std::min(1.0,2048.0/std::max(w,h));
            w=std::max(1u,(UINT)(w*scale)); h=std::max(1u,(UINT)(h*scale));
            IWICBitmapSource* source=frame;
            if(scale<1) {
                if(SUCCEEDED(f->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(frame,w,h,WICBitmapInterpolationModeFant))) source=sc;
                else { w=0; h=0; }
            }
            if(w && h && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
               SUCCEEDED(cv->Initialize(source,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) {
                out.pixels.resize((size_t)w*h*4);
                if(SUCCEEDED(cv->CopyPixels(nullptr,w*4,(UINT)out.pixels.size(),out.pixels.data()))) {out.w=w; out.h=h;}
                else out.pixels.clear();
            }
        }
    }
    Drop(cv); Drop(sc); Drop(frame); Drop(d); Drop(stream); Drop(f);
    if(SUCCEEDED(init)) CoUninitialize();
    return out;
}
struct Slot {
    std::filesystem::path path; std::string uri; bool srgb=false, started=false, done=false;
    unsigned refs=0; size_t bytes=0; ID3D11ShaderResourceView* srv=nullptr;
    std::future<Image> job;
    Image pending; UINT row=0; ID3D11Texture2D* uploading=nullptr;
};
std::map<uint64_t,Slot> slots;
uint64_t next=1;
constexpr size_t budget=256ull*1024*1024;
}
uint64_t Acquire(const std::filesystem::path& path,bool srgb) {
    if(path.empty()) return 0;
    auto key=path.lexically_normal();
    for(auto& [id,s]:slots) if(s.path==key && s.srgb==srgb) {++s.refs; return id;}
    uint64_t id=next++; auto& s=slots[id]; s.path=key; s.srgb=srgb; s.refs=1; return id;
}
uint64_t AcquireData(const std::string& uri,bool srgb) {
    if(!editor::ImageDataUri(uri) || uri.size()>24ull*1024*1024) return 0;
    for(auto& [id,s]:slots) if(s.uri==uri && s.srgb==srgb) {++s.refs; return id;}
    uint64_t id=next++; auto& s=slots[id]; s.uri=uri; s.srgb=srgb; s.refs=1; return id;
}
void Release(uint64_t id) {auto it=slots.find(id); if(it!=slots.end() && it->second.refs) --it->second.refs;}
ID3D11ShaderResourceView* Get(uint64_t id) {auto it=slots.find(id); return it==slots.end()?nullptr:it->second.srv;}
void Poll(ID3D11Device* device, ID3D11DeviceContext* context) {
    if(!device || !context) return;
    size_t used=0; unsigned running=0;
    for(auto& [id,s]:slots) {used+=s.bytes; if(s.started && !s.done) ++running;}
    bool uploaded=false;
    for(auto it=slots.begin();it!=slots.end();) {
        auto& s=it->second;
        if(s.started && !s.done && s.job.valid() &&
           s.job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try {s.pending=s.job.get();} catch(...) {}
            if(!s.refs || !s.pending.w) {s.done=true; --running;}
        }
        if(s.refs && !s.done && s.pending.w && !uploaded) {
            if(!s.uploading) {
                size_t bytes=s.pending.pixels.size();
                if(bytes<=budget-used) {
                    D3D11_TEXTURE2D_DESC desc={}; desc.Width=s.pending.w; desc.Height=s.pending.h;
                    desc.MipLevels=1; desc.ArraySize=1;
                    desc.Format=s.srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:DXGI_FORMAT_R8G8B8A8_UNORM;
                    desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_DEFAULT; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                    if(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&s.uploading))) {s.bytes=bytes; used+=bytes;}
                }
                if(!s.uploading) {s.done=true; --running; s.pending=Image{};}
            }
            if(s.uploading) {
                constexpr UINT chunk=512*1024;
                UINT pitch=s.pending.w*4;
                UINT rows=std::min(s.pending.h-s.row,std::max(1u,chunk/pitch));
                D3D11_BOX box={0,s.row,0,s.pending.w,s.row+rows,1};
                context->UpdateSubresource(s.uploading,0,&box,s.pending.pixels.data()+(size_t)s.row*pitch,pitch,0);
                s.row+=rows; uploaded=true;
                if(s.row==s.pending.h) {
                    device->CreateShaderResourceView(s.uploading,nullptr,&s.srv);
                    Drop(s.uploading);
                    if(!s.srv) {used-=s.bytes; s.bytes=0;}
                    s.pending=Image{}; s.done=true; --running;
                }
            }
        }
        if(!s.refs && (!s.started || s.done || !s.job.valid())) {
            used-=s.bytes; Drop(s.srv); Drop(s.uploading); it=slots.erase(it); continue;
        }
        if(s.refs && !s.started && running<4) {
            auto path=s.path; auto uri=s.uri;
            try {s.job=std::async(std::launch::async,[path,uri]{return Decode(path,uri);}); s.started=true; ++running;}
            catch(...) {s.started=s.done=true;}
        }
        ++it;
    }
}
}
