// Cloth near the camera: who moves, in which wind, and its points for the shader (world/cloth.h, shaders/cloth.hlsl)
#include <array>

#include "shot.h"

static const float kFarCloth = 70, kFadeCloth = 15; static const size_t kMostCloths = 64;      // metres; the nearest ones

void WorldView::DropCloths() { for (auto& [i, h] : hanging_) { REL(ID3D11ShaderResourceView, h.srv); REL(ID3D11Buffer, h.buf); } hanging_.clear(); }

void WorldView::MoveCloths(Shot& shot) {
    static const bool off = [] { const char* v = getenv("TTPF_WIND"); return v && *v == '-'; }();      // testing aid
    if (off || !windOn || orbit || !clothVs_ || !wind.Ready()) { if (!hanging_.empty()) DropCloths(); return; }
    struct Near { float d; size_t k; }; static std::vector<Near> all; all.clear();
    for (size_t k = 0; k < shot.inst.size(); k++) {
        const auto [mi, i] = shot.inst[k]; if (i < 0 || !models_[mi].cloth) continue;
        if ((size_t)i < ents_.size() && ents_[i].inside) continue;                                      // no wind in rooms
        const Seen e = Look(i); const float d = sqrtf((e.x - cam[0]) * (e.x - cam[0]) + (e.y - cam[1]) * (e.y - cam[1]) + (e.z - cam[2]) * (e.z - cam[2])) - e.radius; if (d < kFarCloth) all.push_back({d, k});
    }
    std::sort(all.begin(), all.end(), [](const Near& a, const Near& b) { return a.d < b.d; }); if (all.size() > kMostCloths) all.resize(kMostCloths);
    const float dt = ImGui::GetIO().DeltaTime, t = FlowTime(); static std::vector<Hanging*> work; static std::vector<std::pair<std::array<float, 12>, std::array<float, 3>>> at; work.clear(); at.clear();
    for (auto& n : all) {
        const auto [mi, i] = shot.inst[n.k]; Hanging& h = hanging_[i]; if (h.used == frame_) continue;       // (twice while one level of detail turns into the next)
        if (h.state.model != models_[mi].cloth) { REL(ID3D11ShaderResourceView, h.srv); REL(ID3D11Buffer, h.buf); h.state.Start(models_[mi].cloth); }
        h.used = frame_; h.still = std::clamp((n.d - (kFarCloth - kFadeCloth)) / kFadeCloth, 0.0f, 1.0f);
        std::pair<std::array<float, 12>, std::array<float, 3>> a; MatrixOf(i, a.first.data()); wind.Blow(a.first[3], a.first[7], t, a.second.data()); work.push_back(&h); at.push_back(a);
    }
    LARGE_INTEGER began; QueryPerformanceCounter(&began);
    FramePool::Get().Run(work.size(), [&](size_t j) { work[j]->state.Step(dt, at[j].first.data(), at[j].second.data()); });
    static FILE* log = [] { const char* v = getenv("TTPF_CLOTH_LOG"); return v ? fopen(v, "w") : nullptr; }();      // testing aid: where cloth hangs outdoors, then every second how many pieces move, how long that takes, how far they went
    if (log) {
        static bool listed = false; if (!listed && !work.empty()) { listed = true; for (size_t i = 0; i < ents_.size(); i++) if (const auto& e = ents_[i]; !e.inside && e.model >= 0 && models_[e.model].path.find("_cloth") != std::string::npos) fprintf(log, "at %s %.1f %.1f %.1f r %.1f\n", models_[e.model].path.c_str() + models_[e.model].path.rfind('/') + 1, e.center[0], e.center[1], e.center[2], e.radius); }
        LARGE_INTEGER f, now; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&now); static float most = 0; static int frames = 0; most = std::max(most, (float)((now.QuadPart - began.QuadPart) * 1000.0 / f.QuadPart));
        if (++frames % 60 == 0) { float far_ = 0; int which = -1; for (size_t j = 0; j < work.size(); j++) { size_t q = 0; for (auto& sh : work[j]->state.model->sheets) for (auto& p : sh.points) for (int k = 0; k < 3; k++) if (const float d = fabsf(work[j]->state.now[q++] - p.rest[k]); d > far_) far_ = d, which = (int)j; }
            fprintf(log, "%zu pieces, at most %.2f ms, wind %.1f, farthest %.2f m (%d)\n", work.size(), most, wind.now()[2], far_, which); most = 0; fflush(log); }
    }
    for (Hanging* h : work) {
        const auto& s = h->state; const uint32_t n = s.model->points;
        if (!h->buf) {
            D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = n * 32; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = 16;
            if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&h->buf)) || FAILED(dev_->CreateShaderResourceView((ID3D11Buffer*)h->buf, nullptr, (ID3D11ShaderResourceView**)&h->srv))) continue;
        }
        D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx_->Map((ID3D11Buffer*)h->buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) continue;
        float* o = (float*)mp.pData; size_t j = 0;
        for (auto& sh : s.model->sheets) for (auto& p : sh.points) { for (int k = 0; k < 3; k++) { o[j * 4 + k] = p.rest[k]; o[(n + j) * 4 + k] = s.now[j * 3 + k] + (p.rest[k] - s.now[j * 3 + k]) * h->still; } o[j * 4 + 3] = (float)n; o[(n + j) * 4 + 3] = 0; j++; }
        ctx_->Unmap((ID3D11Buffer*)h->buf, 0);
    }
    for (auto it = hanging_.begin(); it != hanging_.end();) if (it->second.used + 240 < frame_) { REL(ID3D11ShaderResourceView, it->second.srv); REL(ID3D11Buffer, it->second.buf); it = hanging_.erase(it); } else ++it;
}
