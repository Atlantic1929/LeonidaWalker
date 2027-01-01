// Binds the textures and constants of a part
#include "parts.h"

// binds the mask that holds a part's palette colour back; returns how far it does (0: none loaded)
float WorldView::BindMask(Shot& shot, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    if (s.tintMasked <= 0 && !s.detailCb) return s.tintMasked;
    ID3D11ShaderResourceView* mk = s.maskTex ? atlas::Get(s.maskTex) : nullptr;
    if (!mk) return std::min(s.tintMasked, 0.0f);
    ctx->PSSetShaderResources(1, 1, &mk);
    if (shot.fine > 0) shot.fine = 2;
    return s.tintMasked;
}

// close-up detail and what glows; call before Constants
void WorldView::BindDetail(Shot& shot, Parts& parts, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    ID3D11ShaderResourceView* gl = s.glowCb && textured && !wire && !orbit ? atlas::Get(s.glowMap) : nullptr;
    if (gl && s.glowScreen) { ID3D11ShaderResourceView* what[2] = {atlas::Get(s.glowScreen), s.glowOver ? atlas::Get(s.glowOver) : nullptr}; if (what[0] && (what[1] || !s.glowOver)) ctx->PSSetShaderResources(48, 2, what); else gl = nullptr; }      // not here yet: dark
    if (gl) ctx->PSSetShaderResources(32, 1, &gl);
    parts.shines |= gl != nullptr;
    if (void* cb = gl ? s.glowCb : nullptr; cb != parts.boundGlow) { parts.boundGlow = cb; ctx->PSSetConstantBuffers(5, 1, (ID3D11Buffer**)&cb); }
    shot.fine = parts.fineArray && s.detailCb ? 1.0f : 0.0f;
    if (shot.fine > 0 && parts.boundFine != s.detailCb) { parts.boundFine = s.detailCb; ctx->PSSetConstantBuffers(2, 1, (ID3D11Buffer**)&s.detailCb); }
}

// binds a layered part's four colour layers (missing ones replaced); false while none is loaded
bool WorldView::BindLayers(const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    ID3D11ShaderResourceView* L[4];
    ID3D11ShaderResourceView* any = nullptr;
    for (int l = 0; l < 4; l++) { L[l] = s.layers[l] ? atlas::Get(s.layers[l]) : nullptr; if (L[l] && !any) any = L[l]; }
    if (!any) return false;
    bool noMask = s.blend == 2 && !L[2];
    bool noGrime = s.blend == 2 && !L[3];
    if (s.twoLayer) {                    // a missing mask or dirt map reads as 0: neither shows
        if (!L[0]) L[0] = L[1] ? L[1] : any;
        if (!L[1]) L[1] = L[0];
        ctx->PSSetShaderResources(0, 4, L);
        ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
        return true;
    }
    for (int l = 0; l < 4; l++) if (!L[l]) L[l] = l ? L[0] ? L[0] : any : any;
    if (noMask) L[1] = L[0];             // no mask (yet): clean paint only
    if (noGrime) L[3] = L[1];            // no grime (yet): stays paint
    ctx->PSSetShaderResources(0, 4, L);
    if (s.blend == 1) ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
    return true;
}

// binds a terrain part's lookup and tint textures: the fraction Constants' layered value carries for them
float WorldView::BindBlend(const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    ID3D11ShaderResourceView* nz = (s.blend == 1 || s.twoLayer) && s.noise ? atlas::Get(s.noise) : nullptr;
    ID3D11ShaderResourceView* tt = (s.blend == 1 || s.twoLayer) && s.tintTex ? atlas::GetWhole(s.tintTex) : nullptr;
    if (nz) ctx->PSSetShaderResources(8, 1, &nz);
    if (tt) ctx->PSSetShaderResources(9, 1, &tt);
    bool maps = s.blend == 1 && s.mats[0] && s.mats[1] && s.mats[2] && s.mats[3];
    if (maps) {
        ID3D11ShaderResourceView* M[4];
        for (int l = 0; l < 4; l++) if (!(M[l] = atlas::Get(s.mats[l]))) maps = false;
        if (maps) ctx->PSSetShaderResources(10, 4, M);
    }
    if (s.twoLayer && s.mats[0]) {       // a third and fourth layer (one still missing: the layers below stand in)
        ID3D11ShaderResourceView* M[4], *H[2];
        for (int l = 0; l < 4; l++) M[l] = s.mats[l] ? atlas::Get(s.mats[l]) : nullptr;
        for (int l = 0; l < 2; l++) H[l] = s.matMaps[l] ? atlas::Get(s.matMaps[l]) : nullptr;
        ctx->PSSetShaderResources(10, 4, M); ctx->PSSetShaderResources(22, 2, H);
    }
    return (nz ? 0.25f : 0.0f) + (tt ? 0.125f : 0.0f) + (s.twoLayer || maps ? 0.0625f : 0.0f);
}

