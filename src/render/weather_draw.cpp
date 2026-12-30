// Particles, rain, and the roofs that hold it off
#include "shot.h"

// the batches of `particles`: their buffer, textures and constants. Depth, picture and light are bound already
void WorldView::DrawParticles(int& draws) {
    ID3D11DeviceContext* ctx = ctx_; const size_t n = particles.sprites.size(); struct K { uint32_t first; float lies, normal, bends, move[4], tile[4]; };
    if (n > partCap_) {
        if (partSrv_) ((ID3D11ShaderResourceView*)partSrv_)->Release(); if (partBuf_) ((ID3D11Buffer*)partBuf_)->Release(); partSrv_ = partBuf_ = nullptr; partCap_ = 0; const size_t cap = std::max<size_t>(n * 3 / 2, 4096);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(cap * sizeof(effects::Sprite)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = sizeof(effects::Sprite);
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&partBuf_)) || FAILED(dev_->CreateShaderResourceView((ID3D11Buffer*)partBuf_, nullptr, (ID3D11ShaderResourceView**)&partSrv_))) return;
        partCap_ = cap;
    }
    if (!partCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(K); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&partCb_))) return; }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)partBuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    memcpy(mp.pData, particles.sprites.data(), n * sizeof(effects::Sprite)); ctx->Unmap((ID3D11Buffer*)partBuf_, 0);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const float bf[4] = {};
    ctx->VSSetShader((ID3D11VertexShader*)partVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)partPs_, nullptr, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
    ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&partSrv_); ctx->PSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&partSrv_);
    ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&partCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&partCb_); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    for (auto& b : particles.batches) {
        const effects::Look& l = *b.look; atlas::SetPriority(5, 1024); ID3D11ShaderResourceView* mask = atlas::Get(l.mask); if (l.normal) atlas::AsNormal(l.normal); ID3D11ShaderResourceView* nm = l.normal ? atlas::Get(l.normal) : nullptr;
        ID3D11ShaderResourceView* bend[2] = {l.edge ? atlas::Get(l.edge) : nullptr, l.distortion ? atlas::Get(l.distortion) : nullptr}; if (!mask) continue;
        K k = {b.first, l.lies ? 1.0f : 0.0f, nm ? 1.0f : 0.0f, bend[0] && bend[1] ? 1.0f : 0.0f}; memcpy(k.move, l.move, 16); memcpy(k.tile, l.tile, 16);
        if (FAILED(ctx->Map((ID3D11Buffer*)partCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) break; memcpy(mp.pData, &k, sizeof k); ctx->Unmap((ID3D11Buffer*)partCb_, 0);
        ctx->PSSetShaderResources(0, 1, &mask); ctx->PSSetShaderResources(2, 2, bend); ctx->PSSetShaderResources(4, 1, &nm);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)(l.lies ? dsOff_ : dsLine_), 0); ctx->Draw(b.count * 6, 0); draws++;
    }
    ID3D11ShaderResourceView* off = nullptr; ctx->VSSetShaderResources(40, 1, &off); ctx->PSSetShaderResources(40, 1, &off);
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}

// what is over the ground near the camera, seen from above: every part that lets no rain through
void WorldView::DrawRoofs(const std::vector<int>& above) {
    ID3D11DeviceContext* ctx = ctx_; struct K { float from[4], z[4]; }; const UINT N = kRoof;
    if (!roofRead_) {
        for (int k = 0; k < 2; k++) {
            D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = N; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32_TYPELESS; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_DEPTH_STENCIL; if (FAILED(dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&roofTex_[k]))) return;
            D3D11_DEPTH_STENCIL_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_D32_FLOAT; v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D; if (!k) dev_->CreateDepthStencilView((ID3D11Texture2D*)roofTex_[0], &v, (ID3D11DepthStencilView**)&roofDsv_[0]);
            if (!k) { REL(ID3D11Texture2D, roofTex_[1]); D3D11_TEXTURE2D_DESC h = d; h.Format = DXGI_FORMAT_R32_FLOAT; h.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev_->CreateTexture2D(&h, nullptr, (ID3D11Texture2D**)&roofTex_[1])) || FAILED(dev_->CreateShaderResourceView((ID3D11Texture2D*)roofTex_[1], nullptr, (ID3D11ShaderResourceView**)&roofSrv_[1]))) return; break; }
        }
        D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = N; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32_TYPELESS; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&roofRead_))) return;
        D3D11_BUFFER_DESC b = {}; b.ByteWidth = sizeof(K); b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev_->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&roofCb_);
    }
    if (!roofDsv_[0] || !roofCb_ || !roofVs_) return;
    static std::vector<std::pair<int, int>> list; list.clear(); for (int i : above) { const int m = ModelOf(i); if (models_[m].state == WorldModel::Loaded) list.push_back({m, i}); } if (list.empty()) return; std::sort(list.begin(), list.end());
    if ((int)list.size() > roofInstCap_) { REL(ID3D11Buffer, roofInst_); roofInstCap_ = (int)list.size() * 3 / 2; D3D11_BUFFER_DESC b = {}; b.ByteWidth = (UINT)(roofInstCap_ * sizeof(Inst)); b.Usage = D3D11_USAGE_DYNAMIC; b.BindFlags = D3D11_BIND_VERTEX_BUFFER; b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; if (FAILED(dev_->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&roofInst_))) { roofInstCap_ = 0; return; } }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)roofInst_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return; { Inst* o = (Inst*)mp.pData; for (auto [m, i] : list) { float t[12]; MatrixOf(i, t); memcpy(o->r, t, 48); o->fade = 0; o->tint = 0; o++; } } ctx->Unmap((ID3D11Buffer*)roofInst_, 0);
    const float step = kRoofSize / 16; roofNew_[0] = floorf(cam[0] / step + 0.5f) * step - kRoofSize / 2; roofNew_[1] = floorf(cam[1] / step + 0.5f) * step - kRoofSize / 2; roofLowNew_ = cam[2] - 150;
    K c = {{roofNew_[0], roofNew_[1], 2 / kRoofSize, 0}, {roofLowNew_, 1.0f / 400, 0, 0}}; ctx->UpdateSubresource((ID3D11Buffer*)roofCb_, 0, nullptr, &c, 0, 0);
    D3D11_VIEWPORT v = {0, 0, (float)N, (float)N, 0, 1}; ctx->RSSetViewports(1, &v); ctx->ClearDepthStencilView((ID3D11DepthStencilView*)roofDsv_[0], D3D11_CLEAR_DEPTH, 0, 0); ctx->OMSetRenderTargets(0, nullptr, (ID3D11DepthStencilView*)roofDsv_[0]);
    ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader((ID3D11VertexShader*)roofVs_, nullptr, 0); ctx->PSSetShader(nullptr, nullptr, 0); ctx->VSSetConstantBuffers(2, 1, (ID3D11Buffer**)&roofCb_);
    for (size_t k = 0, e; k < list.size(); k = e) {
        for (e = k; e < list.size() && list[e].first == list[k].first; e++) {} WorldModel& m = models_[list[k].first]; if (!m.vb || !m.ib) continue;
        ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)roofInst_}; UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0}; ctx->IASetVertexBuffers(0, 2, bufs, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
        for (auto& s : m.subs) if (!s.level && !s.cable && !s.water && !s.flow && !s.imposter && !s.fade && !s.adecal && !s.valpha && !s.sdf && !s.hidden && !s.glowMap && s.one[13] <= 0.6f) ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)roofRead_, (ID3D11Texture2D*)roofTex_[0]); roofAsked_ = true;
}

