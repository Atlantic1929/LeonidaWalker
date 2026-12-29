#pragma once
#include "editor_collision.h"
#include <cstdint>
#include <map>
#include <limits>
#include <cmath>
namespace native_collision {
// Missing material indices are distinct from every valid native ID.
constexpr uint64_t UnknownMaterial=UINT64_MAX;
inline uint16_t MaterialKey(uint64_t id) { return uint16_t(id & 0x7fff); }
// Reader must provide u8/u16/u32/u64/f32, deref, Need. Native matrices use
// column-major storage with translation in the last row of the stored array.
inline int PartAt(const editor::CollisionGeometry& g,size_t index) {
    size_t lo=0,hi=g.parts.size();
    while(lo<hi) { size_t mid=(lo+hi)/2; if(g.parts[mid].first<=index) lo=mid+1; else hi=mid; }
    if(!lo) return -1; const auto& p=g.parts[lo-1]; return index<p.first+p.count?(int)lo-1:-1;
}
inline std::string PartKey(const std::string& key,int part) { return key+"#part:"+std::to_string(part); }
inline std::shared_ptr<const editor::CollisionGeometry> ExtractPart(const editor::CollisionGeometry& g,int part) {
    if(part<0 || (size_t)part>=g.parts.size()) return {};
    const auto p=g.parts[part]; auto out=std::make_shared<editor::CollisionGeometry>();
    std::map<uint32_t,uint32_t> remap;
    for(size_t j=p.first;j<size_t(p.first)+p.count;j++) {
        auto old=g.indices[j]; auto it=remap.find(old);
        if(it==remap.end()) { uint32_t next=(uint32_t)out->vertices.size(); out->vertices.push_back(g.vertices[old]); it=remap.emplace(old,next).first; }
        out->indices.push_back(it->second);
        if(j%3==0 && !g.triangleMaterials.empty()) out->triangleMaterials.push_back(g.triangleMaterials[j/3]);
    }
    editor::ValidateGeometry(*out); return out;
}
template<class Reader> class BoundDecoder {
    const Reader& r;
    editor::CollisionGeometry g;
    size_t budget=0;
    editor::Vec vec(size_t p) const { return {r.f32(p),r.f32(p+4),r.f32(p+8)}; }
    uint32_t vertex(editor::Vec p,const editor::Matrix& m) {
        if(g.vertices.size()>=1000000) throw std::runtime_error("Collision vertex limit");
        g.vertices.push_back(editor::TransformPoint(m,p)); return (uint32_t)g.vertices.size()-1;
    }
    void tri(uint32_t a,uint32_t b,uint32_t c,uint64_t mat) {
        if(a==b || b==c || a==c) return;
        if(g.indices.size()>=6000000) throw std::runtime_error("Collision triangle limit");
        g.indices.insert(g.indices.end(),{a,b,c}); g.triangleMaterials.push_back(mat);
    }
    void box(const std::array<editor::Vec,8>& p,const editor::Matrix& m,uint64_t mat) {
        uint32_t b=(uint32_t)g.vertices.size(); for(auto v:p) vertex(v,m);
        const int f[36]={0,2,1,1,2,3,4,5,6,5,7,6,0,1,4,1,5,4,2,6,3,3,6,7,0,4,2,2,4,6,1,3,5,3,7,5};
        for(int i=0;i<36;i+=3) tri(b+f[i],b+f[i+1],b+f[i+2],mat);
    }
    void roundShape(editor::Vec a,editor::Vec b,float rad,bool capsule,const editor::Matrix& m,uint64_t mat) {
        if(!std::isfinite(rad) || rad<=0 || rad>1e6f) return;
        editor::Vec axis={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
        float len=std::sqrt(editor::Dot(axis,axis));
        if(len<1e-6f) axis={0,1,0}; else for(auto& x:axis) x/=len;
        auto cross=[](editor::Vec x,editor::Vec y)->editor::Vec { return {x[1]*y[2]-x[2]*y[1],x[2]*y[0]-x[0]*y[2],x[0]*y[1]-x[1]*y[0]}; };
        auto u=editor::Unit(cross(axis,std::abs(axis[2])<.9f?editor::Vec{0,0,1}:editor::Vec{1,0,0}));
        auto v=cross(axis,u); const int n=12; std::vector<uint32_t> rings;
        auto ring=[&](editor::Vec c,float offset,float radius) {
            uint32_t start=(uint32_t)g.vertices.size(); rings.push_back(start);
            for(int j=0;j<n;j++) { float t=6.283185307f*j/n; editor::Vec p{};
                for(int k=0;k<3;k++) p[k]=c[k]+axis[k]*offset+radius*(u[k]*std::cos(t)+v[k]*std::sin(t));
                vertex(p,m);
            }
        };
        if(capsule) for(int i=0;i<4;i++) { float t=1.570796327f*(i+0.01f)/4; ring(a,-rad*std::cos(t),rad*std::sin(t)); }
        ring(a,0,rad); ring(b,0,rad);
        if(capsule) for(int i=1;i<=4;i++) { float t=1.570796327f*(i-.01f)/4; ring(b,rad*std::sin(t),rad*std::cos(t)); }
        for(size_t i=1;i<rings.size();i++) for(int j=0;j<n;j++) {
            uint32_t x=rings[i-1]+j,y=rings[i-1]+(j+1)%n,z=rings[i]+j,w=rings[i]+(j+1)%n;
            tri(x,y,z,mat); tri(y,w,z,mat);
        }
        if(!capsule) for(int j=1;j<n-1;j++) { tri(rings.front(),rings.front()+j+1,rings.front()+j,mat); tri(rings.back(),rings.back()+j,rings.back()+j+1,mat); }
    }
    void read(size_t at,const editor::Matrix& m,int depth) {
        if(depth>8 || ++budget>100000) throw std::runtime_error("Collision nesting limit");
        r.Need(at,0x70); unsigned kind=r.u8(at+0x10);
        if(kind==6) {
            size_t children=r.deref(at+0x70), transforms=r.deref(at+0x78); size_t n=r.u16(at+0x9a);
            if(!n) return;
            if(children==SIZE_MAX || transforms==SIZE_MAX) throw std::runtime_error("Missing composite arrays");
            r.Need(children,n*8); r.Need(transforms,n*64);
            for(size_t i=0;i<n;i++) {
                size_t child=r.deref(children+i*8); if(child==SIZE_MAX) continue;
                editor::Matrix local{};
                for(int y=0;y<3;y++) for(int x=0;x<4;x++) local[y*4+x]=r.f32(transforms+i*64+4*(x*4+y));
                read(child,editor::Multiply(m,local),depth+1);
            }
            return;
        }
        struct LeafPart { editor::CollisionGeometry& g; size_t first; bool enabled;
            ~LeafPart() { if(enabled && g.indices.size()>first) g.parts.push_back({(uint32_t)first,(uint32_t)(g.indices.size()-first)}); }
        } leaf{g,g.indices.size(),kind!=4 && kind!=5};
        uint64_t material=UnknownMaterial;
        if(kind!=4 && kind!=5) {
            material=uint64_t(r.u32(at+0x4c)) | uint64_t(r.u32(at+0x5c))<<32;
            
        }
        if(kind==0) { auto c=vec(at+0x40); roundShape(c,c,r.f32(at+0x14),true,m,material); return; }
        if(kind==1 || kind==9) {
            auto lo=vec(at+0x30),hi=vec(at+0x20),a=vec(at+0x40),b=a;
            float rad=kind==1?r.f32(at+0x2c):(hi[0]-lo[0])*.5f;
            float h=(hi[1]-lo[1])*.5f-(kind==1?rad:0);
            a[1]-=std::max(0.f,h); b[1]+=std::max(0.f,h);
            roundShape(a,b,rad,kind==1,m,material); return;
        }
        if(kind==3) {
            auto lo=vec(at+0x30),hi=vec(at+0x20); std::array<editor::Vec,8> p;
            for(int i=0;i<8;i++) for(int a=0;a<3;a++) p[i][a]=(i&(1<<a))?hi[a]:lo[a];
            box(p,m,material); return;
        }
        if(kind!=4 && kind!=5) return;
        size_t nv=r.u32(at+0xd0),np=r.u32(at+0xd4);
        if(nv>1000000 || np>2000000) throw std::runtime_error("Collision resource limit");
        size_t vs=r.deref(at+0xb0),ps=r.deref(at+0x88),ms=r.deref(at+0xf0),mi=r.deref(at+0x118);
        size_t nm=r.u8(at+0x120);
        if(!nv || !np || vs==SIZE_MAX || ps==SIZE_MAX) return;
        r.Need(vs,nv*6); r.Need(ps,np*16);
        if(ms!=SIZE_MAX) r.Need(ms,nm*8);
        if(mi!=SIZE_MAX) r.Need(mi,np);
        auto center=vec(at+0xa0),scale=vec(at+0x90); std::vector<editor::Vec> verts(nv);
        for(size_t i=0;i<nv;i++) for(int a=0;a<3;a++) verts[i][a]=center[a]+int16_t(r.u16(vs+i*6+a*2))*scale[a];
        uint32_t base=(uint32_t)g.vertices.size(); for(auto p:verts) vertex(p,m);
        auto idx=[&](size_t q)->uint32_t { auto i=r.u16(q)&0x7fff; if(i>=nv) throw std::runtime_error("Invalid collision index"); return base+i; };
        for(size_t i=0;i<np;i++) {
            size_t first=g.indices.size();
            size_t q=ps+i*16; uint64_t id=UnknownMaterial;
            if(ms!=SIZE_MAX && mi!=SIZE_MAX) { unsigned k=r.u8(mi+i); if(k<nm) { id=r.u64(ms+k*8);  } }
            unsigned type=r.u8(q+3);
            if(type==0) tri(idx(q+4),idx(q+6),idx(q+8),id);
            else if(type==3) {
                uint32_t j[4]={idx(q+4),idx(q+6),idx(q+8),idx(q+10)};
                auto point=[&](uint32_t k)->editor::Vec { return verts[k-base]; };
                auto a=point(j[0]),b=point(j[1]),c=point(j[2]),d=point(j[3]); std::array<editor::Vec,8> p;
                for(int k=0;k<8;k++) for(int t=0;t<3;t++) {
                    float mid=(a[t]+b[t]+c[t]+d[t])*.25f;
                    float e0=(b[t]+d[t]-a[t]-c[t])*.5f,e1=(c[t]+d[t]-a[t]-b[t])*.5f,e2=(b[t]+c[t]-a[t]-d[t])*.5f;
                    p[k][t]=mid+((k&1)-.5f)*e0+(((k>>1)&1)-.5f)*e1+(((k>>2)&1)-.5f)*e2;
                } box(p,m,id);
            } else if(type==1 || type==2 || type==4) {
                auto a=verts[idx(q)-base],b=type==1?a:verts[idx(q+8)-base];
                roundShape(a,b,r.f32(q+4),type!=4,m,id);
            }
            if(g.indices.size()>first) g.parts.push_back({(uint32_t)first,(uint32_t)(g.indices.size()-first)});
        }
    }
public:
    explicit BoundDecoder(const Reader& reader):r(reader) {}
    std::shared_ptr<const editor::CollisionGeometry> Decode(size_t at) {
        read(at,editor::Identity(),0); editor::ValidateGeometry(g);
        return std::make_shared<editor::CollisionGeometry>(std::move(g));
    }
};
}
