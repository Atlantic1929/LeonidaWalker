// Power lines, boxes, outlines, the floor grid
#include "shot.h"

void AddBox(std::vector<LineVert>& v, const WorldEntity& e, const WorldEntitySrc* q, uint32_t c) {
    float p[8][3];
    float h = e.radius * 0.577f;     // instances keep no box: a cube inside their bounds sphere
    for (int i = 0; i < 8; i++) {
        if (q) {
            float l[3] = {(i & 1) ? q->bmax[0] : q->bmin[0], (i & 2) ? q->bmax[1] : q->bmin[1], (i & 4) ? q->bmax[2] : q->bmin[2]};
            for (int r = 0; r < 3; r++) p[i][r] = e.m[r * 4] * l[0] + e.m[r * 4 + 1] * l[1] + e.m[r * 4 + 2] * l[2] + e.m[r * 4 + 3];
        } else for (int r = 0; r < 3; r++) p[i][r] = e.center[r] + ((i >> r) & 1 ? h : -h);
    }
    const int ed[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& k : ed) for (int j = 0; j < 2; j++) { LineVert lv; memcpy(lv.p, p[k[j]], 12); lv.c = c; v.push_back(lv); }
}

void WorldView::DrawCables(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (!shot.cables.empty() && cableVs_ && cablePs_) {
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader((ID3D11VertexShader*)cableVs_, nullptr, 0);
        ctx->PSSetShader((ID3D11PixelShader*)cablePs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        const float bf[4] = {};
        ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
        for (auto& d : shot.cables) {
            WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; AskAgain(m);
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
            ID3D11ShaderResourceView* t = textured && s.diffuse ? atlas::Get(s.diffuse) : nullptr;
            ctx->PSSetShaderResources(0, 1, &t);
            // one: colour, radius | second colour, wind | least opacity, tiling, light | pixel size at 1 m
            const float k[16] = {s.one[0], s.one[1], s.one[2], s.one[3], s.one[4], s.one[7], s.one[5], s.one[6],
                                 s.one[8], s.one[10], s.one[9], 0, 2 * tanf(kFov / 2) / shot.H, 0, 0, 0};
            shot.one = k;
            Constants(shot, t ? 1.0f : 0.0f, 0, 2);          // 2: the shader's clock
            ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
            draws++;
        }
        shot.one = kPlain.one;
        ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
        ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
}

void WorldView::DrawLines(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (orbit && floorGrid) {                 // under the model: 1, 10, 100 m or 10 cm squares by its size
        float ext = std::max({max_[0] - min_[0], max_[1] - min_[1], 0.2f}), step = powf(10.0f, floorf(log10f(ext))), z = min_[2];
        float x0 = (floorf(min_[0] / step) - 1) * step, y0 = (floorf(min_[1] / step) - 1) * step;
        float x1 = (ceilf(max_[0] / step) + 1) * step, y1 = (ceilf(max_[1] / step) + 1) * step;
        for (float x = x0; x <= x1 + step / 2; x += step) { shot.lines.push_back({{x, y0, z}, 0xFF6A6460u}); shot.lines.push_back({{x, y1, z}, 0xFF6A6460u}); }
        for (float y = y0; y <= y1 + step / 2; y += step) { shot.lines.push_back({{x0, y, z}, 0xFF6A6460u}); shot.lines.push_back({{x1, y, z}, 0xFF6A6460u}); }
    }
    // area outline + boxes
    if (!orbit) {
        float z = std::max(0.0f, min_[2]);
        float c[4][3] = {{min_[0], min_[1], z}, {max_[0], min_[1], z}, {max_[0], max_[1], z}, {min_[0], max_[1], z}};
        for (int i = 0; i < 4; i++) { LineVert a{{c[i][0], c[i][1], c[i][2]}, 0xFF30A0FFu}, b{{c[(i + 1) % 4][0], c[(i + 1) % 4][1], c[(i + 1) % 4][2]}, 0xFF30A0FFu}; shot.lines.push_back(a); shot.lines.push_back(b); }
    }
    if (!shot.lines.empty()) {
        if ((int)shot.lines.size() > kLineCap) shot.lines.resize(kLineCap);
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)lineVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            memcpy(mp.pData, shot.lines.data(), shot.lines.size() * sizeof(LineVert));
            ctx->Unmap((ID3D11Buffer*)lineVb_, 0);
            Constants(shot, orbit ? 0.0f : 1.0f, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
            ctx->IASetInputLayout((ID3D11InputLayout*)lineLayout_);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            ctx->VSSetShader((ID3D11VertexShader*)lineVs_, nullptr, 0);
            ctx->PSSetShader((ID3D11PixelShader*)linePs_, nullptr, 0);
            UINT stride = sizeof(LineVert), off = 0;
            ctx->IASetVertexBuffers(0, 1, (ID3D11Buffer**)&lineVb_, &stride, &off);
            ctx->Draw((UINT)shot.lines.size(), 0);
        }
    }
}
