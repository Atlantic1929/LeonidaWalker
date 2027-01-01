// Models on the graphics card: asked for, packed, put in, thrown out
#include "shot.h"
#include "rt_shadow.h"

int WorldView::NextRequest() {
    while (!want_.empty()) {
        int m = want_.front(); want_.erase(want_.begin());
        float pr = wantPrio_.empty() ? -1 : wantPrio_.front();
        if (!wantPrio_.empty()) wantPrio_.erase(wantPrio_.begin());
        if (m >= 0 && m < (int)models_.size() && models_[m].state == WorldModel::None) {
            models_[m].state = WorldModel::Requested;
            static FILE* log = [] { const char* v = getenv("TTPF_LOAD_LOG"); return v ? fopen(v, "w") : nullptr; }();
            if (log) { fprintf(log, "%llu %.1f\n", (unsigned long long)frame_, pr); fflush(log); }   // testing aid: request order
            return m;
        }
    }
    return -1;
}

void WorldView::Unrequest(int model) {
    if (model >= 0 && model < (int)models_.size() && models_[model].state == WorldModel::Requested) models_[model].state = WorldModel::None;
}

void WorldView::OnFailed(int model) {
    if (model >= 0 && model < (int)models_.size()) models_[model].state = WorldModel::Failed;
}

// Ground and layered walls: the tangent of their second texture coordinates is what the shader gets, but many layers lie by the first. Which
// way those grow, against the tangent t and t x n: cosine, sine, and whether they are mirrored (3 bytes a vertex; the last one 0: not known)
static std::vector<uint8_t> FirstFrames(const WorldPart& p) {
    const size_t n = p.pos.size() / 3; if (p.first.size() < n * 4 || p.nrm.size() < n * 3) return {};
    std::vector<uint8_t> out(n * 3);
    for (size_t i = 0; i < n; i++) {
        const float* N = &p.nrm[i * 3]; float t[3], u[3]; for (int c = 0; c < 3; c++) { t[c] = p.tangents[i * 4 + c] / 127.0f; u[c] = p.first[i * 4 + c] / 127.0f; }
        const float d = t[0] * N[0] + t[1] * N[1] + t[2] * N[2]; for (int c = 0; c < 3; c++) t[c] -= N[c] * d;
        const float s[3] = {t[1] * N[2] - t[2] * N[1], t[2] * N[0] - t[0] * N[2], t[0] * N[1] - t[1] * N[0]};
        const float x = u[0] * t[0] + u[1] * t[1] + u[2] * t[2], y = u[0] * s[0] + u[1] * s[1] + u[2] * s[2], l = sqrtf(x * x + y * y); if (!(l > 1e-6f)) continue;
        out[i * 3] = (uint8_t)lroundf((x / l * 0.5f + 0.5f) * 255); out[i * 3 + 1] = (uint8_t)lroundf((y / l * 0.5f + 0.5f) * 255); out[i * 3 + 2] = p.first[i * 4 + 3] < 0 ? 128 : 255;
    }
    return out;
}

