#pragma once
#include "editor_transform.h"
#include "json.h"
#include <filesystem>
#include <memory>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <limits>

namespace editor {
struct AssetVertex { Vec position{}, normal{}; std::array<float,2> uv{}; };
struct AssetPart {
    std::string material, textureReference;
    std::string normalTexture, roughnessTexture, metallicTexture, alphaMode="OPAQUE";
    float alphaCutoff=.5f;
    std::array<float,4> baseColor={1,1,1,1};
    float metallic=0,roughness=1;
    std::vector<AssetVertex> vertices;
    std::vector<uint32_t> indices;
};
struct ModelAsset {
    std::string id, name, source;
    std::vector<AssetPart> parts;
};
void ValidateAsset(const ModelAsset& asset);
ModelAsset ImportModel(const std::filesystem::path& path,const std::string& id);
void ExportGlb(const ModelAsset& asset,const std::filesystem::path& path);
void ExportGltf(const ModelAsset& asset,const std::filesystem::path& path);
void ExportObj(const ModelAsset& asset,const std::filesystem::path& path);
inline void WriteAsset(std::ostream& o,const ModelAsset& a) {
    o << "{\"id\":" << json::Quote(a.id) << ",\"name\":" << json::Quote(a.name)
      << ",\"source\":" << json::Quote(a.source) << ",\"parts\":[";
    for(size_t i=0;i<a.parts.size();++i) {
        if(i) o << ',';
        const auto& p=a.parts[i]; o << "{\"material\":" << json::Quote(p.material) << ",\"textureReference\":" << json::Quote(p.textureReference)
          << ",\"normalTexture\":" << json::Quote(p.normalTexture) << ",\"roughnessTexture\":" << json::Quote(p.roughnessTexture)
          << ",\"metallicTexture\":" << json::Quote(p.metallicTexture) << ",\"alphaMode\":" << json::Quote(p.alphaMode)
          << ",\"alphaCutoff\":" << p.alphaCutoff
          << ",\"baseColor\":[" << p.baseColor[0] << ',' << p.baseColor[1] << ',' << p.baseColor[2] << ',' << p.baseColor[3]
          << "],\"metallic\":" << p.metallic << ",\"roughness\":" << p.roughness << ",\"vertices\":[";
        for(size_t j=0;j<p.vertices.size();++j) {
            if(j) o << ',';
            const auto& v=p.vertices[j];
            o << '[' << v.position[0] << ',' << v.position[1] << ',' << v.position[2] << ','
              << v.normal[0] << ',' << v.normal[1] << ',' << v.normal[2] << ',' << v.uv[0] << ',' << v.uv[1] << ']';
        }
        o << "],\"indices\":[";
        for(size_t j=0;j<p.indices.size();++j) { if(j) o << ','; o << p.indices[j]; }
        o << "]}";
    }
    o << "]}";
}
inline ModelAsset ReadAsset(const json::Value& v) {
    ModelAsset a; a.id=v["id"].str(); a.name=v["name"].str(); a.source=v["source"].str();
    if(!v["parts"].isArr()) throw std::runtime_error("Invalid asset parts");
    for(const auto& q:v["parts"].arr) {
        AssetPart p; p.material=q["material"].str(); p.textureReference=q["textureReference"].str();
        p.normalTexture=q["normalTexture"].str(); p.roughnessTexture=q["roughnessTexture"].str();
        p.metallicTexture=q["metallicTexture"].str();
        if(!q["alphaMode"].str().empty()) p.alphaMode=q["alphaMode"].str();
        p.alphaCutoff=(float)q["alphaCutoff"].num(.5);
        for(size_t i=0;i<4;++i) p.baseColor[i]=(float)q["baseColor"][i].num(1);
        p.metallic=(float)q["metallic"].num(); p.roughness=(float)q["roughness"].num(1);
        if(!q["vertices"].isArr() || !q["indices"].isArr()) throw std::runtime_error("Invalid asset mesh");
        for(const auto& x:q["vertices"].arr) {
            if(x.size()!=8) throw std::runtime_error("Invalid asset vertex");
            AssetVertex t;
            for(int i=0;i<3;++i) { t.position[i]=(float)x[(size_t)i].num(std::numeric_limits<double>::quiet_NaN()); t.normal[i]=(float)x[(size_t)i+3].num(std::numeric_limits<double>::quiet_NaN()); }
            for(int i=0;i<2;++i) t.uv[i]=(float)x[(size_t)i+6].num(std::numeric_limits<double>::quiet_NaN());
            p.vertices.push_back(t);
        }
        for(const auto& x:q["indices"].arr) {
            auto n=x.i64(-1); if(n<0 || n>UINT32_MAX) throw std::runtime_error("Invalid asset index");
            p.indices.push_back((uint32_t)n);
        }
        a.parts.push_back(std::move(p));
    }
    ValidateAsset(a); return a;
}
}
