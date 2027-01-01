// The light of the hour: sky, clouds' share, wet ground, exposure, lamps, grade
#include "shot.h"
#include "grade.h"

// room and weather picked, the dome's picture renewed
void WorldView::UpdateSky() {
    ID3D11DeviceContext* ctx = ctx_;
    room = interiors ? RoomAt(cam) : -1;
    const int m0 = room >= 0 ? (int)rooms[room].mod[0] : -1, m1 = room >= 0 ? (int)rooms[room].mod[1] : -1;
    if (timecycle.Update(hour, weather, m0, m1, cam) || !skySrv_) {
        if (!skyTex_) {
            D3D11_TEXTURE2D_DESC td = {}; td.Width = Sky::kW; td.Height = Sky::kH; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            dev_->CreateTexture2D(&td, nullptr, (ID3D11Texture2D**)&skyTex_);
            if (skyTex_) dev_->CreateShaderResourceView((ID3D11Texture2D*)skyTex_, nullptr, (ID3D11ShaderResourceView**)&skySrv_);
        }
        if (skyTex_) ctx->UpdateSubresource((ID3D11Texture2D*)skyTex_, 0, nullptr, timecycle.picture().data(), Sky::kW * 16, 0);
    }
}

// It rains: rings, puddles, what mirrors
void WorldView::WetGround(Sky::Consts& sc) {
    ID3D11DeviceContext* ctx = ctx_;
    if (wet_) {        // It has been raining for as long as it takes to soak the ground. Rings: puddle_ripple_* of the game's drizzle, rain and heavy rain
        const float wind = timecycle.Var(weather, "rain.wind", 0), a = timecycle.Var(weather, "rain.angle", 0) * 0.01745329f; const bool known = !roofZ_.empty();
        sc.wet[0] = std::clamp(1.0f, timecycle.Get("minimum_wetness", 0), std::max(timecycle.Get("maximum_wetness", 1), 0.0f)); sc.wet[1] = 1; sc.wet[2] = FlowTime(); sc.wet[3] = 0.02f + 0.04f * heavy_;
        sc.roof[0] = roofAt_[0]; sc.roof[1] = roofAt_[1]; sc.roof[2] = 1 / kRoofSize; sc.roof[3] = known; sc.wet2[0] = 1 - 0.2f * heavy_; sc.wet2[1] = past_ && depthSrv_ && sceneSrv_; sc.wet2[2] = sinf(a) * wind; sc.wet2[3] = cosf(a) * wind; memcpy(sc.past, pastVp_, 64);
        MakeNoise(); if (!detailNoise_) MakeDetailNoise();
        ID3D11ShaderResourceView* t[4] = {(ID3D11ShaderResourceView*)noise_[2], (ID3D11ShaderResourceView*)roofSrv_[1], (ID3D11ShaderResourceView*)depthSrv_, (ID3D11ShaderResourceView*)sceneSrv_}; ctx->PSSetShaderResources(35, 4, t);
        ctx->PSSetShaderResources(25, 1, (ID3D11ShaderResourceView**)&noise_[1]); ctx->PSSetShaderResources(15, 1, (ID3D11ShaderResourceView**)&detailNoise_);
        if (!noise_[2] || !noise_[1]) sc.wet[1] = 0;
    }
}

// the light of the sky with its clouds, and the sun's behind them
void WorldView::LightThroughClouds(Sky::Consts& sc) {
    if (float sky[4][4], open; cloudy_ && clouds.Ambient(sky, open)) {         // the light of the sky with its clouds, and the sun's behind them
        auto lum = [](const float* c) { return 0.2125f * c[0] + 0.7154f * c[1] + 0.0721f * c[2]; };
        const float pi = 3.14159265f, up0 = std::max(timecycle.lightDir()[2], 0.0f); float ground[3], clear[3], direct[3];
        for (int a = 0; a < 3; a++) { direct[a] = sc.sun[a] * pi; clear[a] = timecycle.skyUp()[a]; ground[a] = (direct[a] * open * up0 + sky[3][a]) * (0.2f / pi); }
        for (int a = 0; a < 3; a++) {
            sc.amb[0][a] = (sky[0][a] + ground[a] * 2 * pi) / (4 * pi); sc.amb[1][a] = sky[1][a] / (2 * pi); sc.amb[2][a] = sky[2][a] / (2 * pi); sc.amb[3][a] = (sky[3][a] - ground[a] * pi) / (2 * pi);
        }
        exposureNow *= powf(std::clamp((lum(direct) * 0.5f * open + lum(sky[3])) / std::max(lum(direct) * 0.5f + lum(clear), 1e-9f), 0.02f, 4.0f), -1.15f * 0.693147f);
        sc.cloud[2] = timecycle.Get("local_atmosphere_cloud_shadow_alpha", 0.8f); sc.cloud[3] = open;
    }
}

