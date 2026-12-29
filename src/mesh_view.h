// DirectX 11 model görüntüleyici: parçaları ekran dışı bir hedefe çizer, ImGui içinde resim olarak gösterilir.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

struct MeshPart {
    std::string name;
    std::vector<float> pos, nrm, uv;   // 3, 3, 2 bileşen
    std::vector<uint32_t> idx;
    bool hasUV = false;
    bool visible = true;
    float color[3] = {0.7f, 0.7f, 0.7f};
    float bmin[3] = {0, 0, 0}, bmax[3] = {0, 0, 0};
    uint32_t exportTint = 0xffffff;
    uint64_t diffuse = 0;                       // atlas hash of the shader's diffusetex (0 = none)
    ID3D11ShaderResourceView* tex = nullptr;    // not owned (atlas cache)
    bool texFailed = false;
    // GPU
    void* vb = nullptr; void* ib = nullptr;
};

inline std::string ObjTextureName(uint64_t hash,uint32_t tint) {
    char name[80];
    if(tint==0xffffff) snprintf(name,sizeof name,"texture_%016llx.png",(unsigned long long)hash);
    else snprintf(name,sizeof name,"texture_%016llx_t%06x.png",(unsigned long long)hash,tint);
    return name;
}

enum ShadeMode { SHADE_TEXTURED, SHADE_SOLID, SHADE_PARTS, SHADE_NORMALS, SHADE_UV, SHADE_COUNT };

class MeshView {
public:
    void Init(ID3D11Device* dev, ID3D11DeviceContext* ctx);
    void Shutdown();
    void SetParts(std::vector<MeshPart>&& parts);   // eski parçalar bırakılır
    void Clear();
    std::vector<MeshPart>& parts() { return parts_; }

    // ImGui alanını çizer ve fare ile kamerayı yönetir; görüntü alanının boyutunu kullanır.
    void Draw(float w, float h);
    void Fit();

    int shade = SHADE_TEXTURED;
    bool alphaTest = true;              // textured: drop pixels with alpha < 0.3 (decals, grilles)
    bool wire = false, grid = true, backfaceCull = false, showBounds = false;
    int highlight = -1;                 // sağ panelde üzerine gelinen parça
    float bg[3] = {0.11f, 0.12f, 0.14f};

    size_t totalVerts() const; size_t totalTris() const;
    bool empty() const { return parts_.empty(); }
    bool SaveObj(const std::wstring& path, const std::vector<uint64_t>& exportedTextures = {}) const;

private:
    void EnsureTarget(int w, int h);
    void Render(int w, int h);
    void Release();
    bool CreatePipeline();

    ID3D11Device* dev_ = nullptr; ID3D11DeviceContext* ctx_ = nullptr;
    std::vector<MeshPart> parts_;
    int tw_ = 0, th_ = 0;
    void *msaaTex_ = nullptr, *msaaRtv_ = nullptr, *depthTex_ = nullptr, *dsv_ = nullptr, *resolveTex_ = nullptr;
    ID3D11ShaderResourceView* srv_ = nullptr;
    void *vs_ = nullptr, *ps_ = nullptr, *layout_ = nullptr, *cb_ = nullptr;
    void *lineVs_ = nullptr, *linePs_ = nullptr, *lineLayout_ = nullptr, *gridVb_ = nullptr; int gridVerts_ = 0;
    void *boxVb_ = nullptr;
    void *sampler_ = nullptr;
    void *rsSolid_ = nullptr, *rsSolidCull_ = nullptr, *rsWire_ = nullptr, *dsState_ = nullptr, *dsLine_ = nullptr;
    int samples_ = 4;
    // kamera (Z yukarı)
    float yaw_ = 0.6f, pitch_ = 0.35f, dist_ = 5, target_[3] = {0, 0, 0}, radius_ = 1;
    float sceneMin_[3] = {0, 0, 0}, sceneMax_[3] = {0, 0, 0};
};
