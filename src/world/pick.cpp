// What is under the cursor
#include "shot.h"

// Everything drawn this frame that the ray cam + t * dir meets, triangle by triangle. The meshes live on the GPU only,
// so those whose bounds the ray crosses are read back, nearest first, until nothing nearer can follow.
void WorldView::Pick(const float* dir, const std::vector<std::pair<int, int>>& inst, const float* grassM, size_t grassStride) {
    hits.clear(); hitSel = -1; pickNew = true; picks++;
    struct Cand { float t; int model, entity; float m[12]; };
    std::vector<Cand> cand;
    for (auto [mi, i] : inst) {
        if (i >= 0 && FadeOf(i).seen != ((uint32_t)frame_ & 0x7FFFFFFF)) continue;          // fading out: its replacement counts
        Cand c{0, mi, i}; float* m = c.m; if (i >= 0) MatrixOf(i, m); else memcpy(m, (const char*)grassM + (size_t)(-1 - i) * grassStride, 48);
        float sc = 0;
        for (int c = 0; c < 3; c++) sc += m[c] * m[c] + m[4 + c] * m[4 + c] + m[8 + c] * m[8 + c];
        float r = models_[mi].radius * sqrtf(sc), d[3] = {m[3] - cam[0], m[7] - cam[1], m[11] - cam[2]};
        float b = d[0] * dir[0] + d[1] * dir[1] + d[2] * dir[2], c2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - b * b;
        if (c2 > r * r || b + r < 0) continue;
        c.t = std::max(0.0f, b - sqrtf(r * r - c2)); cand.push_back(c);
    }
    std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.t < b.t; });
    struct Mesh { std::vector<float> pos; std::vector<uint32_t> idx; float mn[3], mx[3]; };
    std::map<int, Mesh> meshes;
    auto readBack = [&](size_t from, size_t to) {                          // copies first, then maps: one wait for all
        struct Copy { int model; ID3D11Buffer *vb, *ib; UINT vn, in; };
        std::vector<Copy> cs;
        for (size_t k = from; k < to; k++) {
            int mi = cand[k].model;
            if (!meshes.emplace(mi, Mesh{}).second) continue;
            Copy c{mi, nullptr, nullptr, 0, 0};
            auto stage = [&](void* src, UINT& n) {
                ID3D11Buffer* out = nullptr;
                D3D11_BUFFER_DESC bd; ((ID3D11Buffer*)src)->GetDesc(&bd);
                n = bd.ByteWidth;
                bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.MiscFlags = 0;
                if (SUCCEEDED(dev_->CreateBuffer(&bd, nullptr, &out))) ctx_->CopyResource(out, (ID3D11Buffer*)src);
                return out;
            };
            c.vb = stage(models_[mi].vb, c.vn); c.ib = stage(models_[mi].ib, c.in);
            cs.push_back(c);
        }
        for (auto& c : cs) {
            Mesh& q = meshes[c.model];
            D3D11_MAPPED_SUBRESOURCE mp;
            if (c.vb && c.ib && SUCCEEDED(ctx_->Map(c.vb, 0, D3D11_MAP_READ, 0, &mp))) {
                size_t n = c.vn / kStride;
                q.pos.resize(n * 3);
                for (int a = 0; a < 3; a++) { q.mn[a] = 1e30f; q.mx[a] = -1e30f; }
                for (size_t v = 0; v < n; v++) {
                    float* p = &q.pos[v * 3];
                    memcpy(p, (const char*)mp.pData + v * kStride, 12);
                    for (int a = 0; a < 3; a++) { q.mn[a] = std::min(q.mn[a], p[a]); q.mx[a] = std::max(q.mx[a], p[a]); }
                }
                ctx_->Unmap(c.vb, 0);
                if (SUCCEEDED(ctx_->Map(c.ib, 0, D3D11_MAP_READ, 0, &mp))) {
                    q.idx.assign((const uint32_t*)mp.pData, (const uint32_t*)mp.pData + c.in / 4);
                    ctx_->Unmap(c.ib, 0);
                }
            }
            if (c.vb) c.vb->Release();
            if (c.ib) c.ib->Release();
        }
    };
    const float kBehind = 1.0f;            // copies standing in the same place are listed too
    float best = 1e30f;
    size_t have = 0;
    for (size_t k = 0; k < cand.size() && cand[k].t <= best + kBehind; k++) {
        if (k >= have) { have = std::min(cand.size(), k + 16); readBack(k, have); }
        const Cand& c = cand[k];
        const Mesh& q = meshes[c.model];
        const WorldModel& mo = models_[c.model];
        if (q.idx.empty()) continue;
        const float* m = c.m;              // the ray in the model's space: t stays the distance in metres
        float a00 = m[0], a01 = m[1], a02 = m[2], a10 = m[4], a11 = m[5], a12 = m[6], a20 = m[8], a21 = m[9], a22 = m[10];
        float inv[9] = {a11 * a22 - a12 * a21, a02 * a21 - a01 * a22, a01 * a12 - a02 * a11, a12 * a20 - a10 * a22, a00 * a22 - a02 * a20,
                        a02 * a10 - a00 * a12, a10 * a21 - a11 * a20, a01 * a20 - a00 * a21, a00 * a11 - a01 * a10};
        float det = a00 * inv[0] + a01 * inv[3] + a02 * inv[6];
        if (fabsf(det) < 1e-20f) continue;
        float o[3], d[3], w[3] = {cam[0] - m[3], cam[1] - m[7], cam[2] - m[11]};
        for (int a = 0; a < 3; a++) {
            o[a] = (inv[a * 3] * w[0] + inv[a * 3 + 1] * w[1] + inv[a * 3 + 2] * w[2]) / det;
            d[a] = (inv[a * 3] * dir[0] + inv[a * 3 + 1] * dir[1] + inv[a * 3 + 2] * dir[2]) / det;
        }
        float t[2] = {1e30f, 1e30f}; int part[2] = {-1, -1};               // solid, see-through
        for (size_t si = 0; si < mo.subs.size(); si++) {
            const WorldSubmesh& s = mo.subs[si]; if (s.level) continue;
            if (s.sdf || (size_t)s.first + s.count > q.idx.size()) continue;
            bool soft = c.entity < 0 || s.fade || s.adecal;
            if (!soft && !s.blend && s.diffuse) { int alpha = 0; bool bad = false; if (atlas::Get(s.diffuse, &bad, &alpha)) soft = (alpha == 2 && s.bucket != 0 && s.bucket != 3) || (alpha == 1 && s.bucket == 2); }
            if (soft && c.entity >= 0 && !decals) continue;
            for (uint32_t j = s.first; j + 2 < s.first + s.count; j += 3) {
                const float *A = &q.pos[(size_t)q.idx[j] * 3], *B = &q.pos[(size_t)q.idx[j + 1] * 3], *C = &q.pos[(size_t)q.idx[j + 2] * 3];
                float e1[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, e2[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
                float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
                float dt = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                if (dt == 0) continue;
                float s0[3] = {o[0] - A[0], o[1] - A[1], o[2] - A[2]}, u = (s0[0] * p[0] + s0[1] * p[1] + s0[2] * p[2]) / dt;
                if (!(u >= 0 && u <= 1)) continue;
                float r[3] = {s0[1] * e1[2] - s0[2] * e1[1], s0[2] * e1[0] - s0[0] * e1[2], s0[0] * e1[1] - s0[1] * e1[0]};
                float v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / dt;
                if (!(v >= 0 && u + v <= 1)) continue;
                float tt = (e2[0] * r[0] + e2[1] * r[1] + e2[2] * r[2]) / dt;
                if (tt > 0 && tt < t[soft]) { t[soft] = tt; part[soft] = (int)si; }
            }
        }
        int z = part[0] >= 0 ? 0 : 1;
        if (part[z] < 0) continue;
        WorldHit hit;
        hit.model = c.model; hit.entity = c.entity < 0 ? -1 : c.entity;
        memcpy(hit.m, m, 48); memcpy(hit.mn, q.mn, 12); memcpy(hit.mx, q.mx, 12);
        hit.dist = t[z]; hit.soft = z == 1;
        for (int a = 0; a < 3; a++) hit.pos[a] = cam[a] + dir[a] * t[z];
        const WorldSubmesh& s = mo.subs[part[z]];
        hit.sub = part[z]; hit.subs = (int)mo.subs.size(); hit.tris = (int)(q.idx.size() / 3); hit.verts = (int)(q.pos.size() / 3);
        hit.lod = mo.lod; hit.blend = s.blend; hit.bytes = mo.bytes; hit.tex = s.blend ? s.layers[0] : s.diffuse;
        hits.push_back(hit);
        if (!hit.soft) best = std::min(best, hit.dist);
    }
    hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const WorldHit& q) { return q.dist > best + kBehind; }), hits.end());
    std::sort(hits.begin(), hits.end(), [](const WorldHit& a, const WorldHit& b) { return a.dist < b.dist; });
    for (size_t i = 0; i < hits.size() && hitSel < 0; i++) if (!hits[i].soft) hitSel = (int)i;
    if (hitSel < 0 && !hits.empty()) hitSel = 0;
    if (hits.size() > 12) hits.resize(std::max(12, hitSel + 1));
}

