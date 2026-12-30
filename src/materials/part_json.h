// The description of a part, as the world view reads it (reply.h), and the bytes that go with it
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "geometry.h"
#include "json.h"

inline json::Value Num(double v) { json::Value j; j.type = json::Value::Number; j.n = v; return j; }
inline json::Value Yes(bool v) { json::Value j; j.type = json::Value::Bool; j.b = v; return j; }
inline json::Value Text(std::string v) { json::Value j; j.type = json::Value::String; j.s = std::move(v); return j; }
inline json::Value Hex(uint64_t v) { char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return Text(b); }
inline json::Value Arr() { json::Value j; j.type = json::Value::Array; return j; }
inline json::Value Nums(const std::vector<double>& v) { json::Value j = Arr(); for (double x : v) j.arr.push_back(Num(x)); return j; }
inline json::Value Hexes(const std::vector<uint64_t>& v) { json::Value j = Arr(); for (uint64_t x : v) j.arr.push_back(Hex(x)); return j; }
struct Part {
    json::Value v; Part() { v.type = json::Value::Object; }
    bool has(const char* k) const { return v.find(k) != nullptr; }
    bool on(const char* k) const { return v[k].boolean(); }
    void set(const char* k, json::Value x) { for (auto& [n, o] : v.obj) if (n == k) { o = std::move(x); return; } v.obj.emplace_back(k, std::move(x)); }
    void del(const char* k) { v.obj.erase(std::remove_if(v.obj.begin(), v.obj.end(), [&](auto& e) { return e.first == k; }), v.obj.end()); }
};

template <class T> void Put(std::vector<uint8_t>& b, const T* p, size_t n) { const size_t at = b.size(); b.resize(at + n * sizeof(T)); if (n) memcpy(&b[at], p, n * sizeof(T)); }
inline void PutUV(std::vector<uint8_t>& b, const Stream& s) { if (s.k == 2) { Put(b, s.v.data(), s.v.size()); return; } if (s.k < 2) throw std::runtime_error("uv format"); for (size_t i = 0; i < s.n; i++) Put(b, &s.v[i * s.k], 2); }
