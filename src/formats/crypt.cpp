#include "crypt.h"

#include <memory>
#include <mutex>
#include <stdexcept>

#ifdef LW_CRYPT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "rpf9_decrypt.hpp"
#include "rpf9_extract.hpp"
#include "rpf9_nested.hpp"

namespace crypt {
static std::mutex g_mutex; static std::unique_ptr<rpf9crypt::Cipher> g_tables;
static const rpf9crypt::Records g_none; static std::ifstream g_nothing; static std::unique_ptr<rpf9crypt::MemberReader> g_files;

bool Ready() { static const bool there = LoadLibraryW(L"unicorn.dll") != nullptr; return there; }       // (linked with /DELAYLOAD)
static void Need() { if (!Ready()) throw std::runtime_error("unicorn.dll is not there"); }
void Settings(const std::wstring& exe, const std::wstring& config, const std::wstring& keys) {
    std::lock_guard<std::mutex> l(g_mutex);
    if (!exe.empty()) _wputenv_s(L"RPF9_EXE", exe.c_str());
    if (!config.empty()) _wputenv_s(L"RPF9_CRYPT_CFG", config.c_str());
    if (!keys.empty()) _wputenv_s(L"RPF9_KEYBANK", keys.c_str());
    g_tables.reset(); g_files.reset();
}
std::vector<uint8_t> Table(const std::wstring& archive, uint64_t base) {
    Need(); std::lock_guard<std::mutex> l(g_mutex);
    if (!g_tables) g_tables = std::make_unique<rpf9crypt::Cipher>();
    auto f = rpf9crypt::open_binary(archive); return rpf9crypt::decrypt_toc(*g_tables, f, base).table;
}
void Tables(const std::wstring& archive, const std::wstring& folder) { Need(); std::lock_guard<std::mutex> l(g_mutex); rpf9crypt::index_nested(archive, folder); }
void Decrypt(std::vector<uint8_t>& stored, const uint8_t record[64], uint64_t size) {
    Need(); std::lock_guard<std::mutex> l(g_mutex);
    if (!g_files) g_files = std::make_unique<rpf9crypt::MemberReader>(g_nothing, g_none);
    g_files->decrypt(stored, rpf9crypt::FileRecord(rpf9crypt::View(record, 64)), size ? std::optional<uint64_t>(size) : std::nullopt);
}
void Release() { std::lock_guard<std::mutex> l(g_mutex); g_tables.reset(); g_files.reset(); }
}
#else
namespace crypt {
[[noreturn]] static void No() { throw std::runtime_error("built without third_party/rpf9crypt"); }
bool Ready() { return false; }
void Settings(const std::wstring&, const std::wstring&, const std::wstring&) {}
std::vector<uint8_t> Table(const std::wstring&, uint64_t) { No(); }
void Tables(const std::wstring&, const std::wstring&) { No(); }
void Decrypt(std::vector<uint8_t>&, const uint8_t[64], uint64_t) { No(); }
void Release() {}
}
#endif
