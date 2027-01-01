// A vehicle out of the program: a GLB with a model a piece and a material for each of the game's material numbers that it uses
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "app_common.h"
#include <vector>

#include "world_view.h"

namespace garage {
// parts: in their places; from: each one's piece and the name of its model; materials: garage::Materials
bool SaveGlb(const std::wstring& path, const std::string& name, const std::vector<WorldPart>& parts, const std::vector<std::pair<int, std::string>>& from, const std::vector<float>& materials, std::string& said);
}
