// The game's clouds: a 256 x 256 map of where each of four kinds of cloud is (32 km, repeated), how high each reaches, and noise that
// eats into them; marched through on the GPU. After its shaders CS_CloudDensityField, CS_CloudMultiScatteringCache, CS_DensityShadowMap
// and CS_Gather (sts), with the numbers of its sts_config.xml. docs/TECHNICAL.md says what is not done like the game
#pragma once
#include <d3d11.h>

#include <memory>
#include <string>
#include <vector>

#include "json.h"
#include "rpf9.h"

class Clouds {
public:
    struct Layer { float low[4], high[4], erosion[2], density[2], blend0[4], blend1[4], alt[2], light, multi, fade, dilation, shift, pad; };      // as in the shader
    struct Map { std::string weather; int a = -1, b = -1; float wind[2] = {}; };      // textures; metres a second
    struct Picture { int width = 0, height = 0, depth = 0, dxgi = 0; std::vector<std::vector<uint8_t>> levels; };
    struct Data { Layer layers[4] = {}; float scatter[3] = {1, 1, 1}, absorb[3] = {}, scale[3] = {4000, 1000, 200}, speed[3] = {1, 1.1f, 1.2f}, bend[4] = {800, 4000, 8000, 1.15f}, skyShare = 1.5f, bias = -0.01f; std::vector<Map> maps; int cirrus = -1, city = -1, dot = -1, twinkle = -1, blink[2] = {-1, -1}, rooms = -1; float cirrusTile[2] = {0.6f, 0.6f}, cityBox[4] = {-12551, -8199, 3591, 17671}; std::vector<Picture> pictures; int profile = -1, noise = -1; };
    static std::shared_ptr<Data> Read(rpf9::Archives& files);       // throws

    struct View {
        int samples = 1;                                // of a pixel
        ID3D11ShaderResourceView* depth;                // the picture's, multisampled
        ID3D11ShaderResourceView *scene, *sky;          // what is drawn so far, resolved; the sky's picture without clouds
        ID3D11RenderTargetView *target, *direct;        // direct (or null): the sunlight ray traced shadows take away
        int width, height; float cam[3], fwd[3], right[3], up[3];      // right, up: half the picture at 1 m
        float light[3], energy[3], haze[4], ray[4], sun[3], amb[3];    // towards the sun or moon; its light up there; Sky::Consts
        float base, top, radius, multi, skyGain, time, cirrus[4], cirrusLight[4], cirrusHeight, cirrusLeast, cityLight[3], cityGain, cityShape[4]; bool still;      // metres; how much light scattered often is raised; the picture's exposure / the sky picture's
                                                        // cirrus: density of the two kinds, of the veil, its falloff; its light, w how far forward it is scattered; metres, least share;
                                                        // city: its light, exposed; bottom, top, falloff, cone
    };
    void Set(std::shared_ptr<Data> d) { data_ = std::move(d); }
    bool Ready() const { return data_ && !failed_; }
    bool Has(const std::string& weather) const;         // clouds for it
    // before the scene: brings the field, the shadow and the light inside up to date
    void Prepare(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& weather, const View& v);
    void Draw(ID3D11DeviceContext* ctx, const View& v);                       // after it
    ID3D11ShaderResourceView* shadow() const { return shadowSrv_; }           // 32 km, repeated: height where the cloud begins, extinction, optical depth
    ID3D11ShaderResourceView* sky() const { return panoSrv_; }                // Sky::picture with the clouds in it
    // for the lamps seen from far: a dot of light, noise in a, how lamps blink: colour, strength. Null until Prepare has run
    ID3D11ShaderResourceView* farPicture(int k) const { const int i = !data_ ? -1 : k == 4 ? data_->rooms : k > 1 ? data_->blink[k - 2] : k ? data_->twinkle : data_->dot; return i < 0 || (size_t)i >= pic_.size() ? nullptr : pic_[i]; }
    void Offset(float o[2]) const { o[0] = drift_[0]; o[1] = drift_[1]; }
    // light of the cloudy sky as Sky::Consts::amb, from the last picture read back; mean sunlight that gets through around the camera
    bool Ambient(float amb[4][4], float& through) const;
    void Release(bool all);

private:
    bool Make(ID3D11Device* dev);
    void Constants(ID3D11DeviceContext* ctx, const View& v, int slice);
    std::shared_ptr<Data> data_; bool failed_ = false; int map_ = -2, frame_ = 0, slice_ = 0, w_ = 0, h_ = 0, passes_ = 0; uint64_t light_ = 0; bool history_ = false, haveAmb_ = false, asked_ = false;
    float drift_[2] = {}, noiseAt_[3][2] = {}, bendAt_[2] = {}, cirrusAt_[2] = {}, last_ = -1, amb_[4][4] = {}, through_ = 1, pcam_[3] = {}, pf_[3] = {}, pr_[3] = {}, pu_[3] = {};
    std::vector<ID3D11ShaderResourceView*> pic_;
    ID3D11ComputeShader *fieldCs_ = nullptr, *multiCs_ = nullptr, *shadowCs_ = nullptr, *marchCs_ = nullptr, *joinCs_ = nullptr, *panoCs_ = nullptr;
    ID3D11VertexShader* vs_ = nullptr; ID3D11PixelShader *ps_ = nullptr, *edgePs_ = nullptr; ID3D11Buffer* cb_ = nullptr; ID3D11SamplerState *wrap_ = nullptr, *clamp_ = nullptr; ID3D11BlendState *blend_ = nullptr, *edgeBlend_ = nullptr;
    ID3D11DepthStencilState* off_ = nullptr; ID3D11RasterizerState* raster_ = nullptr;
    ID3D11Texture2D *panoTex_ = nullptr, *panoRead_ = nullptr;
    ID3D11ShaderResourceView *fieldSrv_ = nullptr, *multiSrv_ = nullptr, *shadowSrv_ = nullptr, *panoSrv_ = nullptr, *nowSrv_[2] = {}, *oldSrv_[2] = {}, *farSrv_[2] = {};
    ID3D11UnorderedAccessView *fieldUav_ = nullptr, *multiUav_ = nullptr, *shadowUav_ = nullptr, *panoUav_ = nullptr, *nowUav_[2] = {}, *oldUav_[2] = {}, *farUav_[2] = {};
};
