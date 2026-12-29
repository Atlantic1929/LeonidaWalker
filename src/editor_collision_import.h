#pragma once
#include "editor_collision.h"
#include <fstream>
#include <sstream>
#include <filesystem>
namespace editor {
// Wavefront OBJ positions and polygon faces. No external material or texture files are read.
inline std::shared_ptr<const CollisionGeometry> ReadCollisionObj(const std::filesystem::path& path) {
    std::ifstream f(path); if(!f) throw std::runtime_error("Cannot open OBJ");
    auto g=std::make_shared<CollisionGeometry>(); std::string line;
    while(std::getline(f,line)) {
        if(line.size()>1000000) throw std::runtime_error("OBJ line too long");
        std::istringstream s(line); std::string tag; s>>tag;
        if(tag=="v") {
            Vec v; if(!(s>>v[0]>>v[1]>>v[2])) throw std::runtime_error("Invalid OBJ vertex");
            if(g->vertices.size()>=1000000) throw std::runtime_error("Too many vertices");
            g->vertices.push_back(v);
        } else if(tag=="f") {
            std::vector<uint32_t> face; std::string token;
            while(s>>token) {
                if(token[0]=='#') break;
                auto slash=token.find('/'); std::string raw=token.substr(0,slash);
                size_t used=0; long long n=std::stoll(raw,&used);
                if(used!=raw.size() || n==0) throw std::runtime_error("Invalid OBJ face");
                long long idx=n>0 ? n-1 : (long long)g->vertices.size()+n;
                if(idx<0 || idx>=(long long)g->vertices.size()) throw std::runtime_error("OBJ index out of range");
                face.push_back((uint32_t)idx);
                if(face.size()>65536) throw std::runtime_error("OBJ face too large");
            }
            if(face.size()<3) throw std::runtime_error("Invalid OBJ face");
            for(size_t i=1;i+1<face.size();i++) {
                if(g->indices.size()>=6000000) throw std::runtime_error("Too many triangles");
                g->indices.insert(g->indices.end(),{face[0],face[i],face[i+1]});
            }
        }
    }
    ValidateGeometry(*g); return g;
}
}
