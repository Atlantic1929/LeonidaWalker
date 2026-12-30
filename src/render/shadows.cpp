// Ray traced sun shadows (rt_shadow.cpp)
#include "shot.h"
#include <fstream>
#include <unordered_map>
#include "rt_shadow.h"

// Models waiting for their structure: once their diffuse textures are decoded (or after ~4 s), parts that are
// opaque, layered or untextured go into it; so do cut-out ones (leaves, fences, nets) with their alphas; decals and placeholders cast no shadow.
void WorldView::PrepareRt() {
    size_t k = 0;
    int checked = 0;
    for (size_t i = 0; i < rtPending_.size(); i++) {
        int mi = rtPending_[i];
        WorldModel& m = models_[mi];
        if (!m.rtPending || m.state != WorldModel::Loaded) continue;           // evicted meanwhile
        if (checked++ > 64) { rtPending_[k++] = mi; continue; }
        bool waiting = false;
        if (m.imposter && m.subs.size() && m.subs[0].imposter) {      // a plant far away: seen by the sun as by the camera, through its pictures
            const auto& s = m.subs[0]; static std::unordered_map<uint64_t, float> wides; bool failed = false; float wide = 1; std::vector<uint8_t> a;
            if (rt::HasPlant(s.diffuse)) wide = wides[s.diffuse]; else if (!atlas::PlantMask(s.diffuse, &a, &wide, &failed) && !failed) { rtPending_[k++] = mi; continue; }
            if (!failed) { wides[s.diffuse] = wide; m.rt = rt::AddPlant(s.diffuse, a.empty() ? nullptr : &a, wide, s.one, s.one[3], (int)(s.one[4] + 0.5f)); atlas::DropMask(s.diffuse); }
            m.rtPending = false; std::vector<float>().swap(m.rtUv); m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit(); continue;
        }
        std::vector<uint32_t> idx; std::vector<rt::Cut> cuts; static const bool kCuts = !(getenv("TTPF_RT_CUTS") && atoi(getenv("TTPF_RT_CUTS")) == 0);      // testing aid
        for (auto& s : m.subs) {
            bool use = true; if (s.level) continue;
            if (s.sdf || s.water || s.cable || s.imposter || s.noShadow || s.fade || s.adecal) use = false;         // lettering: a sheet with cut-out glyphs; strips and decals: see-through
            else if (const uint64_t skin = !s.blend ? s.diffuse : s.twoLayer && s.bucket == 3 ? s.layers[0] : 0) {      // (cut out of two layers: the first one's holes)
                bool failed = false; int alpha = 0;
                ID3D11ShaderResourceView* t = atlas::Get(skin, &failed, &alpha);
                if (t) use = alpha == 0 || (alpha != 3 && s.bucket == 0);
                else if (!failed) { waiting = true; break; }
                if (t && !use && alpha != 3 && s.bucket == 3 && kCuts && m.rtUv.size() * 3 == m.rtPos.size() * 2) {
                    bool none = false; if (rt::HasMask(skin) || atlas::Mask(skin, nullptr, &none)) cuts.push_back({skin, s.first, s.count}); else if (!none) { waiting = true; break; }
                }
            }
            if (use) idx.insert(idx.end(), m.rtIdx.begin() + s.first, m.rtIdx.begin() + s.first + s.count);
        }
        if (waiting && frame_ < m.loadFrame + 240) { rtPending_[k++] = mi; continue; }
        if (waiting) {          // textures never came: every part
            idx.clear(); cuts.clear();
            for (auto& s : m.subs) if (!s.level) idx.insert(idx.end(), m.rtIdx.begin() + s.first, m.rtIdx.begin() + s.first + s.count);
        }
        for (auto& c : cuts) if (!rt::HasMask(c.skin)) { std::vector<uint8_t> a; bool none; if (atlas::Mask(c.skin, &a, &none)) { rt::AddMask(c.skin, a); atlas::DropMask(c.skin); } }
        if (!idx.empty() || !cuts.empty()) m.rt = rt::AddModel(m.rtPos.data(), (uint32_t)(m.rtPos.size() / 3), idx.data(), (uint32_t)idx.size(), m.rtUv.data(), m.rtIdx.data(), cuts);
        m.rtPending = false; std::vector<float>().swap(m.rtUv); m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
    }
    rtPending_.resize(k);
}

