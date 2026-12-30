// What is encrypted in the game's archives, through third_party/rpf9crypt (runs the game's own cipher function out of its program
// file; the settings and keys stay in the user's files). Built without that folder, or without unicorn.dll or the settings beside it,
// every call throws: encrypted files stay closed. Safe to use from several threads: one at a time gets through.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace crypt {
bool Ready();                                                                         // it was built in and unicorn.dll is there
void Settings(const std::wstring& exe, const std::wstring& config, const std::wstring& keys);      // empty: leaves the environment's
std::vector<uint8_t> Table(const std::wstring& archive, uint64_t base);               // a table of contents in the clear, as the cache keeps it
void Tables(const std::wstring& archive, const std::wstring& folder);                 // all of an archive's, into a folder
void Decrypt(std::vector<uint8_t>& stored, const uint8_t record[64], uint64_t size = 0);     // a member, in place; size: of all of it when only its start is given
void Release();                                                                       // gives back the memory (some 170 MB) until the next call
}
