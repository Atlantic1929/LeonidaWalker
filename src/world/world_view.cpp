// The world as it is held: entities, their grid and tree, map groups; the camera
#include "shot.h"
#include "rt_shadow.h"
#include <fstream>
#include "world_index.h"

void WorldView::SetWorld(std::vector<WorldEntity>&& ents, std::vector<WorldEntitySrc>&& src, std::vector<WorldModel>&& models,
                         const float* mn, const float* mx, std::vector<WorldInstance>&& insts, InstanceFile&& file) {
    Clear();
    insts_ = std::move(insts); file_ = std::move(file);
    ents_ = std::move(ents); src_ = std::move(src); models_ = std::move(models);
    memcpy(min_, mn, 12); memcpy(max_, mx, 12);
    Derive();
    // children lists from the parent links
    int n = (int)ents_.size();
    std::vector<int> count(n + 1, 0);
    roots_.clear();
    for (int i = 0; i < n; i++) {
        int p = ents_[i].parent;
        if (p >= 0 && p < n && p != i) count[p + 1]++; else { ents_[i].parent = -1; roots_.push_back(i); }
    }
    kidStart_.assign(n + 1, 0);
    for (int i = 0; i < n; i++) kidStart_[i + 1] = kidStart_[i] + count[i + 1];
    kids_.assign(kidStart_[n], 0);
    std::vector<int> fill(kidStart_.begin(), kidStart_.end() - 1);
    for (int i = 0; i < n; i++) if (ents_[i].parent >= 0) kids_[fill[ents_[i].parent]++] = i;
    BoundParents();
    BuildGrid();
    std::vector<int>().swap(roots_);
    Home();
}

void InstanceFile::Read(size_t i, float m[12], float box[6]) const {
    float f[19]; memcpy(f, rec + (which.empty() ? i : which[i]) * kRecord, sizeof f);
    // the 3x3 is stored transposed (inverted, like the entities' rotations): batch LODs of fences showed it
    for (int r = 0; r < 3; r++) { for (int c = 0; c < 3; c++) m[r * 4 + c] = f[c * 4 + r]; m[r * 4 + 3] = f[r * 4 + 3]; }
    if (box) memcpy(box, f + 13, 24);
}

WorldEntity WorldView::Entity(int i) const {
    if ((size_t)i < ents_.size()) return ents_[i];
    const WorldInstance& q = insts_[i - ents_.size()]; WorldEntity e; float box[6];
    file_.Read(i - ents_.size(), e.m, box); WorldInstanceBounds(e, box, box + 3);
    e.lodDist = q.lodDist; e.childLod = 0; e.nearDist = q.nearDist; e.model = q.model; e.parent = -1; e.children = 0; e.lodLevel = 6; e.hasM = true;
    if (const int g = InstanceGroup(i - ents_.size()); g >= 0) { e.script = g < (int)groups->start.size() && groups->start[g] ? 2 : 1; e.group = (uint16_t)(g + 1); }
    return e;
}

void WorldView::Adopt(WorldView& b) {
    Clear();
    ents_ = std::move(b.ents_); insts_ = std::move(b.insts_); file_ = std::move(b.file_); src_ = std::move(b.src_); models_ = std::move(b.models_);
    kidStart_ = std::move(b.kidStart_); kids_ = std::move(b.kids_); roots_ = std::move(b.roots_);
    cellStart_ = std::move(b.cellStart_); cellRoots_ = std::move(b.cellRoots_); cellMaxLod_ = std::move(b.cellMaxLod_);
    memcpy(bandMax_, b.bandMax_, sizeof bandMax_); memcpy(gridMin_, b.gridMin_, sizeof gridMin_);
    cellSize_ = b.cellSize_; gridW_ = b.gridW_; gridH_ = b.gridH_;
    memcpy(min_, b.min_, 12); memcpy(max_, b.max_, 12);
    bulbFirst = b.bulbFirst; bulbs = std::move(b.bulbs);
    if (groups) SetGroups(groups);
    Home();
}

