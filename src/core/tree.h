// A decoded file as a tree of values, written out as JSON the way Python's json.dumps(indent=1) does: the archive browser's "decoded" view.
#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tree {
constexpr size_t kMost = 2000;            // values of one list that are shown

struct V {
    enum T : uint8_t { Null, Bool, Int, Whole, Real, Str, List, Dict } t = Null;
    union { int64_t i; uint64_t u; double r; } n{};
    std::string s; std::vector<V> l; std::vector<std::pair<std::string, V>> d; size_t more = 0;       // more: values of a list that were left out
    V() = default;
    V(bool x) : t(Bool) { n.i = x; } V(int x) : t(Int) { n.i = x; } V(int64_t x) : t(Int) { n.i = x; } V(uint32_t x) : t(Int) { n.i = x; } V(uint64_t x) : t(Whole) { n.u = x; }
    V(double x) : t(Real) { n.r = x; } V(std::string x) : t(Str), s(std::move(x)) {} V(const char* x) : t(Str), s(x) {}
    static V list() { V v; v.t = List; return v; } static V dict() { V v; v.t = Dict; return v; }
    static V dict(std::initializer_list<std::pair<const char*, V>> x) { V v = dict(); for (auto& [k, e] : x) v.d.emplace_back(k, e); return v; }
    template <class C> static V of(const C& c) { V v = list(); for (auto& x : c) v.add(V(x)); return v; }
    void add(V x) { if (l.size() < kMost) l.push_back(std::move(x)); else more++; }
    void put(std::string k, V x) { d.emplace_back(std::move(k), std::move(x)); }                      // a new key
    void set(const std::string& k, V x) { for (auto& e : d) if (e.first == k) { e.second = std::move(x); return; } put(k, std::move(x)); }
    const V* find(const char* k) const { for (auto& e : d) if (e.first == k) return &e.second; return nullptr; }
    bool none() const { return t == Null; }
    static V array(std::vector<int64_t> shape, const char* type) { V v = dict(), a = list(); for (int64_t x : shape) a.add(x); v.put("array", std::move(a)); v.put("dtype", type); return v; }      // a large block of numbers: only its size
};

inline double Round(double v, int digits) { if (!std::isfinite(v)) return v; char b[400]; snprintf(b, sizeof b, "%.*f", digits, v); return strtod(b, nullptr); }
inline std::string HexOf(uint64_t v, const char* format = "0x%llx") { char b[32]; snprintf(b, sizeof b, format, (unsigned long long)v); return b; }
inline std::string RawHex(const uint8_t* p, size_t n) { std::string o(n * 2, '0'); static const char* h = "0123456789abcdef"; for (size_t i = 0; i < n; i++) { o[2 * i] = h[p[i] >> 4]; o[2 * i + 1] = h[p[i] & 15]; } return o; }
inline std::string Commas(uint64_t v) { std::string s = std::to_string(v); for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert(i, ","); return s; }

