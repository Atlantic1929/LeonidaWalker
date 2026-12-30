// What the steps of one picture hand on to each other (WorldView::Draw, draw.cpp), and what they share
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <xmmintrin.h>

#include "imgui.h"
#include "atlas.h"
#include "math3d.h"
#include "parallel.h"
#include "perf.h"
#include "world_view.h"

template <class T> static void SafeRelease(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
#define REL(T, p) SafeRelease<T>(*(void**)&(p))

const float kFov = 1.0f, kNear = 0.4f, kFar = 40000.0f;
const size_t kModelBudget = (size_t)1536 << 20;

// constant buffer 0 of the world's shaders (shaders/world/inputs.hlsl)
struct CB {
    M4 viewProj;
    float cam[4];       // xyz camera, w fog density
    float sun[4];
    float params[4];    // x textured, y alpha (1 cut-out, 2 blend, 3 blend x vertex alpha), z wire pass, w water
    float sky[4];
    float mat[4];       // x how far the mask's alpha holds the palette colour back (-1: no palette rule), y its sharpening
    float one[28];      // the material's constants: from colour2 to shineHow of the shader
};
struct LineVert { float p[3]; uint32_t c; };
struct Inst { float r[12]; float fade; uint32_t tint; };   // fade: 0 drawn, (0,1] fading in, [-1,0) fading out;
                                                         // tint: RGBA8 colour x albedo by its a (grass), 0 none
const int kLineCap = 65536;
const UINT kStride = 64;     // model vertex: position, normal, uv, RGBA8 blend weights, SNORM8 tangent, uv1, RGBA8 tint, uv2, tint off
const size_t kVF = kStride / 4;
inline const WorldSubmesh kPlain{};        // the material constants of what has no material

bool CompileShader(const char* src, const char* entry, const char* target, ID3DBlob** out);      // pipeline.cpp
float FlowTime();                          // noise.cpp: seconds the flowing water has run
void AddBox(std::vector<LineVert>& v, const WorldEntity& e, const WorldEntitySrc* q, uint32_t c);      // lines.cpp

// what choosing needs of an entity or an instance
struct WorldView::Seen { int i; const WorldEntity* e; const WorldInstance* q; float x, y, z, radius, lodDist, nearDist; int model, lodLevel; };
// one that is near enough to be drawn; seen: in view
struct WorldView::Chosen { int i; float d; int model; float radius; int16_t lodLevel; bool seen; };

struct WorldView::Shot {
    // the view
    int W = 0, H = 0; ImVec2 topLeft; uint32_t stamp = 0; double now = 0;      // stamp: the frame's number, as Fade::seen keeps it
    float fwd[3], right[3], planes[6][4]; M4 vp;
    bool pick = false; float pickX = 0, pickY = 0;                             // a click, 0..1
    // choosing (src/world)
    std::vector<std::pair<int, float>> stack; std::vector<Chosen> chosen; std::vector<int> instead;      // instead: parents back for a child that is missing, whole at once
    std::vector<int> casters, above;       // entities that may cast ray traced shadows (near, not tiny); over the ground near the camera
    std::vector<std::pair<float, int>> want;                                    // models to ask for, by load order
    bool wantCasters = false, texGate = false, rainAdded = false; size_t spans = 0;
    float fadeStep = 0, fadeTime = FadeSeconds();
    // what is drawn
    std::vector<std::pair<int, int>> inst;                                      // (model, entity); below 0: plants[-1 - entity]
    std::vector<Inst> plants;
    struct Lod { uint8_t level; uint16_t change; };
    static inline std::vector<Lod> lods;                                        // of each of inst
    static inline std::vector<int> fading;                                      // how many of the instances before k do
    std::vector<LineVert> lines;
    struct Wet { size_t k, e; int model, sub; };
    std::vector<Wet> cables, wet;          // power lines; water surfaces, drawn last: they show what is under them
    // drawing (src/render)
    ID3D11RenderTargetView *oldRtv = nullptr, *targets[2] = {}; ID3D11DepthStencilView* oldDsv = nullptr; D3D11_VIEWPORT viewport = {}, oldVp = {}; UINT nTargets = 1, nvp = 1;
    const float* backdrop = nullptr; float sun[3];
    bool meter = false, cornersOn = false, glossOn = false, waterPass = false; float bloomShare = 0, aroundGain = 1, aroundLeast = -11; Occlusion::View corners = {};
    // the constants set last
    void* boundCb = nullptr;
    const float* one = kPlain.one;         // the material constants Constants() passes on
    float fine = 0;                        // ... close-up detail: 0 none, 1 on, 2 on with the material map bound

    static float FadeSeconds() { static const float s = [] { const char* v = getenv("TTPF_FADE_SECONDS"); float f = v ? (float)atof(v) : 0; return f > 0 ? f : 0.5f; }(); return s; }      // testing aid: a slower fade
};

inline WorldView::Seen WorldView::Look(int i) const {
    const size_t placed = ents_.size();
    if ((size_t)i < placed) { const WorldEntity& e = ents_[i]; return Seen{i, &e, nullptr, e.px(), e.py(), e.pz(), e.radius, e.lodDist, e.nearDist, e.model, e.lodLevel}; }
    const WorldInstance& q = insts_[i - placed]; return Seen{i, nullptr, &q, q.pos[0], q.pos[1], q.pos[2], q.radius, q.lodDist, q.nearDist, q.model, 6};
}
inline float WorldView::Distance(const Seen& e) const {
    float dx = e.x - cam[0], dy = e.y - cam[1], dz = e.z - cam[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
inline bool WorldView::Casts(const Shot& shot, const Seen& e, float d) const { return shot.wantCasters && e.model >= 0 && d <= rtDistance + e.radius && !(e.radius > 0 && e.radius < d * 0.004f); }
