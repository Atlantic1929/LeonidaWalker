// Grass batches: the mapped file, and what of it is near
#include "shot.h"

void WorldView::CloseGrass() {
    if (grassView_) UnmapViewOfFile(grassView_);
    if (grassMap_) CloseHandle((HANDLE)grassMap_);
    if (grassFile_) CloseHandle((HANDLE)grassFile_);
    grassView_ = grassMap_ = grassFile_ = nullptr; grassRec_ = nullptr;
    decltype(grass_)().swap(grass_); decltype(grassCache_)().swap(grassCache_); grassCached_ = 0;
}

// <index>.grass: head (magic 'GRS1', version, batches, 0, records u64, table offset u64, pad to 64), the 16-byte
// records, then the batch table (GrassBatch, 64 bytes each). The file stays mapped: records are read when a batch
// first comes near the camera.
bool WorldView::SetGrassFile(const std::wstring& path) {
    CloseGrass();
    HANDLE fh = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return false;
    grassFile_ = fh;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(fh, &sz) || sz.QuadPart < 64) { CloseGrass(); return false; }
    grassMap_ = CreateFileMappingW(fh, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (grassMap_) grassView_ = MapViewOfFile((HANDLE)grassMap_, FILE_MAP_READ, 0, 0, 0);
    if (!grassView_) { CloseGrass(); return false; }
    const uint8_t* b = (const uint8_t*)grassView_;
    uint32_t h[4]; uint64_t recs, at;
    memcpy(h, b, 16); memcpy(&recs, b + 16, 8); memcpy(&at, b + 24, 8);
    static_assert(sizeof(GrassBatch) == 64, "grass batch record");
    if (h[0] != 0x31535247u || h[1] != 1 || at + (uint64_t)h[2] * 64 > (uint64_t)sz.QuadPart || 64 + recs * 16 > at) { CloseGrass(); return false; }
    grass_.resize(h[2]);
    memcpy(grass_.data(), b + at, (size_t)h[2] * 64);
    grassRec_ = b + 64;
    for (auto& g : grass_)
        if (g.first + g.count > recs || g.model >= (int)models_.size()) g.model = -1;
        else if (g.model >= 0) models_[g.model].foliage = true;
    grassCache_.resize(grass_.size());
    return true;
}

void WorldView::KeepGrass(const std::vector<float>& boxes) {
    if (!boxes.empty()) for (auto& g : grass_) { bool in = false; const float x = (g.lo[0] + g.hi[0]) / 2, y = (g.lo[1] + g.hi[1]) / 2; for (size_t i = 0; i < boxes.size(); i += 4) in |= x >= boxes[i] && y >= boxes[i + 1] && x < boxes[i + 2] && y < boxes[i + 3]; if (!in) g.model = -1; }
}

// a batch's records (16 bytes each) made into matrices
void WorldView::DecodeGrass(size_t b) {
    const GrassBatch& g = grass_[b]; GrassCache& gc = grassCache_[b];
    gc.m.resize((size_t)g.count * 13);
    const uint8_t* r = grassRec_ + g.first * 16;
    for (uint32_t j = 0; j < g.count; j++, r += 16) {
        uint16_t u[3]; memcpy(u, r, 6);
        float* o = &gc.m[(size_t)j * 13];
        float p[3];
        for (int a = 0; a < 3; a++) p[a] = g.lo[a] + (g.hi[a] - g.lo[a]) * (u[a] / 65535.0f);
        float nx = r[6] / 127.5f - 1, ny = r[7] / 127.5f - 1, nz = sqrtf(std::max(0.0f, 1 - nx * nx - ny * ny));
        float t = std::clamp(g.orient, 0.0f, 1.0f);           // orient to the ground normal
        float z[3] = {nx * t, ny * t, nz * t + (1 - t)}; Norm(z);
        uint32_t hsh = (uint32_t)(b * 2654435761u) ^ (j * 2246822519u) ^ (uint32_t)u[0] * 3266489917u;
        hsh ^= hsh >> 15; hsh *= 2246822519u; hsh ^= hsh >> 13;
        float ang = (hsh & 0xFFFF) * (6.2831853f / 65536.0f);   // random turn about the normal
        float x[3] = {cosf(ang), sinf(ang), 0};
        float dd = x[0] * z[0] + x[1] * z[1];
        for (int a = 0; a < 3; a++) x[a] -= z[a] * dd;
        Norm(x);
        float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
        float sc = g.s0 + (g.s1 - g.s0) * (r[11] / 255.0f);
        for (int a = 0; a < 3; a++) { o[a * 4] = x[a] * sc; o[a * 4 + 1] = y[a] * sc; o[a * 4 + 2] = z[a] * sc; o[a * 4 + 3] = p[a]; }
        uint32_t tint = r[8] | (uint32_t)r[9] << 8 | (uint32_t)r[10] << 16 | 180u << 24;
        memcpy(&o[12], &tint, 4);
    }
}

