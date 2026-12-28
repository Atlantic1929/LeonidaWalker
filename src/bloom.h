// The game's bloom (bloom.airy in visualsettings.dat; PS_DownSampleBloomFilter*, PS_UpSampleBloomFilterBlend, PS_Composite):
// the picture is halved eight times, 13 taps each, then blended back up, 9 taps each, so that what is left in the half size
// picture is the mean of all eight, each with its own weight. A share of it is added to the picture before the tone curve.
#pragma once
struct ID3D11Device; struct ID3D11DeviceContext; struct ID3D11ShaderResourceView; struct ID3D11RenderTargetView;
class Bloom {
public:
    // scene: the finished picture as the shaders wrote it (grade.h, Bright); target: 8 bits. share 0: only copied.
    // false: nothing was drawn. The constants of grade.h must be bound
    bool Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, ID3D11RenderTargetView* target, int w, int h, float share);
    ID3D11ShaderResourceView* linear() const { return linSrv_; }      // the picture as light, exposed, without the gradient (when share > 0)
    void Release();                         // the pictures
    void Shutdown();
private:
    static const int kLevels = 8;
    bool Size(ID3D11Device* dev, int w, int h);
    void *linTex_ = nullptr, *tex_[kLevels] = {}, *rtv_[kLevels] = {}, *srv_[kLevels] = {}, *linRtv_ = nullptr; ID3D11ShaderResourceView* linSrv_ = nullptr;
    void *vs_ = nullptr, *ps_[5] = {}, *cb_ = nullptr, *smp_ = nullptr, *blend_ = nullptr; bool failed_ = false; int w_ = 0, h_ = 0;
};