// the eye: by day the sun sets it, after sunset and in rooms the picture itself
void WorldView::Expose(Shot& shot, float dark) {
    ID3D11DeviceContext* ctx = ctx_;
    const ImGuiIO& io = ImGui::GetIO();
    const float dayExposure = exposureNow;
    if (shot.meter) {
        static const bool kFilm = getenv("TTPF_FILM") != nullptr;      // (a day in seconds: the eye has to keep up)
        float e = lamps.Exposure(ctx, std::min(dayExposure, 200.0f), timecycle.Setting("postfx_exposure_min", -11), io.DeltaTime * (kFilm ? 60 : 1));
        exposureNow = expf(logf(dayExposure) * (1 - dark) + logf(e) * dark);
        if (dark <= 0) lamps.Reset();
        // By day our sunlight is not in the game's unit: there the surroundings are measured against the picture's mean, so that the whole stays as bright as it was
        if (lamps.luminance > 0) shot.aroundGain = expf(((-3.1f - log2f(std::max(exposureNow * 1e-3f, 1e-9f))) / 1.15f - logf(std::max(lamps.luminance, 1e-4f))) * (1 - dark)); shot.aroundLeast = timecycle.Setting("postfx_exposure_min", -11); shot.aroundLeast += (-32 - shot.aroundLeast) * (1 - dark);
    } else lamps.Reset();
}

