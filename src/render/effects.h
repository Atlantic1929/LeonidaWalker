// The game's particle effects: which objects of the map carry them, their rules (ptfx assets), and the particles themselves,
// made and moved on the processor by the sums of the game's own shaders (GpuParticleEmit, GpuParticleUpdate).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "world_index.h"

class NativeMeshes;

namespace effects {

// an effect an object of the map carries, as its archetype or its map says
struct Item {
    uint32_t effect, mesh, tint;                 // names; mesh: the surface in the object's own model it comes from
    float at[3], turn[4], scale;                 // in the object
    uint32_t count; struct { uint32_t name; float value; } set[12];        // how far its rules go towards their other values
};
struct Placed { float pos[3], rot[4], sxy, sz; int model; Item item; };       // rot: as the map stores it (inverted)
static_assert(sizeof(Placed) == 40 + sizeof(Item));
bool Known(uint32_t effect);                     // one of those this program draws; the index only holds these
bool Read(const world_index::Paths& p, std::vector<Placed>& out);

struct Sprite {                                  // as the shader takes it, 96 bytes
    float pos[3], right[3], up[3], colour[4], uv[4];         // right, up: half extents; uv: corner, extent (negative: flipped)
    float soft, seed, time, depth, distort[2], pad;
};
static_assert(sizeof(Sprite) == 96);
struct Look {                                    // what a kind of particle is drawn with
    uint64_t mask = 0, normal = 0, distortion = 0, edge = 0;
    bool lies = false;                           // laid on what is under it, not standing in the air
    float move[4] = {}, tile[4] = {};            // the two layers of its distortion
};
struct Batch { const Look* look; uint32_t first, count; };

class Particles {
public:
    Particles(); ~Particles();
    void Start(std::shared_ptr<NativeMeshes> meshes);
    void Set(std::vector<Placed>&& placed, std::vector<std::string>&& paths, std::vector<int>&& drawables, std::vector<uint8_t>&& scripted);        // the models' files, by index; scripted: Groups::Mark
    void Mark(std::vector<uint8_t>&& scripted);        // the same, changed
    int scripts = 1;                             // as WorldView's
    // moves everything near the camera on by dt (clock < 0) or holds it at a moment that is always the same (testing aid)
    void Move(const float cam[3], const float fwd[3], float dt, bool still);
    std::vector<Sprite> sprites; std::vector<Batch> batches;         // farthest first; those that lie on things before all others
    int emitters = 0, alive = 0; float ms = 0;
private:
    struct Impl; std::unique_ptr<Impl> i_;
};
} // namespace effects
