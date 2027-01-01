// What is drawn this frame: the level of detail tree, cross-fades, and which models are asked for
#include "shot.h"
#include "rt_shadow.h"

// load order: rings out from the camera. The near side of the bounds counts, but at most 15 m of the radius,
// so a large LOD or terrain tile far off does not jump ahead of what is next to the camera.
// how far down the load order a thing is
static float LoadOrder(float d, float radius) { return std::max(0.0f, d - std::min(radius, 15.0f)); }
bool WorldView::InView(const Shot& shot, const Seen& e) const {
    float r = e.radius;
    if (e.model >= 0 && models_[e.model].radius > 0) {       // archetype boxes can be missing (merged LODs)
        r = std::max(r, models_[e.model].radius * (e.q ? e.q->reach : MatrixReach(e.e->m)));
        for (auto& p : shot.planes) if (p[0] * e.x + p[1] * e.y + p[2] * e.z + p[3] < -r) return false;
        return true;
    }
    float center[3]; if (e.e) memcpy(center, e.e->center, 12); else memcpy(center, Entity(e.i).center, 12);
    for (auto& p : shot.planes) if (p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3] < -r) return false;
    return true;
}

// what the entity's textures are asked for with
void WorldView::Ask(const Seen& e, float d, float at) {
    const float perPixel = 2 * tanf(kFov / 2) / viewH_;                  // metres a pixel covers at 1 m
    float px = orbit ? 1e9f : 2 * e.radius / (std::max(d - e.radius, 1.0f) * perPixel);
    WorldModel& m = models_[e.model];
    if (m.imposter) px *= 2;            // one of 8 x 8 pictures, close to its size on the screen: 8 = 2 x what atlas adds
    atlas::SetPriority(at, px);
    if (m.nearFrame != frame_) { m.nearFrame = frame_; m.nearAt = at; m.pixels = px; }
    else { m.nearAt = std::min(m.nearAt, at); m.pixels = std::max(m.pixels, px); }
}

// a loaded model is shown only once its colour textures are on the GPU (or failed / not in the index), so
// nothing pops in grey: small versions of them all come first (atlas.h). After kTexWait seconds it is shown anyway
// (fail-safe for a texture that never comes). Models out of view for a moment are looked up again: theirs may be gone
bool WorldView::TexturesReady(Shot& shot, WorldModel& m) {
    const double kTexWait = 30.0;
    if (m.texFrame == frame_ || (m.texReady && m.lastUse + 2 >= frame_)) return m.texReady;
    m.texFrame = frame_;
    if (!shot.texGate || shot.now - m.loadTime > kTexWait) return m.texReady = true;
    bool all = true;
    for (auto& s : m.subs) {
        bool bad = false;
        if (!s.blend && s.diffuse && !atlas::Get(s.diffuse, &bad) && !bad) all = false;    // Get also queues it
        if (s.blend) for (uint64_t v : s.layers) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
        if (s.imposter) for (uint64_t v : {s.normals[0], s.mats[0]}) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
        bad = false;
        if (s.maskTex && !atlas::Get(s.maskTex, &bad) && !bad) all = false;
        for (uint64_t v : {s.metalMap, s.metalMap1}) if (bool none; v && !atlas::Metal(v, &bad, &none) && !bad && !none) all = false;
        for (uint64_t v : s.farMaps) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
        if (s.vehicleCb) for (uint64_t v : s.vehicleMaps) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
    }
    return m.texReady = all;
}

// keeps a model's textures from being thrown out
static void Touch(const WorldModel& m) {
    for (auto& s : m.subs) {
        if (s.diffuse && !s.blend) atlas::Get(s.diffuse);
        if (s.blend) for (uint64_t v : s.layers) if (v) atlas::Get(v);
        if (s.maskTex) atlas::Get(s.maskTex);
        for (uint64_t v : s.river) if (v) atlas::Get(v);
        for (uint64_t v : s.scum) if (v) atlas::Get(v);
        if (s.glowMap) atlas::Get(s.glowMap); for (uint64_t v : {s.glowScreen, s.glowOver}) if (v) atlas::Get(v);
        if (s.imposter) atlas::Get(s.mats[0]);
        for (uint64_t v : {s.metalMap, s.metalMap1}) if (bool bad, none; v) atlas::Metal(v, &bad, &none);
        for (uint64_t v : s.normals) if (v) atlas::Get(v);
        for (uint64_t v : s.farMaps) if (v) atlas::Get(v);
    }
}

