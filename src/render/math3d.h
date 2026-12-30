// 4 x 4 matrices and 3-vectors, as the view needs them
#pragma once
#include <cmath>
#include <utility>

struct M4 { float m[4][4]; };
inline M4 Mul(const M4& a, const M4& b) {
    M4 r{};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { float s = 0; for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j]; r.m[i][j] = s; }
    return r;
}
inline void Cross(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
inline void Norm(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
inline float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline M4 LookAtRH(const float* eye, const float* at, const float* up) {
    float z[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]}; Norm(z);
    float x[3]; Cross(up, z, x); Norm(x);
    float y[3]; Cross(z, x, y);
    return {{{x[0], y[0], z[0], 0}, {x[1], y[1], z[1], 0}, {x[2], y[2], z[2], 0}, {-Dot(x, eye), -Dot(y, eye), -Dot(z, eye), 1}}};
}
// reversed Z: near -> 1, far -> 0 (much better precision over kilometres with a 32-bit float depth buffer)
inline M4 PerspectiveRevRH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / tanf(fovY / 2), xs = ys / aspect;
    return {{{xs, 0, 0, 0}, {0, ys, 0, 0}, {0, 0, zn / (zf - zn), -1}, {0, 0, zf * zn / (zf - zn), 0}}};
}
// inverse of a 4x4 matrix (Gauss-Jordan, in double: the reversed-Z projection spans 0.4 m .. 40 km)
inline M4 Inverse(const M4& a) {
    double m[4][8];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { m[i][j] = a.m[i][j]; m[i][j + 4] = i == j; }
    for (int c = 0; c < 4; c++) {
        int pv = c;
        for (int r = c + 1; r < 4; r++) if (fabs(m[r][c]) > fabs(m[pv][c])) pv = r;
        if (pv != c) for (int j = 0; j < 8; j++) std::swap(m[c][j], m[pv][j]);
        double d = m[c][c]; if (fabs(d) < 1e-300) return M4{};
        for (int j = 0; j < 8; j++) m[c][j] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { double f = m[r][c]; for (int j = 0; j < 8; j++) m[r][j] -= f * m[c][j]; }
    }
    M4 r{};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r.m[i][j] = (float)m[i][j + 4];
    return r;
}