void WorldView::Clear() {
    hits.clear(); hitSel = -1; pickNew = false;
    for (auto& m : models_) { REL(ID3D11Buffer, m.vb); REL(ID3D11Buffer, m.ib); REL(ID3D11Buffer, m.roomVb); REL(ID3D11ShaderResourceView, m.bones); if (m.rt) rt::RemoveModel(m.rt); }
    rtPending_.clear(); DropCloths();
    models_.clear(); want_.clear();
    // swapped out, not cleared: a whole-map world holds a few GB here, and clear() keeps the capacity
    bulbs.clear(); std::vector<WorldEntity>().swap(ents_); std::vector<WorldEntitySrc>().swap(src_); std::vector<WorldInstance>().swap(insts_); file_ = {};
    std::vector<int>().swap(kids_); std::vector<int>().swap(kidStart_); std::vector<int>().swap(roots_);
    cellStart_.clear(); cellRoots_.clear(); cellMaxLod_.clear(); gridW_ = gridH_ = 0;
    gpuBytes = 0; instCap_ = 0; REL(ID3D11Buffer, instVb_);
    decltype(fades_)().swap(fades_); fadeList_.clear();
    CloseGrass(); std::vector<uint8_t>().swap(instScript_);
}

void WorldView::SetGroups(std::shared_ptr<const world_index::Groups> g) {
    groups = std::move(g); instScript_.clear(); grassScript_.assign(grass_.size(), 0); if (!groups) return;
    using world_index::Span; size_t last = 0; for (auto& s : groups->spans) if (s.of == Span::Instance) last = std::max(last, (size_t)s.first + s.count);
    instScript_.assign(last / 4 + 1, 0);
    for (auto& s : groups->spans) {
        const size_t a = s.first, b = a + s.count; const uint8_t mark = groups->Mark(s);
        if (s.of == Span::Instance) for (size_t i = a; i < b; i++) instScript_[i >> 2] |= mark << (i & 3) * 2;
        else if (s.of == Span::Grass) for (size_t i = a; i < std::min(b, grassScript_.size()); i++) grassScript_[i] = mark;
        else if (s.of == Span::Windows) for (size_t i = a; i < std::min(b, winGroups_.size()); i++) winGroups_[i].script = mark;
        else if (s.of == Span::Room) { if (roomScript.size() < b) roomScript.resize(b); for (size_t i = a; i < b; i++) roomScript[i] = mark; }
    }
}

void WorldView::SetStates(std::shared_ptr<const world_index::Groups> g) {
    if (!g) return; const auto& on = g->start;
    for (auto& e : ents_) if (e.script) e.script = e.group && e.group <= on.size() && on[e.group - 1] ? 2 : 1;
    SetGroups(std::move(g)); roofDue_ = 0;
}

int WorldView::InstanceGroup(size_t i) const {
    if (!groups) return -1; const size_t r = file_.which.empty() ? i : file_.which[i]; if (r >> 2 >= instScript_.size() || !(instScript_[r >> 2] >> (r & 3) * 2 & 3)) return -1;
    for (auto& s : groups->spans) if (s.of == world_index::Span::Instance && r - s.first < s.count) return (int)s.group;
    return -1;
}

// Merged LODs (whole blocks, terrain, beaches) carry a stand-in box, -1..1 on every axis, whatever their size: with it
// one just off screen counted as out of view, was never loaded and left a hole. Their children do have boxes: the sphere
// around all of them is the parent's.
void WorldView::BoundParents() {
    std::vector<int> todo;
    for (int i = 0; i < (int)ents_.size() && i < (int)src_.size(); i++) {
        const WorldEntitySrc& q = src_[i];
        bool standIn = !ents_[i].hasM && kidStart_[i + 1] > kidStart_[i];
        for (int a = 0; a < 3 && standIn; a++) standIn = fabsf(q.bmin[a] + 1) < 1e-3f && fabsf(q.bmax[a] - 1) < 1e-3f;
        if (standIn) todo.push_back(i);
    }
    std::stable_sort(todo.begin(), todo.end(), [&](int a, int b) { return ents_[a].lodLevel < ents_[b].lodLevel; });   // finest first
    for (int i : todo) {
        WorldEntity& e = ents_[i];
        float p[3] = {e.px(), e.py(), e.pz()}, r = e.radius;
        for (int k = kidStart_[i]; k < kidStart_[i + 1]; k++) {
            const WorldEntity& c = ents_[kids_[k]];
            float x = c.center[0] - p[0], y = c.center[1] - p[1], z = c.center[2] - p[2];
            r = std::max(r, sqrtf(x * x + y * y + z * z) + c.radius);
        }
        memcpy(e.center, p, 12); e.radius = r;
    }
}