inline std::string Repr(double v) {                    // the shortest digits that give the number back, as Python writes them
    if (std::isnan(v)) return "NaN"; if (std::isinf(v)) return v < 0 ? "-Infinity" : "Infinity";
    if (v == 0) return std::signbit(v) ? "-0.0" : "0.0";
    char b[40]; auto r = std::to_chars(b, b + sizeof b, v, std::chars_format::scientific); std::string s(b, r.ptr), sign;
    if (s[0] == '-') { sign = "-"; s.erase(0, 1); }
    const size_t e = s.find('e'); const int x = atoi(s.c_str() + e + 1); std::string dg = s.substr(0, 1) + (e > 2 ? s.substr(2, e - 2) : "");
    if (x < -4 || x >= 16) { snprintf(b, sizeof b, "e%c%02d", x < 0 ? '-' : '+', abs(x)); return sign + dg.substr(0, 1) + (dg.size() > 1 ? "." + dg.substr(1) : "") + b; }
    if (x < 0) return sign + "0." + std::string(-x - 1, '0') + dg;
    if ((int)dg.size() <= x + 1) return sign + dg + std::string(x + 1 - dg.size(), '0') + ".0";
    return sign + dg.substr(0, x + 1) + "." + dg.substr(x + 1);
}
// the next character of UTF-8 text; what is not UTF-8 becomes U+FFFD as in Python's decode(..., 'replace')
inline uint32_t Next(const std::string& s, size_t& i) {
    const uint8_t c = s[i++]; if (c < 0x80) return c;
    const int n = c >= 0xC2 && c <= 0xDF ? 1 : c >= 0xE0 && c <= 0xEF ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0; if (!n) return 0xFFFD;
    uint32_t v = c & (0x3F >> n);
    for (int k = 0; k < n; k++) {
        const uint8_t x = i < s.size() ? (uint8_t)s[i] : 0; uint8_t lo = 0x80, hi = 0xBF; if (!k) { if (c == 0xE0) lo = 0xA0; if (c == 0xED) hi = 0x9F; if (c == 0xF0) lo = 0x90; if (c == 0xF4) hi = 0x8F; }
        if (x < lo || x > hi) return 0xFFFD; v = v << 6 | (x & 63); i++;
    }
    return v;
}
inline std::string Replace(const std::string& s) {      // as valid UTF-8
    std::string o; o.reserve(s.size());
    for (size_t i = 0; i < s.size();) { const size_t at = i; const uint32_t v = Next(s, i); if (v == 0xFFFD) o += "\xEF\xBF\xBD"; else o.append(s, at, i - at); }
    return o;
}
inline void Quote(const std::string& s, std::string& o) {
    o += '"'; char b[16];
    for (size_t i = 0; i < s.size();) {
        const uint32_t c = Next(s, i);
        switch (c) { case '"': o += "\\\""; continue; case '\\': o += "\\\\"; continue; case '\n': o += "\\n"; continue; case '\r': o += "\\r"; continue; case '\t': o += "\\t"; continue; case '\b': o += "\\b"; continue; case '\f': o += "\\f"; continue; }
        if (c >= 0x20 && c < 0x7F) o += (char)c; else if (c < 0x10000) { snprintf(b, sizeof b, "\\u%04x", c); o += b; } else { snprintf(b, sizeof b, "\\u%04x\\u%04x", 0xD800 + ((c - 0x10000) >> 10), 0xDC00 + ((c - 0x10000) & 0x3FF)); o += b; }
    }
    o += '"';
}
inline std::string Name(const V& v) {                    // Python's str() of a map's key
    switch (v.t) {
    case V::Null: return "None"; case V::Bool: return v.n.i ? "True" : "False"; case V::Int: return std::to_string(v.n.i); case V::Whole: return std::to_string(v.n.u); case V::Real: { const std::string r = Repr(v.n.r); return r == "NaN" ? "nan" : r == "Infinity" ? "inf" : r == "-Infinity" ? "-inf" : r; } case V::Str: return v.s;
    case V::List: { std::string o = "["; for (size_t i = 0; i < v.l.size(); i++) o += (i ? ", " : "") + (v.l[i].t == V::Str ? "'" + v.l[i].s + "'" : Name(v.l[i])); return o + "]"; }
    default: { std::string o = "{"; for (size_t i = 0; i < v.d.size(); i++) o += (i ? ", '" : "'") + v.d[i].first + "': " + (v.d[i].second.t == V::Str ? "'" + v.d[i].second.s + "'" : Name(v.d[i].second)); return o + "}"; }
    }
}
// text past `limit` characters is counted, not kept
struct Writer {
    std::string out; size_t limit, total = 0;
    explicit Writer(size_t most) : limit(most) {}
    void Put(const std::string& s) { total += s.size(); if (out.size() < limit) out.append(s, 0, limit - out.size()); }
    void Line(int depth) { Put("\n" + std::string(depth, ' ')); }
    void Write(const V& v, int depth = 0) {
        if (depth > 40) { Put("\"...\""); return; }
        switch (v.t) {
        case V::Null: Put("null"); return; case V::Bool: Put(v.n.i ? "true" : "false"); return; case V::Int: Put(std::to_string(v.n.i)); return; case V::Whole: Put(std::to_string(v.n.u)); return; case V::Real: Put(Repr(v.n.r)); return;
        case V::Str: { std::string q; Quote(v.s, q); Put(q); return; }
        case V::List:
            if (v.l.empty()) { Put("[]"); return; } Put("[");
            for (size_t i = 0; i < v.l.size(); i++) { if (i) Put(","); Line(depth + 1); Write(v.l[i], depth + 1); }
            if (v.more) { Put(","); Line(depth + 1); Put("\"... " + Commas(v.more) + " more\""); }
            Line(depth); Put("]"); return;
        case V::Dict:
            if (v.d.empty()) { Put("{}"); return; } Put("{");
            for (size_t i = 0; i < v.d.size() && i < kMost; i++) { if (i) Put(","); Line(depth + 1); std::string q; Quote(v.d[i].first, q); Put(q + ": "); Write(v.d[i].second, depth + 1); }
            Line(depth); Put("}"); return;
        }
    }
};
inline std::string Text(const V& v, size_t limit) { Writer w(limit); w.Write(v); if (w.total > limit) w.out += "\n... cut, " + Commas(w.total - limit) + " more characters"; return std::move(w.out); }
}