// grass batches: every record of a batch near enough is placed (decoded once into matrices, kept while used);
// each fades out by dithering between the batch's fade start and end distances (x grassScale)
void WorldView::ChooseGrass(Shot& shot) {
    struct Field { int b; float d2; }; std::vector<Field> fields;
    grassDrawn = 0;
    if (grass && instances && !wire && !grass_.empty()) {
        const float gs = std::max(0.05f, grassScale);
        // (the whole map's batches are looked through: in pieces, on the threads)
        const size_t per = 8192, pieces = (grass_.size() + per - 1) / per;
        static std::vector<std::vector<Field>> close; if (close.size() < pieces) close.resize(pieces);
        FramePool::Get().Run(pieces, [&](size_t job) {
        close[job].clear();
        for (size_t b = job * per; b < std::min(grass_.size(), (job + 1) * per); b++) {
            const GrassBatch& g = grass_[b];
            if (g.model < 0 || (b < grassScript_.size() && Gone(grassScript_[b]))) continue;
            float end = g.fadeEnd * gs;
            float dx = std::max({0.0f, g.lo[0] - cam[0], cam[0] - g.hi[0]}), dy = std::max({0.0f, g.lo[1] - cam[1], cam[1] - g.hi[1]}),
                  dz = std::max({0.0f, g.lo[2] - cam[2], cam[2] - g.hi[2]});
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= end * end) continue;
            bool out = false;
            for (auto& p : shot.planes) {
                float c = 0, r = 0;
                for (int a = 0; a < 3; a++) { c += p[a] * (g.lo[a] + g.hi[a]) * 0.5f; r += fabsf(p[a]) * (g.hi[a] - g.lo[a]) * 0.5f; }
                if (c + p[3] + r + 2.0f < 0) { out = true; break; }
            }
            if (!out) close[job].push_back({(int)b, d2});
        } });
        for (size_t p = 0; p < pieces; p++) for (auto [b, d2] : close[p]) {
            const GrassBatch& g = grass_[b];
            WorldModel& m = models_[g.model];
            if (m.state == WorldModel::None) { m.lastUse = frame_; shot.want.push_back({sqrtf(d2), g.model}); continue; }
            atlas::SetPriority(sqrtf(d2));
            if (m.nearFrame != frame_ || m.nearAt > sqrtf(d2)) { m.nearFrame = frame_; m.nearAt = sqrtf(d2); m.pixels = 1e9f; }
            const bool shown = m.state == WorldModel::Loaded && TexturesReady(shot, m);
            m.lastUse = frame_;
            if (shown) fields.push_back({b, d2});
        }
        static std::vector<std::vector<Inst>> placed; if (placed.size() < fields.size()) placed.resize(fields.size());
        std::atomic<long long> decoded{0};
        FramePool::Get().Run(fields.size(), [&](size_t job) {
            std::vector<Inst>& out = placed[job]; out.clear();
            const size_t b = fields[job].b; const GrassBatch& g = grass_[b]; const WorldModel& m = models_[g.model];
            const float end = g.fadeEnd * gs;
            GrassCache& gc = grassCache_[b];
            gc.lastUse = frame_;
            if (gc.m.empty()) {
                DecodeGrass(b);
                decoded += g.count;
            }
            float start = std::min(g.fadeStart * gs, end - 0.01f), span = end - start;
            float rad = std::max(0.5f, m.radius * std::max(g.s0, g.s1));
            for (uint32_t j = 0; j < g.count; j++) {
                const float* o = &gc.m[(size_t)j * 13];
                float ex = o[3] - cam[0], ey = o[7] - cam[1], ez = o[11] - cam[2];
                float d = sqrtf(ex * ex + ey * ey + ez * ez);
                if (d >= end) continue;
                bool vis = true;
                for (auto& p : shot.planes) if (p[0] * o[3] + p[1] * o[7] + p[2] * o[11] + p[3] < -rad) { vis = false; break; }
                if (!vis) continue;
                Inst q; memcpy(q.r, o, 48); memcpy(&q.tint, &o[12], 4);
                q.fade = d > start ? std::min(1.0f, (d - start) / span) : 0.0f;
                if (q.fade >= 0.999f) continue;
                out.push_back(q);
            }
        });
        grassCached_ += decoded;
        for (size_t f = 0; f < fields.size(); f++) {
            for (size_t j = 0; j < placed[f].size(); j++) shot.inst.push_back({grass_[fields[f].b].model, -1 - (int)(shot.plants.size() + j)});
            shot.plants.insert(shot.plants.end(), placed[f].begin(), placed[f].end());
        }
        grassDrawn = (int)shot.plants.size();
        if (grassCached_ > 6000000) {          // ~310 MB of matrices: drop batches not used for a while
            for (auto& gc : grassCache_)
                if (!gc.m.empty() && gc.lastUse + 120 < frame_) { grassCached_ -= gc.m.size() / 13; std::vector<float>().swap(gc.m); }
        }
    }
}
