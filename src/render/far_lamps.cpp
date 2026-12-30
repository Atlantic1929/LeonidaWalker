// The city from far: lamps and lit windows
#include "shot.h"
#include "world_index.h"

void WorldView::DropFarLamps() {
    if (farSrv_) ((ID3D11ShaderResourceView*)farSrv_)->Release(); if (farBuf_) ((ID3D11Buffer*)farBuf_)->Release(); farSrv_ = farBuf_ = nullptr; farCount_ = farStart_ = farLate_ = 0;
}

void WorldView::SetFarLamps(const void* data, size_t n, size_t stride, size_t start, size_t late) {
    if (!n || !dev_ || farSrv_) return;
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(n * stride); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = (UINT)stride; D3D11_SUBRESOURCE_DATA sd = {data};
    if (SUCCEEDED(dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&farBuf_)) && SUCCEEDED(dev_->CreateShaderResourceView((ID3D11Buffer*)farBuf_, nullptr, (ID3D11ShaderResourceView**)&farSrv_))) { farCount_ = n; farStart_ = start; farLate_ = late; }
}

static float HalfOf(uint16_t h) { const int e = h >> 10 & 31, m = h & 1023; const float v = e ? ldexpf(1 + m / 1024.0f, e - 15) : ldexpf((float)m, -24); return h >> 15 ? -v : v; }
void WorldView::SetWindows(world_index::Windows&& w) {
    if (w.list.empty() || w.groups.empty() || !dev_ || !winGroups_.empty()) return; struct G { float mid[3]; uint32_t seed; float reach[6]; int32_t type; float pad; }; std::vector<G> gs; static_assert(sizeof(world_index::Window) == 32);
    const int types = std::max((int)w.types.size() - 1, 0);         // one more: always on
    for (auto& g : w.groups) {
        G r = {}; memcpy(r.mid, g.mid, 12); memcpy(r.reach, g.reach, 24); r.seed = g.seed; r.type = g.type >= 0 && g.type < types && w.types[g.type + 1] > w.types[g.type] ? g.type : types; gs.push_back(r);
        WinGroup c = {}; float d = 0; for (int a = 0; a < 3; a++) { c.at[a] = (g.lo[a] + g.hi[a]) / 2; const float h = (g.hi[a] - g.lo[a]) / 2; d += h * h; c.mid[a] = g.mid[a]; } c.r = sqrtf(d) + 5; c.reach = g.reach[2]; c.first = g.first; c.count = g.count; winGroups_.push_back(c);
    }
    auto make = [&](int k, const void* data, size_t n, UINT stride, bool still) {
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(n * stride); bd.Usage = still ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = stride; D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
        if (SUCCEEDED(dev_->CreateBuffer(&bd, data ? &sd : nullptr, (ID3D11Buffer**)&winBuf_[k]))) dev_->CreateShaderResourceView((ID3D11Buffer*)winBuf_[k], nullptr, (ID3D11ShaderResourceView**)&winSrv_[k]);
    };
    make(0, w.list.data(), w.list.size(), sizeof(world_index::Window), true); make(1, gs.data(), gs.size(), sizeof(G), true); make(2, nullptr, types + 1, sizeof(WinState), false);
    // which windows are near a point, for the rooms: cells of 4 m, by a number made of their place
    const uint32_t kMask = 0xfffff; std::vector<uint32_t> heads(kMask + 2), items; std::vector<std::pair<uint32_t, uint32_t>> in; in.reserve(w.list.size() * 3);
    for (uint32_t i = 0; i < w.list.size(); i++) {
        const auto& q = w.list[i]; int lo[3], hi[3]; for (int a = 0; a < 3; a++) { const float x = HalfOf(q.edge[a]), y = HalfOf(q.edge[3 + a]), l = q.pos[a] - std::max(x, 0.0f) - std::max(y, 0.0f) - 0.5f, h = q.pos[a] - std::min(x, 0.0f) - std::min(y, 0.0f) + 0.5f; lo[a] = (int)floorf(l / 4); hi[a] = std::min((int)floorf(h / 4), lo[a] + 12); }
        for (int x = lo[0]; x <= hi[0]; x++) for (int y = lo[1]; y <= hi[1]; y++) for (int z = lo[2]; z <= hi[2]; z++) { const uint32_t h = ((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u) & kMask; in.push_back({h, i}); heads[h + 1]++; }
    }
    for (uint32_t h = 0; h <= kMask; h++) heads[h + 1] += heads[h];
    items.resize(in.size()); { std::vector<uint32_t> at(heads.begin(), heads.end() - 1); for (auto& [h, i] : in) items[at[h]++] = i; }
    make(3, heads.data(), heads.size(), 4, true); make(4, items.data(), items.size(), 4, true);
    winTypes_ = std::move(w.types); if (winTypes_.empty()) winTypes_.push_back(0); for (auto& s : w.states) { winStates_.push_back({s.light, 0, (int32_t)s.minute * 60, s.spread * 60, s.rgb, 0}); }
}

// What the windows show at this hour, for the rooms behind them and for those seen from far; false: no windows are known
bool WorldView::PrepareWindows(int H) {
    ID3D11DeviceContext* ctx = ctx_; for (void* p : winSrv_) if (!p) return false;
    // what each kind of light does now, and did before
    const int32_t clock = (int32_t)(fmodf(hour + 24, 24.0f) * 3600); std::vector<WinState> now;
    for (size_t t = 0; t + 1 < winTypes_.size(); t++) {
        const int a = (int)winTypes_[t], n = (int)winTypes_[t + 1] - a; WinState r = {1, 1, 0, 0, 0, 0};
        if (n > 0) { int k = -1; for (int i = 0; i < n; i++) if (winStates_[a + i].from <= clock) k = i; const bool wrap = k < 0; if (wrap) k = n - 1; r = winStates_[a + k]; const WinState& p = winStates_[a + (k + n - 1) % n]; r.before = p.now; r.rgbBefore = p.rgb; if (wrap) r.from -= 86400; }
        now.push_back(r);
    }
    now.push_back({1, 1, 0, 0, 0, 0}); if (now.size() != winNow_.size() || memcmp(now.data(), winNow_.data(), now.size() * sizeof(WinState))) { winNow_ = std::move(now); ctx->UpdateSubresource((ID3D11Buffer*)winBuf_[2], 0, nullptr, winNow_.data(), 0, 0); }
    // the 64 colours a window may have, out of the program; visualsettings.dat: windowemissives.additiveQuadIntensityMultiplier, crossfadeLength, streamingExtents
    static const uint8_t kColours[64][3] = {{93, 127, 254}, {93, 127, 254}, {202, 219, 252}, {232, 240, 255}, {255, 249, 232}, {255, 220, 183}, {255, 180, 99}, {255, 151, 39}, {255, 102, 9}, {246, 251, 173}, {239, 249, 86}, {219, 255, 189}, {172, 255, 105}, {154, 255, 218}, {39, 255, 176}, {39, 255, 125}, {50, 68, 135}, {80, 98, 135}, {108, 117, 134}, {124, 128, 136}, {136, 133, 124}, {136, 117, 98}, {136, 96, 53}, {136, 81, 21}, {136, 54, 5}, {131, 134, 92}, {127, 133, 46}, {117, 136, 101}, {92, 136, 56}, {82, 136, 116}, {21, 136, 94}, {21, 136, 67}, {26, 35, 70}, {42, 51, 70}, {56, 61, 70}, {65, 67, 71}, {71, 69, 65}, {71, 61, 51}, {71, 50, 28}, {71, 42, 11}, {71, 28, 3}, {68, 70, 48}, {66, 69, 24}, {61, 71, 53}, {48, 71, 29}, {43, 71, 61}, {11, 71, 49}, {11, 71, 35}, {11, 71, 35}, {24, 29, 39}, {31, 34, 39}, {36, 38, 40}, {40, 39, 36}, {40, 34, 29}, {40, 28, 16}, {40, 24, 6}, {40, 16, 2}, {38, 39, 27}, {37, 39, 13}, {34, 40, 30}, {27, 40, 16}, {24, 40, 34}, {6, 40, 27}, {6, 40, 20}};
    static const bool only = [] { const char* v = getenv("TTPF_WINDOWS"); return !v || *v != '1'; }();      // nearer than that the rooms are drawn (1: testing aid, everywhere)
    static const float kLoose = getenv("TTPF_LOOSE") ? (float)atof(getenv("TTPF_LOOSE")) : 1;      // the light of a room no window is known for
    struct K { float k[4], fade[4]; uint32_t pal[64]; } k = {{(float)clock, 5, 2 * tanf(kFov / 2) / H, only ? 1.f : 0.f}, {100, 8000, kLoose, 0.25f}, {}}; for (int i = 0; i < 64; i++) k.pal[i] = kColours[i][0] | kColours[i][1] << 8 | kColours[i][2] << 16;
    if (!winCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof k; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&winCb_))) return false; }
    ctx->UpdateSubresource((ID3D11Buffer*)winCb_, 0, nullptr, &k, 0, 0);
    ctx->PSSetConstantBuffers(9, 1, (ID3D11Buffer**)&winCb_); ctx->PSSetShaderResources(40, 5, (ID3D11ShaderResourceView**)winSrv_); return true;
}

