// The game's models with their materials (geometry, colours, textures' ids), ready for the world view. The few models that need more than their own file: special.h.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

#include "reply.h"
#include "rpf9.h"
#include "special.h"

class NativeMeshes {
public:
    // sign: the texts of its boards (JSON, special::Special::Write) or the number of a vehicle prop's colour set; detail: adds what the
    // parts are made of; standins: keeps the models the main view does not draw (both for the model viewer)
    struct Want { std::string path; int drawable = -1, lod = 0; std::string sign; bool detail = false, standins = false;
        bool vehicle = false, turning = false; std::vector<uint16_t> without; float wheel[4] = {}; };      // turning: its rotors and propellers blurred, not still; vehicle: a part of a vehicle, its corners keep their material numbers; without: bones whose share of it is left out; wheel: radius of its rim, its own, how its model is scaled across, how much wider it was made (0: no wheel)
    explicit NativeMeshes(const world_index::Paths& paths);
    ~NativeMeshes();
    Reply Mesh(const Want& w);                                        // any thread; throws
    // where the plant x of each x_imposter is (name of x -> path, drawable): drawn in its place if the table of pictures cannot be read
    using PlantPaths = std::unordered_map<std::string, std::pair<std::string, int>>;
    void Plants(PlantPaths p);
    special::Special& special();
    rpf9::Archives& files();
    bool Box(const std::string& path, float* lo, float* hi);                     // of the finest level of the first drawable; false: none; throws
    static std::wstring TocDir();                            // where the archives' tables are
    static void TocDir(const std::wstring& folder);          // from now on
private:
    struct Impl;
    std::unique_ptr<Impl> i_;
};

// --native-check list.txt folder [threads]: writes the answers (n.json, n.bin) for the models listed ("path TAB drawable")
int NativeCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads);