// The grid cells near enough. Entities without children are settled here, on the threads; the others go through the tree
void WorldView::ScanCells(Shot& shot) {
    const size_t placed = ents_.size();
    struct Cells { int from, to; };
    std::vector<Cells> spans;                         // the cells near enough, cut into pieces for the threads
    for (int b = 0; b < kBands && gridW_ > 0; b++) {
        float R = bandMax_[b] * lodScale;
        if (R <= 0) continue;
        int base = b * gridW_ * gridH_;
        int x0 = std::max(0, (int)floorf((cam[0] - R - gridMin_[0]) / cellSize_)), x1 = std::min(gridW_ - 1, (int)floorf((cam[0] + R - gridMin_[0]) / cellSize_));
        int y0 = std::max(0, (int)floorf((cam[1] - R - gridMin_[1]) / cellSize_)), y1 = std::min(gridH_ - 1, (int)floorf((cam[1] + R - gridMin_[1]) / cellSize_));
        for (int cy = y0; cy <= y1; cy++) {
            float cy0 = gridMin_[1] + cy * cellSize_, dy = std::max({0.0f, cy0 - cam[1], cam[1] - (cy0 + cellSize_)});
            for (int cx = x0; cx <= x1; cx++) {
                int c = base + cy * gridW_ + cx;
                if (cellStart_[c] == cellStart_[c + 1]) continue;
                float cx0 = gridMin_[0] + cx * cellSize_, dx = std::max({0.0f, cx0 - cam[0], cam[0] - (cx0 + cellSize_)});
                float reach = cellMaxLod_[c] * lodScale;
                if (dx * dx + dy * dy >= reach * reach) continue;     // nothing in this cell is near enough
                for (int k = cellStart_[c]; k < cellStart_[c + 1]; k += 1024) spans.push_back({k, std::min(k + 1024, cellStart_[c + 1])});
            }
        }
    }
    auto ofScript = [&](size_t i) { const size_t r = file_.which.empty() ? i : file_.which[i]; return r >> 2 < instScript_.size() ? instScript_[r >> 2] >> (r & 3) * 2 & 3 : 0; };
    {   // Most entities have no children: whether they are drawn is settled here. The others go through the tree below
        struct Found { std::vector<std::pair<int, float>> up; std::vector<Chosen> draw; std::vector<int> cast; };
        const size_t per = 8, n = (spans.size() + per - 1) / per;
        static std::vector<Found> found; if (found.size() < n) found.resize(n);
        FramePool::Get().Run(n, [&](size_t job) {
            Found& o = found[job]; o.up.clear(); o.draw.clear(); o.cast.clear();
            for (size_t s = job * per; s < std::min(spans.size(), (job + 1) * per); s++) for (int k = spans[s].from; k < spans[s].to; k++) {
                if (k + 8 < spans[s].to) { const size_t z = (size_t)cellRoots_[k + 8]; _mm_prefetch(z < placed ? (const char*)&ents_[z] : (const char*)&insts_[z - placed], _MM_HINT_T0); }
                int r = cellRoots_[k];
                const Seen e = Look(r);
                if ((e.q || e.e->hasM) && (!instances || finestLevel > 0)) continue;
                if (e.e && e.e->inside && (!interiors || finestLevel > 0)) continue;
                if (e.e && Gone(e.e->script)) continue;
                float d = Distance(e);
                if (!(d < e.lodDist * lodScale && d >= e.nearDist * lodScale)) continue;
                if (e.q && scripts < 2 && Gone(ofScript((size_t)r - placed))) continue;
                if (e.e && kidStart_[r + 1] > kidStart_[r]) { o.up.push_back({r, d}); continue; }
                if (e.e && e.e->children > 0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale) continue;      // (see below)
                o.draw.push_back({r, d, e.model, e.radius, (int16_t)e.lodLevel, InView(shot, e)});
                if (Casts(shot, e, d)) o.cast.push_back(r);
            }
        });
        for (size_t j = 0; j < n; j++) {
            shot.stack.insert(shot.stack.end(), found[j].up.begin(), found[j].up.end());
            shot.chosen.insert(shot.chosen.end(), found[j].draw.begin(), found[j].draw.end());
            shot.casters.insert(shot.casters.end(), found[j].cast.begin(), found[j].cast.end());
        }
    }
    shot.spans = spans.size();
}

