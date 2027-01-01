// Streaming world viewer: map entities placed by their map data, drawn with GTA's LOD rule
// (an entity is drawn when the camera is within its lodDist, unless it has children and the camera is
// within its childLodDist, where its children take over). Models are asked for nearest first and kept
// in a GPU cache with a memory budget; equal models are drawn instanced.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "clouds.h"
#include "cloth.h"
#include "rain.h"
#include "ocean.h"
#include "shore.h"
#include "wind.h"
#include "sky.h"
#include "lamps.h"
#include "ao.h"
#include "bloom.h"
#include "effects.h"
namespace world_index { struct Windows; struct Groups; }

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

// A placed entity. Position = m's translation.
struct WorldEntity {
    float m[12];                             // 3x4 rows: world = m * (x, y, z, 1)
    float center[3], radius;                 // bounds sphere (world)
    float lodDist, childLod;
    float nearDist = 0;                      // batch LODs: drawn only beyond the detailed model's lodDist
    int model, parent, children;
    int16_t lodLevel;                        // 0 HD .. 5, 6 = instance (rock, plant)
    bool hasM = false;                       // instances come with their own matrix
    bool inside = false;                     // belongs to a building's interior
    uint8_t script = 0;                      // 0: always there; else Groups::Mark: 1 when a script of the game loads its group, 2 from the start
    uint16_t group = 0;                      // 1 + the place of that group's name (or of its room's set) in world_index::Groups
    float px() const { return m[3]; } float py() const { return m[7]; } float pz() const { return m[11]; }
};
// what the matrix of a placed (non-instance) entity is made from: kept to rebuild it when invertRot changes
struct WorldEntitySrc {
    float pos[3], rot[4], sxy, sz, bmin[3], bmax[3];
};
// The map has ~26 million instances (rocks, plants, small props): each keeps only what choosing it needs. Its matrix is read
// from the index file, which stays mapped (InstanceFile), once it is drawn.
struct WorldInstance {
    float pos[3], radius, lodDist, nearDist, reach;      // reach: a model's radius times this bounds it
    int model;
};
struct InstanceFile {
    static constexpr size_t kRecord = 80;    // world_index: 12 floats (3x4, the 3x3 transposed), lodDist, box 2 x 3, model
    std::shared_ptr<void> held;              // keeps the records there
    const uint8_t* rec = nullptr;
    std::vector<uint32_t> which;             // the record of each instance; empty: all of them, in order
    void Read(size_t i, float m[12], float box[6]) const;
};
// an instance's bounds from its matrix and archetype box
void WorldInstanceBounds(WorldEntity& e, const float* bmin, const float* bmax);
inline float MatrixReach(const float* m) { auto col = [&](int c) { return fabsf(m[c]) + fabsf(m[4 + c]) + fabsf(m[8 + c]); }; return std::max({col(0), col(1), col(2)}); }

struct WorldSubmesh {