void WorldView::BindLamps(Shot& shot, Sky::Consts& sc) {
    ID3D11DeviceContext* ctx = ctx_;
    Lamps::View lv = {}; const float t = tanf(kFov / 2), up3[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
    memcpy(lv.cam, cam, 12); memcpy(lv.fwd, shot.fwd, 12); memcpy(lv.right, shot.right, 12); memcpy(lv.up, up3, 12);
    lv.tanX = t * shot.W / shot.H; lv.tanY = t; lv.W = shot.W; lv.H = shot.H; lv.hour = (int)hour % 24;
    lv.outside = sc.sunDir[2] < 0.15f; lv.inside = interiors; lv.scripts = scripts; lv.scale = exposureNow * 1e-3f / 3.14159265f * timecycle.Setting("light_intensity_mult", 1);
    lv.tint[0] = timecycle.Setting("light_interior_tint_r", 1); lv.tint[1] = timecycle.Setting("light_interior_tint_g", 1); lv.tint[2] = timecycle.Setting("light_interior_tint_b", 1);
    lamps.Bind(dev_, ctx, lv, sc.lampGrid);
}

void WorldView::PrepareClouds(Shot& shot, const Sky::Consts& sc) {
    ID3D11DeviceContext* ctx = ctx_;
    Clouds::View& q = cloudView_; q = {}; static const bool still = getenv("TTPF_TIME") != nullptr;
    q.depth = (ID3D11ShaderResourceView*)depthSrv_; q.scene = (ID3D11ShaderResourceView*)sceneSrv_; q.sky = (ID3D11ShaderResourceView*)skySrv_; q.target = shot.targets[0]; q.direct = shot.nTargets > 1 ? shot.targets[1] : nullptr; q.width = shot.W; q.height = shot.H;
    for (int a = 0; a < 3; a++) { q.cam[a] = cam[a]; q.fwd[a] = shot.fwd[a]; q.right[a] = sc.right[a]; q.up[a] = sc.up[a]; q.light[a] = timecycle.lightDir()[a]; q.energy[a] = timecycle.highLight()[a] * sc.more[0]; q.sun[a] = sc.sun[a] * sc.cloud[3]; q.amb[a] = sc.amb[0][a]; }
    memcpy(q.haze, sc.fog, 16); memcpy(q.ray, sc.ray, 16); q.base = timecycle.Get("local_atmosphere_cloud_height", 200); q.top = std::max(timecycle.Get("local_atmosphere_cloud_height_top", 1500), q.base + 100);
    q.radius = timecycle.Get("sky_new_planet_radius", 6360) * 1000 * std::max(timecycle.Get("local_atmosphere_cloud_sphere_radius_scale", 0.05f), 0.01f); q.multi = timecycle.Get("local_atmosphere_cloud_multi_scatter_radiance_scale", 1);
    q.skyGain = sc.more[0]; q.time = FlowTime(); q.still = still;
    const std::string cir = "local_atmosphere_cloud_cirr", lp = "local_atmosphere_light_pollution_"; auto get = [&](const std::string& k, float d) { return timecycle.Get(k.c_str(), d); };
    q.cirrus[0] = get(cir + "us_density_x", 0); q.cirrus[1] = get(cir + "us_density_y", 0); q.cirrus[2] = std::max(get(cir + "ostratus_density", 0), 0.0f); q.cirrus[3] = std::max(get(cir + "ostratus_falloff", 4), 0.01f);
    for (int a = 0; a < 3; a++) q.cirrusLight[a] = timecycle.iceLight()[a] * sc.more[0]; q.cirrusLight[3] = std::clamp(get("local_atmosphere_anisotropy_cirrus", 0.8f), -0.95f, 0.95f);
    q.cirrusHeight = get(cir + "us_height", 8000); q.cirrusLeast = get("local_atmosphere_phase_min_cirrus", 0.05f);
    const char* const rgb[3] = {"color_r", "color_g", "color_b"}; const float gain = exposureNow * 1e-3f, I = get(lp + "intensity", 0) * 0.0795775f * gain; q.cityGain = gain; for (int a = 0; a < 3; a++) q.cityLight[a] = I * get(lp + rgb[a], 1);
    q.cityShape[0] = get(lp + "height_bottom", 0); q.cityShape[1] = get(lp + "height_top", 1000); q.cityShape[2] = std::max(get(lp + "falloff", 1), 0.01f); q.cityShape[3] = get(lp + "cone", 50);
    clouds.Prepare(dev_, ctx, timecycle.names()[weather], q);
    ID3D11ShaderResourceView* sh = clouds.shadow(); ctx->PSSetShaderResources(34, 1, &sh);
}

// the gradient over the picture, night vision, bloom
void WorldView::SetGrade(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    static const bool kNoGrade = [] { const char* v = getenv("TTPF_GRADE"); return v && *v == '0'; }();      // testing aid
    Grade g = {{1, 1, 1, 0.01f}, {1, 1, 1, 0.5f}, {1, 1, 1, 0}, {0, 0, 0, 0}, {0, 0, 1000 / std::max(exposureNow, 1e-6f), 1.0f / shot.H}};
    static const bool kNoBloom = [] { const char* v = getenv("TTPF_BLOOM"); return v && *v == '0'; }();      // testing aid
    if (!orbit) shot.bloomShare = kNoBloom ? 1e-6f : std::max(timecycle.Get("postfx_intensity_bloom", 0.15f), 1e-6f);
    if (!orbit && !kNoGrade) {
        auto colour = [&](float* o, const std::string& n) { const float m = timecycle.Get((n + "_col_mult").c_str(), 1); const char* c[3] = {"_col_r", "_col_g", "_col_b"}; for (int a = 0; a < 3; a++) o[a] = timecycle.Get((n + c[a]).c_str(), 1) * m; };
        colour(g.top, "postfx_grad_top"); colour(g.mid, "postfx_grad_middle"); colour(g.low, "postfx_grad_bottom"); g.mid[3] = timecycle.Get("postfx_grad_midpoint", 0.5f);
        g.top[3] = 0.01f * (1 - std::clamp((exposureNow * 1e-3f - 0.03125f) / (0.176777f - 0.03125f), 0.0f, 1.0f));      // 2^-5 .. 2^-2.5 (Tonemapping.bright, .dark)
        g.night[0] = timecycle.Get("postfx_scotopic_col_r", 0.368f); g.night[1] = timecycle.Get("postfx_scotopic_col_g", 0.535f); g.night[2] = timecycle.Get("postfx_scotopic_col_b", 1); g.night[3] = timecycle.Get("postfx_scotopic_blue_shift_intensity", 0.7f);
        g.eye[0] = timecycle.Get("postfx_scotopic_weight_scale", 0.3f); g.eye[1] = timecycle.Get("postfx_scotopic_weight_bias", -0.15f);
    }
    if (!gradeCb_) { D3D11_BUFFER_DESC d = {}; d.ByteWidth = sizeof g; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev_->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&gradeCb_); }
    if (gradeCb_) { ctx->UpdateSubresource((ID3D11Buffer*)gradeCb_, 0, nullptr, &g, 0, 0); ctx->PSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_); }
}