void WorldView::TraceShadows(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    LARGE_INTEGER qf, q1, q2; QueryPerformanceFrequency(&qf); const float blend[4] = {};
    // ray traced sun shadows: every entity chosen by the LOD rule near enough casts (also those off screen)
    if (rtActive) { PERF("plants"); PrepareRt(); Perf::Get().Mark("rt-prepare", false); }
    else if (!rtPending_.empty()) {               // shadows off: let go of the positions kept for them
        for (int mi : rtPending_) {
            WorldModel& m = models_[mi];
            m.rtPending = false; std::vector<float>().swap(m.rtUv); m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
        }
        rtPending_.clear();
    }
    if (rtActive) {
        {   // the depth each ray starts from
            ID3D11RenderTargetView* z = (ID3D11RenderTargetView*)rtDepthRtv_; ctx->OMSetRenderTargets(1, &z, nullptr);
            ctx->RSSetViewports(1, &shot.viewport); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetBlendState(nullptr, blend, 0xffffffff);
            ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)rtDepthPs_, nullptr, 0);
            ID3D11ShaderResourceView* in[2] = {(ID3D11ShaderResourceView*)rtDepthSrv_, (ID3D11ShaderResourceView*)wideSrv_[1]}; ctx->PSSetShaderResources(16, 2, in);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* off[2] = {}; ctx->PSSetShaderResources(16, 2, off);
            ctx->OMSetRenderTargets(1, &shot.oldRtv, shot.oldDsv);
        }
        std::vector<rt::Instance> ri;
        {   // small and far ones were left out: their shadow is a pixel or two
            const size_t per = 2048, jobs = (shot.casters.size() + per - 1) / per; static std::vector<std::vector<rt::Instance>> some; if (some.size() < jobs) some.resize(jobs);
            FramePool::Get().Run(jobs, [&](size_t j) {
                some[j].clear();
                for (size_t k = j * per; k < std::min(shot.casters.size(), (j + 1) * per); k++) {
                    const WorldModel& m = models_[ModelOf(shot.casters[k])]; if (!m.rt) continue;
                    rt::Instance x; MatrixOf(shot.casters[k], (float*)x.m); x.model = m.rt; some[j].push_back(x);
                }
            });
            ri.reserve(shot.casters.size()); for (size_t j = 0; j < jobs; j++) ri.insert(ri.end(), some[j].begin(), some[j].end());
        }
        static const char* who = getenv("TTPF_RT_WHO");      // testing aid: a file that gets the numbers' models
        if (who && frame_ % 50 == 0) {
            std::ofstream f(who); size_t n = 0;
            for (int i : shot.casters) { const WorldEntity e = Entity(i); WorldModel& m = models_[e.model]; if (m.rt) f << n++ << ' ' << m.path << " lod " << (int)e.lodLevel << " z " << e.m[11] << '\n'; }
        }
        M4 ivp = Inverse(shot.vp);
        QueryPerformanceCounter(&q1);
        rt::Trace(ri, &ivp.m[0][0], shot.sun, cam, rtDistance, shot.W, shot.H, 2 * tanf(kFov / 2) / shot.H);
        QueryPerformanceCounter(&q2);
        rtMs = rtMs * 0.9f + 0.1f * (float)((q2.QuadPart - q1.QuadPart) * 1000.0 / qf.QuadPart);
        rtInstances = rt::LastInstances();
    } else rtInstances = 0;
}
