// Everything solid, one function for each kind of part
#include "parts.h"

void WorldView::DrawImposter(Shot& shot, Parts& parts, const Part& p) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    ID3D11ShaderResourceView *t = atlas::Get(s.diffuse), *n = atlas::Get(s.normals[0]), *c = atlas::Get(s.mats[0]);
    if (!t || !n || !c) return;
    ID3D11ShaderResourceView* both[2] = {t, c};
    ctx->PSSetShaderResources(0, 2, both); ctx->PSSetShaderResources(4, 1, &n); ctx->VSSetShaderResources(0, 1, &t);
    shot.one = s.one; Constants(shot, 1, 0); parts.lastTex = -1;
    ctx->VSSetShader((ID3D11VertexShader*)imposterVs_, nullptr, 0);
    UsePs(parts, imposterPs_);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
    draws++;
}

// terrain, or paint over a wall; false: none of its layers is there yet
bool WorldView::DrawLayered(Shot& shot, Parts& parts, const Part& p, float nmode) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    if (!BindLayers(s)) return false;
    if (s.twoLayer) BindMetal(shot, parts, s);
    const float layered = (float)s.blend + BindBlend(s);
    Constants(shot, 1, 0, 0, 1, layered, nmode);
    const bool cut = s.twoLayer && s.one[13] > 0 && samples_ > 1; float bf[4] = {0, 0, 0, 0};      // cut-outs: the alpha is their coverage
    UsePs(parts, layered > 2.03f && layered < 2.5f ? kindPs_[4 + (still && !cut)] : layered < 1.5f ? kindPs_[6 + still] : ps_);
    parts.lastTex = -1; const bool behind = s.twoLayer && roomPs_[2] && BindRoom(parts, m, s); if (behind) UsePs(parts, roomPs_[2]);
    const bool raised = s.raised > 0 && layered < 1.5f && Raise(shot, m, s);
    if (cut) ctx->OMSetBlendState((ID3D11BlendState*)blendCover_, bf, 0xffffffff);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k); if (behind) UnbindRoom(); if (raised) Lower(); if (cut) ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
    draws++;
    return true;
}

// sign lettering, cut out of the sheet by its glyph atlas
void WorldView::DrawSign(Shot& shot, Parts& parts, const Part& p, ID3D11ShaderResourceView* t) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    ID3D11ShaderResourceView* g = atlas::GetWhole(s.sdf);
    if (!g) return;                   // not here yet: no blank rectangles meanwhile
    shot.one = s.one;
    ID3D11ShaderResourceView* ov = s.overlay ? atlas::GetWhole(s.overlay) : nullptr;
    ctx->PSSetShaderResources(0, 1, &t); ctx->PSSetShaderResources(8, 1, &g);
    if (ov) ctx->PSSetShaderResources(3, 1, &ov);
    Constants(shot, 1, 0, 0, t ? 5.0f : 6.0f, !ov ? 0.0f : s.overlayMode ? 4.0f : 3.0f, 0, t ? BindMask(shot, s) : 0.0f, s.tintSharpen); parts.lastTex = -1;
    float bf[4] = {0, 0, 0, 0}; UsePs(parts, ps_);
    if (samples_ > 1) ctx->OMSetBlendState((ID3D11BlendState*)blendCover_, bf, 0xffffffff);
    ctx->RSSetState((ID3D11RasterizerState*)rsDecal_);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    draws++;
}

// the dirt on a vehicle: its pictures, the grain of it (in the place of the world's detail, which has to be put back)
void WorldView::BindDirt(const WorldSubmesh& s) {
    ID3D11ShaderResourceView* d[2] = {s.dirt[0] ? atlas::Get(s.dirt[0]) : nullptr, s.dirt[1] ? atlas::Get(s.dirt[1]) : nullptr};
    ID3D11ShaderResourceView* grain = s.dirt[0] ? atlas::Grain() : nullptr; if (!grain) d[0] = d[1] = nullptr;
    ctx_->PSSetShaderResources(62, 2, d); if (grain) ctx_->PSSetShaderResources(14, 1, &grain);
}

// a vehicle prop: its materials and maps