// GTA's LOD tree: a root is drawn within its lodDist; a parent hands over to its children within its
// childLodDist, but only once every child's model is ready, so the parent never leaves a hole.
void WorldView::WalkTree(Shot& shot) {
    auto ready = [&](int i) {         // a model that will not change any more: shown, failed or none
        const Seen e = Look(i); int m = e.model;
        if (m >= 0) { float d = Distance(e); Ask(e, d, LoadOrder(d, e.radius)); models_[m].keep = frame_; }
        return m < 0 || models_[m].state == WorldModel::Failed || (models_[m].state == WorldModel::Loaded && TexturesReady(shot, models_[m]));
    };
    // a child counts for the hand-over only if the camera may see it; a child without an archetype box (radius 0.5 stand-in)
    // has no bounds until its model has been loaded once, so till then it counts. (Not "while it is unloaded": out of view it
    // is never drawn, so it was unloaded, counted again, and the whole group fell back to its coarse model till it was back)
    auto kidSeen = [&](int i) {
        const Seen c = Look(i);
        if (c.model >= 0 && models_[c.model].radius <= 0 && models_[c.model].state != WorldModel::Loaded && models_[c.model].state != WorldModel::Failed && c.radius <= 0.5f) return true;
        return InView(shot, c);
    };
    while (!shot.stack.empty()) {
        auto [i, d] = shot.stack.back(); shot.stack.pop_back();
        const Seen e = Look(i);              // (always a placed one: instances have no children and are nobody's)
        int k0 = kidStart_[i], k1 = kidStart_[i + 1];
        bool split = k1 > k0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale;
        // without what scripts load: a parent whose children all are of that kind stays in their place, as in the game until they come
        auto gone = [&](int c) { return Gone(ents_[c].script); };
        if (split && scripts < 2) { bool any = false; for (int k = k0; k < k1 && !any; k++) any = !gone(kids_[k]); split = any; }
        // In the game the coarse maps reach further than the detailed ones (their streaming boxes: 355 m and more past their
        // contents against 75), so what stands in is there all the time. So here: a parent that handed over stays loaded, its
        // textures small, for when a child comes into view that is not
        if (split && e.model >= 0 && d < e.radius + 600.0f && models_[e.model].state == WorldModel::Loaded) {
            WorldModel& m = models_[e.model];
            m.lastUse = frame_;
            if ((frame_ + (uint64_t)e.model) % 8 == 0) { atlas::SetPriority(LoadOrder(d, e.radius), 0); Touch(m); }
        }
        if (split && InView(shot, e)) {
            bool all = true, any = false;
            for (int k = k0; k < k1; k++) {
                int c = kids_[k];
                if (gone(c) || !kidSeen(c)) continue;          // out of view: not loaded for the hand-over
                if (!fades_.empty()) if (auto& b = fades_[c / kFadeBlock]; b && b->f[c % kFadeBlock].in) any = true;       // (its own place was covered a moment ago)
                if (ready(c)) any = true;
                else {
                    all = false;
                    if (const Seen q = Look(c); models_[q.model].state == WorldModel::None) shot.want.push_back({LoadOrder(Distance(q), q.radius), q.model});
                }
            }
            if (!all && any) { FadeBlock* b = fades_.empty() ? nullptr : fades_[i / kFadeBlock].get(); if (!b || b->f[i % kFadeBlock].a <= 0) shot.instead.push_back(i); }
            if (all) { for (int k = k0; k < k1; k++) if (!gone(kids_[k])) shot.stack.push_back({kids_[k], Distance(Look(kids_[k]))}); continue; }
        } else if (split) {
            for (int k = k0; k < k1; k++) if (!gone(kids_[k])) shot.stack.push_back({kids_[k], Distance(Look(kids_[k]))});
            continue;
        }
        // children not linked (parent unknown): plain distance band, the children draw themselves as roots
        if (k1 == k0 && e.e->children > 0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale) continue;
        shot.chosen.push_back({i, d, e.model, e.radius, (int16_t)e.lodLevel, InView(shot, e)});
        if (Casts(shot, e, d)) shot.casters.push_back(i);
    }
}

