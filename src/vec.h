#pragma once
#include <math.h>
#include <stdint.h>

// Shared math. The engine is left-handed, Y up, row vectors (v' = v * M), metres.
struct V3 {
  float x, y, z;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 &operator+=(V3 &a, V3 b) { return a = a + b; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float len2(V3 a) { return dot(a, a); }
inline float len(V3 a) { return sqrtf(dot(a, a)); }
inline V3 unit(V3 a, V3 fallback = {0, 1, 0}) {
  float q = len2(a);
  return q > 1e-14f ? a * (1.f / sqrtf(q)) : fallback;
}
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline bool finite3(V3 a) {
  return fabsf(a.x) < 1e5f && fabsf(a.y) < 1e5f && fabsf(a.z) < 1e5f;
}
inline V3 perpendicular(V3 n) {
  return unit(fabsf(n.y) < .9f ? cross(n, {0, 1, 0}) : cross(n, {1, 0, 0}));
}

struct M4 {
  float m[4][4];
};
inline V3 xformPoint(V3 p, const M4 &a) {
  return {p.x * a.m[0][0] + p.y * a.m[1][0] + p.z * a.m[2][0] + a.m[3][0],
          p.x * a.m[0][1] + p.y * a.m[1][1] + p.z * a.m[2][1] + a.m[3][1],
          p.x * a.m[0][2] + p.y * a.m[1][2] + p.z * a.m[2][2] + a.m[3][2]};
}
inline V3 xformDir(V3 p, const M4 &a) {
  return {p.x * a.m[0][0] + p.y * a.m[1][0] + p.z * a.m[2][0],
          p.x * a.m[0][1] + p.y * a.m[1][1] + p.z * a.m[2][1],
          p.x * a.m[0][2] + p.y * a.m[1][2] + p.z * a.m[2][2]};
}
inline M4 mul(const M4 &a, const M4 &b) {
  M4 r;
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++)
      r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] +
                  a.m[i][3] * b.m[3][j];
  return r;
}
inline V3 rowOf(const M4 &a, int i) { return {a.m[i][0], a.m[i][1], a.m[i][2]}; }

struct Rng {
  uint32_t s = 0x9e3779b9u;
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  float unit() { return float(next() >> 8) * (1.f / 16777216.f); }
  float range(float a, float b) { return a + (b - a) * unit(); }
  float gauss() { return (unit() + unit() + unit() + unit() - 2.f) * 1.7320508f; }
  V3 ball() {
    for (;;) {
      V3 v{range(-1, 1), range(-1, 1), range(-1, 1)};
      if (len2(v) <= 1.f)
        return v;
    }
  }
};
inline uint32_t hash32(uint32_t a) {
  a ^= a >> 16;
  a *= 0x7feb352du;
  a ^= a >> 15;
  a *= 0x846ca68bu;
  return a ^ (a >> 16);
}
