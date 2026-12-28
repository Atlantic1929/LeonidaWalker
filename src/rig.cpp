#include "rig.h"
#include <cmath>
#include <functional>
#include <mutex>

namespace rig {
M4 Mul(const M4& a, const M4& b) { M4 o{}; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) for (int k = 0; k < 4; k++) o[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j]; return o; }
M4 Inverse(const M4& a) {
    M4 o{}; const double d = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]); const double s = fabs(d) > 1e-12 ? 1 / d : 0;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { const int r = (j + 1) % 3, t = (j + 2) % 3, c = (i + 1) % 3, e = (i + 2) % 3; o[i * 4 + j] = (a[r * 4 + c] * a[t * 4 + e] - a[r * 4 + e] * a[t * 4 + c]) * s; }
    for (int j = 0; j < 3; j++) o[12 + j] = -(a[12] * o[j] + a[13] * o[4 + j] + a[14] * o[8 + j]); o[15] = 1; return o;
}
void Skeleton::Add(const std::vector<raw::Bone>& more) {
    std::unordered_map<uint32_t, size_t> here; for (size_t i = 0; i < more.size(); i++) here.emplace(more[i].hash, i);
    std::function<int(size_t, int)> put = [&](size_t i, int deep) -> int {
        const raw::Bone& b = more[i]; if (auto k = at.find(b.hash); k != at.end()) return k->second; if (deep > 200) return -1;
        int on = -1; if (b.parent >= 0 && b.parent < (int)more.size()) on = put(b.parent, deep + 1); else if (auto k = at.find(b.attach); k != at.end()) on = k->second; else if (auto h = here.find(b.attach); h != here.end() && h->second != i) on = put(h->second, deep + 1);
        Bone n; n.name = b.name; n.parent = on; for (int k = 0; k < 16; k++) n.world[k] = b.local[k]; if (on >= 0) n.world = Mul(n.world, bones[on].world);
        at.emplace(b.hash, (int)bones.size()); bones.push_back(std::move(n)); return (int)bones.size() - 1;
    };
    for (size_t i = 0; i < more.size(); i++) put(i, 0);
}
int Skeleton::Find(const char* name) const { for (size_t i = 0; i < bones.size(); i++) if (bones[i].name == name) return (int)i; return -1; }
bool Skeleton::Wrist(M4& move) {
    const int root = Find("Watch_Root"), to = Find("Watch_L_Wrist"); if (root < 0 || to < 0) return false; if (bones[root].parent == to) return false; move = Mul(Inverse(bones[root].world), bones[to].world);
    for (size_t i = 0; i < bones.size(); i++) { int k = (int)i; for (int d = 0; k >= 0 && k != root && d < 200; d++) k = bones[k].parent; if (k == root) bones[i].world = Mul(bones[i].world, move); }
    bones[root].parent = to; return true;
}
const Skeleton& Main(rpf9::Archives& a, bool man) {
    static std::mutex m; static Skeleton s[2]; std::lock_guard<std::mutex> l(m); Skeleton& o = s[man]; if (!o.bones.empty()) return o;
    rpf9::Entry e; auto d = a.Read(man ? "packs/packs/base/models/metaped_fragments/ambient_malebody" : "packs/packs/base/models/metaped_fragments/ambient_femalebody", &e);
    const rpf9::Resource r(std::move(d), e.system); o.Add(raw::Bones(r, r.must(0x18))); return o;
}
}
