// Light that does not reach corners: the game's CS_ScreenSpaceBentCones and the part of CS_FinalGather that uses it.
// For every pixel the depth picture is searched along two lines for what stands above the surface; what is left open is a cone,
// kept as its middle direction times its width. The light of the sky and the ground is then gathered in that cone only.
#pragma once
struct ID3D11Device; struct ID3D11DeviceContext; struct ID3D11ShaderResourceView; struct ID3D11RenderTargetView;
class Occlusion {
public:
    struct View {
        ID3D11ShaderResourceView *depth, *light, *normal;       // several samples: reversed depth, the sky's light in the picture, normals
        ID3D11ShaderResourceView *scene, *direct;               // one sample: the picture and (or null) the direct light's part of it
        ID3D11RenderTargetView *target, *directTarget;          // several samples: both are multiplied
        float right[4], up[4], fwd[4], amb[4][4];               // sky.h
        int W, H; bool room;
    };
    void Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const View& v);      // the constants of grade.h must be bound
    void Release();                         // the pictures
    void Shutdown();
private:
    bool Size(ID3D11Device* dev, int w, int h);
    void *tex_[2] = {}, *rtv_[2] = {}, *srv_[2] = {}, *vs_ = nullptr, *ps_[3] = {}, *cb_ = nullptr, *blend_ = nullptr; bool failed_ = false; int w_ = 0, h_ = 0;
};