void WorldView::DrawVehicle(Shot& shot, Parts& parts, const Part& p, float nmode, ID3D11ShaderResourceView* ramps) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    if (!neutral_) {
        const uint8_t px[4] = {128, 128, 255, 255};
        D3D11_TEXTURE2D_DESC td = {}; td.Width = td.Height = td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {px, 4}; ID3D11Texture2D* g = nullptr;
        if (SUCCEEDED(dev_->CreateTexture2D(&td, &sd, &g))) { dev_->CreateShaderResourceView(g, nullptr, (ID3D11ShaderResourceView**)&neutral_); g->Release(); }
    }
    ID3D11ShaderResourceView* M[4];
    for (int l = 0; l < 4; l++) if (!(M[l] = s.vehicleMaps[l] ? atlas::Get(s.vehicleMaps[l]) : nullptr)) M[l] = (ID3D11ShaderResourceView*)neutral_;
    ctx->PSSetShaderResources(0, 4, M); ctx->PSSetShaderResources(26, 1, &ramps);
    ctx->PSSetConstantBuffers(3, 1, (ID3D11Buffer**)&s.vehicleCb); BindDirt(s);
    if (s.sticker[0]) { ID3D11ShaderResourceView* on[2] = {atlas::Get(s.sticker[0]), s.sticker[1] ? atlas::Get(s.sticker[1]) : nullptr}; if (!on[0]) return; ctx->PSSetShaderResources(5, 2, on); if (s.livery[0]) { ID3D11ShaderResourceView* relief = atlas::Get(s.livery[0]); ctx->PSSetShaderResources(56, 1, &relief); } ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); }
    if (s.liveried) { ID3D11ShaderResourceView* on[6]; for (int l = 0; l < 6; l++) on[l] = s.livery[l] ? atlas::Get(s.livery[l]) : nullptr; ctx->PSSetShaderResources(56, 6, on); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); }
    Constants(shot, 1, 0, 0, s.faint ? -2.1f : s.liveried ? -2.25f : s.sticker[0] ? atlas::Srgb(s.sticker[0]) ? -4.0f : -3.0f : -2.0f, 0, nmode); parts.lastTex = -1; UsePs(parts, ps_);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    if (s.dirt[0]) ctx->PSSetShaderResources(14, 1, &parts.fineArray);
    draws++;
}

// no texture: the colours of its corners
void WorldView::DrawVertexColours(Shot& shot, Parts& parts, const Part& p, float nmode) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    BindMetal(shot, parts, s);
    Constants(shot, 1, 0, 0, -1, 0, nmode, BindMask(shot, s), s.tintSharpen); parts.lastTex = -1; UsePs(parts, kindPs_[8 + (still && !(s.one[7] > 0))]);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    draws++;
}