    uint32_t first, count; uint64_t diffuse; uint64_t layers[4]; int blend;   // blend: 0 none, 1 terrain layers, 2 paint
    uint64_t normals[4];                                                      // normal maps (one, or one per terrain layer)
    float one[32] = {1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -0.3f};   // material constants, laid out as one0..one3 of the shader
    float mirrored = 0.04f;               // what it mirrors that is no metal
    uint64_t metalMap = 0, metalMap1 = 0;                                                    // r metalness, g roughness; metalMap1: of a second layer
    uint64_t overlay = 0;                                                     // plain diffuse: grime / advert layer (uv1)
    bool overlayMode = false;                                                 // that layer is an "overlay" blend, not a mix
    uint64_t maskTex = 0;                                                     // its alpha holds the palette colour back
    uint64_t river[2] = {};                                                   // a tile of a river: where its water flows and its slopes; how rough it is, its foam
    uint64_t scum[6] = {};                                                    // what floats on water (flow 4; diffuse: its mask): colours and normal maps of its layers
    float tintMasked = -1, tintSharpen = 0;                                   // ... this far (-1: material does not say)
    uint64_t noise = 0;                                                       // terrain: lookup texture (weights of layers 0..2)
    uint64_t heights = 0;                                                     // one texture with depth: its heights (blue)
    uint64_t farMaps[3] = {};                                                 // far ground: its gloss, that of a second layer, how much light comes through that
    uint64_t thinMap = 0;                                                     // far ground: how much light comes through (green); signs: how much goes back (red)
    uint64_t tintTex = 0, tintBump = 0;                                       // terrain: tint texture, the relief that goes with it
    uint64_t mats[4] = {};                                                    // terrain: material map per layer
    int level = 0;                        // which level of detail it belongs to
    bool twoLayer = false;                // paint: two-layer rule (terrainCb holds its constants)
    uint64_t glowMap = 0, glowScreen = 0, glowOver = 0; void* glowCb = nullptr;      // a surface that shines (owned by WorldView::vehicleCbs_)
    float raised = 0;                     // terrain raised by its heights near the camera: how fine (0: not)
    void* terrainCb = nullptr;            // terrain: its material constants (owned by WorldView::terrainCbs_)
    bool fade = false;                                                        // always blended (leaf litter)
    bool valpha = false;                                                      // blended by vertex alpha too (weights r)
    bool adecal = false;                                                      // layered decal (base layer alpha)
    int bucket = -1;                                                          // the game's draw class: 0 solid, 1 see-through, 2 decal, 3 cut out
    uint64_t sdf = 0;                                                         // sign lettering: glyph distance field (uv)
    void* detailCb = nullptr;             // close-up detail constants (owned by WorldView::detailCbs_), null: none
    bool hidden = false;                                                      // switched off in the model viewer
    bool plain = false;                   // no texture: coloured by vertex (vehicle props)
    bool imposter = false;                // a far plant: one card, pictures from 64 sides (one: centre, radius, up axis; mats[0]: chroma)
    bool noShadow = false;                // casts none: a plant in the place of its card
    bool cable = false;                   // a power line: a strip the vertex shader gives its width (one: CABLE_CONSTANTS)
    float mid[3] = {};                    // flow 5 (a lens or a window): its middle
    bool water = false;                   // a water surface: one = scattering, extinction per metre (0: the world's map)
    uint64_t matMaps[2] = {};             // paint of three or four layers: material maps of layers 2 and 3 (mats: colour, mask, colour, mask)
    void* vehicleCb = nullptr;            // vehicle props: their materials (owned by WorldView::vehicleCbs_)
    uint64_t livery[6] = {}; bool liveried = false, faint = false; uint64_t dirt[2] = {}, sticker[2] = {};     // a sticker on it: see WorldPart
    uint64_t vehicleMaps[4] = {};         // ... ramp position, metalness / roughness / shade, two wear masks
    int flow = 0;                         // flowing water: 2 stream, 3 waterfall, 4 what floats on water (terrainCb holds its constants)
    bool tied = false;                    // (some of) it hangs on sheets of cloth
    void* swayCb = nullptr;               // a part of a plant that moves in the wind (owned by WorldView::vehicleCbs_): how its leaves flutter
    void* roomCb = nullptr; uint64_t roomMaps[3] = {};      // glass with a room behind it (owned by WorldView::vehicleCbs_): colours and light of its walls (cubes), furniture
};
struct WorldModel {
    std::string path, name;
    std::string sign;            // texts the map puts on it (JSON)
    int drawable = -1;
    bool batch = false;          // a batch LOD (x_batchlod / y_batch_slod): unloaded soon after it stops drawing
    bool imposter = false;       // a far plant's card
    bool foliage = false;        // used by grass batches: alpha-tested, never in the blended pass
    enum { None, Requested, Loaded, Failed } state = None; bool empty = false;      // empty: read, but holds nothing to draw (state Failed too)
    void* vb = nullptr; void* ib = nullptr; void* roomVb = nullptr;      // roomVb: 16 bytes a vertex, where a part has rooms
    void* bones = nullptr;       // a plant that bends in the wind: how (Wind::Bones); cloth: what each corner hangs on
    std::shared_ptr<const cloth::Model> cloth;
    std::vector<WorldSubmesh> subs;
    size_t bytes = 0; uint64_t lastUse = 0;
    uint64_t keep = 0;           // last frame a group of details needed it to be there, drawn or not: not unloaded meanwhile
    uint64_t LastNeed() const { return lastUse > keep ? lastUse : keep; }
    int lod = 0;
    int levels = 1; float until[4] = {};      // levels of detail (WorldSubmesh::level), each drawn up to so many metres away
    bool texReady = false;     // its textures are uploaded, at least their small versions (or failed, or it waited kTexWait)
    uint64_t texFrame = 0;     // when that was looked up
    float nearAt = 0, pixels = 0; uint64_t nearFrame = 0;   // nearest entity drawn with it this frame and its size on the screen
    double loadTime = 0;       // when its mesh arrived (seconds, ImGui clock)
    float radius = 0;      // half diagonal of the model's own bounds (entities without an archetype box use it)
    // ray tracing: positions and indices kept until the textures say which parts are opaque, then its structure
    // (it outlives the mesh while the model is near enough to cast a shadow into view: castUse)
    uint64_t castUse = 0;
    uint64_t rt = 0; bool rtPending = false; uint64_t loadFrame = 0;
    std::vector<float> rtPos, rtUv; std::vector<uint32_t> rtIdx;      // rtUv: where the picture lies that cuts a part out
};

