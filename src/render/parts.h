// The solid pass: what stays bound from one part to the next, and one part of a model (solid.cpp, bind.cpp, decals.cpp)
#pragma once
#include "shot.h"

struct WorldView::Parts {
    int lastTex = -1; void *boundPs = nullptr, *boundFine = nullptr, *boundGlow = nullptr;
    ID3D11ShaderResourceView* fineArray = nullptr;       // close-up detail textures; none: not wanted, not there yet
    bool roomy = false;                                  // glass shows the room behind it
    bool shines = false;                                 // something here gives light of its own
    float shiny[32], flat[32];
    struct Soft { size_t k, e; int model, sub; };
    std::vector<Soft> soft;                              // soft-alpha parts, drawn after everything opaque
    std::vector<Soft> stickers;                          // on vehicles
    std::vector<Soft> signs;                             // lettering, drawn between the two: it asks what it lies on
};
// instances k .. e of model mi, its part si; still: none of them is fading
struct WorldView::Part { size_t k, e; int mi, si; bool still; WorldModel& m; WorldSubmesh& s; };
