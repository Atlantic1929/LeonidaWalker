#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
namespace project_tex {
uint64_t Acquire(const std::filesystem::path& path, bool srgb);
uint64_t AcquireData(const std::string& uri, bool srgb);
void Release(uint64_t id);
ID3D11ShaderResourceView* Get(uint64_t id);
void Poll(ID3D11Device* device, ID3D11DeviceContext* context);
}