// A model's vertices, indices and their buffers: apart from OnMesh, as the threads that read the models do this too
PackedMesh::~PackedMesh() { REL(ID3D11ShaderResourceView, gbones); REL(ID3D11Buffer, gvb); REL(ID3D11Buffer, gib); REL(ID3D11Buffer, groom); }
std::unique_ptr<PackedMesh> PackMesh(ID3D11Device* dev, std::vector<WorldPart>& parts, const float* until, bool rays) {
    auto made = std::make_unique<PackedMesh>(); PackedMesh& q = *made;
    std::vector<float> bones; for (auto& p : parts) if (!p.bones.empty()) bones.swap(p.bones);
    std::vector<uint32_t> tied; for (auto& p : parts) if (p.cloth) q.cloth = p.cloth; if (q.cloth) bones.clear();
    // levels without a part, and what follows them, are left out: the one before goes on
    q.levels = 1; if (until) { bool there[4] = {}; for (auto& p : parts) if (p.level >= 0 && p.level < 4 && !p.idx.empty()) there[p.level] = true; while (q.levels < 4 && there[0] && there[q.levels] && until[q.levels - 1] > 0) q.levels++; }
    if (until) { int least = 99; for (auto& p : parts) least = std::min(least, p.level); if (least > 0) for (auto& p : parts) p.level = p.level == least ? 0 : 99; }
    parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const WorldPart& p) { return until && p.level >= q.levels; }), parts.end());
    size_t allV = 0, allI = 0, rtV = 0, rtI = 0;            // rt: of the first level, what casts shadows
    for (auto& p : parts) { allV += p.pos.size() / 3; allI += p.idx.size(); }
    q.vb.reserve(allV * kVF); q.ib.reserve(allI); std::vector<uint8_t> rooms;
    for (auto& p : parts) {
        size_t n = p.pos.size() / 3;
        if (!n || p.idx.empty()) continue;
        uint32_t base = (uint32_t)(q.vb.size() / kVF);
        bool has1 = p.hasUV && p.uv1.size() >= n * 2;
        bool tan = p.hasUV && p.normals[0] && p.tangents.size() >= n * 4;
        int mode = !p.hasUV || !p.layers[0] ? 0 : p.paint ? 2 : p.weights.size() >= n * 4 ? 1 : 0;
        bool blend = p.weights.size() >= n * 4;   // terrain: layer weights; paint: grime + palette colour; else palette colour
        const size_t start = q.vb.size(); q.vb.resize(start + n * kVF);
        if (p.room.size() == n * 16) { rooms.resize(allV * 16); memcpy(&rooms[start / kVF * 16], p.room.data(), n * 16); }
        const bool has2 = p.uv2.size() >= n * 2, tinted = p.tint.size() >= n * 4;
        const std::vector<uint8_t> frames = tan && has1 && !p.water && !p.flow && !p.imposter && p.vehicle.empty() ? FirstFrames(p) : std::vector<uint8_t>();
        float* o = q.vb.data() + start;
        const bool second = p.twoLayer && has1 && p.terrain[0] >= 1.5f;      // (what is cut out of two layers: the first one's place)
        if (rays && (!until || !p.level)) { q.rtUv.resize((start / kVF + n) * 2); for (size_t v = 0; v < n && p.hasUV; v++) { q.rtUv[(start / kVF + v) * 2] = (second ? p.uv1 : p.uv)[v * 2]; q.rtUv[(start / kVF + v) * 2 + 1] = (second ? p.uv1 : p.uv)[v * 2 + 1]; } }
        for (size_t v = 0; v < n; v++, o += kVF) {
            for (int a = 0; a < 3; a++) { float x = p.pos[v * 3 + a]; o[a] = std::isfinite(x) ? x : 0; }
            for (int a = 0; a < 3; a++) o[3 + a] = v * 3 + a < p.nrm.size() ? p.nrm[v * 3 + a] : 0;
            o[6] = p.hasUV ? p.uv[v * 2] : 0; o[7] = p.hasUV ? p.uv[v * 2 + 1] : 0;
            uint32_t w = 0, tg = 0, tc = 0xFFFFFFFFu;           // (bit patterns: copied, never kept as floats)
            if (blend) memcpy(&w, &p.weights[v * 4], 4);
            else if (mode == 0) w = 0xFFFFFF00u;                // no palette: white (untinted)
            memcpy(o + 8, &w, 4);
            if (tan) memcpy(&tg, &p.tangents[v * 4], 4);
            memcpy(o + 9, &tg, 4);
            o[10] = has1 ? p.uv1[v * 2] : o[6]; o[11] = has1 ? p.uv1[v * 2 + 1] : o[7];
            if (tinted) memcpy(&tc, &p.tint[v * 4], 4);
            memcpy(o + 12, &tc, 4);
            o[13] = has2 ? p.uv2[v * 2] : 0; o[14] = has2 ? p.uv2[v * 2 + 1] : 0;
            uint8_t last[4] = {v < p.tintOff.size() ? p.tintOff[v] : (uint8_t)0}; if (!frames.empty()) memcpy(last + 1, &frames[v * 3], 3); else if (!bones.empty() && p.sway.size() >= n * 4) memcpy(last + 1, &p.sway[v * 4], 3);
            memcpy(o + 15, last, 4);
        }
        for (size_t v = 0; v < n; v++) {
            float x = p.pos[v * 3], y = p.pos[v * 3 + 1], z = p.pos[v * 3 + 2];
            if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) q.radius = std::max(q.radius, sqrtf(x * x + y * y + z * z));
        }
        if (q.cloth) { tied.resize((base + n) * 3); if (p.tied.size() >= n * 3) memcpy(&tied[base * 3], p.tied.data(), n * 12); }
        q.first.push_back((uint32_t)q.ib.size());
        for (uint32_t i : p.idx) q.ib.push_back(i + base);
        if (!until || !p.level) { rtV = q.vb.size() / kVF; rtI = q.ib.size(); }
    }
    if (q.vb.empty() || q.ib.empty()) return made;
    D3D11_BUFFER_DESC bd = {}; bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.ByteWidth = (UINT)(q.vb.size() * 4);
    D3D11_SUBRESOURCE_DATA sd = {q.vb.data()}; dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.gvb);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER; bd.ByteWidth = (UINT)(q.ib.size() * 4); sd.pSysMem = q.ib.data(); dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.gib);
    if (!rooms.empty()) { bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.ByteWidth = (UINT)rooms.size(); sd.pSysMem = rooms.data(); dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.groom); }
    if (!bones.empty()) {
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.ByteWidth = (UINT)(bones.size() * 4); bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = Wind::kBone * 4; sd.pSysMem = bones.data(); ID3D11Buffer* b = nullptr;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &sd, &b))) { dev->CreateShaderResourceView(b, nullptr, (ID3D11ShaderResourceView**)&q.gbones); b->Release(); }
    }
    if (!tied.empty()) {
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.ByteWidth = (UINT)(tied.size() * 4); bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = 12; sd.pSysMem = tied.data(); ID3D11Buffer* b = nullptr;
        if (SUCCEEDED(dev->CreateBuffer(&bd, &sd, &b))) { dev->CreateShaderResourceView(b, nullptr, (ID3D11ShaderResourceView**)&q.gbones); b->Release(); }
    }
    q.bytes = (bones.size() + tied.size()) * 4 + q.vb.size() * 4 + q.ib.size() * 4 + rooms.size();
    if (rays) { q.ib.resize(rtI); q.ib.shrink_to_fit(); q.rtPos.resize(rtV * 3); q.rtUv.resize(rtV * 2); for (size_t v = 0; v < rtV; v++) memcpy(&q.rtPos[v * 3], &q.vb[v * kVF], 12); } else std::vector<uint32_t>().swap(q.ib);
    std::vector<float>().swap(q.vb);
    return made;
}

