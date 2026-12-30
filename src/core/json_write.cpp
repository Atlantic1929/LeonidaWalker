#include "json.h"

#include <cmath>
#include <cstdio>

void json::Write(const json::Value& v, std::string& o) {
    char b[40];
    switch (v.type) {
    case json::Value::Bool: o += v.b ? "true" : "false"; break;
    case json::Value::Number: if (std::isnan(v.n)) o += "NaN"; else if (std::isinf(v.n)) o += v.n < 0 ? "-Infinity" : "Infinity"; else { snprintf(b, sizeof b, "%.17g", v.n); o += b; } break;
    case json::Value::String: o += json::Quote(v.s); break;
    case json::Value::Array: o += '['; for (size_t i = 0; i < v.arr.size(); i++) { if (i) o += ','; json::Write(v.arr[i], o); } o += ']'; break;
    case json::Value::Object: o += '{'; for (size_t i = 0; i < v.obj.size(); i++) { if (i) o += ','; o += json::Quote(v.obj[i].first) + ':'; json::Write(v.obj[i].second, o); } o += '}'; break;
    default: o += "null";
    }
}