void WorldView::SetLight(Shot& shot) {
    ID3D11DeviceContext* ctx = ctx_;
    shot.sun[0] = 0.45f; shot.sun[1] = 0.3f; shot.sun[2] = 0.84f; Norm(shot.sun);
    Sky::Consts sc;
    if (orbit) {
        Sky::Studio(sc);
        // A vehicle's lamps: the game's candela over the studio's light, which stays as it is. How many lux that is stands nowhere: kStudio (an overcast day), a stand-in
        if (lampsOn && !lamps.empty() && textured && !wire) { const float kStudio = 2500; exposureNow = 0.62f * 3.14159265f / kStudio * 1e3f; BindLamps(shot, sc); ID3D11ShaderResourceView* b = atlas::Beams(beams); ctx->PSSetShaderResources(39, 1, &b); }
        for (int c = 0; c < 3; c++) sc.sun[c] *= studio;
    }
    else {
        UpdateSky();
        sc = timecycle.consts(); sc.ray[3] = fog ? 1.0f : 0.0f; sc.wet[2] = FlowTime();
        if (wet_) WetGround(sc);
        memcpy(shot.sun, timecycle.lightDir(), 12);
        // By day the sun sets the exposure (sky.cpp); after sunset and in rooms the picture itself does, as in the game
        static const bool kNoLamps = [] { const char* v = getenv("TTPF_LAMPS"); return v && *v == '0'; }();      // testing aid
        const bool lit = lampsOn && !kNoLamps && !lamps.empty() && textured && !wire;
        sunUp_ = sc.sunDir[2]; float dark = std::clamp((0.12f - sc.sunDir[2]) / 0.14f, 0.0f, 1.0f); dark = dark * dark * (3 - 2 * dark);
        if (room >= 0) dark = 1;
        shot.meter = textured && !wire; if (!lit) dark = 0;
        exposureNow = timecycle.exposure; sc.cloud[3] = 1;
        const std::string kind = weather >= 0 && weather < (int)timecycle.names().size() ? timecycle.names()[weather] : "";
        static const bool kNoClouds = [] { const char* v = getenv("TTPF_CLOUDS"); return v && *v == '0'; }();      // testing aid
        cloudy_ = cloudsOn && !kNoClouds && textured && !wire && depthSrv_ && sceneSrv_ && clouds.Ready() && clouds.Has(kind);
        if (cloudy_) LightThroughClouds(sc);
        Expose(shot, dark);
        sc.more[0] = exposureNow / timecycle.exposure; for (int a = 0; a < 3; a++) sc.sunDisc[a] = std::min(sc.sunDisc[a] * sc.more[0], 60000.0f);
        sc.more[1] = 0.008f;
        sc.more[2] = lampsOn && !kNoLamps ? exposureNow * 1e-3f : 0; sc.more[3] = std::clamp((sc.sunDir[2] + 0.02f) / 0.14f, 0.0f, 1.0f);
        for (int a = 0; a < 3; a++) { sc.sun[a] *= sc.more[0]; for (auto& m : sc.amb) m[a] *= sc.more[0]; }
        if (lit) BindLamps(shot, sc); else lamps.lit = 0;
    }
    float ty = tanf(kFov / 2), u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
    for (int a = 0; a < 3; a++) { sc.fwd[a] = shot.fwd[a]; sc.right[a] = shot.right[a] * ty * shot.W / shot.H; sc.up[a] = u[a] * ty; }
    cloudy_ = cloudy_ && !orbit; memcpy(shot.corners.right, sc.right, 16); memcpy(shot.corners.up, sc.up, 16); memcpy(shot.corners.fwd, sc.fwd, 16); memcpy(shot.corners.amb, sc.amb, 64);
    if (cloudy_) PrepareClouds(shot, sc);
    D3D11_MAPPED_SUBRESOURCE mp;
    if (SUCCEEDED(ctx->Map((ID3D11Buffer*)skyCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) { memcpy(mp.pData, &sc, sizeof sc); ctx->Unmap((ID3D11Buffer*)skyCb_, 0); }
    ctx->PSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_);
    SetGrade(shot);
    ctx->PSSetShaderResources(28, 1, (ID3D11ShaderResourceView**)&skySrv_);
}
