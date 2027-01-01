// Sea, rivers and running water
#include "shot.h"

// the picture and depth under the water, and its maps
void WorldView::PrepareWater(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (shot.waterPass && (water || !shot.wet.empty())) {
        ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        // water writes its depth: where two surfaces lie over each other (a river 1.2 m above the marsh) the upper one is seen
        ID3D11DepthStencilView* zv = (ID3D11DepthStencilView*)dsv_;
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_);
        ctx->OMSetRenderTargets(shot.nTargets, shot.targets, zv);
        ID3D11ShaderResourceView* v6[6] = {(ID3D11ShaderResourceView*)depthSrv_, (ID3D11ShaderResourceView*)sceneSrv_, (ID3D11ShaderResourceView*)waterMap_[0],
            (ID3D11ShaderResourceView*)waterMap_[1], (ID3D11ShaderResourceView*)waterMap_[2], (ID3D11ShaderResourceView*)waterMap_[3]};
        ctx->PSSetShaderResources(16, 6, v6);
        if (!detailNoise_) MakeDetailNoise();
        ctx->PSSetShaderResources(15, 1, (ID3D11ShaderResourceView**)&detailNoise_);
        static const bool still = getenv("TTPF_TIME") != nullptr; const float a = timecycle.Var(weather, "rain.angle", 0) * 0.01745329f;
        ocean.Bind(dev_, ctx, FlowTime(), timecycle.Get("water_ocean_beaufort_scale", 3), timecycle.Get("water_ocean_fetch", 100), sinf(a), cosf(a), still, !orbit && ocean.Ready());
        static const bool flat = getenv("TTPF_NO_SHORE") != nullptr;      // testing aid
        shoreOn_ = shore.Bind(dev_, ctx, FlowTime(), timecycle.Get("water_ocean_beaufort_scale", 3), cam, waterLevel, !orbit && !flat && shoreVs_ && shore.Ready() && water && room < 0);
    }
}

void WorldView::DrawSea(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (water && !wire && waterVb_ && waterInst_ && (room < 0 || timecycle.Setting("water_rendering_disabled", 0) < 0.5f)) {
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)waterInst_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            Inst w = {{1, 0, 0, floorf(cam[0] / 1000) * 1000, 0, 1, 0, floorf(cam[1] / 1000) * 1000, 0, 0, 1, waterLevel}};
            memcpy(mp.pData, &w, sizeof w);
            ctx->Unmap((ID3D11Buffer*)waterInst_, 0);
            ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
            ctx->PSSetShader((ID3D11PixelShader*)(shot.waterPass ? waterPs_ : ps_), nullptr, 0);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)waterVb_, (ID3D11Buffer*)waterInst_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)waterIb_, DXGI_FORMAT_R32_UINT, 0);
            static const float zero[16] = {};
            if (shot.waterPass) shot.one = zero;
            Constants(shot, 0, 0, 1); shot.one = kPlain.one;
            ctx->DrawIndexedInstanced(6, 1, 0, 0, 0);
            draws++;
            if (shot.waterPass && shoreOn_ && fabsf(cam[2] - waterLevel) < 800) {      // the waves that break on the shore
                shot.one = zero; Constants(shot, 0, 0, 1, 0, 0, 0, 2); shot.one = kPlain.one;
                ctx->VSSetShader((ID3D11VertexShader*)shoreVs_, nullptr, 0); ctx->VSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_); shore.DrawGrid(ctx); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); draws++;
            }
        }
    }
}