// The lit windows of far buildings, into the picture of the far lamps
int WorldView::DrawWindows(int H, const float planes[6][4], const float eye[3]) {
    ID3D11DeviceContext* ctx = ctx_; ID3D11ShaderResourceView* rooms = clouds.farPicture(4); if (winGroups_.empty() || !winVs_ || !winPs_ || !rooms || !PrepareWindows(H)) return 0;
    static const bool only = [] { const char* v = getenv("TTPF_WINDOWS"); return !v || *v != '1'; }();      // nearer than that the rooms are drawn (1: testing aid, everywhere)
    ctx->VSSetShader((ID3D11VertexShader*)winVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)winPs_, nullptr, 0); ctx->VSSetShaderResources(40, 3, (ID3D11ShaderResourceView**)winSrv_); ctx->VSSetConstantBuffers(9, 1, (ID3D11Buffer**)&winCb_); ctx->PSSetShaderResources(0, 1, &rooms);
    uint32_t from = 0, to = 0; int draws = 0; auto flush = [&] { if (to > from) { ctx->Draw((to - from) * 6, from * 6); draws++; } from = to = 0; };
    for (auto& g : winGroups_) {
        if (Gone(g.script)) { flush(); continue; }
        const float d = sqrtf((g.mid[0] - eye[0]) * (g.mid[0] - eye[0]) + (g.mid[1] - eye[1]) * (g.mid[1] - eye[1]) + (g.mid[2] - eye[2]) * (g.mid[2] - eye[2])); if (d > 8000 || (only && d < g.reach - 100)) continue;
        bool in = true; for (int i = 0; i < 6 && in; i++) in = planes[i][0] * g.at[0] + planes[i][1] * g.at[1] + planes[i][2] * g.at[2] + planes[i][3] > -g.r; if (!in) continue;
        if (to > from && g.first >= to && g.first - to < 256) to = g.first + g.count; else { flush(); from = g.first; to = g.first + g.count; }       // a few unseen ones between cost less than one more call
    }
    flush(); ID3D11ShaderResourceView* off[3] = {}; ctx->VSSetShaderResources(40, 3, off); return draws;
}

