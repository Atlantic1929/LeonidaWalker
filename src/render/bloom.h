// The game's bloom (bloom.airy in visualsettings.dat; PS_DownSampleBloomFilter*, PS_UpSampleBloomFilterBlend, PS_Composite):
// the picture is halved eight times, 13 taps each, then blended back up, 9 taps each, so that what is left in the half size
// picture is the mean of all eight, each with its own weight. A share of it is added to the picture before the tone curve.
#pragma once
struct ID3D11Device; struct ID3D11DeviceContext; struct ID3D11ShaderResourceView; struct ID3D11RenderTargetView;
class Bloom {
public:
    // several samples a pixel to one; direct: the direct sunlight (or null), joined the same way. false: not done
    bool Join(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* many, ID3D11ShaderResourceView* direct, ID3D11RenderTargetView* one, ID3D11RenderTargetView* directOne, int w, int h);
    // the last steps. scene: the picture as light, exposed; target: 8 bits. share 0: scene is what the screen shows, only copied.
    // stops: the exposure now (log2, per cd/m2), least: its lower end, around: how far each place goes to the exposure of its own surroundings,
    // gain: the picture's unit in cd/m2 for that.
    // false: nothing was drawn. The constants of grade.h must be bound
    bool Draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, ID3D11RenderTargetView* target, int w, int h, float share, float stops, float least, float around, float gain);
    void Release();                         // the pictures
    void Shutdown();
private:
    static const int kLevels = 8;
    bool Make(ID3D11Device* dev); bool Size(ID3D11Device* dev, int w, int h);
    void *tex_[kLevels] = {}, *rtv_[kLevels] = {}, *srv_[kLevels] = {};
    void *vs_ = nullptr, *ps_[5] = {}, *cb_ = nullptr, *smp_ = nullptr, *blend_ = nullptr; bool failed_ = false; int w_ = 0, h_ = 0;
};
