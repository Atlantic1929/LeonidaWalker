#pragma once
#include "editor_collision.h"
#include <cstring>
namespace native_collision {
inline bool Bounds(const std::vector<uint8_t>& head,editor::Vec& lo,editor::Vec& hi) {
    if(head.size()<0x3c) return false;
    unsigned kind=head[0x10]; if(kind!=0 && kind!=1 && kind!=3 && kind!=4 && kind!=5 && kind!=6 && kind!=9) return false;
    memcpy(hi.data(),head.data()+0x20,12); memcpy(lo.data(),head.data()+0x30,12);
    for(int a=0;a<3;a++) if(!std::isfinite(lo[a]) || !std::isfinite(hi[a]) || lo[a]>hi[a] || std::abs(lo[a])>1e7f || std::abs(hi[a])>1e7f) return false;
    return true;
}
}