// the material map; call before Constants, after shot.one = s.one
void WorldView::BindMetal(Shot& shot, Parts& parts, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    bool bad, none;
    ID3D11ShaderResourceView* g = s.metalMap ? atlas::Metal(s.metalMap, &bad, &none) : nullptr;
    ID3D11ShaderResourceView* g1 = g && s.metalMap1 ? atlas::Metal(s.metalMap1, &bad, &none) : nullptr;
    if (!g || (s.metalMap1 && !g1)) return;
    ctx->PSSetShaderResources(27, 1, &g);
    if (g1) ctx->PSSetShaderResources(33, 1, &g1);
    memcpy(parts.shiny, s.one, sizeof parts.shiny); parts.shiny[15] = 1 + s.mirrored; shot.one = parts.shiny;
}

// far ground's gloss and what its second layer has; not all there yet: neither (the second layer's colour is the overlay). Call before Constants
void WorldView::BindFar(Shot& shot, Parts& parts, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    ID3D11ShaderResourceView* m[3] = {}; for (int l = 0; l < 3; l++) if (s.farMaps[l] && !(m[l] = atlas::Get(s.farMaps[l]))) return;
    static const bool kDull = [] { const char* v = getenv("TTPF_FAR_GLOSS"); return v && *v == '0'; }(); if (kDull) return;      // testing aid
    ctx->PSSetShaderResources(27, 1, &m[0]);
    if (m[1] && m[2]) { ctx->PSSetShaderResources(33, 1, &m[1]); ctx->PSSetShaderResources(22, 1, &m[2]); }
    memcpy(parts.shiny, s.one, sizeof parts.shiny); parts.shiny[15] = 1 + s.mirrored; parts.shiny[27] = m[1] && m[2] ? 2.0f : 1.0f; shot.one = parts.shiny;
}

// the heights that give one texture its depth: not there yet, flat; call before Constants
void WorldView::BindHeights(Shot& shot, Parts& parts, const WorldSubmesh& s) {
    if (s.one[16] <= 0) return;
    ID3D11ShaderResourceView* h = s.heights && normalMaps ? atlas::Get(s.heights) : nullptr;
    static const bool kFlat = [] { const char* v = getenv("TTPF_DEPTH"); return v && *v == '0'; }();      // testing aid
    if (h && !kFlat) { ctx_->PSSetShaderResources(52, 1, &h); return; }
    memcpy(parts.flat, shot.one, sizeof parts.flat); parts.flat[16] = 0; shot.one = parts.flat;
}

// binds the normal maps of a part: 0 none, 1 one map, 2 one per layer (missing ones: the first), 3 the same and the tint texture's relief
float WorldView::BindNormals(const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    if (!textured || wire || !normalMaps || !s.normals[0]) return 0.0f;
    ID3D11ShaderResourceView* N[4] = {};
    for (int l = 0; l < 4; l++) N[l] = s.normals[l] ? atlas::Get(s.normals[l]) : nullptr;
    if (!N[0]) return 0.0f;
    for (int l = 1; l < 4; l++) if (!N[l]) N[l] = N[0];
    ctx->PSSetShaderResources(4, 4, N);
    if (ID3D11ShaderResourceView* t = s.blend == 1 && s.normals[1] && s.tintBump ? atlas::GetWhole(s.tintBump) : nullptr) { ctx->PSSetShaderResources(50, 1, &t); return 3.0f; }
    return s.normals[1] ? 2.0f : 1.0f;
}

void WorldView::UsePs(Parts& parts, void* p) { if (!p) p = ps_; if (p != parts.boundPs) { parts.boundPs = p; ctx_->PSSetShader((ID3D11PixelShader*)p, nullptr, 0); } }

// glass with a room behind it: its own vertices and pictures (false: not all there yet, or not wanted: drawn as the wall it is in)
bool WorldView::BindRoom(Parts& parts, const WorldModel& m, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_;
    if (!parts.roomy || !s.roomCb || !m.roomVb) return false; atlas::SetPriority(m.nearAt < 0 ? 0 : m.nearAt, m.pixels);
    ID3D11ShaderResourceView* t[3] = {atlas::Cube(s.roomMaps[0]), atlas::Cube(s.roomMaps[1]), s.roomMaps[2] ? atlas::Get(s.roomMaps[2]) : nullptr}; if (!t[0] || !t[1]) return false;
    ctx->PSSetShaderResources(45, 3, t); ctx->PSSetConstantBuffers(10, 1, (ID3D11Buffer**)&s.roomCb); const UINT st = 16, of = 0; ctx->IASetVertexBuffers(2, 1, (ID3D11Buffer**)&m.roomVb, &st, &of);
    ctx->IASetInputLayout((ID3D11InputLayout*)roomLayout_); ctx->VSSetShader((ID3D11VertexShader*)roomVs_, nullptr, 0); return true;
}

