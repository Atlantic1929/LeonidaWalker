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
        std::stable_sort(shot.wet.begin(), shot.wet.end(), [&](const Shot::Wet& a, const Shot::Wet& b) { return !models_[a.model].subs[a.sub].flow && models_[b.model].subs[b.sub].flow; });
        bool flowing = false;
        for (auto& d : shot.wet) {
            WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; AskAgain(m);
            if (s.flow && !flowPs_) continue;
            if (s.flow && !flowing) {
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
            if (s.flow) {
                ID3D11ShaderResourceView* t[2] = {s.diffuse ? atlas::Get(s.diffuse) : nullptr, s.overlay ? atlas::Get(s.overlay) : nullptr};
                ID3D11ShaderResourceView* nm[2] = {s.normals[0] ? atlas::Get(s.normals[0]) : nullptr, s.normals[1] ? atlas::Get(s.normals[1]) : nullptr};
                if (!nm[1]) nm[1] = nm[0];
                ctx->PSSetShaderResources(0, 2, t); ctx->PSSetShaderResources(4, 2, nm);
                ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
                Constants(shot, 1, 0, (float)s.flow, 1, 0, nm[0] && normalMaps ? 1.0f : 0.0f);
            } else {
                static const bool bare = getenv("TTPF_NO_PLANTS") != nullptr;      // testing aid
                ID3D11ShaderResourceView* c = s.maskTex && !bare ? atlas::Get(s.diffuse) : nullptr, *k = c ? atlas::Get(s.maskTex) : nullptr;
                if (k) { ctx->PSSetShaderResources(0, 1, &c); ctx->PSSetShaderResources(2, 1, &k); }
                Constants(shot, 1, 0, 0, k ? 7.0f : 1.0f);
            }
            ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
            draws++;
        }
        if (flowing) ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        if (flowing) { const float bf[4] = {}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff); }
        shot.one = kPlain.one;
        ID3D11ShaderResourceView* off[6] = {};
        ctx->PSSetShaderResources(16, 6, off);
        ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
}
