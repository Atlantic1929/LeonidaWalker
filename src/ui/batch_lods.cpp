// Where the stand-ins for many small props begin and end
#include "app_state.h"

namespace app {
// ------------------------------------------------------------------ world
// Batch LODs ("x_batchlod", "y_batch_slod" instances) stand in for many small props at a distance; their records
// carry only an outer lodDist, so without a near limit they draw on top of the props themselves. A batchlod starts
// where its prop ("x") ends, a batch_slod where the batchlods whose names it begins ("y...") end. Batch LODs with no
// such match (generic "prop_box_regiontint_batch_slod" stand-ins, ~250k instances) start at 0.3 of their own
// lodDist, the median ratio of the matched ones (0.26 batchlod, 0.30 batch_slod).
// The names come in several spellings, so the kind (1 batchlod, 2 batch_slod, 0 neither) and x / y are read here.
static int BatchKind(const std::string& nm, std::string& stem) {
    static const struct { const char* t; int kind; } kEnds[] = {
        {"_batchlod", 1}, {"_batch_lod", 1}, {"_batch_slod", 2}, {"_batchslod", 2}, {"_bathchslod", 2}, {"_batch_sslod", 2}, {"_batch_slo", 2}};
    for (auto& e : kEnds) {
        size_t n = strlen(e.t);
        if (nm.size() > n && nm.compare(nm.size() - n, n, e.t) == 0) { stem = nm.substr(0, nm.size() - n); return e.kind; }
    }
    if (nm.compare(0, 11, "batch_slod_") == 0) { stem = nm.substr(11); return 2; }
    if (nm.compare(0, 5, "prop_") == 0 && nm.size() > 10 && nm.compare(nm.size() - 5, 5, "_slod") == 0) { stem = nm.substr(0, nm.size() - 5); return 2; }
    return 0;
}

// What stands in for x (its imposter, its batchlod) stands exactly where x does: the lodDist of the x at the very place of each stand-in
// (0: none there). Taken from the whole map's largest x instead, one far-reaching x anywhere left gaps everywhere else.
static std::vector<float> OwnReach(const Everything& ents, const std::vector<int>& stemOf, const std::vector<char>& standIn) {
    struct Rec { uint64_t key; uint32_t at; float lod; }; constexpr int kRounds = 2, kBuckets = 64; std::vector<float> own(ents.size(), 0.0f);
    for (int round = 0; round < kRounds; round++) {              // in rounds, to need less memory
        std::mutex join; std::vector<std::vector<std::vector<Rec>>> parts[2];
        ParallelRanges(ents.size(), [&](size_t from, size_t to) {
            std::vector<std::vector<Rec>> mine[2]; mine[0].resize(kBuckets); mine[1].resize(kBuckets);
            for (size_t i = from; i < to; i++) {
                const auto e = ents[i]; if (e.model < 0 || stemOf[e.model] < 0) continue; const bool in = standIn[e.model]; if (in && !e.hasM) continue;
                uint32_t b[3]; memcpy(b, &e.x, 4); memcpy(b + 1, &e.y, 4); memcpy(b + 2, &e.z, 4);
                uint64_t h = (uint64_t)stemOf[e.model] + 1; for (uint32_t v : b) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
                if ((int)(h % kRounds) != round) continue; mine[in][(h >> 8) % kBuckets].push_back({h, (uint32_t)i, e.lodDist});
            }
            std::lock_guard<std::mutex> l(join); for (int k = 0; k < 2; k++) parts[k].push_back(std::move(mine[k]));
        });
        std::atomic<int> next{0}; std::vector<std::thread> pool;
        auto work = [&] { for (int b; (b = next++) < kBuckets;) {
            std::vector<Rec> x; for (auto& q : parts[0]) { x.insert(x.end(), q[b].begin(), q[b].end()); std::vector<Rec>().swap(q[b]); }
            std::sort(x.begin(), x.end(), [](const Rec& a, const Rec& c) { return a.key != c.key ? a.key < c.key : a.lod > c.lod; });       // the farthest of two first
            for (auto& q : parts[1]) for (auto& r : q[b]) { auto it = std::lower_bound(x.begin(), x.end(), r.key, [](const Rec& a, uint64_t k) { return a.key < k; }); if (it != x.end() && it->key == r.key) own[r.at] = it->lod; }
        } };
        for (int k = 0; k < std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 12); k++) pool.emplace_back(work); for (auto& t : pool) t.join();
    }
    return own;
}