// one part of a model as native_mesh.cpp describes it
struct WorldPart {
    int level = 0;
    std::vector<float> pos, nrm, uv, uv1, uv2; std::vector<uint32_t> idx; bool hasUV = false; uint64_t diffuse = 0, overlay = 0, noise = 0;   // uv1: layer tiling (terrain)
    uint64_t layers[4] = {};             // terrain blend: four colour layers ...
    std::vector<uint32_t> tied; std::shared_ptr<const cloth::Model> cloth;            // hangs on sheets that move: cloth::Tie, three numbers a vertex
    std::vector<float> swayK, bones; std::vector<uint8_t> sway;      // wind: how leaves flutter; how the plant bends (first part only); four bytes a vertex: branch, leaf, how freely, 0
    std::vector<uint8_t> weights;        // ... and per vertex RGBA8 weights of layers 1..3
    bool paint = false;                  // layers = clean paint, weathered paint, mask (no weights)
    bool twoLayer = false;               // paint by the game's own two-layer rule: its constants are in terrain[],
                                         // weights = layer 1 + palette colour 0, tint = palette colour 1 + dirt
    bool overlayMode = false;
    float one[32] = {1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -0.3f};   // material constants (see WorldSubmesh)
    float mirrored = 0.04f;               // what it mirrors that is no metal

    uint64_t metalMap = 0, metalMap1 = 0;               // r metalness, g roughness; metalMap1: of a second layer
    uint64_t maskTex = 0; float tintMasked = -1, tintSharpen = 0;   // palette colour held back by a mask's alpha
    uint64_t river[2] = {}, scum[6] = {};              // see WorldSubmesh
    bool detail = false; float detailK[32] = {}; uint32_t detailTable[16] = {};                   // close-up detail, laid out as cbuffer D of the shader
    bool fade = false;                   // overlay (leaf litter): always blended, by its weights' r (colour0.a)
    bool valpha = false;                 // weights' r = opacity (colour0.a), used when the part is blended
    bool adecal = false;                 // layered decal: blended by its base layer's alpha
    int bucket = -1;                     // the game's draw class
    bool plain = false;                  // no texture: its weights' gba are its colour (vehicle props)
    uint64_t glowMap = 0, glowScreen = 0, glowOver = 0; float glow[16] = {};      // (the last four: how the picture over the screen slides, how it is laid on, 1: there is one, + 2: the vertices have a colour)
         // shines: colour, cd/m2; power, view exponent; uv set (2: the first, and a screen), turn, cd/m2 by day (-1: the same)
    std::vector<float> vehicle;          // vehicle props: 10 x 4 numbers a material (cbuffer V of the shader); weights' gba
    std::vector<float> sheets; std::vector<uint8_t> panel;          // a part of a vehicle: its second to fourth texture coordinates, its panels' numbers (for stickers)
    uint64_t sticker[2] = {};            // a sticker on it (by uv1): picture, gloss; its colours are in terrain[]
    uint64_t livery[6] = {}; bool liveried = false, plate = false, faint = false, advert = false;      // faint: blended by the alpha of its paint; plate: a number plate; two liveries (by uv1, uv2): lower and upper mask, picture
    int tyre = 0;                        // 1: a tread, 2: the wall of a tyre
    uint64_t dirt[2] = {};               // ... its pictures of dirt and of what rain drew into it
    uint64_t vehicleMaps[4] = {};        // = where it wears, tint's a = the material's number
    bool cable = false;                  // a power line
    bool imposter = false;
    bool noShadow = false;
    bool water = false; int flow = 0;    // flow: 2 or 3, 5 a lens or a window; its constants in terrain[]
    uint64_t sdf = 0;                    // sign lettering: glyph distance field that cuts the part out (uv)
    uint64_t normals[4] = {};            // normal maps ...
    std::vector<int8_t> tangents;        // ... and per vertex SNORM8 tangent (xyz, w = handedness)
    std::vector<int8_t> first;           // ... of the first texture coordinates, where the other belongs to the second
    std::vector<uint8_t> tint;           // terrain: per vertex RGBA8 paint colour (sRGB), a: vertex weights 1, lookup texture 0
    std::vector<uint8_t> tintOff;        // terrain: per vertex, how far the tint texture is kept off
    uint64_t tintTex = 0, tintBump = 0, thinMap = 0, heights = 0, farMaps[3] = {};
    uint64_t mats[4] = {};               // terrain: material map per layer (blue: height, alpha: how far paints take);
                                         // three- and four-layer paint: colour, mask of layer 2, of layer 3
    uint64_t matMaps[2] = {};            // ... and their material maps
    float terrain[96] = {};              // terrain: material constants, laid out as cbuffer T of the shader
    std::vector<uint8_t> room; float roomK[24] = {}; uint64_t roomMaps[3] = {};      // a room behind the glass: tangent, colour2, texcoord3 per vertex; cbuffer R
};

