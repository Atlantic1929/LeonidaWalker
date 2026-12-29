#pragma once
#include <array>
#include <cmath>
#include <algorithm>
namespace editor {
using Matrix=std::array<float,12>;
using Vec=std::array<float,3>;
inline Matrix Identity() { return {1,0,0,0, 0,1,0,0, 0,0,1,0}; }
inline Vec Position(const Matrix& m) { return {m[3],m[7],m[11]}; }
inline float Dot(Vec a,Vec b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline Vec Unit(Vec a) { float n=std::sqrt(Dot(a,a)); if(n<1e-8f) return {0,0,0}; for(auto& v:a) v/=n; return a; }
inline Matrix Multiply(const Matrix& a,const Matrix& b) {
    Matrix c{};
    for(int r=0;r<3;r++) { for(int j=0;j<3;j++) for(int k=0;k<3;k++) c[r*4+j]+=a[r*4+k]*b[k*4+j];
        c[r*4+3]=a[r*4+3]; for(int k=0;k<3;k++) c[r*4+3]+=a[r*4+k]*b[k*4+3]; }
    return c;
}
inline bool Inverse(const Matrix& m,Matrix& o) {
    float a=m[0],b=m[1],c=m[2],d=m[4],e=m[5],f=m[6],g=m[8],h=m[9],i=m[10];
    float det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    if(!std::isfinite(det)||std::abs(det)<1e-9f) return false;
    float v[9]={e*i-f*h,c*h-b*i,b*f-c*e, f*g-d*i,a*i-c*g,c*d-a*f, d*h-e*g,b*g-a*h,a*e-b*d};
    o={}; for(int r=0;r<3;r++) { for(int k=0;k<3;k++) { o[r*4+k]=v[r*3+k]/det; o[r*4+3]-=o[r*4+k]*m[k*4+3]; } } return true;
}
inline Matrix Basis(const Matrix& m) {
    Matrix b=Identity();
    for(int j=0;j<3;j++) { Vec v=Unit({m[j],m[4+j],m[8+j]}); for(int r=0;r<3;r++) b[r*4+j]=v[r]; }
    return b;
}
inline Matrix Delta(Vec pivot,Vec axis,float amount,int mode) {
    Matrix d=Identity(); axis=Unit(axis);
    if(mode==0) { for(int r=0;r<3;r++) d[r*4+3]=axis[r]*amount; return d; }
    if(mode==1) {
        float c=std::cos(amount),s=std::sin(amount),t=1-c,x=axis[0],y=axis[1],z=axis[2];
        d={t*x*x+c,t*x*y-s*z,t*x*z+s*y,0, t*x*y+s*z,t*y*y+c,t*y*z-s*x,0, t*x*z-s*y,t*y*z+s*x,t*z*z+c,0};
    } else {
        float s=std::max(.001f,amount);
        for(int r=0;r<3;r++) for(int j=0;j<3;j++) d[r*4+j]+=(s-1)*axis[r]*axis[j];
    }
    for(int r=0;r<3;r++) { d[r*4+3]=pivot[r]; for(int j=0;j<3;j++) d[r*4+3]-=d[r*4+j]*pivot[j]; }
    return d;
}
inline float Snap(float v,float step) { return step>0 ? std::round(v/step)*step : v; }
}