// how hard it rains, and what is over the ground near the camera (now and then)
void WorldView::ChooseRoofs(Shot& shot) {
    static const bool kNoRain = [] { const char* v = getenv("TTPF_RAIN"); return v && atof(v) == 0; }();      // testing aid
    static const float kHeavy = [] { const char* v = getenv("TTPF_RAIN"); return v ? (float)atof(v) : -1.0f; }();
    wet_ = rainOn && !kNoRain && !orbit && textured && !wire && rainVs_ && (kHeavy > 0 || timecycle.Var(weather, "rain.on", 0) > 0); shot.rainAdded = timecycle.Var(weather, "rain.added", -1) > 0;
    heavy_ = !wet_ ? 0 : kHeavy > 0 ? kHeavy : shot.rainAdded ? timecycle.Var(weather, "rain.added", 0) : timecycle.Get("gpu_fx_heaviness", 0);
    const bool look4roofs = wet_ && !roofAsked_ && (roofDue_-- <= 0 || roofZ_.empty() || fabsf(cam[0] - roofAt_[0] - kRoofSize / 2) > 6 || fabsf(cam[1] - roofAt_[1] - kRoofSize / 2) > 6);
    if (look4roofs) {
        roofDue_ = 30; const float R = kRoofSize * 0.75f;
        for (auto& p : shot.chosen) {
            if (p.model < 0) continue; const Seen e = Look(p.i); if (fabsf(e.x - cam[0]) > R + e.radius || fabsf(e.y - cam[1]) > R + e.radius) continue;
            WorldModel& m = models_[p.model]; m.lastUse = frame_; shot.above.push_back(p.i); if (m.state == WorldModel::None && !p.seen) shot.want.push_back({LoadOrder(p.d, p.radius) + 20, p.model});
        }
    }
}

// chosen and ready: comes in, or stays
void WorldView::MarkShown(const Shot& shot, int i) {
    Fade& x = FadeOf(i);
    if (x.seen == shot.stamp) return;
    x.seen = shot.stamp;
    if (!x.in) { x.in = 1; fades_[i / kFadeBlock]->used++; fadeList_.push_back(i); }
    x.a = std::min(1.0f, x.a + shot.fadeStep); x.hold = shot.fadeTime;
}

// cross-fade: an entity chosen to draw (and ready) fades in over kFade seconds, one no longer chosen fades out
// over the same time while still drawn; out-of-view entities fade too, so turning the camera shows no fades.
// What goes stays whole until what comes has had the time to be whole: fading both at once, any change of mind halfway
// (a child coming into view that is not loaded: up to 8 in a row) left buildings one could see through
void WorldView::CrossFade(Shot& shot) {
    if (const size_t n = (entityCount() + kFadeBlock - 1) / kFadeBlock; fades_.size() != n) { fades_.clear(); fades_.resize(n); fadeList_.clear(); }
    {   // those out of view, three in four, only go on being there: on the threads. New ones are entered here, one after another
        static std::vector<std::vector<int>> fresh; const size_t per = 4096, jobs = (shot.chosen.size() + per - 1) / per; if (fresh.size() < jobs) fresh.resize(jobs);
        FramePool::Get().Run(jobs, [&](size_t j) {
            fresh[j].clear();
            for (size_t k = j * per, end = std::min(shot.chosen.size(), k + per); k < end; k++) {
                if (k + 16 < end && shot.chosen[k + 16].model >= 0) _mm_prefetch((const char*)&models_[shot.chosen[k + 16].model].state, _MM_HINT_T0);
                if (k + 8 < end) if (auto& b = fades_[shot.chosen[k + 8].i / kFadeBlock]) _mm_prefetch((const char*)&b->f[shot.chosen[k + 8].i % kFadeBlock], _MM_HINT_T0);
                const Chosen& p = shot.chosen[k]; if (p.seen || p.model < 0) continue; const WorldModel& m = models_[p.model]; auto& b = fades_[p.i / kFadeBlock]; Fade* x = b ? &b->f[p.i % kFadeBlock] : nullptr;
                if (m.state != WorldModel::Loaded || !m.texReady) { if (x && x->in) x->a = x->hold = 0; continue; }
                if (!x || !x->in) { fresh[j].push_back(p.i); continue; }
                if (x->seen != shot.stamp) { x->seen = shot.stamp; x->a = std::min(1.0f, x->a + shot.fadeStep); x->hold = shot.fadeTime; }
            }
        });
        for (size_t j = 0; j < jobs; j++) for (int i : fresh[j]) MarkShown(shot, i);
    }
}

