// A small JSON reader and writer.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace json {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;   // sıra korunur

    bool isNull() const { return type == Null; }
    bool isObj() const { return type == Object; }
    bool isArr() const { return type == Array; }
    bool isStr() const { return type == String; }
    bool isNum() const { return type == Number; }
    const Value* find(const std::string& k) const {
        for (auto& [key, v] : obj) if (key == k) return &v;
        return nullptr;
    }
    const Value& operator[](const std::string& k) const { static const Value none; auto* v = find(k); return v ? *v : none; }
    const Value& operator[](size_t i) const { static const Value none; return i < arr.size() ? arr[i] : none; }
    size_t size() const { return type == Array ? arr.size() : type == Object ? obj.size() : 0; }
    std::string str(const std::string& def = "") const { return type == String ? s : def; }
    double num(double def = 0) const { return type == Number ? n : type == Bool ? (b ? 1 : 0) : def; }
    int64_t i64(int64_t def = 0) const { return type == Number ? (int64_t)n : def; }
    int i32(int def = 0) const { return type == Number ? (int)n : def; }
    bool boolean(bool def = false) const { return type == Bool ? b : type == Number ? n != 0 : def; }
};

void Write(const Value& v, std::string& out);      // (native_mesh.cpp)

class Parser {
public:
    explicit Parser(const std::string& t) : t_(t) {}
    Value Parse() { Value v = Val(); Ws(); if (p_ != t_.size()) Fail("trailing data"); return v; }

private:
    const std::string& t_;
    size_t p_ = 0;
    [[noreturn]] void Fail(const char* m) { throw std::runtime_error(std::string("JSON: ") + m + " @" + std::to_string(p_)); }
    void Ws() { while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\n' || t_[p_] == '\r' || t_[p_] == '\t')) p_++; }
    char Peek() { Ws(); if (p_ >= t_.size()) Fail("unexpected end"); return t_[p_]; }
    void Expect(char c) { if (Peek() != c) Fail("unexpected character"); p_++; }
    static void Utf8(std::string& o, uint32_t c) {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
        else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 0x3F)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    }
    uint32_t Hex4() {
        if (p_ + 4 > t_.size()) Fail("short \\u escape");
        uint32_t v = (uint32_t)strtoul(t_.substr(p_, 4).c_str(), nullptr, 16); p_ += 4; return v;
    }
    std::string Str() {
        Expect('"'); std::string o;
        while (true) {
            if (p_ >= t_.size()) Fail("unterminated string");
            char c = t_[p_++];
            if (c == '"') break;
            if (c != '\\') { o += c; continue; }
            if (p_ >= t_.size()) Fail("escape");
            char e = t_[p_++];
            switch (e) {
            case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break;
            case 'b': o += '\b'; break; case 'f': o += '\f'; break;
            case 'u': {
                uint32_t c1 = Hex4();
                if (c1 >= 0xD800 && c1 < 0xDC00 && p_ + 6 <= t_.size() && t_[p_] == '\\' && t_[p_ + 1] == 'u') {
                    p_ += 2; uint32_t c2 = Hex4(); c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                }
                Utf8(o, c1); break;
            }
            default: o += e;
            }
        }
        return o;
    }
    Value Val() {
        Value v; char c = Peek();
        if (c == '{') {
            v.type = Value::Object; p_++;
            if (Peek() == '}') { p_++; return v; }
            while (true) {
                std::string k = Str(); Expect(':');
                v.obj.emplace_back(std::move(k), Val());
                char d = Peek(); p_++;
                if (d == '}') break;
                if (d != ',') Fail("object");
            }
        } else if (c == '[') {
            v.type = Value::Array; p_++;
            if (Peek() == ']') { p_++; return v; }
            while (true) {
                v.arr.push_back(Val());
                char d = Peek(); p_++;
                if (d == ']') break;
                if (d != ',') Fail("array");
            }
        } else if (c == '"') { v.type = Value::String; v.s = Str(); }
        else if (t_.compare(p_, 4, "true") == 0) { v.type = Value::Bool; v.b = true; p_ += 4; }
        else if (t_.compare(p_, 5, "false") == 0) { v.type = Value::Bool; p_ += 5; }
        else if (t_.compare(p_, 4, "null") == 0) { p_ += 4; }
        else if (t_.compare(p_, 3, "NaN") == 0) { v.type = Value::Number; v.n = 0; p_ += 3; }
        else if (t_.compare(p_, 8, "Infinity") == 0) { v.type = Value::Number; v.n = 1e308; p_ += 8; }
        else if (t_.compare(p_, 9, "-Infinity") == 0) { v.type = Value::Number; v.n = -1e308; p_ += 9; }
        else {
            const char* s = t_.c_str() + p_; char* e = nullptr;
            v.type = Value::Number; v.n = strtod(s, &e);
            if (e == s) Fail("unknown value");
            p_ += e - s;
        }
        return v;
    }
};

inline Value Parse(const std::string& t) { return Parser(t).Parse(); }

inline std::string Quote(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

} // namespace json