// ground raised by its heights (raised.hlsl); false: too far away, or its pictures are not all there
bool WorldView::Raise(Shot& shot, const WorldModel& m, const WorldSubmesh& s) {
    ID3D11DeviceContext* ctx = ctx_; const float kNearest = 25, kLast = 65;                 // (metres; the game's, quality 2)
    static const bool kFlat = [] { const char* v = getenv("TTPF_RAISE"); return v && *v == '0'; }();      // testing aid
    if (!raisedVs_ || !raisedHs_ || !raisedDs_ || kFlat || wire || orbit || !textured || m.nearFrame != frame_ || (m.nearAt < -5e4f ? m.nearAt + 1e5f : m.nearAt) > kLast) return false;
    ID3D11ShaderResourceView *M[4], *look = s.noise ? atlas::Get(s.noise) : nullptr; if (s.noise && !look) return false;
    for (int l = 0; l < 4; l++) if (!(M[l] = atlas::Get(s.mats[l]))) return false;
    if (!raisedCb_) { D3D11_BUFFER_DESC d = {}; d.ByteWidth = sizeof raisedNow_; d.Usage = D3D11_USAGE_DYNAMIC; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; if (FAILED(dev_->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&raisedCb_))) return false; }
    // an edge of e metres d metres away: H / (tan x 0.7) x e / d x multiplier / 24 pieces
    float c[24] = {cam[0], cam[1], cam[2], shot.H / (tanf(kFov * 0.5f) * 0.7f) * s.raised / 24, 1 / (kLast - kNearest), -kNearest / (kLast - kNearest), 15, 0}; memcpy(c + 8, &shot.vp, 64);
    if (memcmp(c, raisedNow_, sizeof c)) { D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)raisedCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return false; memcpy(mp.pData, c, sizeof c); memcpy(raisedNow_, c, sizeof c); ctx->Unmap((ID3D11Buffer*)raisedCb_, 0); }
    ID3D11Buffer* b[2] = {(ID3D11Buffer*)shot.boundCb, (ID3D11Buffer*)s.terrainCb};
    ctx->VSSetShader((ID3D11VertexShader*)raisedVs_, nullptr, 0); ctx->HSSetShader((ID3D11HullShader*)raisedHs_, nullptr, 0); ctx->DSSetShader((ID3D11DomainShader*)raisedDs_, nullptr, 0);
    ctx->HSSetConstantBuffers(9, 1, (ID3D11Buffer**)&raisedCb_); ctx->DSSetConstantBuffers(9, 1, (ID3D11Buffer**)&raisedCb_); ctx->DSSetConstantBuffers(0, 2, b); ctx->DSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_);
    ctx->DSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_); ctx->DSSetShaderResources(8, 1, &look); ctx->DSSetShaderResources(10, 4, M);
    ID3D11ShaderResourceView* pool = nullptr; ctx->PSGetShaderResources(35, 1, &pool); ctx->DSSetShaderResources(35, 1, &pool); if (pool) pool->Release(); ctx->DSSetShaderResources(25, 1, (ID3D11ShaderResourceView**)&noise_[1]);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST); return true;
}
void WorldView::Lower() {
    ctx_->HSSetShader(nullptr, nullptr, 0); ctx_->DSSetShader(nullptr, nullptr, 0); ctx_->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

// a part of a plant that moves in the wind (wind.hlsl); k: the first of its instances. False: drawn as it is
bool WorldView::Sway(const Shot& shot, const WorldModel& m, const WorldSubmesh& s, size_t k) {
    if (s.tied && m.cloth && clothVs_) {
        const auto it = hanging_.find(shot.inst[k].second); if (it == hanging_.end() || !it->second.srv || it->second.state.model != m.cloth) return false;
        ctx_->VSSetShaderResources(57, 1, (ID3D11ShaderResourceView**)&m.bones); ctx_->VSSetShaderResources(60, 1, (ID3D11ShaderResourceView**)&it->second.srv); ctx_->VSSetShader((ID3D11VertexShader*)clothVs_, nullptr, 0); return true;
    }
    if (!s.swayCb || !m.bones || !windVs_ || m.cloth) return false;
    // branches move on their own as far as the plant is drawn before its picture takes over (what the game puts there is only known while it runs)
    static const float kUntil = [] { const char* v = getenv("TTPF_WIND_UNTIL"); return v ? (float)atof(v) : 0.0f; }();      // testing aid
    const int i = shot.inst[k].second; const float until = kUntil > 0 ? kUntil : i < 0 ? 100.0f : std::min(Look(i).lodDist * lodScale, 1000.0f);
    static const bool off = [] { const char* v = getenv("TTPF_WIND"); return v && *v == '-'; }();      // testing aid
    if (!wind.Bind(dev_, ctx_, FlowTime(), until, windOn && !off && !orbit)) return false;
    ctx_->VSSetShaderResources(57, 1, (ID3D11ShaderResourceView**)&m.bones); ctx_->VSSetConstantBuffers(8, 1, (ID3D11Buffer**)&s.swayCb); ctx_->VSSetShader((ID3D11VertexShader*)windVs_, nullptr, 0); return true;
}
void WorldView::Still() { ctx_->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); }

void WorldView::UnbindRoom() { ctx_->IASetInputLayout((ID3D11InputLayout*)layout_); ctx_->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); }