// the picture of heights, a frame or two later: for the drops here, and for the shader
void WorldView::ReadRoofs() {
    if (!roofAsked_) return; D3D11_MAPPED_SUBRESOURCE mp; if (ctx_->Map((ID3D11Texture2D*)roofRead_, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mp) != S_OK) return;
    roofZ_.resize((size_t)kRoof * kRoof); for (int y = 0; y < kRoof; y++) { const float* s = (const float*)((const char*)mp.pData + (size_t)y * mp.RowPitch); float* o = &roofZ_[(size_t)y * kRoof]; for (int x = 0; x < kRoof; x++) o[x] = s[x] > 0 ? roofLowNew_ + s[x] * 400 : -1e6f; }
    ctx_->Unmap((ID3D11Texture2D*)roofRead_, 0); roofAsked_ = false; roofAt_[0] = roofNew_[0]; roofAt_[1] = roofNew_[1]; ctx_->UpdateSubresource((ID3D11Texture2D*)roofTex_[1], 0, nullptr, roofZ_.data(), kRoof * 4, 0);
}

void WorldView::DrawRain(int& draws) {
    ID3D11DeviceContext* ctx = ctx_; size_t n = 0; for (auto& i : rain.items) n += i.size(); if (!n || !rainVs_ || !rainPs_) return;
    if (n > rainCap_) {
        REL(ID3D11ShaderResourceView, rainSrv_); REL(ID3D11Buffer, rainBuf_); rainCap_ = 0; const size_t cap = std::max<size_t>(n * 3 / 2, 24576);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(cap * sizeof(Rain::Item)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = sizeof(Rain::Item);
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&rainBuf_)) || FAILED(dev_->CreateShaderResourceView((ID3D11Buffer*)rainBuf_, nullptr, (ID3D11ShaderResourceView**)&rainSrv_))) return; rainCap_ = cap;
    }
    if (!rainCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&rainCb_))) return; }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)rainBuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return; { char* o = (char*)mp.pData; for (auto& i : rain.items) { memcpy(o, i.data(), i.size() * sizeof(Rain::Item)); o += i.size() * sizeof(Rain::Item); } } ctx->Unmap((ID3D11Buffer*)rainBuf_, 0);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const float bf[4] = {};
    ctx->VSSetShader((ID3D11VertexShader*)rainVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)rainPs_, nullptr, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&rainSrv_); ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&rainCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&rainCb_); ctx->VSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_); ctx->VSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_);
    uint32_t first = 0;
    for (int k = 0; k < Rain::kKinds; k++) {
        const uint32_t many = (uint32_t)rain.items[k].size(); atlas::SetPriority(5, 1024); ID3D11ShaderResourceView* t = atlas::Get(Rain::kTexture[k]);
        if (many && t) { const uint32_t c[4] = {first, k > 0, 4, k ? 4u : 2u}; ctx->UpdateSubresource((ID3D11Buffer*)rainCb_, 0, nullptr, c, 0, 0); ctx->PSSetShaderResources(0, 1, &t); ctx->Draw(many * 6, 0); draws++; }
        first += many;
    }
    ID3D11ShaderResourceView* off = nullptr; ctx->VSSetShaderResources(40, 1, &off);
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}