void BatchLodBands(Everything ents, std::vector<WorldModel>& models) {
    auto base = [](const std::string& p) { size_t s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1); };
    auto ends = [](const std::string& s, const char* t) { size_t n = strlen(t); return s.size() > n && s.compare(s.size() - n, n, t) == 0; };
    std::vector<std::string> names(models.size());
    for (size_t i = 0; i < models.size(); i++) names[i] = base(models[i].path);
    std::vector<int> kind(models.size()); std::vector<std::string> stem(models.size());
    for (size_t i = 0; i < models.size(); i++) kind[i] = BatchKind(names[i], stem[i]);
    std::vector<int> stemOf(models.size(), -1); std::vector<char> standIn(models.size(), 0), imposter(models.size(), 0);
    {
        std::unordered_map<std::string, int> ids;
        for (size_t i = 0; i < models.size(); i++) { imposter[i] = ends(names[i], "_imposter"); if (!imposter[i] && kind[i] != 1) continue; standIn[i] = 1; stemOf[i] = ids.try_emplace(imposter[i] ? names[i].substr(0, names[i].size() - 9) : stem[i], (int)ids.size()).first->second; }
        for (size_t i = 0; i < models.size(); i++) if (!standIn[i]) if (auto it = ids.find(names[i]); it != ids.end()) stemOf[i] = it->second;
    }
    const std::vector<float> own = OwnReach(ents, stemOf, standIn);
    std::unordered_map<std::string, float> reach;                 // model name -> largest lodDist of its users
    std::vector<float> most(models.size(), -1.0f);
    std::mutex join;
    ParallelRanges(ents.size(), [&](size_t from, size_t to) {
        std::vector<float> mine(models.size(), -1.0f);
        for (size_t i = from; i < to; i++) if (const auto e = ents[i]; e.model >= 0) mine[e.model] = std::max(mine[e.model], e.lodDist);
        std::lock_guard<std::mutex> l(join);
        for (size_t i = 0; i < mine.size(); i++) most[i] = std::max(most[i], mine[i]);
    });
    for (size_t i = 0; i < models.size(); i++) {
        if (most[i] < 0) continue;
        float& r = reach[names[i]];
        r = std::max(r, most[i]);
    }
    std::vector<float> nearOf(models.size(), 0.0f); std::vector<std::vector<int>> before(models.size());        // the models a stand-in follows
    {
        std::unordered_map<std::string, std::vector<int>> called; for (size_t i = 0; i < models.size(); i++) if (most[i] >= 0 && kind[i] != 1) called[names[i]].push_back((int)i);
        std::map<std::string, std::vector<int>> batches; for (size_t i = 0; i < models.size(); i++) if (most[i] >= 0 && kind[i] == 1) batches[stem[i]].push_back((int)i);
        for (size_t i = 0; i < models.size(); i++) {
            const std::string& pre = stem[i]; if (!kind[i] || most[i] < 0) continue;
            if (kind[i] == 2) for (auto it = batches.lower_bound(pre); it != batches.end() && !it->first.compare(0, pre.size(), pre); ++it) before[i].insert(before[i].end(), it->second.begin(), it->second.end());
            if (before[i].empty()) if (auto it = called.find(pre); it != called.end()) before[i] = it->second;        // no batchlod between it and the prop
            for (int m : before[i]) nearOf[i] = std::max(nearOf[i], most[m]);
        }
    }
    // the farthest-reaching of them around (cells of 1 km), for the stand-ins that are not at the place of one
    std::vector<char> asked(models.size(), 0); for (auto& b : before) for (int m : b) asked[m] = 1;
    auto cellOf = [](int model, int cx, int cy) { return (uint64_t)(uint32_t)model << 32 | (uint64_t)(uint16_t)cx << 16 | (uint16_t)cy; };
    auto at = [](float v) { return (int)floorf(v / 1024); };
    std::unordered_map<uint64_t, float> around;
    ParallelRanges(ents.size(), [&](size_t from, size_t to) {
        std::unordered_map<uint64_t, float> mine; uint64_t last = ~0ull; float* r = nullptr;       // (neighbours in the list are mostly of one cell)
        for (size_t i = from; i < to; i++) { const auto e = ents[i]; if (e.model < 0 || !asked[e.model]) continue; const uint64_t k = cellOf(e.model, at(e.x), at(e.y)); if (k != last) { r = &mine[k]; last = k; } *r = std::max(*r, e.lodDist); }
        std::lock_guard<std::mutex> l(join); for (auto& [k, v] : mine) { float& r = around[k]; r = std::max(r, v); }
    });
    auto nearby = [&](const Everything::One& e, std::unordered_map<uint64_t, float>& known) {
        const int cx = at(e.x), cy = at(e.y); auto [it, fresh] = known.try_emplace(cellOf(e.model, cx, cy), 0.0f); if (!fresh) return it->second; float r = 0;
        for (int m : before[e.model]) for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) if (auto q = around.find(cellOf(m, cx + dx, cy + dy)); q != around.end()) r = std::max(r, q->second);
        return it->second = r > 0 ? r : nearOf[e.model];
    };
    // x_imposter: a few flat cards standing in for the plant x far away, each exactly where an x is: it starts where that x ends.
    // The few without one: their own lodDist scaled by x's / the imposter's.
    std::vector<float> impRatio(models.size(), 0.0f);
    for (size_t i = 0; i < models.size(); i++) {
        const std::string& nm = names[i];
        if (!ends(nm, "_imposter")) continue;
        auto b = reach.find(nm.substr(0, nm.size() - 9)), me = reach.find(nm);
        if (b != reach.end() && me != reach.end() && me->second > 0) impRatio[i] = b->second / me->second;
    }
    ParallelRanges(ents.size(), [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
        const auto e = ents[i]; if (!e.hasM || e.model < 0 || !imposter[e.model]) continue;
        const float nearD = own[i] > 0 ? own[i] : e.lodDist * impRatio[e.model];
        if (nearD > 0 && nearD < e.lodDist) ents.nearDist(i) = nearD;
    } });
    for (size_t i = 0; i < models.size(); i++) models[i].batch = kind[i] != 0;
    // invisible helpers of the game: untextured shells for its global illumination, rain, effects, shadows and
    // collision (x_gi_proxy ...). Drawn, they cover the building they stand for. Other "proxy" models are real ones.
    static const char* kHelpers[] = {"gi_proxy", "giproxy", "gi_occ_proxy", "rainfall_proxy", "rainfallproxy", "vfx_proxy", "vfx_drip_proxy",
                                     "shadow_proxy", "_col_proxy", "fire_proxy", "fire_burning_proxy"};
    std::vector<char> helper(models.size(), 0);
    for (size_t i = 0; i < models.size(); i++)
        for (const char* h : kHelpers) if (names[i].find(h) != std::string::npos) { helper[i] = 1; break; }
    ParallelRanges(ents.size(), [&](size_t from, size_t to) { std::unordered_map<uint64_t, float> known; for (size_t i = from; i < to; i++) {
        const auto e = ents[i]; if (e.model >= 0 && helper[e.model]) { ents.model(i) = -1; continue; } if (!e.hasM || e.model < 0 || !models[e.model].batch) continue;
        float nearD = own[i] > 0 ? own[i] : before[e.model].empty() ? 0 : nearby(e, known); if (nearD <= 0) nearD = 0.3f * e.lodDist;
        if (nearD < e.lodDist) ents.nearDist(i) = nearD;
    } });
}
} // namespace app
