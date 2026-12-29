#pragma once
#include "editor_collision.h"
#include <vector>
#include <memory>
namespace collision_gpu {
struct Instance {
    std::shared_ptr<const editor::CollisionGeometry> geometry;
    editor::Matrix transform;
    uint64_t material=UINT64_MAX;
    bool selected=false;
};
struct Options { bool enabled=false, only=false, xray=false, wire=false, filter=false; uint64_t material=UINT64_MAX; };
struct Stats { uint64_t triangles=0, draws=0, instances=0, bytes=0, budget=0, pending=0; double cpuMs=0; bool available=false; };
void SetFrame(std::vector<Instance> instances, Options options);
bool Active();
bool Only();
double LocalUsage();
void Draw(void* color11, void* depth11, const float* viewProjection, unsigned width, unsigned height);
Stats GetStats();
void Shutdown();
}