std::string WorldView::Memory() const {
    auto mb = [](size_t b) { return std::to_string(b >> 20); }; size_t sub = 0, rtw = 0, gc = 0;
    for (auto& m : models_) { sub += sizeof m + m.path.capacity() + m.name.capacity() + m.subs.capacity() * sizeof(WorldSubmesh); rtw += m.rtPos.capacity() * 4 + m.rtUv.capacity() * 4 + m.rtIdx.capacity() * 4; }
    for (auto& g : grassCache_) gc += g.m.capacity() * 4;
    return "entities " + mb(ents_.capacity() * sizeof(WorldEntity)) + " instances " + mb(insts_.capacity() * sizeof(WorldInstance)) + " sources " + mb(src_.capacity() * sizeof(WorldEntitySrc)) + " lists " + mb((kidStart_.capacity() + kids_.capacity() + roots_.capacity() + cellRoots_.capacity() + cellStart_.capacity()) * 4) +
        " fades " + mb([&] { size_t n = 0; for (auto& b : fades_) n += b ? sizeof(FadeBlock) : 0; return n; }()) + " models " + mb(sub) + " for rays " + mb(rtw) + " + " + mb(rt::Waiting()) + " grass " + mb(gc + grass_.capacity() * sizeof(GrassBatch));
}

void WorldView::BuildGrid() {
    cellStart_.clear(); cellRoots_.clear(); cellMaxLod_.clear(); gridW_ = gridH_ = 0;
    for (float& b : bandMax_) b = 0;
    const size_t own = roots_.size(), all = own + insts_.size(); if (!all) return;       // every instance is a root
    auto root = [&](size_t k) { return k < own ? roots_[k] : (int)(ents_.size() + (k - own)); };
    struct At { float x, y, lodDist; };
    auto at = [&](size_t k) { if (k < own) { const WorldEntity& e = ents_[roots_[k]]; return At{e.px(), e.py(), e.lodDist}; } const WorldInstance& q = insts_[k - own]; return At{q.pos[0], q.pos[1], q.lodDist}; };
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (size_t k = 0; k < all; k++) { const At e = at(k); lo[0] = std::min(lo[0], e.x); hi[0] = std::max(hi[0], e.x); lo[1] = std::min(lo[1], e.y); hi[1] = std::max(hi[1], e.y); }
    cellSize_ = std::max(128.0f, std::max(hi[0] - lo[0], hi[1] - lo[1]) / 512.0f);
    gridMin_[0] = lo[0]; gridMin_[1] = lo[1];
    gridW_ = (int)((hi[0] - lo[0]) / cellSize_) + 1; gridH_ = (int)((hi[1] - lo[1]) / cellSize_) + 1;
    int cells = gridW_ * gridH_, total = cells * kBands;
    auto slotOf = [&](const At& e) {
        int cx = std::clamp((int)((e.x - gridMin_[0]) / cellSize_), 0, gridW_ - 1);
        int cy = std::clamp((int)((e.y - gridMin_[1]) / cellSize_), 0, gridH_ - 1);
        float l = e.lodDist;
        int b = l < 300 ? 0 : l < 1000 ? 1 : l < 3000 ? 2 : 3;
        return b * cells + cy * gridW_ + cx;
    };
    std::vector<int> count(total + 1, 0);
    cellMaxLod_.assign(total, 0.0f);
    for (size_t k = 0; k < all; k++) {
        const At e = at(k); int c = slotOf(e);
        count[c + 1]++;
        cellMaxLod_[c] = std::max(cellMaxLod_[c], e.lodDist);
        bandMax_[c / cells] = std::max(bandMax_[c / cells], e.lodDist);
    }
    cellStart_.assign(total + 1, 0);
    for (int c = 0; c < total; c++) cellStart_[c + 1] = cellStart_[c] + count[c + 1];
    cellRoots_.assign(all, 0);
    std::vector<int> fill(cellStart_.begin(), cellStart_.end() - 1);
    for (size_t k = 0; k < all; k++) cellRoots_[fill[slotOf(at(k))]++] = root(k);
}

