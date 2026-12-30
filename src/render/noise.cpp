// Noise images and the water map, shared by several passes
#include "shot.h"

// 256 x 256 smooth noise that repeats: four octaves of value noise (the game makes its own at run time)
void WorldView::MakeDetailNoise() {
    const int N = 256;
    std::vector<uint8_t> px(N * N);
    auto h = [](int x, int y, int o) { uint32_t v = (uint32_t)(x * 374761393 + y * 668265263 + o * 974711); v = (v ^ (v >> 13)) * 1274126177u; return ((v ^ (v >> 16)) & 0xFFFF) / 65535.0f; };
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float sum = 0, amp = 0.5f;
        for (int o = 0; o < 4; o++, amp *= 0.5f) {
            int c = 16 << o; float fx = x * c / (float)N, fy = y * c / (float)N;
            int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy; fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
            float a = h(ix, iy, o), b = h((ix + 1) % c, iy, o), d = h(ix, (iy + 1) % c, o), e = h((ix + 1) % c, (iy + 1) % c, o);
            sum += amp * ((a + (b - a) * fx) * (1 - fy) + (d + (e - d) * fx) * fy);
        }
        px[y * N + x] = (uint8_t)std::clamp(sum / 0.9375f * 255, 0.0f, 255.0f);
    }
    std::vector<std::vector<uint8_t>> mips{px};             // smaller ones, so that it fades out instead of sparkling
    for (int n = N / 2; n; n /= 2) {
        auto& a = mips.back(); std::vector<uint8_t> b(n * n);
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
            b[y * n + x] = (uint8_t)((a[y * 2 * n * 2 + x * 2] + a[y * 2 * n * 2 + x * 2 + 1] + a[(y * 2 + 1) * n * 2 + x * 2] + a[(y * 2 + 1) * n * 2 + x * 2 + 1] + 2) / 4);
        mips.push_back(std::move(b));
    }
    D3D11_TEXTURE2D_DESC td = {}; td.Width = td.Height = N; td.MipLevels = (UINT)mips.size(); td.ArraySize = 1; td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (size_t k = 0; k < mips.size(); k++) sd.push_back({mips[k].data(), (UINT)(N >> k), 0});
    ID3D11Texture2D* t = nullptr;
    if (FAILED(dev_->CreateTexture2D(&td, sd.data(), &t))) return;
    dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&detailNoise_);
    t->Release();
}

static struct { std::vector<uint8_t> data; std::vector<uint32_t> levels; int w = 0, h = 0, dxgi = 0; } gNoise[3];

void WorldView::SetNoise(int which, const uint8_t* data, const std::vector<uint32_t>& levels, int width, int height, int dxgi) {
    if (which < 0 || which > 2 || gNoise[which].w) return;
    size_t len = 0; for (uint32_t l : levels) len += l;
    auto& n = gNoise[which]; n.data.assign(data, data + len); n.levels = levels; n.w = width; n.h = height; n.dxgi = dxgi;
}

// seconds the flowing water has run; TTPF_TIME holds it still (testing aid)
float FlowTime() {
    static const char* fixed = getenv("TTPF_TIME");
    return fixed ? (float)atof(fixed) : (float)fmod(ImGui::GetTime(), 3600);
}

void WorldView::MakeNoise() {
    for (int k = 0; k < 3; k++) {
        auto& n = gNoise[k];
        if (noise_[k] || !n.w || n.levels.empty()) continue;
        D3D11_TEXTURE2D_DESC td = {}; td.Width = n.w; td.Height = n.h; td.MipLevels = (UINT)n.levels.size(); td.ArraySize = 1; td.Format = (DXGI_FORMAT)n.dxgi;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const UINT block = n.dxgi == 71 || n.dxgi == 80 ? 8 : 16;       // BC1, BC4: 8 bytes per 4 x 4 pixels
        std::vector<D3D11_SUBRESOURCE_DATA> sd; const uint8_t* p = n.data.data();
        for (size_t l = 0; l < n.levels.size(); l++) { sd.push_back({p, (std::max(n.w >> l, 1) + 3) / 4 * block, 0}); p += n.levels[l]; }
        ID3D11Texture2D* t = nullptr;
        if (FAILED(dev_->CreateTexture2D(&td, sd.data(), &t))) continue;
        dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&noise_[k]);
        t->Release();
    }
}

void WorldView::SetWaterMap(const uint8_t* data, size_t size, int width, int height) {
    if (!dev_ || width <= 0 || height <= 0 || size < (size_t)width * height * 2 + 2 * 512 * 1056) return;
    for (int k = 0; k < 4; k++) {
        REL(ID3D11ShaderResourceView, waterMap_[k]);
        D3D11_TEXTURE2D_DESC d = {}; d.Width = k < 2 ? width : 512; d.Height = k < 2 ? height : 1056; d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_BC6H_UF16; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {data, d.Width * 4, 0};
        data += (size_t)d.Width * d.Height;
        ID3D11Texture2D* t = nullptr;
        if (FAILED(dev_->CreateTexture2D(&d, &sd, &t))) return;
        dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&waterMap_[k]);
        t->Release();
    }
}