// those in view: drawn if they are ready, asked for if not
void WorldView::ShowChosen(Shot& shot) {
    for (size_t pk = 0; pk < shot.chosen.size(); pk++) {
        if (!shot.chosen[pk].seen) continue;
        // (models and fades lie all over the memory: fetched ahead)
        if (pk + 24 < shot.chosen.size()) { const Chosen& a = shot.chosen[pk + 24]; if (a.model >= 0) { const char* p = (const char*)&models_[a.model]; for (size_t o = offsetof(WorldModel, state) & ~63ull; o < offsetof(WorldModel, castUse); o += 64) _mm_prefetch(p + o, _MM_HINT_T0); } }
        if (pk + 12 < shot.chosen.size()) { const int a = shot.chosen[pk + 12].i; if (auto& b = fades_[a / kFadeBlock]) _mm_prefetch((const char*)&b->f[a % kFadeBlock], _MM_HINT_T0); }
        const int i = shot.chosen[pk].i; const float d = shot.chosen[pk].d; Seen e{}; e.i = i; e.model = shot.chosen[pk].model; e.radius = shot.chosen[pk].radius; e.lodLevel = shot.chosen[pk].lodLevel;
        if (e.model >= 0) {
            WorldModel& m = models_[e.model];
            Ask(e, d, LoadOrder(d, e.radius));
            if (m.state == WorldModel::Loaded && TexturesReady(shot, m)) MarkShown(shot, i);
            else if (auto& b = fades_[i / kFadeBlock]; b && b->f[i % kFadeBlock].in) { Fade& x = b->f[i % kFadeBlock]; x.a = x.hold = 0; }       // back in view without its textures: comes in again with them
        }
        visible++;
        levelCount[std::clamp((int)e.lodLevel, 0, 7)]++;
        if (e.model < 0) { if (showMissing && shot.lines.size() + 24 < kLineCap) AddBox(shot.lines, Entity(i), (size_t)i < src_.size() ? &src_[i] : nullptr, 0xA04060FFu); continue; }
        WorldModel& m = models_[e.model];
        m.lastUse = frame_;
        // As the game's map files, the far picture comes first: a LOD model that is all there is to draw goes before details,
        // which take its place once they are complete
        const float at = e.lodLevel > 0 && e.lodLevel < 6 ? LoadOrder(d, e.radius) - 1e5f : LoadOrder(d, e.radius);
        Ask(e, d, at);
        if (m.state == WorldModel::Loaded && TexturesReady(shot, m)) shot.inst.push_back({e.model, i});
        else if (m.state == WorldModel::Loaded) { waiting++; holesTex += e.lodLevel > 0 && e.lodLevel < 6; }   // textures on the way
        else {
            holes += e.lodLevel > 0 && e.lodLevel < 6 && m.state != WorldModel::Failed;
            if (m.state != WorldModel::Failed) waiting++;
            if (m.state == WorldModel::None) shot.want.push_back({at, e.model});
            if (showMissing && shot.lines.size() + 24 < kLineCap) AddBox(shot.lines, Entity(i), (size_t)i < src_.size() ? &src_[i] : nullptr, m.state == WorldModel::Failed ? 0xA04060FFu : 0x80C0C0C0u);
        }
    }
}

