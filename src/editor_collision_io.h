#pragma once
#include "editor_collision.h"
#include <ostream>
namespace editor {
inline void WriteCollisions(std::ostream& f,const std::vector<Collision>& cs,std::string (*quote)(const std::string&)) {
    f << "[";
    for(size_t i=0;i<cs.size();i++) {
        const auto& c=cs[i]; if(!c.geometry) throw std::runtime_error("Missing collision geometry");
        ValidateGeometry(*c.geometry);
        if(i) f << ',';
        f << "{\"name\":" << quote(c.name) << ",\"owner\":" << c.owner << ",\"material\":" << c.material
          << ",\"hidden\":" << (c.hidden?"true":"false") << ",\"matrix\":[";
        for(int j=0;j<12;j++) { if(j) f << ','; f << c.transform[j]; }
        f << "],\"vertices\":[";
        for(size_t j=0;j<c.geometry->vertices.size();j++) {
            if(j) f << ','; auto v=c.geometry->vertices[j]; f << '[' << v[0] << ',' << v[1] << ',' << v[2] << ']';
        }
        f << "],\"indices\":[";
        for(size_t j=0;j<c.geometry->indices.size();j++) { if(j) f << ','; f << c.geometry->indices[j]; }
        f << "]}";
    }
    f << "]";
}
inline std::vector<Collision> ReadCollisions(const json::Value& cs,size_t owners) {
    if(!cs.isArr() || cs.size()>100000) throw std::runtime_error("Invalid collisions");
    auto number=[](const json::Value& v)->float {
        double n=v.num(std::numeric_limits<double>::quiet_NaN());
        if(!std::isfinite(n) || std::abs(n)>1e8) throw std::runtime_error("Invalid collision number");
        return (float)n;
    };
    std::vector<Collision> out;
    for(const auto& v:cs.arr) {
        Collision c; c.name=v["name"].str(); c.owner=v["owner"].i32(-2);
        double mat=v["material"].num(-1);
        if(c.owner< -1 || c.owner>=(int)owners || mat<0 || mat>UINT32_MAX || std::floor(mat)!=mat ||
           !v["matrix"].isArr() || v["matrix"].size()!=12) throw std::runtime_error("Invalid collision");
        c.material=(uint32_t)mat; c.hidden=v["hidden"].boolean();
        for(int j=0;j<12;j++) c.transform[j]=number(v["matrix"][(size_t)j]);
        Matrix inv; if(!Inverse(c.transform,inv)) throw std::runtime_error("Singular collision transform");
        auto g=std::make_shared<CollisionGeometry>();
        const auto& vs=v["vertices"]; const auto& is=v["indices"];
        if(!vs.isArr() || vs.size()>1000000 || !is.isArr() || is.size()>6000000) throw std::runtime_error("Invalid collision mesh");
        for(const auto& pt:vs.arr) {
            if(!pt.isArr() || pt.size()!=3) throw std::runtime_error("Invalid collision vertex");
            g->vertices.push_back({number(pt[0]),number(pt[1]),number(pt[2])});
        }
        for(const auto& n:is.arr) {
            double x=n.num(-1); if(x<0 || x>=g->vertices.size() || std::floor(x)!=x) throw std::runtime_error("Invalid collision index");
            g->indices.push_back((uint32_t)x);
        }
        ValidateGeometry(*g); c.geometry=g; out.push_back(std::move(c));
    }
    return out;
}
}