void WorldView::OnMesh(int model, std::vector<WorldPart>&& parts, int lod, const float* until, std::unique_ptr<PackedMesh> made) {
    if (model < 0 || model >= (int)models_.size()) return;
    WorldModel& m = models_[model];
    if (!made) made = PackMesh(dev_, parts, orbit ? nullptr : until, rt::Available() && rtShadows && !m.rt);
    m.subs.clear();
m.levels = made->levels; if (until) memcpy(m.until, until, 16);
    size_t part = 0;
    for (auto& p : parts) {
        size_t n = p.pos.size() / 3;
        if (!n || p.idx.empty()) continue;
        bool has1 = p.hasUV && p.uv1.size() >= n * 2;
        bool tan = p.hasUV && p.normals[0] && p.tangents.size() >= n * 4;
        int mode = !p.hasUV || !p.layers[0] ? 0 : p.paint ? 2 : p.weights.size() >= n * 4 ? 1 : 0;
        bool blend = p.weights.size() >= n * 4;   // terrain: layer weights; paint: grime + palette colour; else palette colour
        WorldSubmesh s{made->first[part++], (uint32_t)p.idx.size(), p.hasUV ? p.diffuse : 0, {}, mode};
        if (mode) memcpy(s.layers, p.layers, sizeof s.layers);
        const bool farGround = p.farMaps[0] && p.hasUV;
        if (tan || farGround) memcpy(s.normals, p.normals, sizeof s.normals);
        if ((tan || farGround) && !p.imposter && !p.water && !p.flow) for (uint64_t v : s.normals) if (v) atlas::AsNormal(v);
        s.valpha = p.valpha && blend;
        s.fade = p.fade && s.valpha;
        s.adecal = p.adecal && mode == 2; s.bucket = p.bucket;
        s.imposter = p.imposter; m.imposter |= p.imposter; s.noShadow = p.noShadow;
        if (s.imposter) { memcpy(s.mats, p.mats, sizeof s.mats); memcpy(s.normals, p.normals, sizeof s.normals); for (uint64_t v : {s.diffuse, s.normals[0], s.mats[0]}) atlas::KeepMips(v); }
        s.cable = p.cable; s.water = p.water; s.flow = p.flow; s.plain = p.plain && blend && p.hasUV;
        if (s.water && !s.flow && p.hasUV) { s.maskTex = p.maskTex; memcpy(s.river, p.river, sizeof s.river); }
        if (s.flow == 5) { s.overlay = p.overlay; s.maskTex = p.maskTex; s.metalMap = p.metalMap; for (size_t v = 0; v < n; v++) for (int k = 0; k < 3; k++) s.mid[k] += p.pos[v * 3 + k] / n; }
        if (s.flow == 4) memcpy(s.scum, p.scum, sizeof s.scum);           // plants on it; where it flows
        if ((s.plain && p.tint.size() >= n * 4 || s.flow == 5) && !p.vehicle.empty() && p.vehicle.size() % 40 == 0) {
            void*& buf = vehicleCbs_[p.vehicle];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = (UINT)(p.vehicle.size() * 4); td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {p.vehicle.data()};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.vehicleCb = buf; memcpy(s.vehicleMaps, p.vehicleMaps, sizeof s.vehicleMaps);
        }
        memcpy(s.one, p.one, sizeof s.one); s.mirrored = p.mirrored; if (s.bucket == 0 && !s.fade && s.one[13] == 0) s.one[13] = -1;
        if (s.bucket == 3 && !s.fade && s.one[13] == 0) s.one[13] = 0.5f;      // whatever is cut out is dithered; (0.5: still keeps the rain off)
        if (p.glowMap && p.hasUV) {
            if (p.glow[8] < 3 && atlas::Has(p.glowMap) && !atlas::Srgb(p.glowMap)) p.glow[8] += 4;
            void*& buf = vehicleCbs_[std::vector<float>(p.glow, p.glow + 16)];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.glow; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {p.glow};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.glowCb = buf; s.glowMap = p.glowMap; s.glowScreen = p.glowScreen; s.glowOver = p.glowOver;
        }
        if (mode == 0 && p.hasUV && !s.water && !s.vehicleCb && (!s.fade || p.one[24] > 0)) s.metalMap = p.metalMap;
        if (mode == 0 && blend && has1) { s.overlay = p.overlay; s.overlayMode = p.overlayMode; }
        if (mode == 0 && blend) { s.tintMasked = p.tintMasked; s.tintSharpen = p.tintSharpen; s.maskTex = p.maskTex; }
        if (p.detail && p.hasUV) {
            TerrainKey key = {}; memcpy(key.v, p.detailK, sizeof p.detailK); memcpy(key.v + 32, p.detailTable, sizeof p.detailTable);
            void*& buf = detailCbs_[key];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.detailK + sizeof p.detailTable; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {key.v};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.detailCb = buf;
            if (mode == 0) s.maskTex = p.maskTex;
        }
        if (mode == 0 && p.hasUV) { s.sdf = p.sdf; s.thinMap = p.thinMap; s.heights = p.heights; memcpy(s.farMaps, p.farMaps, sizeof s.farMaps); }
        s.twoLayer = mode == 2 && p.twoLayer && blend;
        if (s.twoLayer && ((!s.fade && !s.adecal) || p.one[24] > 0) && p.metalMap1) { s.metalMap = p.metalMap; s.metalMap1 = p.metalMap1; }
        memcpy(s.sticker, p.sticker, sizeof s.sticker); memcpy(s.dirt, p.dirt, sizeof s.dirt); s.liveried = p.liveried; s.faint = p.faint; memcpy(s.livery, p.livery, sizeof s.livery);
        if (mode == 1 || s.twoLayer || s.flow || s.sticker[0] || s.liveried) {
            s.noise = p.noise;
            s.tintTex = p.tintTex;
            s.tintBump = mode == 1 ? p.tintBump : 0; if (s.tintBump) atlas::AsNormal(s.tintBump);
            memcpy(s.mats, p.mats, sizeof s.mats); memcpy(s.matMaps, p.matMaps, sizeof s.matMaps);
            TerrainKey key; memcpy(key.v, p.terrain, sizeof key.v);
            void*& buf = terrainCbs_[key];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof key.v; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {key.v};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.terrainCb = buf; s.raised = mode == 1 && !p.fade && p.terrain[92] > 0 && p.mats[0] && p.mats[1] && p.mats[2] && p.mats[3] ? p.terrain[94] : 0;
        }
        if (p.room.size() == n * 16 && p.roomMaps[0]) {
            void*& buf = vehicleCbs_[std::vector<float>(p.roomK, p.roomK + 24)];
            if (!buf) { D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.roomK; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER; D3D11_SUBRESOURCE_DATA ts = {p.roomK}; dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf); }
            s.roomCb = buf; memcpy(s.roomMaps, p.roomMaps, sizeof s.roomMaps);
        }
        s.tied = made->cloth && made->gbones && p.tied.size() >= n * 3;
        if (made->gbones && !made->cloth && p.swayK.size() == 12 && p.sway.size() >= n * 4) {
            void*& buf = vehicleCbs_[p.swayK];
            if (!buf) { D3D11_BUFFER_DESC td = {}; td.ByteWidth = 48; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER; D3D11_SUBRESOURCE_DATA ts = {p.swayK.data()}; dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf); }
            s.swayCb = buf;
        }
        s.level = until ? p.level : 0;
        m.subs.push_back(s);
    }
    m.radius = std::max(m.radius, made->radius);
    if (m.subs.empty()) { m.state = WorldModel::Failed; m.empty = true; return; }
    if (!made->gvb || !made->gib) { m.subs.clear(); m.state = WorldModel::Failed; return; }
    m.vb = std::exchange(made->gvb, nullptr); m.ib = std::exchange(made->gib, nullptr); m.roomVb = std::exchange(made->groom, nullptr); m.bones = std::exchange(made->gbones, nullptr); m.cloth = m.bones ? made->cloth : nullptr;
    m.bytes = made->bytes; gpuBytes += m.bytes;
    g_made.models++; g_made.modelBytes += m.bytes;
    m.state = WorldModel::Loaded; m.lod = lod; m.lastUse = frame_;
    m.texReady = false; m.loadTime = ImGui::GetTime();
    if (rt::Available() && rtShadows && !m.rt && !made->rtPos.empty()) {          // kept only while ray traced shadows are on
        m.rtPos = std::move(made->rtPos); m.rtUv = std::move(made->rtUv); m.rtIdx = std::move(made->ib);
        m.rtPending = true; m.loadFrame = frame_;
        rtPending_.push_back(model);
    }
    evictDue_ = true;
}

