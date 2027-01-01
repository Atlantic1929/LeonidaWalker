// What the program is started with. Most of it is for testing: tools/ and docs/TECHNICAL.md
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct Options {
    int argc = 0;
    std::vector<std::wstring> openPaths; int argSel = -1, argTab = -1, argMip = -1, argScreen = 0, argW = 0, argH = 0; bool argFind = false, argDx11 = false; std::wstring capture; int captureFrames = 90; std::vector<std::pair<std::wstring, std::wstring>> shots; size_t shot = 0;
    std::wstring rpf9Open, rpf9Tab, worldTile, worldCam; int rpf9Lod = 0; bool world = false;
    std::wstring clothesOf, clothesOutfit, clothesWear, clothesCam, clothesSave; bool vehicleTurning = false; float vehicleStudio = 1; std::wstring vehicle, vehicleParts, vehicleCam, vehicleSave, vehicleLamps, vehicleDirt; std::wstring modelName, modelCam, modelSign; int modelLod = 0; bool modelStandins = false;
};
// which part of the program is shown (main.cpp)
extern bool g_rpf9, g_world, g_model, g_clothes, g_vehicles;

std::optional<int> ReadCommandLine(Options& opt);      // a value: the program has done what it was asked, and ends with it