// those no longer chosen: drawn until they are gone
void WorldView::FadeOut(Shot& shot) {
    const ImGuiIO& io = ImGui::GetIO();
    static const bool kSizes = getenv("TTPF_COUNT") != nullptr; if (kSizes && frame_ % 240 == 0) { static FILE* f = fopen((std::string(getenv("TTPF_COUNT")) + ".sizes").c_str(), "w"); if (f) { size_t s = 0; for (auto& p : shot.chosen) s += p.seen; fprintf(f, "near enough %zu, of them in view %zu, fading list %zu, casters %zu, spans %zu, wanted %zu\n", shot.chosen.size(), s, fadeList_.size(), shot.casters.size(), shot.spans, shot.want.size()); fflush(f); } }
    for (int i : shot.instead) if (Fade& x = FadeOf(i); x.seen == shot.stamp) x.a = 1;
    {   // fading out: drawn until transparent. The threads find them, few of many
        static std::vector<std::vector<int>> going; const size_t per = 8192, jobs = (fadeList_.size() + per - 1) / per; if (going.size() < jobs) going.resize(jobs);
        FramePool::Get().Run(jobs, [&](size_t j) {
            going[j].clear();
            for (size_t k = j * per, end = std::min(fadeList_.size(), k + per); k < end; k++) {
                if (k + 12 < end) { const int n = fadeList_[k + 12]; _mm_prefetch((const char*)&fades_[n / kFadeBlock]->f[n % kFadeBlock], _MM_HINT_T0); }
                if (const int i = fadeList_[k]; fades_[i / kFadeBlock]->f[i % kFadeBlock].seen != shot.stamp) going[j].push_back((int)k);
            }
        });
        for (size_t j = jobs; j-- > 0;) for (size_t q = going[j].size(); q-- > 0;) {       // from the end: the last takes the place of one that is gone
            const int k = going[j][q], i = fadeList_[k]; Fade& x = FadeOf(i);
            if (x.hold > 0) x.hold -= std::max(io.DeltaTime, 1e-4f); else x.a -= shot.fadeStep;
            if (x.a <= 0) { x.a = 0; x.in = 0; if (auto& b = fades_[i / kFadeBlock]; !--b->used) b.reset(); fadeList_[k] = fadeList_.back(); fadeList_.pop_back(); continue; }
            const Seen e = Look(i);
            if (e.model >= 0 && models_[e.model].state == WorldModel::Loaded && InView(shot, e)) {
                models_[e.model].lastUse = frame_;
                shot.inst.push_back({e.model, i});
            }
        }
    }
}

// testing aid
void WorldView::LogSeenThrough(Shot& shot) {
    static FILE* fadeLog = [] { const char* v = getenv("TTPF_FADE_LOG"); return v ? fopen(v, "w") : nullptr; }();
    // testing aid: SEEN-THROUGH, a second at a time: places covered within the last second that are not now, by the finest model there and what
    // stands in for it; how many in a frame, and how much is open of them together
    if (fadeLog) {
        static std::vector<double> full; full.resize(ents_.size()); static double told = shot.now, open = 0; static int cases = 0, frames = 0;
        auto stateOf = [&](int i, float& lo, float& hi) { auto& b = fades_[i / kFadeBlock]; if (!b) return false; const Fade& x = b->f[i % kFadeBlock]; if (!x.in || x.a <= 0) return false; if (x.seen == shot.stamp) lo = std::max(lo, x.a); else hi = std::max(hi, x.a); return true; };
        for (int i : fadeList_) if ((size_t)i < ents_.size() && FadeOf(i).a >= 1) full[i] = shot.now;
        for (int i : fadeList_) {
            if ((size_t)i >= ents_.size() || FadeOf(i).a >= 1) continue; const Seen e = Look(i); if (e.model < 0 || !(e.e->parent >= 0 || kidStart_[i + 1] > kidStart_[i]) || !InView(shot, e)) continue;
            bool finer = false; float t1 = 0, t2 = 0; for (int k = kidStart_[i]; k < kidStart_[i + 1] && !finer; k++) finer = stateOf(kids_[k], t1, t2); if (finer) continue;
            float lo = 0, hi = 0; bool was = false; for (int p = i; p >= 0; p = ents_[p].parent) { stateOf(p, lo, hi); was |= shot.now - full[p] < 1; }
            if (const float o = 1 - lo - hi; was && o > 0.03f) { cases++; open += o; }
        }
        frames++; if (shot.now - told > 1) { fprintf(fadeLog, "%.1f SEEN-THROUGH %.2f %.2f\n", shot.now, (double)cases / frames, open / frames); fflush(fadeLog); cases = frames = 0; open = 0; told = shot.now; }
    }
}

// what is drawn, and what is asked for
void WorldView::Choose(Shot& shot) {
    visible = drawn = waiting = grey = holes = holesTex = 0;
    memset(levelCount, 0, sizeof levelCount);
    shot.wantCasters = rtTargets_ && rtShadows && textured && !wire;
    ScanCells(shot); PERF("scan");
    WalkTree(shot); PERF("tree");
    ChooseRoofs(shot);
    CrossFade(shot);
    ShowChosen(shot); PERF("chosen");
    FadeOut(shot);
    LogSeenThrough(shot);
    PERF("choose");
}

