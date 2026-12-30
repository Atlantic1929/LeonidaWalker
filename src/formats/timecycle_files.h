// The game's weather, time of day and timecycle modifiers from its XML files: what tools/python_reference/openvi_timecycle.py does, same results.
#pragma once
#include <vector>

#include "json.h"
#include "rpf9.h"

namespace timecycle_files {
json::Value Weathers(rpf9::Archives& files, const std::wstring& names);                                                                  // for Sky::Load
json::Value Modifiers(rpf9::Archives& files, const std::wstring& names, const std::vector<uint32_t>& wanted);        // {"mods": [{"hash", "name", "v": {setting: value}}]}
}