void WorldInstanceBounds(WorldEntity& e, const float* bmin, const float* bmax) {
    float bc[3], ext = 0, sc = 0;
    for (int a = 0; a < 3; a++) { bc[a] = (bmin[a] + bmax[a]) * 0.5f; float d = bmax[a] - bmin[a]; ext += d * d; }
    for (int c = 0; c < 3; c++) sc = std::max(sc, sqrtf(e.m[c] * e.m[c] + e.m[4 + c] * e.m[4 + c] + e.m[8 + c] * e.m[8 + c]));
    for (int r = 0; r < 3; r++) e.center[r] = e.m[r * 4] * bc[0] + e.m[r * 4 + 1] * bc[1] + e.m[r * 4 + 2] * bc[2] + e.m[r * 4 + 3];
    e.radius = std::max(0.5f, 0.5f * sqrtf(ext) * std::max(sc, 0.01f));
}

void WorldView::Derive() {
    ParallelRanges(std::min(src_.size(), ents_.size()), [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
        WorldEntity& e = ents_[i]; const WorldEntitySrc& q = src_[i];
        if (e.hasM) continue;
        float x = q.rot[0], y = q.rot[1], z = q.rot[2], w = q.rot[3];
        float l = sqrtf(x * x + y * y + z * z + w * w); if (l < 1e-6f) { x = y = z = 0; w = 1; l = 1; }
        x /= l; y /= l; z /= l; w /= l;
        if (invertRot) { x = -x; y = -y; z = -z; }
        float R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
        float s[3] = {q.sxy > 0 ? q.sxy : 1, q.sxy > 0 ? q.sxy : 1, q.sz > 0 ? q.sz : 1};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) e.m[r * 4 + c] = R[r][c] * s[c];
            e.m[r * 4 + 3] = q.pos[r];
        }
        float bc[3], ext = 0;
        for (int a = 0; a < 3; a++) { bc[a] = (q.bmin[a] + q.bmax[a]) * 0.5f; float d = q.bmax[a] - q.bmin[a]; ext += d * d; }
        for (int r = 0; r < 3; r++) e.center[r] = e.m[r * 4] * bc[0] + e.m[r * 4 + 1] * bc[1] + e.m[r * 4 + 2] * bc[2] + e.m[r * 4 + 3];
        e.radius = std::max(0.5f, 0.5f * sqrtf(ext) * std::max(s[0], s[2]));
    } });
    if (kidStart_.size() == ents_.size() + 1) BoundParents();      // (not yet linked while a world loads)
}

// the smallest room around the point: rooms overlap where one opens into another
int WorldView::RoomAt(const float p[3]) const {
    int best = -1; float least = FLT_MAX;
    for (size_t i = 0; i < rooms.size(); i++) {
        if (i < roomScript.size() && Gone(roomScript[i])) continue;
        const Room& r = rooms[i]; float vol = 1; bool in = true;
        for (int a = 0; a < 3 && in; a++) {
            const float* m = r.m + a * 4; float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
            in = x >= r.box[a] && x <= r.box[a + 3]; vol *= r.box[a + 3] - r.box[a];
        }
        if (in && vol < least) { least = vol; best = (int)i; }
    }
    return best;
}

void WorldView::SetCamera(float x, float y, float z, float yawDeg, float pitchDeg) {
    cam[0] = x; cam[1] = y; cam[2] = z; yaw = yawDeg * 3.14159265f / 180; pitch = pitchDeg * 3.14159265f / 180;
}

