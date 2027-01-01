// One picture from beginning to end
#include "parts.h"
#include "rt_shadow.h"

// One picture. Each step is a function of its own; what they hand on to each other is in the Shot (shot.h)
void WorldView::Draw(float w, float h) {
    LARGE_INTEGER qf, q0, q2; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    Shot shot;
    shot.W = std::max(16, (int)w); shot.H = std::max(16, (int)h); viewH_ = shot.H;
    Steer(shot);
    frame_++;
    shot.stamp = (uint32_t)frame_ & 0x7FFFFFFF; shot.now = ImGui::GetTime();
    shot.fadeStep = orbit ? 1.0f : std::clamp(ImGui::GetIO().DeltaTime / shot.fadeTime, 0.0f, 1.0f);   // a lone model has nothing to fade from
    shot.texGate = textured && !wire && atlas::state() != atlas::Off && atlas::state() != atlas::Failed;
    LookThrough(shot); PERF("ui");
    // what is in the picture (src/world)
    Choose(shot);
    ChooseGrass(shot); PERF("grass");
    Click(shot);
    AskForModels(shot); PERF("count");
    EnsureTarget(shot.W, shot.H);
    if (!srv_) return;
    SortInstances(shot); PERF("sort");
    // the picture (src/render)
    BeginPicture(shot);
    SetLight(shot);
    DrawSky(shot); PERF("light");
    static const char* kWear = getenv("TTPF_WEAR");      // testing aid
    if (kWear) wear = (float)atof(kWear);
    draws = 0;
    shot.waterPass = textured && !wire && waterPs_ && depthSrv_ && sceneSrv_ && (waterMap_[3] || orbit);      // (the model viewer has no water map)
    UploadInstances(shot); MoveCloths(shot); PERF("upload");
    if (!shot.inst.empty() && instVb_) {
        Parts parts;
        DrawSolid(shot, parts); PERF("solid");
        DrawStickers(shot, parts); DrawDecals(shot, parts);
    }
    PERF("decals");
    DrawCorners(shot); PERF("corners");
    DrawCity(shot); PERF("far lamps");
    PrepareWater(shot);
    DrawSea(shot);
    DrawWaterParts(shot); PERF("water");
    DrawEffects(shot); PERF("particles");
    DrawFallingRain(shot); PERF("rain");
    DrawCables(shot);
    DrawLines(shot);
    DrawClouds(shot); PERF("clouds");
    JoinSamples(shot);
    TraceShadows(shot);
    Tone(shot); PERF("bloom");
    EndPicture(shot);
    QueryPerformanceCounter(&q2);
    PERF("rest");
    lastMs = (float)((q2.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
    cpuMs = cpuMs * 0.9f + 0.1f * (float)((q2.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
}

// the targets, cleared
void WorldView::BeginPicture(Shot& shot) {
    if (wind.Ready()) {
        static const bool still = getenv("TTPF_TIME") != nullptr; auto v = [&](const char* n) { return timecycle.Var(weather, n, 0); };
        const Wind::Weather w = {v("wind.least"), v("wind.most"), v("rain.angle"), v("gust.chance"), {v("gust.speed0"), v("gust.speed1")}, {v("gust.time0"), v("gust.time1")}, {v("gust.up0"), v("gust.up1")}, {v("gust.down0"), v("gust.down1")}};
        wind.NewFrame(); wind.Step(ImGui::GetIO().DeltaTime, w, still);
    }
    ID3D11DeviceContext* ctx = ctx_;
    ctx->OMGetRenderTargets(1, &shot.oldRtv, &shot.oldDsv);
    ctx->RSGetViewports(&shot.nvp, &shot.oldVp);
    static const float skyWorld[4] = {0.55f, 0.66f, 0.78f, 1}, skyModel[4] = {0.27f, 0.29f, 0.32f, 1};
    shot.backdrop = orbit ? skyModel : skyWorld;
    rtActive = rtTargets_ && rtShadows && textured && !wire;
    shot.nTargets = rtActive ? 2 : 1;               // the direct sunlight on its own is only for the shadow rays
    if (wet_) { ReadRoofs(); if (!shot.above.empty()) DrawRoofs(shot.above); }
    ctx->ClearRenderTargetView((ID3D11RenderTargetView*)msaaRtv_, shot.backdrop);
    ctx->ClearDepthStencilView((ID3D11DepthStencilView*)dsv_, D3D11_CLEAR_DEPTH, 0, 0);
    shot.targets[0] = (ID3D11RenderTargetView*)msaaRtv_; shot.targets[1] = (ID3D11RenderTargetView*)directRtv_;
    if (rtActive) {
        const float zero[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(shot.targets[1], zero);
    }
    ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_);
    shot.viewport = {0, 0, (float)shot.W, (float)shot.H, 0, 1};
    ctx->RSSetViewports(1, &shot.viewport);
    float blend[4] = {0, 0, 0, 0};
    ctx->OMSetBlendState(nullptr, blend, 0xffffffff);
}

// the constants of a draw: a buffer for each combination, written once a frame
void WorldView::Constants(Shot& shot, float textured, float wirePass, float waterPass, float alphaMode, float layered, float normalMode, float masked, float sharpen) {
    ID3D11DeviceContext* ctx = ctx_;
    float key[41] = {textured, wirePass, waterPass, alphaMode, layered, normalMode, masked, sharpen};
    memcpy(key + 8, shot.one, 128); key[40] = shot.fine;
    CbSlot* slot = nullptr;
    uint64_t hash = 14695981039346656037ull;
    for (int a = 0; a < 41; a++) { uint32_t u; memcpy(&u, key + a, 4); hash = (hash ^ u) * 1099511628211ull; hash ^= hash >> 29; }
    for (auto [at, to] = cbAt_.equal_range(hash); at != to; ++at) if (!memcmp(cbs_[at->second].key, key, sizeof key)) { slot = &cbs_[at->second]; break; }
    if (!slot) {
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        CbSlot c = {}; memcpy(c.key, key, sizeof key);
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&c.buf))) return;
        cbAt_.emplace(hash, (int)cbs_.size()); cbs_.push_back(c); slot = &cbs_.back();
    }
    if (slot->frame != frame_) {
        slot->frame = frame_;
        D3D11_MAPPED_SUBRESOURCE mp;
        if (FAILED(ctx->Map((ID3D11Buffer*)slot->buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
        CB* c = (CB*)mp.pData; c->viewProj = shot.vp;
    c->cam[0] = cam[0]; c->cam[1] = cam[1]; c->cam[2] = cam[2]; c->cam[3] = fog ? 0.00022f : 0.0f;
    c->sun[0] = shot.sun[0]; c->sun[1] = shot.sun[1]; c->sun[2] = shot.sun[2]; c->sun[3] = normalMode;
    c->params[0] = textured; c->params[1] = alphaMode; c->params[2] = wirePass; c->params[3] = waterPass;
        memcpy(c->sky, shot.backdrop, 16); c->sky[3] = layered;
        c->mat[0] = masked; c->mat[1] = sharpen; c->mat[2] = shot.fine; c->mat[3] = waterPass > 1.5f ? FlowTime() : wear; memcpy(c->one, shot.one, sizeof c->one);
        ctx->Unmap((ID3D11Buffer*)slot->buf, 0);
    }
    if (slot->buf != shot.boundCb) {
        shot.boundCb = slot->buf;
        ctx->VSSetConstantBuffers(0, 1, (ID3D11Buffer**)&slot->buf);
        ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&slot->buf);
    }
}

// the draw pass asks again, for what choosing set
void WorldView::AskAgain(const WorldModel& m) const { if (m.nearFrame == frame_) atlas::SetPriority(m.nearAt, m.pixels); else atlas::SetPriority(FLT_MAX); }

// the instances' matrices, colours and fades, on the threads
void WorldView::UploadInstances(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    shot.fading.assign(shot.inst.size() + 1, 0);
    if (shot.inst.empty() || !instVb_) return;
    D3D11_MAPPED_SUBRESOURCE mp;
    if (SUCCEEDED(ctx->Map((ID3D11Buffer*)instVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
        Inst* d = (Inst*)mp.pData;
        const size_t per = 2048;
        FramePool::Get().Run((shot.inst.size() + per - 1) / per, [&](size_t job) { for (size_t k = job * per; k < std::min(shot.inst.size(), (job + 1) * per); k++) {
            int i = shot.inst[k].second;
            const int ch = shot.lods[k].change; const float turn = !ch ? 0.0f : ch < 512 ? 1 - ch / 511.0f : -(ch - 512) / 511.0f;       // from one level of detail to the next
            if (i < 0) { Inst g = shot.plants[-1 - i]; if (ch) g.fade = turn; d[k] = g; shot.fading[k + 1] = g.fade != 0; continue; }       // grass
            if (size_t b = (size_t)i - bulbFirst; (size_t)i >= bulbFirst && b < bulbs.size()) d[k].tint = bulbs[b];
            else d[k].tint = (size_t)i < ents_.size() && ents_[i].inside ? 1 : 0;                 // no colour, only the mark for the shader
            float mat[12]; MatrixOf(i, mat); memcpy(d[k].r, mat, sizeof d[k].r);
            const Fade& x = FadeOf(i); float a = x.a;
            shot.fading[k + 1] = a < 1 || ch;
            d[k].fade = a >= 1 ? turn : x.seen == shot.stamp ? 1 - a : -(1 - a);
        } });
        for (size_t k = 0; k < shot.inst.size(); k++) shot.fading[k + 1] += shot.fading[k];
        ctx->Unmap((ID3D11Buffer*)instVb_, 0);
    }
}

// the dome behind everything, and the extra targets for the ambient corners
void WorldView::DrawSky(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    ctx->PSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_);
    if (!orbit && skyVs_ && skyPs_) {
        Constants(shot, 0, 0);
        ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)skyPs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        ctx->Draw(3, 0);
    }
    if (cloudy_) if (ID3D11ShaderResourceView* s = clouds.sky()) ctx->PSSetShaderResources(28, 1, &s);        // what mirrors the sky mirrors its clouds

    static const bool kNoAo = [] { const char* v = getenv("TTPF_AO"); return v && *v == '0'; }();      // testing aid
    shot.cornersOn = aoOn && !kNoAo && !orbit && textured && !wire && depthSrv_ && sceneSrv_ && wideSrv_[0] && wideSrv_[1];
    if (shot.cornersOn) {
        const float zero[4] = {}; for (void* t : wideRtv_) ctx->ClearRenderTargetView((ID3D11RenderTargetView*)t, zero);
    }
    else if (rtActive && wideRtv_[1]) { const float zero[4] = {}; ctx->ClearRenderTargetView((ID3D11RenderTargetView*)wideRtv_[1], zero); }      // (the shadow rays start along the normals)
    shot.glossOn = decals && !orbit && textured && !wire && glossRtv_ && glossSrv_;
    if (shot.glossOn) { const float zero[4] = {}; ctx->ClearRenderTargetView((ID3D11RenderTargetView*)glossRtv_, zero); }
    if (shot.cornersOn || shot.glossOn || rtActive) BindTargets(shot);
}

void WorldView::BindTargets(Shot& shot) {
    if (!shot.cornersOn && !shot.glossOn && !rtActive) { ctx_->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_); return; }
    ID3D11RenderTargetView* t[5] = {shot.targets[0], shot.nTargets > 1 ? shot.targets[1] : nullptr, shot.cornersOn ? (ID3D11RenderTargetView*)wideRtv_[0] : nullptr, shot.cornersOn || rtActive ? (ID3D11RenderTargetView*)wideRtv_[1] : nullptr,
        shot.glossOn ? (ID3D11RenderTargetView*)glossRtv_ : nullptr};
    ctx_->OMSetRenderTargets(shot.glossOn ? 5 : 4, t, (ID3D11DepthStencilView*)dsv_);
}

// the corners the sky's light does not reach (ao.cpp)
void WorldView::DrawCorners(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (shot.cornersOn) {                             // the corners the sky's light does not reach
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        shot.corners.depth = (ID3D11ShaderResourceView*)depthSrv_; shot.corners.light = (ID3D11ShaderResourceView*)wideSrv_[0]; shot.corners.normal = (ID3D11ShaderResourceView*)wideSrv_[1]; shot.corners.scene = (ID3D11ShaderResourceView*)sceneSrv_;
        shot.corners.target = shot.targets[0]; shot.corners.W = shot.W; shot.corners.H = shot.H; shot.corners.room = room >= 0;
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
        ao.Draw(dev_, ctx, shot.corners);
        ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
}

// falling and splashing water
void WorldView::DrawEffects(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (particlesOn && !orbit && textured && !wire && partVs_ && partPs_ && depthSrv_) {
        static const bool still = getenv("TTPF_TIME") != nullptr; static const bool none = getenv("TTPF_NO_PARTICLES") != nullptr; const float fwd[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
        particles.scripts = scripts; particles.Move(cam, fwd, ImGui::GetIO().DeltaTime, still);
        if (!particles.sprites.empty() && !none) {
            ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_);
            ctx->PSSetShaderResources(16, 1, (ID3D11ShaderResourceView**)&depthSrv_); Constants(shot, 1, 0); DrawParticles(draws);
            ID3D11ShaderResourceView* off = nullptr; ctx->PSSetShaderResources(16, 1, &off);
        }
    }
}

void WorldView::DrawFallingRain(Shot& shot) {
    const ImGuiIO& io = ImGui::GetIO();
    if (heavy_ > 0 || !rain.items[0].empty()) {
        const float t = tanf(kFov / 2); const Rain::Weather w = {heavy_, shot.rainAdded ? 1.0f : timecycle.Get("gpu_fx_density", 1), timecycle.Var(weather, "rain.wind", 0), timecycle.Var(weather, "rain.angle", 0), timecycle.Var(weather, "wind_strength", 0)};
        const Rain::Ground g = {roofZ_.empty() ? nullptr : roofZ_.data(), kRoof, roofAt_[0], roofAt_[1], kRoofSize, waterLevel};
        rain.Move(cam, shot.fwd, shot.right, t * shot.W / shot.H, t, io.DeltaTime, w, g); Constants(shot, 1, 0); DrawRain(draws); shot.boundCb = nullptr;
    }
}

// clouds and haze (clouds.cpp), over everything solid
void WorldView::DrawClouds(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    if (cloudy_) {
        ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        cloudView_.samples = samples_; clouds.Draw(ctx, cloudView_); ctx->OMSetRenderTargets(shot.nTargets, shot.targets, (ID3D11DepthStencilView*)dsv_); shot.boundCb = nullptr;
    }
    else if (wet_ && depthSrv_) { ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); }
    past_ = wet_ && depthSrv_; memcpy(pastVp_, &shot.vp.m[0][0], 64);
}

void WorldView::JoinSamples(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
    if (samples_ == 1) ctx->CopyResource((ID3D11Texture2D*)sceneTex_, (ID3D11Texture2D*)msaaTex_);
    else if (!shot.bloomShare || !bloom.Join(dev_, ctx, (ID3D11ShaderResourceView*)msaaSrv_, rtActive ? (ID3D11ShaderResourceView*)directMsaaSrv_ : nullptr, (ID3D11RenderTargetView*)sceneRtv_, rtActive ? (ID3D11RenderTargetView*)directResRtv_ : nullptr, shot.W, shot.H))
        ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ctx->OMSetRenderTargets(1, &shot.oldRtv, shot.oldDsv);
}

// everything is in it now: the bloom, the gradient and the tone curve
void WorldView::Tone(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    // everything is in it now: the bloom, the gradient and the tone curve
    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetViewports(1, &shot.viewport);
    static const bool kNoLocal = [] { const char* v = getenv("TTPF_LOCAL"); return v && *v == '0'; }();      // testing aid
    bloom.Draw(dev_, ctx, (ID3D11ShaderResourceView*)sceneSrv_, (ID3D11RenderTargetView*)outRtv_, shot.W, shot.H, shot.bloomShare, log2f(std::max(exposureNow * 1e-3f, 1e-9f)), shot.aroundLeast, kNoLocal ? 0 : timecycle.Get("postfx_exposure_perpixel_amount", 0.2f), shot.aroundGain);
    if (shot.meter && shot.bloomShare > 0) lamps.Meter(dev_, ctx, skyVs_, meterPs_, sceneSrv_, exposureNow);
}

// back to the window's own target
void WorldView::EndPicture(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    ctx->OMSetRenderTargets(1, &shot.oldRtv, shot.oldDsv);
    if (shot.nvp) ctx->RSSetViewports(1, &shot.oldVp);
    if (shot.oldRtv) shot.oldRtv->Release(); if (shot.oldDsv) shot.oldDsv->Release();
    ImGui::GetWindowDrawList()->AddImage(ImTextureRef((ImTextureID)(intptr_t)srv_), shot.topLeft, ImVec2(shot.topLeft.x + shot.W, shot.topLeft.y + shot.H));
}
