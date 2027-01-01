// Decals and transition strips
#include "parts.h"

// some decals leave light that shines under them as it is ("decalblendmode"): they read the picture without decals, whose alpha - 1 is the share of that light
bool WorldView::PictureSoFar(Shot& shot, Parts& parts) {
    static const bool off = [] { const char* v = getenv("TTPF_DECAL_LIGHT"); return v && *v == '0'; }();      // testing aid
    if (off || !parts.shines || samples_ < 2 || !sceneSrv_ || !msaaTex_) return false;
    if (std::none_of(parts.soft.begin(), parts.soft.end(), [&](const Parts::Soft& d) { return models_[d.model].subs[d.sub].one[23] > 0; })) return false;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr); ctx_->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    BindTargets(shot); ctx_->PSSetShaderResources(53, 1, (ID3D11ShaderResourceView**)&sceneSrv_);
    return true;
}

// stickers on vehicles: the vehicle's own surface again with the colours of the sticker, blended over it
void WorldView::DrawStickers(Shot& shot, Parts& parts) {
    ID3D11ShaderResourceView* ramps = parts.stickers.empty() ? nullptr : atlas::Ramps(); if (!ramps) return;
    ID3D11DeviceContext* ctx = ctx_; const float bf[4] = {}; const bool known = shot.glossOn; if (known) { shot.glossOn = false; BindTargets(shot); }
    ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsDecal_);
    for (auto& d : parts.stickers) {
        WorldModel& m = models_[d.model]; AskAgain(m); auto& s = m.subs[d.sub]; ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_}; UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
        ctx->IASetVertexBuffers(0, 2, bufs, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0); shot.one = s.one;
        DrawVehicle(shot, parts, {d.k, d.e, d.model, d.sub, false, m, s}, BindNormals(s), ramps);
    }
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    ID3D11ShaderResourceView* none[2] = {}; ctx->PSSetShaderResources(5, 2, none); shot.one = kPlain.one; if (known) { shot.glossOn = true; BindTargets(shot); }
}

// decals and other soft edges: blended over what is there, no depth writes, pulled forward
void WorldView::DrawDecals(Shot& shot, Parts& parts) {
    ID3D11DeviceContext* ctx = ctx_; const bool known = shot.glossOn;
    if (known) { shot.glossOn = false; BindTargets(shot); ctx->PSSetShaderResources(54, 1, (ID3D11ShaderResourceView**)&glossSrv_); }      // written so far, read from here
    for (auto& d : parts.signs) {
        WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_}; UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
        ctx->IASetVertexBuffers(0, 2, bufs, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
        BindDetail(shot, parts, s); DrawSign(shot, parts, {d.k, d.e, d.model, d.sub, false, m, s}, s.diffuse ? atlas::Get(s.diffuse) : nullptr);
    }
    if (!parts.soft.empty()) {
        float bf[4] = {0, 0, 0, 0};
        const bool under = PictureSoFar(shot, parts);
        ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsDecal_);
        Constants(shot, 1, 0, 0, 2);
        int lastModel = -1, lastFade = 0;
        for (auto& d : parts.soft) {
            WorldModel& m = models_[d.model]; AskAgain(m);
            if (d.model != lastModel) {
                ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
                UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
                ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
                ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
                lastModel = d.model;
            }
            auto& s = m.subs[d.sub];
            shot.one = s.one;
            BindDetail(shot, parts, s);
            if (s.one[24] > 0) BindMetal(shot, parts, s);
            // the normal map first: what it does to the light on the ground, then the colours on top
            static const bool kNoRelief = getenv("TTPF_NO_RELIEF") != nullptr;      // testing aid
            const float relief = !kNoRelief && s.one[14] > 0 && (!s.blend || s.twoLayer) ? BindNormals(s) : 0.0f;
            const bool glass = !s.fade && !s.adecal && !s.blend && blendGlass_;
            auto lay = [&](bool blended) {
                if (!blended && glass) ctx->OMSetBlendState((ID3D11BlendState*)blendGlass_, bf, 0xffffffff);
                if (blended) ctx->OMSetBlendState((ID3D11BlendState*)blendRelief_, bf, 0xffffffff);
                const bool sways = Sway(shot, m, s, d.k);
                ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k); if (sways) Still();
                if (blended || glass) ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
                draws++;
            };
            if (s.blend) {                // layered transition strip: its layers, faded by vertex alpha
                if (!BindLayers(s)) continue;
                const float how = s.fade ? 3.0f : 4.0f, layered = (float)s.blend + BindBlend(s);
                if (relief > 0) { Constants(shot, 1, 0, -1, how, layered, relief); lay(true); }
                if (s.one[12] <= 0) continue;
                Constants(shot, 1, 0, 0, how, layered, relief); lastFade = -1;
            } else {
                int want = s.valpha ? 1 : 0;
                const float how = s.valpha ? 3.0f : 2.0f, held = BindMask(shot, s);
                ID3D11ShaderResourceView* t = s.diffuse ? atlas::Get(s.diffuse) : nullptr;
                ctx->PSSetShaderResources(0, 1, &t); BindHeights(shot, parts, s);
                if (relief > 0) { Constants(shot, 1, 0, s.diffuse ? -1.0f : -2.0f, how, 0, relief, held, s.tintSharpen); lay(true); }
                if (s.one[12] <= 0 || !t) continue;
                Constants(shot, 1, 0, 0, how, 0, relief, held, s.tintSharpen); lastFade = want;
            }
            lay(false);
        }
        if (under) { ID3D11ShaderResourceView* off = nullptr; ctx->PSSetShaderResources(53, 1, &off); }
        ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    }
    shot.one = kPlain.one; shot.fine = 0;
    ID3D11ShaderResourceView* none = nullptr; if (known) ctx->PSSetShaderResources(54, 1, &none);
    ctx->PSSetShaderResources(0, 1, &none);
}