// everything with a texture of its own
void WorldView::DrawTextured(Shot& shot, Parts& parts, const Part& p, float nmode) {
    ID3D11DeviceContext* ctx = ctx_; auto& [k, e, mi, si, still, m, s] = p;
    int alpha = 0; bool bad = false;
    ID3D11ShaderResourceView* t = textured && !wire && s.diffuse ? atlas::Get(s.diffuse, &bad, &alpha) : nullptr;
    grey += textured && !wire && s.diffuse && !t && !bad;
    if (textured && !wire && s.sdf && (t || !s.diffuse)) { if (shot.glossOn) parts.signs.push_back({k, e, mi, (int)si}); else DrawSign(shot, parts, p, t); return; }
    if (alpha == 1 || alpha == 2) { if (s.bucket == 0) alpha = 0; else if (s.bucket == 3) alpha = 1; else if (s.bucket == 2) alpha = 2; }       // the game's word counts, not the texture's look
    if (t && alpha == 3) return;          // black placeholder: drawing it gives black squares
    if (s.fade && !s.diffuse && textured && !wire) {     // a decal without colours: its relief
        if (decals && normalMaps && s.normals[0] && atlas::Get(s.normals[0])) parts.soft.push_back({k, e, mi, (int)si});
        return;
    }
    if (s.fade && !t && textured && !wire) return;     // a decal without its texture is a grey sheet
    const bool behind = t && alpha != 3 && roomPs_[0] && roomPs_[1] && BindRoom(parts, m, s);
    if (!behind && t && (alpha == 2 || s.fade) && decals && !m.foliage && s.one[13] < 1.5f) { parts.soft.push_back({k, e, mi, (int)si}); return; }
    ID3D11ShaderResourceView* ramps = s.vehicleCb && textured && !wire ? atlas::Ramps() : nullptr;
    if (ramps && (s.sticker[0] || s.faint)) { if (decals) parts.stickers.push_back({k, e, mi, (int)si}); return; }
    if (ramps) { DrawVehicle(shot, parts, p, nmode, ramps); return; }
    if (s.plain && !s.vehicleCb && textured && !wire) { DrawVertexColours(shot, parts, p, nmode); return; }
    if (t) BindMetal(shot, parts, s);
    if (t && s.farMaps[0]) BindFar(shot, parts, s);
    if (s.thinMap) { ID3D11ShaderResourceView* thin = atlas::Get(s.thinMap); ctx->PSSetShaderResources(51, 1, &thin); }      // (not there yet: nothing comes through)
    BindHeights(shot, parts, s); int want = t ? 1 : 0;
    ID3D11ShaderResourceView* ov = t && s.overlay ? atlas::GetWhole(s.overlay) : nullptr;
    if (ov) {
        ctx->PSSetShaderResources(0, 1, &t); ctx->PSSetShaderResources(3, 1, &ov);
        Constants(shot, 1, 0, 0, 1, s.overlayMode ? 4.0f : 3.0f, nmode, BindMask(shot, s), s.tintSharpen); parts.lastTex = -1;
    } else if (want != parts.lastTex || t) { ctx->PSSetShaderResources(0, 1, &t); Constants(shot, (float)want, wire ? 1.0f : 0.0f, 0, 1, 0, t ? nmode : 0, t ? BindMask(shot, s) : -1.0f, s.tintSharpen); parts.lastTex = want; }
    shot.one = s.one;
    bool cover = t && s.one[13] > 0 && samples_ > 1;     // cut-outs: the alpha is their coverage
    float bf[4] = {0, 0, 0, 0};
    const bool leaves = t && s.one[13] > 1.5f && foliagePs_;
    UsePs(parts, ov || !t || wire ? leaves ? foliagePs_ : ps_ : leaves ? kindPs_[0] ? kindPs_[0] : foliagePs_ : kindPs_[2 + (still && alpha == 0 && s.one[13] <= 0 && !(s.one[7] > 0))]);
    if (behind) { UsePs(parts, roomPs_[ov ? 0 : 1]); cover = false; }
    if (leaves) {}
    else if (cover) ctx->OMSetBlendState((ID3D11BlendState*)blendCover_, bf, 0xffffffff);
    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    if (!leaves && cover) ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
    if (behind) UnbindRoom();
    draws++;
}

