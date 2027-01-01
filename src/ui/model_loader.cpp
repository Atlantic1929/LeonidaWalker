// The threads that read the world's models, and what they hand to it
#include "app_state.h"

namespace app {
int DefaultLoadThreads() { return std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 8); }
int LoadThreads() { return g_loadThreadsArg > 0 ? g_loadThreadsArg : S.cfg.loadThreads > 0 ? S.cfg.loadThreads : DefaultLoadThreads(); }
// the parts of a world_mesh reply; throws when the data does not match its description
std::vector<WorldPart> ParseParts(Reply& r) {
    std::vector<WorldPart> parts;
    size_t off = 0; const uint8_t* b = r.bin.data(); size_t n = r.bin.size();
    auto take = [&](std::vector<float>& v, size_t count) {
        if (off + count * 4 > n) throw std::runtime_error("short data");
        v.resize(count); memcpy(v.data(), b + off, count * 4); off += count * 4;
    };
    for (auto& pi : r.head["parts"].arr) {
        WorldPart p; p.level = pi["level"].i32();
        size_t nv = (size_t)pi["vertices"].i64(), nt = (size_t)pi["triangles"].i64();
        p.hasUV = pi["uv"].boolean();
        std::string dh = pi["diffuse"].str();
        if (!dh.empty()) p.diffuse = strtoull(dh.c_str(), nullptr, 16);
        std::string oh = pi["overlay"].str();
        if (!oh.empty()) p.overlay = strtoull(oh.c_str(), nullptr, 16);
        p.overlayMode = pi["overlaymode"].num() != 0;
        auto& tm = pi["tintmask"].arr;
        if (tm.size() == 2) { p.tintMasked = (float)tm[0].num(); p.tintSharpen = (float)tm[1].num(); }
        auto& mo = pi["material"].arr;

        if (mo.size() == 16) for (int l = 0; l < 16; l++) p.one[l] = (float)mo[l].num();

        auto& de = pi["detail"].arr;
        if (de.size() == 48) {
            p.detail = true;
            for (int l = 0; l < 32; l++) p.detailK[l] = (float)de[l].num();
            for (int l = 0; l < 16; l++) p.detailTable[l] = (uint32_t)de[32 + l].i64();
        }
        auto& gl = pi["glow"].arr;
        if (gl.size() == 12) { p.glowMap = strtoull(pi["glowmap"].str().c_str(), nullptr, 16); for (int l = 0; l < 12; l++) p.glow[l] = (float)gl[l].num(); }
        std::string gs = pi["glowscreen"].str();
        if (!gs.empty()) p.glowScreen = strtoull(gs.c_str(), nullptr, 16);
        if (auto& sl = pi["glowslide"].arr; sl.size() == 3) { p.glowOver = strtoull(pi["glowover"].str().c_str(), nullptr, 16); for (int l = 0; l < 3; l++) p.glow[12 + l] = (float)sl[l].num(); p.glow[15] = 1; }
        if (pi["glowtint"].boolean()) p.glow[15] += 2;
        std::string me = pi["metalmap"].str();
        if (!me.empty()) p.metalMap = strtoull(me.c_str(), nullptr, 16);
        std::string m1 = pi["metalmap1"].str();
        if (!m1.empty()) p.metalMap1 = strtoull(m1.c_str(), nullptr, 16);
        std::string mh = pi["masktex"].str();
        if (!mh.empty()) p.maskTex = strtoull(mh.c_str(), nullptr, 16);
        if (auto& sc = pi["scum"].arr; sc.size() == 6) for (int l = 0; l < 6; l++) p.scum[l] = strtoull(sc[l].str().c_str(), nullptr, 16);
        for (auto [name, to] : {std::pair<const char*, uint64_t*>{"riverflow", &p.river[0]}, {"riversurface", &p.river[1]}}) if (const std::string h = pi[name].str(); !h.empty()) *to = strtoull(h.c_str(), nullptr, 16);
        std::string gh = pi["sdf"].str();
        if (!gh.empty()) p.sdf = strtoull(gh.c_str(), nullptr, 16);
        std::string nh = pi["noise"].str();
        if (!nh.empty()) p.noise = strtoull(nh.c_str(), nullptr, 16);
        size_t start = off;
        auto& ls = pi["layers"].arr;
        auto& ma = pi["mats"].arr;
        for (size_t l = 0; l < ma.size() && l < 4; l++) p.mats[l] = strtoull(ma[l].str().c_str(), nullptr, 16);
        auto& tc = pi["terrain"].arr;
        if (tc.size() == std::size(p.terrain)) for (size_t l = 0; l < tc.size(); l++) p.terrain[l] = (float)tc[l].num();
        auto& tw = pi["twolayer"].arr;
        if (tw.size() == 32 || tw.size() == 64) { p.twoLayer = true; for (size_t l = 0; l < tw.size(); l++) p.terrain[l] = (float)tw[l].num(); }
        auto& mm = pi["matmaps"].arr;
        for (size_t l = 0; l < mm.size() && l < 2; l++) p.matMaps[l] = strtoull(mm[l].str().c_str(), nullptr, 16);
        std::string th = pi["tinttex"].str();
        if (!th.empty()) p.tintTex = strtoull(th.c_str(), nullptr, 16);
        std::string thin = pi["thinmap"].str();
        if (!thin.empty()) p.thinMap = strtoull(thin.c_str(), nullptr, 16);
        if (auto& fm = pi["farmaps"].arr; !fm.empty()) for (size_t l = 0; l < fm.size() && l < 3; l++) p.farMaps[l] = strtoull(fm[l].str().c_str(), nullptr, 16);
        if (pi["maskblue"].boolean()) p.one[27] = 3;
        if (auto& dp = pi["deep"].arr; dp.size() == 4) for (size_t l = 0; l < 4; l++) p.one[16 + l] = (float)dp[l].num();
        if (auto& di = pi["dirt"].arr; di.size() == 4) for (size_t l = 0; l < 4; l++) p.one[20 + l] = (float)di[l].num();
        if (auto& sh = pi["shine"].arr; sh.size() == 3) { for (size_t l = 0; l < 2; l++) p.one[24 + l] = (float)sh[l].num(); p.mirrored = (float)sh[2].num(); }
        if (auto& ba = pi["back"].arr; ba.size() == 4) for (size_t l = 0; l < 4; l++) p.one[28 + l] = (float)ba[l].num();
        p.one[26] = (float)pi["hard"].num();
        if (const float st = (float)pi["stays"].num(); st > 0) p.one[23] = st;      // (the same place as the 0 of "dirt")
        static const bool allLight = [] { const char* v = getenv("TTPF_DECAL_LIGHT"); return v && *v == '2'; }(); if (allLight && pi["fade"].num() > 0) p.one[23] = 1;      // testing aid
        if (std::string ht = pi["heights"].str(); !ht.empty()) p.heights = strtoull(ht.c_str(), nullptr, 16);
        std::string bh = pi["tintbump"].str();
        if (!bh.empty()) p.tintBump = strtoull(bh.c_str(), nullptr, 16);
        for (size_t l = 0; l < ls.size() && l < 4; l++) p.layers[l] = strtoull(ls[l].str().c_str(), nullptr, 16);
        take(p.pos, nv * 3); take(p.nrm, nv * 3);
        if (p.hasUV) take(p.uv, nv * 2);
        if (pi["uv1"].boolean()) take(p.uv1, nv * 2);
        if (pi["uv2"].boolean()) take(p.uv2, nv * 2);
        p.paint = pi["paint"].boolean();
        p.fade = pi["fade"].boolean();
        p.valpha = pi["valpha"].boolean();
        p.adecal = pi["adecal"].boolean(); p.noShadow = pi["noshadow"].boolean();
        p.bucket = (int)pi["bucket"].num(-1);
        p.water = pi["water"].boolean();
        p.cable = pi["cable"].boolean();
        p.imposter = pi["imposter"].boolean();
        p.plain = pi["plain"].boolean(); p.plate = pi["plate"].boolean(); p.faint = pi["faint"].boolean(); p.advert = pi["advert"].boolean(); { auto& q = pi["dirt"].arr; for (size_t l = 0; l < q.size() && l < 2; l++) p.dirt[l] = strtoull(q[l].str().c_str(), nullptr, 16); }
        for (auto& x : pi["vehicle"].arr) p.vehicle.push_back((float)x.num());
        auto& vm = pi["vehiclemaps"].arr;
        for (size_t l = 0; l < vm.size() && l < 4; l++) p.vehicleMaps[l] = strtoull(vm[l].str().c_str(), nullptr, 16);
        auto& fw = pi["flow"].arr;
        if (fw.size() == 64) { for (int l = 0; l < 64; l++) p.terrain[l] = (float)fw[l].num(); p.flow = (int)p.terrain[63]; }
        auto& nm = pi["normals"].arr;
        for (size_t l = 0; l < nm.size() && l < 4; l++) p.normals[l] = strtoull(nm[l].str().c_str(), nullptr, 16);
        if (pi["weights"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short weight data");
            p.weights.assign(b + off, b + off + nv * 4); off += nv * 4;
        }
        if (pi["tangent"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short tangent data");
            p.tangents.assign((const int8_t*)b + off, (const int8_t*)b + off + nv * 4); off += nv * 4;
        }
        if (pi["first"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short tangent data");
            p.first.assign((const int8_t*)b + off, (const int8_t*)b + off + nv * 4); off += nv * 4;
        }
        if (pi["tint"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short tint data");
            p.tint.assign(b + off, b + off + nv * 4); off += nv * 4;
        }
        if (pi["tintoff"].boolean()) {
            size_t padded = (nv + 3) & ~(size_t)3;
            if (off + padded > n) throw std::runtime_error("short tint data");
            p.tintOff.assign(b + off, b + off + nv); off += padded;
        }
        if (auto& rm = pi["room"].arr; rm.size() == 24) {
            if (off + nv * 16 > n) throw std::runtime_error("short room data");
            for (int l = 0; l < 24; l++) p.roomK[l] = (float)rm[l].num();
            auto& rt = pi["roomtex"].arr; for (size_t l = 0; l < rt.size() && l < 3; l++) p.roomMaps[l] = strtoull(rt[l].str().c_str(), nullptr, 16);
            p.room.assign(b + off, b + off + nv * 16); off += nv * 16;
        }
        if (auto& sw = pi["sway"].arr; sw.size() == 12) {
            if (off + nv * 4 > n) throw std::runtime_error("short wind data");
            for (int l = 0; l < 12; l++) p.swayK.push_back((float)sw[l].num());
            p.sway.assign(b + off, b + off + nv * 4); off += nv * 4;
        }
        if (pi["hangs"].boolean()) {
            if (off + nv * 16 > n) throw std::runtime_error("short cloth data");
            if (r.cloth) { std::vector<uint32_t> raw(nv * 4); memcpy(raw.data(), b + off, nv * 16); p.tied.resize(nv * 3); if (cloth::Tie(*r.cloth, p.pos.data(), nv, raw.data(), p.tied.data())) p.cloth = r.cloth; else p.tied.clear(); }
            off += nv * 16;
        }
        if (pi["panels"].boolean()) {
            take(p.sheets, nv * 6); const size_t padded = (nv + 3) & ~(size_t)3; if (off + padded > n) throw std::runtime_error("short panel data"); p.panel.assign(b + off, b + off + nv); off += padded; for (size_t v = 0; v < nv; v++) p.uv1.insert(p.uv1.end(), {p.sheets[v * 6], p.sheets[v * 6 + 1]}), p.uv2.insert(p.uv2.end(), {p.sheets[v * 6 + 2], p.sheets[v * 6 + 3]});      // dirt lies by the second, what rain drew by the third
        }
        if (off + nt * 12 > n) throw std::runtime_error("short index data");
        p.idx.resize(nt * 3); memcpy(p.idx.data(), b + off, nt * 12); off += nt * 12;
        // native_mesh.cpp says how many bytes it wrote: a mismatch means it sends fields this build does
        // not know (scripts newer than the exe), and reading on would turn the mesh into garbage
        if (pi["bytes"].i64() && (size_t)pi["bytes"].i64() != off - start)
            throw std::runtime_error("mesh layout mismatch: rebuild the viewer");
        if (auto& w = pi["wall"].arr; w.size() == 3 && p.tint.size() >= nv * 4) {      // tread and wall: a part each
            WorldPart side = p; side.tyre = 2; p.tyre = 1; side.idx.clear(); std::vector<uint32_t> tread; for (size_t k = 0; k + 2 < p.idx.size(); k += 3) { auto& to = p.tint[p.idx[k] * 4] ? side.idx : tread; to.insert(to.end(), &p.idx[k], &p.idx[k] + 3); } p.idx = std::move(tread);
            uint64_t h[3]; for (int k = 0; k < 3; k++) h[k] = strtoull(w[k].str().c_str(), nullptr, 16); side.vehicleMaps[0] = h[0]; side.vehicleMaps[1] = h[1]; side.normals[0] = h[2];
            for (WorldPart* q : {&p, &side}) for (size_t v = 0; v < nv; v++) q->tint[v * 4] = 0; if (!side.idx.empty()) parts.push_back(std::move(side)); if (p.idx.empty()) continue;
        }
        parts.push_back(std::move(p));
    }
    if (const size_t k = (size_t)r.head["bones"].i64(); k && !parts.empty()) take(parts[0].bones, k);
    return parts;
}

void NativePool::Loop(int k) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Job j; std::vector<std::vector<WorldPart>> old;
        {
            std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return quit || (k < limit && !jobs.empty()); });
            if (quit) return;
            old.swap(trash); j = std::move(jobs.front()); jobs.pop_front(); busy++;
        }
        old.clear(); Done d; d.gen = j.gen; d.model = j.model;
        try { Reply r = meshes->Mesh({j.path, j.drawable, -1, j.sign}); d.parts = ParseParts(r);
            static const char* skip = getenv("TTPF_SKIP"); if (skip && j.path.size() >= strlen(skip) && !j.path.compare(j.path.size() - strlen(skip), std::string::npos, skip)) d.parts.clear();      // testing aid: a model left out
            auto& u = r.head["until"].arr; for (size_t k = 0; k < 4 && k < u.size(); k++) d.until[k] = (float)u[k].num(); d.made = PackMesh(g_dev, d.parts, d.until, rays); d.lod = r.head["lod"].i32(); d.ok = true; } catch (std::exception& e) { d.parts.clear(); static const char* tell = getenv("TTPF_FAILED"); if (tell) { std::lock_guard<std::mutex> l(m); std::ofstream(tell, std::ios::app) << j.path << "\t" << j.drawable << "\t" << e.what() << "\n"; } }        // (testing aid)
        std::lock_guard<std::mutex> l(m); busy--; done.push_back(std::move(d));
    }
}

// models the program's own threads have read, some `ms` of them
double TakeNative(double ms) {
    if (!S.native) return 0;
    const auto t0 = std::chrono::steady_clock::now(); double took = 0; NativePool::Done d;
    while (took < ms && S.native->Next(d)) {
        if (d.gen != S.worldGen) continue;
        if (d.ok) { S.worldInflight--; S.nativeDone++; S.world.OnMesh(d.model, std::move(d.parts), d.lod, d.until, std::move(d.made)); S.native->Trash(std::move(d.parts)); } else { S.worldInflight--; S.nativeFailed++; S.world.OnFailed(d.model); }
        took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return took;
}

void PumpWorld() {
    if (!S.native) return;
    S.native->Threads(LoadThreads()); S.native->rays = rt::Available() && S.world.rtShadows;
    for (int room = S.native->Room(); room > 0; room--) {
        const int m = S.world.NextRequest(); if (m < 0) break;
        auto& wm = S.world.models()[m]; S.worldInflight++;
        S.native->Add({S.worldGen, m, wm.drawable, wm.path, wm.sign});
    }
}
} // namespace app