// something under the cursor when the right button was clicked (kept as it was then: models come and go)
struct WorldHit {
    int model = -1, entity = -1;         // entity -1: a grass batch's plant
    float m[12], mn[3], mx[3];           // its matrix, the drawn mesh's own bounds
    float pos[3], dist = 0;              // point hit
    bool soft = false;                   // decal, grass: see-through, chosen only when nothing solid is there
    int sub = 0, subs = 0, tris = 0, verts = 0, lod = 0, blend = 0; size_t bytes = 0; uint64_t tex = 0;
};

struct PackedMesh {
    std::vector<float> vb, rtPos, rtUv; std::vector<uint32_t> ib, first; void *gvb = nullptr, *gib = nullptr, *groom = nullptr, *gbones = nullptr;        // ib: afterwards only what rtPos (of the first level of detail) needs; first: of each part
    std::shared_ptr<const cloth::Model> cloth;
    float radius = 0; int levels = 1; size_t bytes = 0;
    PackedMesh() = default; PackedMesh(const PackedMesh&) = delete; ~PackedMesh();
};
std::unique_ptr<PackedMesh> PackMesh(ID3D11Device* dev, std::vector<WorldPart>& parts, const float* until, bool rays);

class WorldView {
public:
    void Init(ID3D11Device* dev, ID3D11DeviceContext* ctx);
    void Shutdown();
    void Adopt(WorldView& built);        // takes the world set in another view (built on a thread), keeping this one's device
    // src: one per entity. Entity numbers go on after them with the instances
    void SetWorld(std::vector<WorldEntity>&& ents, std::vector<WorldEntitySrc>&& src, std::vector<WorldModel>&& models,
                  const float* mn, const float* mx, std::vector<WorldInstance>&& insts = {}, InstanceFile&& file = {});
    void Clear();
    bool empty() const { return ents_.empty() && insts_.empty(); }
    // grass batches (<index>.grass): mapped, decoded near the camera. After SetWorld.
    bool SetGrassFile(const std::wstring& path);
    void KeepGrass(const std::vector<float>& boxes);      // only batches in these areas (x0, y0, x1, y1 each); none: all
    size_t grassBatches() const { return grass_.size(); }

    void Draw(float w, float h);           // input, visibility, rendering
    int NextRequest();                     // nearest visible model not loaded yet (marks it Requested), or -1
    void OnMesh(int model, std::vector<WorldPart>&& parts, int lod, const float* until = nullptr, std::unique_ptr<PackedMesh> made = nullptr);      // until: the distances of the levels of detail, 4
    void OnFailed(int model);
    void Unrequest(int model);             // a request that will not be answered (its loader stopped): ask again later
    void Home();                           // camera above the middle of the area, looking down at it
    void SetCamera(float x, float y, float z, float yawDeg, float pitchDeg);

    std::vector<WorldModel>& models() { return models_; }
    size_t entityCount() const { return ents_.size() + insts_.size(); }
    WorldEntity Entity(int i) const;        // an instance's with all that follows from its record