void WorldView::DrawSolid(Shot& shot, Parts& parts) {
    ID3D11DeviceContext* ctx = ctx_;
    static const bool kCount = getenv("TTPF_COUNT") != nullptr; static ID3D11Query* count = nullptr; static bool counting = false;      // testing aid: what the solid pass draws
    if (kCount && !count) { D3D11_QUERY_DESC cq = {D3D11_QUERY_PIPELINE_STATISTICS, 0}; dev_->CreateQuery(&cq, &count); }
    if (count && counting) { D3D11_QUERY_DATA_PIPELINE_STATISTICS c; if (ctx->GetData(count, &c, sizeof c, 0) == S_OK) { counting = false; static FILE* f = fopen(getenv("TTPF_COUNT"), "w"); if (f) { fprintf(f, "triangles %.2f M, vertices %.2f M, on screen %.2f M, pixels shaded %.2f M of %.2f M, draws %d, instances %zu\n", c.IAPrimitives / 1e6, c.VSInvocations / 1e6, c.CPrimitives / 1e6, c.PSInvocations / 1e6, shot.W * shot.H / 1e6, draws, shot.inst.size()); fflush(f); } } }
    const bool countNow = count && !counting && frame_ % 60 == 0; if (countNow) ctx->Begin(count);
    ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
    ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0); ctx->HSSetShader(nullptr, nullptr, 0); ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
    ctx->RSSetState((ID3D11RasterizerState*)(wire ? rsWire_ : rsSolid_));
    static const bool kNoDetail = getenv("TTPF_NO_DETAIL") != nullptr;      // testing aid
    parts.fineArray = textured && !wire && detail && !kNoDetail ? atlas::Detail() : nullptr;
    if (parts.fineArray) {
        if (!detailNoise_) MakeDetailNoise();
        ID3D11ShaderResourceView* F[2] = {parts.fineArray, (ID3D11ShaderResourceView*)detailNoise_};
        ctx->PSSetShaderResources(14, 2, F);
    }
    ID3D11Buffer* noGlow = nullptr; ctx->PSSetConstantBuffers(5, 1, &noGlow);
    // near models first (in coarse steps of distance): what they cover need not be shaded
    struct Group { int step; size_t k, e; };
    std::vector<Group> groups;
    static const bool byModel = getenv("TTPF_MODEL_ORDER") != nullptr;      // testing aid
    for (size_t k = 0, e; k < shot.inst.size(); k = e) {
        for (e = k; e < shot.inst.size() && shot.inst[e].first == shot.inst[k].first && shot.lods[e].level == shot.lods[k].level;) { e++; if (Hangs(shot.inst[k].first, shot.inst[k].second) || (e < shot.inst.size() && Hangs(shot.inst[e].first, shot.inst[e].second))) break; }      // (moving cloth: one by one)
        const WorldModel& m = models_[shot.inst[k].first];
        const float at = m.nearFrame != frame_ ? 1e6f : m.nearAt < -5e4f ? m.nearAt + 1e5f : m.nearAt;
        groups.push_back({byModel ? 0 : (int)(log2f(std::max(at, 0.0f) + 4) * 4), k, e});
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.step < b.step; });
    static const bool kNoRooms = [] { const char* v = getenv("TTPF_WINDOWS"); return v && (*v == '0' || *v == '1'); }();      // testing aid
    parts.roomy = textured && !wire && roomVs_ && roomLayout_ && !kNoRooms && (orbit || PrepareWindows(shot.H));
    for (auto [step, k, e] : groups) {
        int mi = shot.inst[k].first;
        const bool still = shot.fading[e] == shot.fading[k];
        WorldModel& m = models_[mi]; AskAgain(m);
        ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
        UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
        ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
        ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
        for (size_t si = 0; si < m.subs.size(); si++) {
            auto& s = m.subs[si];
            if (s.hidden || s.level != shot.lods[k].level) continue;
            if (s.cable) { shot.cables.push_back({k, e, mi, (int)si}); continue; }
            if (s.water && textured && !wire) { if (shot.waterPass && (water || orbit)) shot.wet.push_back({k, e, mi, (int)si}); continue; }
            const Part p{k, e, mi, (int)si, still, m, s};
            if (s.imposter && textured && !wire && imposterVs_ && imposterPs_) { DrawImposter(shot, parts, p); continue; }
            shot.one = s.one;
            BindDetail(shot, parts, s);
            const float nmode = BindNormals(s); struct Back { WorldView* w; ~Back() { if (w) w->Still(); } } back{Sway(shot, m, s, k) ? this : nullptr};
            if (textured && !wire && s.blend) {            // layered: terrain (1) or paint (2)
                if ((s.fade || s.adecal) && decals) { parts.soft.push_back({k, e, mi, (int)si}); continue; }   // strip, decal
                if (DrawLayered(shot, parts, p, nmode)) continue;
                grey++;
            }
            DrawTextured(shot, parts, p, nmode);
        }
    }
    UsePs(parts, ps_);
    // what is blended goes on in the models' own order, as before: it must not depend on where the camera is
    std::stable_sort(parts.soft.begin(), parts.soft.end(), [](const Parts::Soft& a, const Parts::Soft& b) { return a.k < b.k; });
    std::stable_sort(shot.wet.begin(), shot.wet.end(), [](const Shot::Wet& a, const Shot::Wet& b) { return a.k < b.k; });
    std::stable_sort(shot.cables.begin(), shot.cables.end(), [](const Shot::Wet& a, const Shot::Wet& b) { return a.k < b.k; });
    if (countNow) { ctx->End(count); counting = true; }
}
