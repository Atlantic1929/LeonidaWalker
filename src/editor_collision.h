#pragma once
#include "editor_transform.h"
#include "json.h"
#include <memory>
#include <vector>
#include <string>
#include <stdexcept>
#include <sstream>
#include <limits>
#include <cstdint>

namespace editor {
struct CollisionPart { uint32_t first=0, count=0; };
struct CollisionGeometry {
    std::vector<Vec> vertices;
    std::vector<uint32_t> indices;
    std::vector<CollisionPart> parts; // native leaf bounds or polygons, in index order
    std::vector<uint64_t> triangleMaterials; // empty for project meshes without native surface IDs
    mutable Vec lo{},hi{};
};
struct Collision {
    std::string name, nativeSource; // optional read-only source identity for replacement previews
    std::string interior, room;
    int owner=-1; // project entity slot, or -1 for world space
    Matrix transform=Identity(); // relative to owner when attached
    uint32_t material=0;
    bool hidden=false;
    std::shared_ptr<const CollisionGeometry> geometry;
};
inline Vec TransformPoint(const Matrix& m,Vec p) {
    Vec o{}; for(int r=0;r<3;r++) o[r]=m[r*4+3]+m[r*4]*p[0]+m[r*4+1]*p[1]+m[r*4+2]*p[2]; return o;
}
inline void ValidateGeometry(const CollisionGeometry& g) {
    if(g.vertices.empty() || g.vertices.size()>1000000 || g.indices.empty() || g.indices.size()>6000000 || g.indices.size()%3)
        throw std::runtime_error("Invalid collision mesh size");
    if(!g.triangleMaterials.empty() && g.triangleMaterials.size()!=g.indices.size()/3) throw std::runtime_error("Invalid collision materials");
    g.lo=g.hi=g.vertices[0];
    for(auto v:g.vertices) for(int a=0;a<3;a++) {
        float x=v[a]; if(!std::isfinite(x) || std::abs(x)>1e8f) throw std::runtime_error("Invalid collision vertex");
        g.lo[a]=std::min(g.lo[a],x); g.hi[a]=std::max(g.hi[a],x);
    }
    for(size_t i=0;i<g.indices.size();i+=3) {
        auto a=g.indices[i],b=g.indices[i+1],c=g.indices[i+2];
        if(a>=g.vertices.size() || b>=g.vertices.size() || c>=g.vertices.size() || a==b || a==c || b==c)
            throw std::runtime_error("Invalid collision triangle");
    }
}
inline std::shared_ptr<const CollisionGeometry> CollisionBox(float x,float y,float z) {
    if(!(x>0 && y>0 && z>0) || !std::isfinite(x+y+z)) throw std::runtime_error("Invalid box dimensions");
    auto g=std::make_shared<CollisionGeometry>();
    for(int i=0;i<8;i++) g->vertices.push_back({(i&1?1.f:-1.f)*x/2,(i&2?1.f:-1.f)*y/2,(i&4?1.f:-1.f)*z/2});
    g->indices={0,2,1,1,2,3,4,5,6,5,7,6,0,1,4,1,5,4,2,6,3,3,6,7,0,4,2,2,4,6,1,3,5,3,7,5};
    ValidateGeometry(*g); return g;
}
inline Matrix CollisionWorld(const Collision& c,const std::vector<Matrix>& owners) {
    return c.owner>=0 && (size_t)c.owner<owners.size() ? Multiply(owners[c.owner],c.transform) : c.transform;
}
inline bool CollisionAttach(Collision& c,int owner,const Matrix& ownerWorld,const Matrix& currentWorld) {
    Matrix inv; if(owner>=0 && !Inverse(ownerWorld,inv)) return false;
    c.owner=owner; c.transform=owner>=0 ? Multiply(inv,currentWorld) : currentWorld; return true;
}
inline bool CollisionRayBox(Vec o,Vec d,Vec lo,Vec hi) {
    float tMin=0,tMax=1e30f;
    for(int a=0;a<3;a++) {
        if(std::abs(d[a])<1e-12f) { if(o[a]<lo[a] || o[a]>hi[a]) return false; }
        else { float x=(lo[a]-o[a])/d[a],y=(hi[a]-o[a])/d[a]; if(x>y) std::swap(x,y); tMin=std::max(tMin,x); tMax=std::min(tMax,y); if(tMin>tMax) return false; }
    } return true;
}
inline bool CollisionBounds(const CollisionGeometry& g,const Matrix& m,Vec& lo,Vec& hi) {
    if(g.vertices.empty()) return false;
    lo=hi=TransformPoint(m,g.vertices[0]);
    for(auto v:g.vertices) { v=TransformPoint(m,v); for(int a=0;a<3;a++) { lo[a]=std::min(lo[a],v[a]); hi[a]=std::max(hi[a],v[a]); } } return true;
}
// Moller-Trumbore, with the ray parameter preserved under affine transforms.
inline bool CollisionRay(Vec origin,Vec dir,Vec a,Vec b,Vec c,float& t) {
    auto sub=[](Vec x,Vec y)->Vec { return {x[0]-y[0],x[1]-y[1],x[2]-y[2]}; };
    auto cross=[](Vec x,Vec y)->Vec { return {x[1]*y[2]-x[2]*y[1],x[2]*y[0]-x[0]*y[2],x[0]*y[1]-x[1]*y[0]}; };
    Vec e=sub(b,a),f=sub(c,a),p=cross(dir,f); float det=Dot(e,p);
    if(std::abs(det)<1e-8f) return false;
    Vec s=sub(origin,a); float u=Dot(s,p)/det; if(u<0 || u>1) return false;
    Vec q=cross(s,e); float v=Dot(dir,q)/det; if(v<0 || u+v>1) return false;
    float d=Dot(f,q)/det; if(d<0) return false; t=d; return true;
}
}