    // options
    float lodScale = 1.0f, speed = 60.0f; bool modelLevels = !getenv("TTPF_ONE_LEVEL");      // modelLevels: a model's own levels of detail
    bool textured = true, wire = false, showMissing = false, invertRot = true, fog = true;
    // rooms of the interiors: 3 x 4 matrix world -> interior, box, up to two of timecycle.modifiers (-1: none)
    struct Room { float m[12], box[6], mod[2]; };
    std::vector<uint8_t> roomScript;                     // rooms of an interior that scripts load
    std::vector<Room> rooms; int room = -1;              // room: the one the camera is in
    int RoomAt(const float p[3]) const;
    Sky timecycle; float hour = 10; int weather = 0;     // the light: the game's settings, time of day, one of timecycle.names()
    bool water = true;          // sea plane at waterLevel
    // the world's water map (openvi_world.World.water): scattering and extinction, fine and coarse, BC6H blocks
    // the game's noise images (0: 83c6939e, 1: perlinnoise), shared by every view
    static void SetNoise(int which, const uint8_t* data, const std::vector<uint32_t>& levels, int width, int height, int dxgi);
    void SetWaterMap(const uint8_t* data, size_t size, int width, int height);
    bool HasWaterMap() const { return waterMap_[0] != nullptr; }
    bool decals = true;         // soft-alpha parts blended in a second pass
    bool detail = true;         // close-up detail textures
    size_t bulbFirst = 0; std::vector<uint32_t> bulbs;      // entities bulbFirst.. are lamps' bulbs: colour, a 1 outside, 2 in a room
    void SetFarLamps(const void* data, size_t n, size_t stride, size_t start, size_t late);      // world_index::Far, once; the last ones are scripts': there from the start, later
    void DropFarLamps();
    void SetStates(std::shared_ptr<const world_index::Groups> g);      // the same groups, others of them there
    void SetGroups(std::shared_ptr<const world_index::Groups> g);      // after the map and its grass
    std::shared_ptr<const world_index::Groups> groups;
    int scripts = getenv("TTPF_SCRIPTS") ? atoi(getenv("TTPF_SCRIPTS")) : 1; bool roomSets = On("TTPF_ROOM_SETS");      // what the game's scripts load: 0 none, 1 as a new game starts, 2 all; roomSets: read at the map's load
    bool Gone(int mark) const { return mark && mark + scripts < 3; }
    void SetWindows(world_index::Windows&& w); bool HasWindows() const { return !winGroups_.empty(); }      // seen from far, once
    bool HasFarLamps() const { return farSrv_ != nullptr; }
    Occlusion ao; bool aoOn = true; Bloom bloom; Lamps lamps; bool lampsOn = true;     // street lamps, room lamps, lit signs
    Clouds clouds; bool cloudsOn = true;
    effects::Particles particles; bool particlesOn = true;      // falling and splashing water
    Wind wind; bool windOn = true; Ocean ocean; Shore shore;
    Rain rain; bool rainOn = true; bool raining() const { return wet_; }
    float exposureNow = 0;      // what the picture is exposed with
    float studio = 1;           // a lone model: how much light is around it
    std::vector<uint64_t> beams;        // the pictures its lamps throw
    static bool On(const char* n) { const char* v = getenv(n); return v && *v == '1'; }
    bool interiors = true;      // draw what is inside buildings
    float wear = 0.5f;          // vehicle props: how old they look (the game rolls it for each vehicle)
    bool normalMaps = true;     // per-pixel normals where a part has a normal map and tangents
    bool rtShadows = true;      // ray traced sun shadows (Direct3D 12 with DXR 1.1 only)
    float rtDistance = 1500;    // entities further than this cast no shadow
    float waterLevel = 0.0f;
    int finestLevel = 0;                   // do not switch to children finer than this (0 = down to HD)
    bool instances = true;                 // draw instanced rocks / plants
    bool grass = true;                     // grass, weeds and ground debris from the grass batches
    float grassScale = 1.0f;               // x the batches' own fade distances
    int grassDrawn = 0;                    // stats: grass instances drawn last frame
    // stats of the last frame
    float lastMs = 0;                    // CPU time of the last frame
    int holes = 0, holesTex = 0;         // LOD models that should stand in but are not there / wait for their textures
    int grey = 0;                        // parts drawn without their texture (still on its way) in the last frame
    int visible = 0, drawn = 0, waiting = 0, draws = 0, loaded = 0, failed = 0;
    size_t gpuBytes = 0;
    int rtInstances = 0; bool rtActive = false;
    float cpuMs = 0, rtMs = 0;          // time spent in Draw, and in the ray tracing part of it (includes GPU waits)
    int levelCount[8] = {};
    float cam[3] = {0, 0, 100}, yaw = 0.8f, pitch = -0.5f;

    // model viewer: the camera turns around a point instead of flying, over a floor grid
    bool orbit = false, floorGrid = true, allowRt = true;
    float target[3] = {0, 0, 0}, orbitDist = 10;
    void Frame(const float* mn, const float* mx, float yawDeg, float pitchDeg);   // orbit camera: the box fills the view

    // right click (without dragging): everything under the cursor, nearest first; hitSel is the one chosen
    std::vector<WorldHit> hits; int hitSel = -1, picks = 0;      // picks: counts the clicks
    bool pickNew = false;                  // set by a click, for the owner to clear
    float pickAt[2] = {-1, -1};            // testing aid: click here (0..1) once everything in view is loaded