// water that is part of a model: still first, then the sheets that run over things
void WorldView::DrawWaterParts(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (shot.waterPass && (water || !shot.wet.empty())) {
        ctx->PSSetShader((ID3D11PixelShader*)waterPs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        // still water first, then the sheets that run over things
        std::stable_sort(shot.wet.begin(), shot.wet.end(), [&](const Shot::Wet& a, const Shot::Wet& b) { auto at = [&](const Shot::Wet& w) { const int f = models_[w.model].subs[w.sub].flow; return f == 4 ? 1 : f ? 2 : 0; }; return at(a) < at(b); });      // still, what floats on it, running
        bool flowing = false, floats = false;
        for (auto& d : shot.wet) {
            WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; AskAgain(m);
            if (s.flow == 5 || (s.flow && !flowPs_)) continue;
            if (s.flow == 4) {
                static const bool bare = getenv("TTPF_NO_SCUM") != nullptr;      // testing aid
                ID3D11ShaderResourceView* t[7] = {s.diffuse ? atlas::Get(s.diffuse) : nullptr}; bool all = t[0] && scumPs_ && !bare;
                for (int k = 0; k < 6; k++) { t[k + 1] = s.scum[k] ? atlas::Get(s.scum[k]) : nullptr; all &= t[k + 1] != nullptr; }
                if (!all) continue;
                if (!floats) { floats = true; const float bf[4] = {}; ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsOff_, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff); ctx->PSSetShader((ID3D11PixelShader*)scumPs_, nullptr, 0); }      // (it compares the depth itself)
                ctx->PSSetShaderResources(0, 7, t);
            }
            else if (s.flow && !flowing) {
                flowing = true;
                ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
                ctx->PSSetShader((ID3D11PixelShader*)flowPs_, nullptr, 0);
                MakeNoise();
                ctx->PSSetShaderResources(24, 2, (ID3D11ShaderResourceView**)noise_);
                static const bool still = getenv("TTPF_NO_SWAY") != nullptr;      // testing aid
                if (flowVs_ && noise_[1] && !still) {
                    ctx->VSSetShader((ID3D11VertexShader*)flowVs_, nullptr, 0);
                    ctx->VSSetShaderResources(25, 1, (ID3D11ShaderResourceView**)&noise_[1]);
                    ctx->VSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_);
                }
                const float bf[4] = {};
                ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
            }
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
            shot.one = s.one;
            if (s.flow == 4) { ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); Constants(shot, 1, 0, 4, 1); }
            else if (s.flow) {
                ID3D11ShaderResourceView* t[2] = {s.diffuse ? atlas::Get(s.diffuse) : nullptr, s.overlay ? atlas::Get(s.overlay) : nullptr};
                ID3D11ShaderResourceView* nm[2] = {s.normals[0] ? atlas::Get(s.normals[0]) : nullptr, s.normals[1] ? atlas::Get(s.normals[1]) : nullptr};
                if (!nm[1]) nm[1] = nm[0];
                ctx->PSSetShaderResources(0, 2, t); ctx->PSSetShaderResources(4, 2, nm);
                ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
                Constants(shot, 1, 0, (float)s.flow, 1, 0, nm[0] && normalMaps ? 1.0f : 0.0f);
            } else {
                static const bool bare = getenv("TTPF_NO_PLANTS") != nullptr, still = getenv("TTPF_NO_RIVERS") != nullptr;      // testing aids
                ID3D11ShaderResourceView* c = s.maskTex && !bare ? atlas::Get(s.diffuse) : nullptr, *k = c ? atlas::Get(s.maskTex) : nullptr;
                if (k) { ctx->PSSetShaderResources(0, 1, &c); ctx->PSSetShaderResources(2, 1, &k); }
                ID3D11ShaderResourceView* r[2] = {s.river[0] ? atlas::Get(s.river[0]) : nullptr, s.river[1] ? atlas::Get(s.river[1]) : nullptr}; const bool runs = r[0] && r[1] && !still;
                if (runs) ctx->PSSetShaderResources(60, 2, r);
                Constants(shot, 1, 0, 0, k ? 7.0f : 1.0f, 0, 0, runs ? 1.0f : 0.0f);
            }
            ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
            draws++;
        }
        if (flowing) ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        if (flowing || floats) { const float bf[4] = {}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff); }
        shot.one = kPlain.one;
        DrawLenses(shot);
        ID3D11ShaderResourceView* off[6] = {};
        ctx->PSSetShaderResources(16, 6, off); shore.Unbind(ctx);
        ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
}

// Lamp lenses and windows, the farthest first
void WorldView::DrawLenses(Shot& shot) {
    std::vector<std::pair<float, const Shot::Wet*>> all;
    for (auto& d : shot.wet) { const WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; if (s.flow != 5) continue; float a = 0; for (int k = 0; k < 3; k++) a += (s.mid[k] - cam[k]) * (s.mid[k] - cam[k]); all.push_back({orbit ? sqrtf(a) : m.nearAt, &d}); }
    if (all.empty() || !lensPs_ || !blendLens_) return;
    std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first > b.first; });
    ID3D11DeviceContext* ctx = ctx_; const float bf[4] = {};
    ctx->OMSetRenderTargets(1, shot.targets, (ID3D11DepthStencilView*)dsv_);              // (a blend by two colours has one target)
    ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendLens_, bf, 0xffffffff);
    ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)lensPs_, nullptr, 0);
    for (auto& [far_, d] : all) {
        WorldModel& m = models_[d->model]; auto& s = m.subs[d->sub]; AskAgain(m); auto get = [](uint64_t v) { return v ? atlas::Get(v) : nullptr; };
        ID3D11ShaderResourceView *t[4] = {get(s.diffuse), get(s.overlay), get(s.maskTex), get(s.metalMap)}, *nm = get(s.normals[0]); if (!t[0] || !t[1] || !t[2] || !t[3]) continue;
        ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_}; UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
        ctx->IASetVertexBuffers(0, 2, bufs, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
        ctx->PSSetShaderResources(0, 4, t); ctx->PSSetShaderResources(4, 1, &nm); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
        const bool dirty = s.vehicleCb && s.dirt[0] && atlas::Get(s.dirt[0]); if (dirty) { BindDirt(s); ctx->PSSetConstantBuffers(3, 1, (ID3D11Buffer**)&s.vehicleCb); }
        if (s.sticker[0]) { ID3D11ShaderResourceView* on[2] = {get(s.sticker[0]), get(s.sticker[1])}; if (!on[0]) continue; ctx->PSSetShaderResources(5, 2, on); }
        shot.one = s.one; Constants(shot, 1, 0, 5, 1, 0, 0, nm && normalMaps ? 1.0f : 0.0f, (s.sticker[0] && atlas::Srgb(s.sticker[0]) ? 1.0f : 0.0f) + (dirty ? 2.0f : 0.0f));
        ctx->DrawIndexedInstanced(s.count, (UINT)(d->e - d->k), s.first, 0, (UINT)d->k); draws++;
    }
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); shot.one = kPlain.one; ID3D11ShaderResourceView* fine = atlas::Detail(); ctx->PSSetShaderResources(14, 1, &fine);
}
