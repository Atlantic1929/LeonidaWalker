#pragma once
#include "editor_collision.h"
#include <cmath>
#include <algorithm>
namespace native_collision {
// Conservative sphere/frustum test matching the world viewport projection.
inline bool InView(editor::Vec center,float radius,const float* cam,float yaw,float pitch,float aspect) {
    float f[3]={cosf(pitch)*cosf(yaw),cosf(pitch)*sinf(yaw),sinf(pitch)};
    float r[3]={sinf(yaw),-cosf(yaw),0},u[3]={-sinf(pitch)*cosf(yaw),-sinf(pitch)*sinf(yaw),cosf(pitch)};
    float z=0,x=0,y=0;
    for(int a=0;a<3;a++) { float d=center[a]-cam[a]; z+=d*f[a]; x+=d*r[a]; y+=d*u[a]; }
    float ty=tanf(.5f),tx=ty*std::max(1.f,aspect);
    return z+radius>=.4f && std::abs(x)<=z*tx+radius*sqrtf(1+tx*tx) &&
        std::abs(y)<=z*ty+radius*sqrtf(1+ty*ty);
}
}