// the click itself, and the box of the chosen one
void WorldView::Click(Shot& shot) {
    if (pickAt[0] >= 0 && (pickCalm_ = waiting == 0 && drawn + visible > 0 ? pickCalm_ + 1 : 0) > 40) {
        shot.pick = true; shot.pickX = pickAt[0]; shot.pickY = pickAt[1]; pickAt[0] = -1;
    }
    if (shot.pick) {
        float ty = tanf(kFov / 2), x = (shot.pickX * 2 - 1) * ty * shot.W / shot.H, y = (1 - shot.pickY * 2) * ty;
        float u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)}, dir[3];
        for (int a = 0; a < 3; a++) dir[a] = shot.fwd[a] + shot.right[a] * x + u[a] * y;
        Norm(dir);
        Pick(dir, shot.inst, shot.plants.empty() ? nullptr : shot.plants[0].r, sizeof(Inst));
    }
    if (hitSel >= 0 && hitSel < (int)hits.size()) {      // the chosen one's box
        const WorldHit& q = hits[hitSel];
        WorldEntity e; memcpy(e.m, q.m, 48); e.radius = 0;
        WorldEntitySrc b; memcpy(b.bmin, q.mn, 12); memcpy(b.bmax, q.mx, 12);
        if (shot.lines.size() + 24 >= kLineCap) shot.lines.resize(kLineCap - 24);
        AddBox(shot.lines, e, &b, 0xFF00E0FFu);
    }
}