void WorldView::Evict() {
    g_card.models = gpuBytes;
    // ray tracing structures count against the model budget too (with 768 MB more for them)
    size_t budget = kModelBudget + std::min(rt::Bytes(), (size_t)768 << 20);
    auto drop = [&](WorldModel& m) {
        REL(ID3D11Buffer, m.vb); REL(ID3D11Buffer, m.ib); REL(ID3D11Buffer, m.roomVb); REL(ID3D11ShaderResourceView, m.bones);
        if (m.rt && m.castUse + 120 < frame_) { rt::RemoveModel(m.rt); m.rt = 0; }
        m.rtPending = false; m.rtPos.clear(); m.rtPos.shrink_to_fit(); std::vector<float>().swap(m.rtUv); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
        m.cloth = nullptr; gpuBytes -= m.bytes; m.bytes = 0; g_made.freed++; m.subs.clear(); m.state = WorldModel::None;
    };
    // batch LODs only stand in at a distance: once the camera is close enough for the real props they go at once
    if ((frame_ & 31) == 0)
        for (auto& m : models_) if (m.batch && m.state == WorldModel::Loaded && m.LastNeed() + 300 < frame_) drop(m);
    // the card is short of room for the textures in view: what has not been drawn for two seconds goes, longest first
    for (auto& m : models_) if (m.rt && m.state != WorldModel::Loaded && m.castUse + 120 < frame_) { rt::RemoveModel(m.rt); m.rt = 0; }
    size_t goal = budget * 3 / 4;
    const size_t held = gpuBytes + rt::Bytes(), lack = atlas::Short();
    if (held <= budget) {
        if (!lack) return;
        goal = held - std::min(held, lack + ((size_t)64 << 20));
    } else if (lack) goal = std::min(goal, held - std::min(held, lack + ((size_t)64 << 20)));
    const int rest = lack > ((size_t)512 << 20) ? 30 : 120;       // far past what the card holds every frame waits for memory to be moved: worse than loading again
    std::vector<int> order;
    for (int i = 0; i < (int)models_.size(); i++) if (models_[i].state == WorldModel::Loaded && models_[i].LastNeed() + rest < frame_) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return models_[a].LastNeed() < models_[b].LastNeed(); });
    for (int i : order) {
        if (gpuBytes + rt::Bytes() <= goal) break;
        drop(models_[i]);
    }
}