void WorldView::AskForModels(Shot& shot) {
    std::sort(shot.want.begin(), shot.want.end());
    want_.clear();
    wantPrio_.clear();
    for (auto& [d, m] : shot.want) if (std::find(want_.begin(), want_.end(), m) == want_.end()) { want_.push_back(m); wantPrio_.push_back(d); if (want_.size() >= 64) break; }
    if (evictDue_ && ((frame_ & 7) == 0 && gpuBytes + rt::Bytes() > kModelBudget || (frame_ & 31) == 0) || (frame_ % 32 == 0 && atlas::Short())) { Evict(); evictDue_ = false; }      // (looks through every model)
    for (int i : shot.casters) models_[ModelOf(i)].castUse = frame_;
    if (frame_ % 16 == 0) loaded = failed = 0;
    if (frame_ % 16 == 0) for (auto& m : models_) { loaded += m.state == WorldModel::Loaded; failed += m.state == WorldModel::Failed && !m.empty; }
    if (gpuBytes + rt::Bytes() > kModelBudget + std::min(rt::Bytes(), (size_t)768 << 20)) Evict();
}

// by model, level of detail and entity; the change from one level to the next
void WorldView::SortInstances(Shot& shot) {
    {   // by model, then by entity: a radix sort, as the pairs' own order
        // key: model 20 bits, level of detail 2, entity 32, how far the change from one level to the next is 10 (0: none; to 511 coming, from 512 going)
        static std::vector<uint64_t> a, b; a.clear();
        uint64_t any = 0, all = ~0ull;
        for (auto [mi, i] : shot.inst) {
            const uint64_t key = (uint64_t)mi << 44 | (uint64_t)((uint32_t)i ^ 0x80000000u) << 10; const WorldModel& m = models_[mi];
            if (m.levels < 2 || !modelLevels) { a.push_back(key); continue; }
            float x, y, z; if (i < 0) { const float* g = shot.plants[-1 - i].r; x = g[3]; y = g[7]; z = g[11]; } else { const Seen e = Look(i); x = e.x; y = e.y; z = e.z; }
            const float d = sqrtf((x - cam[0]) * (x - cam[0]) + (y - cam[1]) * (y - cam[1]) + (z - cam[2]) * (z - cam[2])) / lodScale;
            int l = 0; while (l + 1 < m.levels && d >= m.until[l]) l++;
            // The last tenth of a level's reach: the next one comes in over it, then it goes. (Something fading by itself changes at once)
            const float end = l + 1 < m.levels ? m.until[l] : 0, band = end * 0.1f, t = end > 0 && d > end - band ? (d - (end - band)) / band : 0;
            if (t <= 0 || (i < 0 ? shot.plants[-1 - i].fade != 0 : FadeOf(i).a < 1)) { a.push_back(key | (uint64_t)l << 42); continue; }
            const int come = std::clamp((int)(t * 2 * 511), 1, 511), go = std::clamp((int)((t * 2 - 1) * 511), 0, 511);
            a.push_back(key | (uint64_t)l << 42 | (go ? 512 + go : 0)); a.push_back(key | (uint64_t)(l + 1) << 42 | (come < 511 ? come : 0));
        }
        b.resize(a.size()); for (uint64_t x : a) { any |= x; all &= x; }
        for (int sh = 0; sh < 66; sh += 11) {
            if (!(((any ^ all) >> sh) & 2047)) continue;             // the same everywhere
            uint32_t at[2049] = {};
            for (uint64_t x : a) at[((x >> sh) & 2047) + 1]++;
            for (int q = 0; q < 2048; q++) at[q + 1] += at[q];
            for (uint64_t x : a) b[at[(x >> sh) & 2047]++] = x;
            a.swap(b);
        }
        shot.inst.resize(a.size()); shot.lods.resize(a.size());
        for (size_t k = 0; k < a.size(); k++) { shot.inst[k] = {(int)(a[k] >> 44), (int)((uint32_t)(a[k] >> 10) ^ 0x80000000u)}; shot.lods[k] = {(uint8_t)(a[k] >> 42 & 3), (uint16_t)(a[k] & 1023)}; }
    }
    drawn = (int)shot.inst.size();
    if ((int)shot.inst.size() > instCap_) {
        REL(ID3D11Buffer, instVb_);
        instCap_ = std::max(4096, (int)shot.inst.size() * 3 / 2);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(instCap_ * sizeof(Inst)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&instVb_);
    }
}