    void Derive();                         // recomputes entity matrices (after invertRot changes)
    void BoundParents();

private:
    // One picture, step by step (render/draw.cpp). Shot: what the steps hand on to each other (render/shot.h)
    struct Shot; struct Seen; struct Chosen; struct Parts; struct Part;
    int viewH_ = 1;                        // height of the picture
    // world_view.cpp, choose.cpp, grass.cpp, pick.cpp: what is in the picture
    void Steer(Shot& shot); void LookThrough(Shot& shot);
    void Choose(Shot& shot);
    void ScanCells(Shot& shot); void WalkTree(Shot& shot); void ChooseRoofs(Shot& shot); void CrossFade(Shot& shot); void ShowChosen(Shot& shot); void FadeOut(Shot& shot); void LogSeenThrough(Shot& shot);
    void ChooseGrass(Shot& shot); void DecodeGrass(size_t b);
    void Click(Shot& shot); void AskForModels(Shot& shot); void SortInstances(Shot& shot);
    Seen Look(int i) const; float Distance(const Seen& e) const; bool InView(const Shot& shot, const Seen& e) const; bool Casts(const Shot& shot, const Seen& e, float d) const;
    void Ask(const Seen& e, float d, float at); void AskAgain(const WorldModel& m) const; bool TexturesReady(Shot& shot, WorldModel& m); void MarkShown(const Shot& shot, int i);
    // light.cpp
    void SetLight(Shot& shot); void UpdateSky(); void WetGround(Sky::Consts& sc); void LightThroughClouds(Sky::Consts& sc); void Expose(Shot& shot, float dark);
    void BindLamps(Shot& shot, Sky::Consts& sc); void PrepareClouds(Shot& shot, const Sky::Consts& sc); void SetGrade(Shot& shot);
    // draw.cpp
    void BeginPicture(Shot& shot); void DrawSky(Shot& shot); void UploadInstances(Shot& shot); void DrawCorners(Shot& shot); void DrawEffects(Shot& shot); void DrawFallingRain(Shot& shot); void DrawClouds(Shot& shot);
    void JoinSamples(Shot& shot); void Tone(Shot& shot); void EndPicture(Shot& shot);
    void Constants(Shot& shot, float textured, float wirePass, float waterPass = 0, float alphaMode = 1, float layered = 0, float normalMode = 0, float masked = -1, float sharpen = 0);
    // solid.cpp, decals.cpp, bind.cpp: Parts, one Part (render/parts.h)
    void DrawSolid(Shot& shot, Parts& parts); void DrawDecals(Shot& shot, Parts& parts); void DrawStickers(Shot& shot, Parts& parts);
    void DrawImposter(Shot& shot, Parts& parts, const Part& p); bool DrawLayered(Shot& shot, Parts& parts, const Part& p, float nmode); void DrawSign(Shot& shot, Parts& parts, const Part& p, ID3D11ShaderResourceView* t);
    void DrawVehicle(Shot& shot, Parts& parts, const Part& p, float nmode, ID3D11ShaderResourceView* ramps); void DrawVertexColours(Shot& shot, Parts& parts, const Part& p, float nmode); void DrawTextured(Shot& shot, Parts& parts, const Part& p, float nmode);
    float BindMask(Shot& shot, const WorldSubmesh& s); void BindDetail(Shot& shot, Parts& parts, const WorldSubmesh& s); bool BindLayers(const WorldSubmesh& s); float BindBlend(const WorldSubmesh& s);
    void BindMetal(Shot& shot, Parts& parts, const WorldSubmesh& s); void BindFar(Shot& shot, Parts& parts, const WorldSubmesh& s); float BindNormals(const WorldSubmesh& s); void BindHeights(Shot& shot, Parts& parts, const WorldSubmesh& s); void UsePs(Parts& parts, void* p); bool BindRoom(Parts& parts, const WorldModel& m, const WorldSubmesh& s); void UnbindRoom();
    // water.cpp, far_lamps.cpp, lines.cpp, shadows.cpp
    void PrepareWater(Shot& shot); void DrawSea(Shot& shot); void DrawWaterParts(Shot& shot); void DrawLenses(Shot& shot); void BindDirt(const WorldSubmesh& s); void DrawCity(Shot& shot); void DrawCables(Shot& shot); void DrawLines(Shot& shot); void TraceShadows(Shot& shot);

    void EnsureTarget(int w, int h);
    void Release();
    bool CreatePipeline();
    void Evict();
public:
    std::string Memory() const;              // testing aid: what its larger parts hold, MB
private:

