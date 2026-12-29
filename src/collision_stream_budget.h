#pragma once
#include <cstddef>
#include <algorithm>
namespace native_collision {
inline size_t& DecodeBudget() { static size_t bytes=384ull<<20; return bytes; }
inline size_t DecodeBatchBudget() { return std::clamp(DecodeBudget()/32,2ull<<20,32ull<<20); }
}
