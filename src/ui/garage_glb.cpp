#include "garage_glb.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>

namespace garage {
bool SaveGlb(const std::wstring& path, const std::string& name, const std::vector<WorldPart>& parts, const std::vector<std::pair<int, std::string>>& from, const std::vector<float>& table, std::string& said) {
    std::vector<uint8_t> bin; std::string views, accessors, materials, meshes, nodes, kids; int nv = 0, na = 0, nm = 0, nn = 0; char b[700]; std::map<int, int> made;
    auto view = [&](const void* p, size_t n, int target) { while (bin.size() % 4) bin.push_back(0); snprintf(b, sizeof b, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu,\"target\":%d}", nv ? "," : "", bin.size(), n, target); views += b; bin.insert(bin.end(), (const uint8_t*)p, (const uint8_t*)p + n); return nv++; };
    // number: of the game's table; -1: another surface (lamps, signs); -2: glass
    auto material = [&](int number) {
        auto [it, fresh] = made.try_emplace(number, nm); if (!fresh) return it->second; nm++; if (materials.size()) materials += ",";
        if (number < 0) { materials += number == -2 ? "{\"name\":\"glass\",\"alphaMode\":\"BLEND\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.05,0.06,0.06,0.35],\"metallicFactor\":0,\"roughnessFactor\":0.05}}" : "{\"name\":\"other\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.5,0.5,0.5,1],\"metallicFactor\":0,\"roughnessFactor\":0.5}}"; return it->second; }
        const float* m = &table[(size_t)number * 40]; const bool ramp = m[0] < 0; float c[3]; for (int k = 0; k < 3; k++) c[k] = ramp ? 0.03f : m[k];       // a ramp's colours are in a texture
        snprintf(b, sizeof b, "{\"name\":\"material_%d\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[%.4f,%.4f,%.4f,1],\"metallicFactor\":%.3f,\"roughnessFactor\":%.3f}", number, c[0], c[1], c[2], std::clamp((m[4] + m[5]) / 2, 0.0f, 1.0f), std::clamp((m[6] + m[7]) / 2, 0.0f, 1.0f)); materials += b;
        if (m[3] > 0) { snprintf(b, sizeof b, ",\"extensions\":{\"KHR_materials_clearcoat\":{\"clearcoatFactor\":%.3f,\"clearcoatRoughnessFactor\":%.3f}}", std::clamp(m[3], 0.0f, 1.0f), std::clamp(m[12], 0.0f, 1.0f)); materials += b; } materials += "}"; return it->second;
    };
    for (size_t i = 0; i < parts.size();) {
        size_t e = i; while (e < parts.size() && from[e].first == from[i].first) e++; std::string prims;
        for (size_t k = i; k < e; k++) {
            const WorldPart& p = parts[k]; const size_t n = p.pos.size() / 3; if (!n || p.idx.empty()) continue; const bool numbered = p.plain && p.vehicleMaps[0] && p.tint.size() >= n * 4 && table.size() >= 256 * 40;
            std::map<int, std::vector<uint32_t>> by; for (size_t t = 0; t + 2 < p.idx.size(); t += 3) { auto& l = by[numbered ? p.tint[p.idx[t] * 4 + 3] : p.bucket == 1 ? -2 : -1]; l.insert(l.end(), &p.idx[t], &p.idx[t] + 3); }
            std::vector<float> P(n * 3), N(n * 3); float lo[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, hi[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
            for (size_t v = 0; v < n; v++) {                                                  // Y is up in the file
                const float *a = &p.pos[v * 3], *c = &p.nrm[v * 3], q[3] = {a[0], a[2], -a[1]}, r[3] = {c[0], c[2], -c[1]}, l = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                for (int j = 0; j < 3; j++) { P[v * 3 + j] = q[j]; N[v * 3 + j] = l > 1e-9f ? r[j] / l : j == 1; lo[j] = std::min(lo[j], q[j]); hi[j] = std::max(hi[j], q[j]); }
            }
            const int vP = view(P.data(), P.size() * 4, 34962), vN = view(N.data(), N.size() * 4, 34962), p0 = na; const bool uv = p.uv.size() >= n * 2; const int vU = uv ? view(p.uv.data(), n * 8, 34962) : -1;
            snprintf(b, sizeof b, "%s{\"bufferView\":%d,\"componentType\":5126,\"count\":%zu,\"type\":\"VEC3\",\"min\":[%.7g,%.7g,%.7g],\"max\":[%.7g,%.7g,%.7g]},{\"bufferView\":%d,\"componentType\":5126,\"count\":%zu,\"type\":\"VEC3\"}", na ? "," : "", vP, n, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], vN, n); accessors += b; na += 2;
            if (uv) { snprintf(b, sizeof b, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%zu,\"type\":\"VEC2\"}", vU, n); accessors += b; na++; }
            for (auto& [number, l] : by) {
                double way = 0; for (size_t t = 0; t + 2 < l.size(); t += 3) { const float *a = &P[l[t] * 3], *c = &P[l[t + 1] * 3], *d = &P[l[t + 2] * 3], *q = &N[l[t] * 3]; for (int j = 0; j < 3; j++) { const int s = (j + 1) % 3, y = (j + 2) % 3; way += ((c[s] - a[s]) * (d[y] - a[y]) - (c[y] - a[y]) * (d[s] - a[s])) * q[j]; } }
                if (way < 0) for (size_t t = 0; t + 2 < l.size(); t += 3) std::swap(l[t + 1], l[t + 2]);
                const int vI = view(l.data(), l.size() * 4, 34963); snprintf(b, sizeof b, ",{\"bufferView\":%d,\"componentType\":5125,\"count\":%zu,\"type\":\"SCALAR\"}", vI, l.size()); accessors += b; const int mat = material(number);
                snprintf(b, sizeof b, "%s{\"attributes\":{\"POSITION\":%d,\"NORMAL\":%d", prims.empty() ? "" : ",", p0, p0 + 1); prims += b; if (uv) { snprintf(b, sizeof b, ",\"TEXCOORD_0\":%d", p0 + 2); prims += b; } snprintf(b, sizeof b, "},\"indices\":%d,\"material\":%d}", na++, mat); prims += b;
            }
        }
        if (!prims.empty()) { std::string n = from[i].second; for (char& c : n) if (c == '"' || c == '\\') c = '_'; meshes += (nn ? ",{\"name\":\"" : "{\"name\":\"") + n + "\",\"primitives\":[" + prims + "]}"; snprintf(b, sizeof b, "%d", nn); nodes += (nn ? ",{\"name\":\"" : "{\"name\":\"") + n + "\",\"mesh\":" + b + "}"; kids += (nn ? "," : "") + std::string(b); nn++; }
        i = e;
    }
    if (!nn) { said = "There is nothing to save."; return false; } while (bin.size() % 4) bin.push_back(0);
    std::string js = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"LeonidaWalker\"},\"extensionsUsed\":[\"KHR_materials_clearcoat\"],\"scene\":0,\"scenes\":[{\"nodes\":[" + std::to_string(nn) + "]}],\"nodes\":[" + nodes + ",{\"name\":\"" + name + "\",\"children\":[" + kids + "]}],\"meshes\":[" + meshes + "],\"materials\":[" + materials + "],\"accessors\":[" + accessors + "],\"bufferViews\":[" + views + "],\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}]}";
    while (js.size() % 4) js += ' ';
    FILE* o = _wfopen(path.c_str(), L"wb"); if (!o) { said = "Could not write the file."; return false; }
    const uint32_t head[5] = {0x46546C67, 2, (uint32_t)(28 + js.size() + bin.size()), (uint32_t)js.size(), 0x4E4F534A}, second[2] = {(uint32_t)bin.size(), 0x004E4942};
    bool ok = fwrite(head, 1, 20, o) == 20 && fwrite(js.data(), 1, js.size(), o) == js.size() && fwrite(second, 1, 8, o) == 8 && fwrite(bin.data(), 1, bin.size(), o) == bin.size(); ok = !fclose(o) && ok;
    snprintf(b, sizeof b, "Saved: %d pieces, %d materials, %.1f MB", nn, nm, (28 + js.size() + bin.size()) / 1048576.0); said = ok ? b : "Could not write the file."; return ok;
}
}
