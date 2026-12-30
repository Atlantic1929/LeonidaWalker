// An answer about the game's files: a description and the numbers that go with it.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "json.h"

struct Reply {
    bool ok = false;
    std::string error;
    json::Value head;
    std::vector<uint8_t> bin;
};