void WorldView::Home() {
    float c[3] = {(min_[0] + max_[0]) / 2, (min_[1] + max_[1]) / 2, std::max(0.0f, min_[2])};
    float ext = std::max(max_[0] - min_[0], max_[1] - min_[1]);
    yaw = 0.8f; pitch = -0.55f;
    float f[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
    float d = std::max(50.0f, ext * 0.45f);
    for (int a = 0; a < 3; a++) cam[a] = c[a] - f[a] * d;
    speed = std::clamp(ext * 0.05f, 20.0f, 400.0f);
}

void WorldView::Frame(const float* mn, const float* mx, float yawDeg, float pitchDeg) {
    float r = 0;
    for (int a = 0; a < 3; a++) { target[a] = (mn[a] + mx[a]) / 2; r += (mx[a] - mn[a]) * (mx[a] - mn[a]); }
    orbitDist = std::max(0.05f, sqrtf(r) / 2 / sinf(kFov / 2) * 0.85f);
    yaw = yawDeg * 3.14159265f / 180; pitch = pitchDeg * 3.14159265f / 180;
}

// mouse and keys: the camera, and a right click
void WorldView::Steer(Shot& shot) {
    const int W = shot.W, H = shot.H;
    shot.topLeft = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##world3d", ImVec2((float)W, (float)H), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();
    // a right click that did not turn the camera
    shot.pick = !orbit && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && io.MouseDragMaxDistanceSqr[1] < 16;
    shot.pickX = (io.MousePos.x - shot.topLeft.x) / W; shot.pickY = (io.MousePos.y - shot.topLeft.y) / H;
    if (orbit) {
        if (active && (ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyShift)) {
            float px = orbitDist * 2 * tanf(kFov / 2) / H;             // metres per pixel at the target
            float r[3] = {sinf(yaw), -cosf(yaw), 0}, u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
            for (int a = 0; a < 3; a++) target[a] += (u[a] * io.MouseDelta.y - r[a] * io.MouseDelta.x) * px;
        } else if (active) {
            yaw -= io.MouseDelta.x * 0.008f;
            pitch = std::clamp(pitch - io.MouseDelta.y * 0.008f, -1.55f, 1.55f);
        }
        if (hovered && io.MouseWheel != 0) orbitDist = std::clamp(orbitDist * powf(0.85f, io.MouseWheel), 0.02f, 5000.0f);
        float d[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
        for (int a = 0; a < 3; a++) cam[a] = target[a] - d[a] * orbitDist;
    } else if (active) {
        yaw -= io.MouseDelta.x * 0.004f;
        pitch = std::clamp(pitch - io.MouseDelta.y * 0.004f, -1.55f, 1.55f);
    }
    shot.fwd[0] = cosf(pitch) * cosf(yaw); shot.fwd[1] = cosf(pitch) * sinf(yaw); shot.fwd[2] = sinf(pitch);
    shot.right[0] = sinf(yaw); shot.right[1] = -cosf(yaw); shot.right[2] = 0;
    if (!orbit && (hovered || active)) {
        if (io.MouseWheel != 0) speed = std::clamp(speed * powf(1.25f, io.MouseWheel), 1.0f, 5000.0f);
        float mul = io.KeyShift ? 4.0f : io.KeyCtrl ? 0.25f : 1.0f, step = speed * mul * io.DeltaTime;
        auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k); };
        for (int a = 0; a < 3; a++) {
            if (key(ImGuiKey_W) || key(ImGuiKey_UpArrow)) cam[a] += shot.fwd[a] * step;
            if (key(ImGuiKey_S) || key(ImGuiKey_DownArrow)) cam[a] -= shot.fwd[a] * step;
            if (key(ImGuiKey_D) || key(ImGuiKey_RightArrow)) cam[a] += shot.right[a] * step;
            if (key(ImGuiKey_A) || key(ImGuiKey_LeftArrow)) cam[a] -= shot.right[a] * step;
        }
        if (key(ImGuiKey_E) || key(ImGuiKey_Space)) cam[2] += step;
        if (key(ImGuiKey_Q)) cam[2] -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_H)) Home();
    }
}

// the matrix and the six planes of what is in view
void WorldView::LookThrough(Shot& shot) {
    float at[3] = {cam[0] + shot.fwd[0], cam[1] + shot.fwd[1], cam[2] + shot.fwd[2]}, up[3] = {0, 0, 1};
    shot.vp = Mul(LookAtRH(cam, at, up), PerspectiveRevRH(kFov, (float)shot.W / shot.H, orbit ? std::clamp(orbitDist * 0.01f, 0.001f, kNear) : kNear, kFar));
    for (int i = 0; i < 6; i++) {
        int col = i / 2; float sgn = (i & 1) ? -1.0f : 1.0f;
        for (int r = 0; r < 4; r++) {
            float c3 = shot.vp.m[r][3];
            shot.planes[i][r] = i < 4 ? c3 + sgn * shot.vp.m[r][col] : (i == 4 ? c3 - shot.vp.m[r][2] : shot.vp.m[r][2]);
        }
        float l = sqrtf(shot.planes[i][0] * shot.planes[i][0] + shot.planes[i][1] * shot.planes[i][1] + shot.planes[i][2] * shot.planes[i][2]);
        for (int r = 0; r < 4; r++) shot.planes[i][r] /= l;
    }
}
