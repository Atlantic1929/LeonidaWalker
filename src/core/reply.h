// An answer about the game's files: a description and the numbers that go with it.
#pragma once
#include <memory>
#include <cstdint>
#include <string>
#include <vector>

#include "json.h"

namespace cloth { struct Model; }
struct Reply {
    bool ok = false;
    std::string error;
    json::Value head;
    std::vector<uint8_t> bin;
    std::shared_ptr<const cloth::Model> cloth;      // the sheets its parts hang on, where there are any (world/cloth.h)
};