    ID3D11Device* dev_ = nullptr; ID3D11DeviceContext* ctx_ = nullptr;
    std::vector<WorldEntity> ents_; std::vector<WorldInstance> insts_; InstanceFile file_;
    void MatrixOf(int i, float m[12]) const { if ((size_t)i < ents_.size()) memcpy(m, ents_[i].m, 48); else file_.Read(i - ents_.size(), m, nullptr); }
    int ModelOf(int i) const { return (size_t)i < ents_.size() ? ents_[i].model : insts_[i - ents_.size()].model; }
    std::vector<WorldEntitySrc> src_;
    std::vector<uint8_t> instScript_, grassScript_;      // Groups::Mark: two bits for each record of the file; a byte for each batch
    int InstanceGroup(size_t i) const;
    std::vector<WorldModel> models_;
    std::vector<int> want_;                // models wanted this frame, nearest first
    std::vector<float> wantPrio_;          // their load-order distances
    std::vector<int> kidStart_, kids_;     // children of placed entity i: kids_[kidStart_[i] .. kidStart_[i + 1])
    std::vector<int> roots_;
    // roots bucketed on a 2D grid, so a frame only visits cells whose largest lodDist reaches the camera
    // one grid per lodDist band (so far-reaching SLODs do not make every plant in their cell visited)
    static const int kBands = 4;
    std::vector<int> cellStart_, cellRoots_;   // cell c of band b: index b * gridW_ * gridH_ + c
    std::vector<float> cellMaxLod_;
    float bandMax_[kBands] = {};
    float gridMin_[2] = {0, 0}, cellSize_ = 256.0f;
    int gridW_ = 0, gridH_ = 0;
    void BuildGrid();
    // grass: batch table and records from the mapped file; batches decoded to instance matrices on demand
    struct GrassBatch { float lo[3], hi[3], s0, s1, fadeStart, fadeEnd, lod, orient; int32_t model; uint32_t count; uint64_t first; };
    std::vector<GrassBatch> grass_;
    const uint8_t* grassRec_ = nullptr;
    void *grassFile_ = nullptr, *grassMap_ = nullptr, *grassView_ = nullptr;
    struct GrassCache { std::vector<float> m; uint64_t lastUse = 0; };   // 13 floats an instance: 3x4, tint
    std::vector<GrassCache> grassCache_;
    size_t grassCached_ = 0;               // instances held in grassCache_
    void CloseGrass();
    float min_[3] = {0, 0, 0}, max_[3] = {0, 0, 0};
    uint64_t frame_ = 0;
    int tw_ = 0, th_ = 0, samples_ = 4;
    void *msaaTex_ = nullptr, *msaaRtv_ = nullptr, *depthTex_ = nullptr, *dsv_ = nullptr, *resolveTex_ = nullptr;
    ID3D11ShaderResourceView* srv_ = nullptr;
    void *vs_ = nullptr, *ps_ = nullptr, *layout_ = nullptr, *cb_ = nullptr, *instVb_ = nullptr;
    void *lineVs_ = nullptr, *linePs_ = nullptr, *lineLayout_ = nullptr, *lineVb_ = nullptr;
    void *waterVb_ = nullptr, *waterIb_ = nullptr, *waterInst_ = nullptr;
    void *sampler_ = nullptr, *rsSolid_ = nullptr, *rsWire_ = nullptr, *dsState_ = nullptr, *dsLine_ = nullptr;
    void *blendAlpha_ = nullptr, *blendGlass_ = nullptr, *rsDecal_ = nullptr, *blendCover_ = nullptr, *blendRelief_ = nullptr;   // soft-alpha pass (decals)
    // ray tracing: depth, resolved colour and resolved direct sunlight are Direct3D 12 textures (rt_shadow)
    bool rtTargets_ = false;
    bool evictDue_ = false;
    void* kindPs_[10] = {};      // [2 x kind + solid]: 1 one texture, 2 two layers, 3 terrain, 4 vertex colours; [0] foliage of kind 1
    void *raisedVs_ = nullptr, *raisedHs_ = nullptr, *raisedDs_ = nullptr, *raisedCb_ = nullptr; float raisedNow_[24] = {};      // raised.hlsl
    bool Raise(Shot& shot, const WorldModel& m, const WorldSubmesh& s); void Lower();
    void *rtDepthPs_ = nullptr, *rtDepthRtv_ = nullptr, *rtDepthSrv_ = nullptr;
    void *directMsaa_ = nullptr, *directRtv_ = nullptr, *directRes_ = nullptr, *directMsaaSrv_ = nullptr, *directResRtv_ = nullptr, *msaaSrv_ = nullptr, *sceneRtv_ = nullptr;
    void BindTargets(Shot& shot); bool PictureSoFar(Shot& shot, Parts& parts);
    void *glossTex_ = nullptr, *glossRtv_ = nullptr, *glossSrv_ = nullptr;      // reflectance and roughness of what is solid (surface.hlsl, PO.s)
    void *wideTex_[2] = {}, *wideRtv_[2] = {}, *wideSrv_[2] = {};      // ao.cpp
    std::vector<int> rtPending_;
    // LOD cross-fade (dithered, like GTA): per entity its opacity, the frame it was last chosen to draw, and
    // whether it is in fadeList_ (the entities drawn or still fading out)
    struct Fade { uint32_t seen : 31, in : 1; float a, hold; };      // hold: seconds it stays as it is once no longer chosen
    static constexpr int kFadeBlock = 1024;      // made where something is drawn, gone with the last one in it
    struct FadeBlock { Fade f[kFadeBlock] = {}; int used = 0; };
    std::vector<std::unique_ptr<FadeBlock>> fades_; std::vector<int> fadeList_;
    Fade& FadeOf(int i) { auto& b = fades_[i / kFadeBlock]; if (!b) b = std::make_unique<FadeBlock>(); return b->f[i % kFadeBlock]; }
    // constant buffers, one per combination of pass parameters, written once a frame (instead of a Map per draw)
    struct CbSlot { float key[41]; void* buf; uint64_t frame; };
    std::vector<CbSlot> cbs_; std::unordered_multimap<uint64_t, int> cbAt_;      // by a hash of the key
    struct TerrainKey { float v[96]; bool operator<(const TerrainKey& o) const { return memcmp(v, o.v, sizeof v) < 0; } };
    std::map<TerrainKey, void*> detailCbs_; void* noDetailCb_ = nullptr;   // the same for close-up detail
    std::map<std::vector<float>, void*> vehicleCbs_; void* neutral_ = nullptr;     // materials of vehicle props; a grey texel
    void* detailNoise_ = nullptr;              // smooth noise that picks between its two shifted samples
    std::map<TerrainKey, void*> terrainCbs_;   // constant buffers of terrain materials, shared by their parts
    void PrepareRt();
    void MakeDetailNoise();
    void *roomPs_[3] = {}, *roomVs_ = nullptr, *roomLayout_ = nullptr;      // kindPs_ 0 .. 2 with a room behind the glass
    void* foliagePs_ = nullptr;                // trees, grass: the game's dither pattern, per sample
    void *lensPs_ = nullptr, *blendLens_ = nullptr, *flowPs_ = nullptr, *scumPs_ = nullptr, *shoreVs_ = nullptr; bool shoreOn_ = false;
    void *partPs_ = nullptr, *partVs_ = nullptr, *partCb_ = nullptr, *partBuf_ = nullptr, *partSrv_ = nullptr, *dsOff_ = nullptr; size_t partCap_ = 0;
    void DrawParticles(int& draws);
    void* flowVs_ = nullptr;
    void *cablePs_ = nullptr, *cableVs_ = nullptr;
    // cloths.cpp: the pieces of cloth near the camera, by entity
    struct Hanging { cloth::State state; void *buf = nullptr, *srv = nullptr; uint64_t used = 0; float still = 0; }; std::unordered_map<int, Hanging> hanging_; void* clothVs_ = nullptr;
    void MoveCloths(Shot& shot); void DropCloths(); bool Hangs(int model, int entity) const { return models_[model].cloth && hanging_.count(entity); }
    void* windVs_ = nullptr; bool Sway(const Shot& shot, const WorldModel& m, const WorldSubmesh& s, size_t k); void Still();      // wind.hlsl
    void *imposterPs_ = nullptr, *imposterVs_ = nullptr;
    void* meterPs_ = nullptr;
    bool cloudy_ = false; Clouds::View cloudView_ = {};
    void *skyVs_ = nullptr, *skyPs_ = nullptr, *skyCb_ = nullptr, *gradeCb_ = nullptr, *outRtv_ = nullptr, *skyTex_ = nullptr, *skySrv_ = nullptr;
    // rain: the heights the drops land on, seen from above (kRoof x kRoof over kRoofSize metres), and the drops' pipeline
    static constexpr int kRoof = 1024; static constexpr float kRoofSize = 64;
    bool wet_ = false; float heavy_ = 0, roofAt_[2] = {}, roofNew_[2] = {}, pastVp_[16] = {}; bool past_ = false, roofAsked_ = false; int roofDue_ = 0; std::vector<float> roofZ_; size_t rainCap_ = 0; float roofLow_ = 0, roofLowNew_ = 0;
    void *roofTex_[2] = {}, *roofDsv_[2] = {}, *roofSrv_[2] = {}, *roofRead_ = nullptr, *roofVs_ = nullptr, *roofCb_ = nullptr, *roofInst_ = nullptr, *rainVs_ = nullptr, *rainPs_ = nullptr, *farVs_ = nullptr, *farPs_ = nullptr, *farJoinPs_ = nullptr, *farBuf_ = nullptr, *farSrv_ = nullptr, *farCb_ = nullptr, *farTex_ = nullptr, *farRtv_ = nullptr, *farTexSrv_ = nullptr, *farAdd_ = nullptr, *rainBuf_ = nullptr, *rainSrv_ = nullptr, *rainCb_ = nullptr; int roofNow_ = 0, roofInstCap_ = 0;
    void DrawRoofs(const std::vector<int>& above); void ReadRoofs(); void DrawRain(int& draws); void DrawFarLamps(int W, int H, int hour, void* target, const float planes[6][4], const float eye[3]); bool PrepareWindows(int H); int DrawWindows(int H, const float planes[6][4], const float eye[3]);
    struct WinGroup { float mid[3], r, at[3], reach; uint32_t first, count; uint8_t script = 0; }; struct WinState { float now, before; int32_t from; uint32_t spread, rgb, rgbBefore; };
    std::vector<WinGroup> winGroups_; std::vector<uint32_t> winTypes_; std::vector<WinState> winStates_, winNow_; void *winBuf_[5] = {}, *winSrv_[5] = {}, *winVs_ = nullptr, *winPs_ = nullptr, *winCb_ = nullptr; size_t farCount_ = 0, farStart_ = 0, farLate_ = 0; int farW_ = 0, farH_ = 0; float sunUp_ = 1;
    void* noise_[3] = {};                     // SetNoise, made when first needed
    void MakeNoise();
    void *waterPs_ = nullptr, *depthCopy_ = nullptr, *depthSrv_ = nullptr, *sceneTex_ = nullptr, *sceneSrv_ = nullptr;   // water pass
    void* waterMap_[4] = {};                   // SetWaterMap
    void Pick(const float* dir, const std::vector<std::pair<int, int>>& inst, const float* grassM, size_t grassStride);
    int pickCalm_ = 0;
    int instCap_ = 0;
};