// The lamps seen from far, over the finished scene and under the clouds. scene (t resolved copy) and depthSrv_ have to be up to date
void WorldView::DrawFarLamps(int W, int H, int hour, void* target, const float planes[6][4], const float eye[3]) {
    ID3D11DeviceContext* ctx = ctx_; ID3D11ShaderResourceView* pic[4]; for (int k = 0; k < 4; k++) if (!(pic[k] = clouds.farPicture(k))) return;
    if (!farSrv_ || !farVs_ || !farPs_ || !farJoinPs_) return;
    if (!farTex_ || farW_ != W || farH_ != H) {
        REL(ID3D11ShaderResourceView, farTexSrv_); REL(ID3D11RenderTargetView, farRtv_); REL(ID3D11Texture2D, farTex_); farW_ = W; farH_ = H;
        D3D11_TEXTURE2D_DESC t = {}; t.Width = W; t.Height = H; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&t, nullptr, (ID3D11Texture2D**)&farTex_))) return;
        dev_->CreateRenderTargetView((ID3D11Texture2D*)farTex_, nullptr, (ID3D11RenderTargetView**)&farRtv_); dev_->CreateShaderResourceView((ID3D11Texture2D*)farTex_, nullptr, (ID3D11ShaderResourceView**)&farTexSrv_);
    }
    if (!farAdd_) { D3D11_BLEND_DESC b = {}; auto& r = b.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = r.DestBlend = r.SrcBlendAlpha = r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; dev_->CreateBlendState(&b, (ID3D11BlendState**)&farAdd_); }
    // visualsettings.dat: lodlight.distant.*.fadeNear, fadeFar, range; distantlights.lightScreenCoverage, lightWorldArea, transmittanceScale, twinkle*
    struct K { float from[4], slope[4], most[4], size[4], twinkle[4]; uint32_t hour; float time, pad[2]; } k = {{30, 37, 70, 0}, {1 / 7.0f, 1 / 63.0f, 1 / 80.0f, 0}, {3000, 6500, 10000, 0},
        {0.011111f * H / W, 0.011111f, H * 0.05f / tanf(kFov / 2), 0.0007f}, {fmodf(FlowTime() * 0.01953125f, 1.0f), 100, 100, 1 / 4900.0f}, (uint32_t)hour % 24, FlowTime(), {}};
    if (!farCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof k; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&farCb_))) return; }
    ctx->UpdateSubresource((ID3D11Buffer*)farCb_, 0, nullptr, &k, 0, 0);
    const float black[4] = {}; ctx->ClearRenderTargetView((ID3D11RenderTargetView*)farRtv_, black); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&farRtv_, nullptr);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsOff_, 0); ctx->OMSetBlendState((ID3D11BlendState*)farAdd_, black, 0xffffffff);
    ctx->VSSetShader((ID3D11VertexShader*)farVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)farPs_, nullptr, 0); ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&farSrv_);
    ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&farCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&farCb_); ctx->VSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_); ctx->VSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_);
    ctx->PSSetShaderResources(0, 1, &pic[0]); ctx->PSSetShaderResources(2, 1, &pic[1]); ctx->VSSetShaderResources(1, 1, &pic[2]); ctx->VSSetShaderResources(3, 1, &pic[3]); ctx->VSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_); ctx->PSSetShaderResources(16, 1, (ID3D11ShaderResourceView**)&depthSrv_); ctx->Draw((UINT)(farCount_ - (scripts < 2 ? farLate_ : 0) - (scripts < 1 ? farStart_ : 0)) * 6, 0);
    static const bool kDark = [] { const char* v = getenv("TTPF_WINDOWS"); return v && *v == '0'; }();       // testing aid
    if (!kDark) DrawWindows(H, planes, eye);
    ID3D11ShaderResourceView* off[1] = {}; ctx->VSSetShaderResources(40, 1, off); ctx->VSSetShaderResources(1, 1, off); ctx->VSSetShaderResources(3, 1, off); ctx->PSSetShaderResources(16, 1, off); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&target, nullptr);
    ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)farJoinPs_, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, (ID3D11ShaderResourceView**)&farTexSrv_); ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 1, off); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}

// before the water: it mirrors them
void WorldView::DrawCity(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    static const bool kNone = [] { const char* v = getenv("TTPF_FAR"); return v && *v == '0'; }();      // testing aid
    if (farSrv_ && !kNone && lampsOn && !orbit && textured && !wire && depthSrv_ && sceneSrv_ && samples_ > 1 && sunUp_ < 0.15f) {
        ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_);
        DrawFarLamps(shot.W, shot.H, (int)hour, shot.targets[0], shot.planes, cam); ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_); shot.boundCb = nullptr; draws++;
        const float bf[4] = {}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
}
