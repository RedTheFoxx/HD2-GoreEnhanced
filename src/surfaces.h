#pragma once
#include "vec.h"
#include <unordered_map>
#include <vector>

// Copy of the visible world geometry around the action. Fluid follows these
// triangles, and stains are drawn on exactly the same ones.
struct SurfTri {
  V3 p[3];
  V3 n;
  float uv[3][2];
  uint16_t tex, obj;
  uint8_t mat; // SubstrateId
};
struct RayHit {
  float t = 1.f;
  int tri = -1;
};

struct SurfaceDb {
  static constexpr float CELL = 1.f;
  struct TexRelief {
    uint16_t w = 0, h = 0;
    std::vector<int8_t> height;
  };
  std::vector<SurfTri> tris;
  std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
  std::vector<uint8_t> deadObj;
  std::vector<TexRelief> texReliefs;

  static uint64_t key(int x, int z) { return uint64_t(uint32_t(x)) << 32 | uint32_t(z); }
  void clear() {
    tris.clear();
    grid.clear();
    deadObj.clear();
    texReliefs.clear();
  }
  bool alive(const SurfTri &t) const { return t.obj >= deadObj.size() || !deadObj[t.obj]; }

  // Bilinear sample of extracted surface luminance relief in [-1, 1] (dark seams < 0).
  float sampleRelief(uint16_t tex, float u, float v) const {
    if (tex >= texReliefs.size())
      return 0.f;
    const TexRelief &tr = texReliefs[tex];
    if (tr.w == 0 || tr.h == 0 || tr.height.size() < size_t(tr.w) * tr.h)
      return 0.f;
    u -= floorf(u);
    v -= floorf(v);
    if (u < 0.f) u += 1.f;
    if (v < 0.f) v += 1.f;
    float fx = u * float(tr.w) - .5f, fy = v * float(tr.h) - .5f;
    int x0 = int(floorf(fx)), y0 = int(floorf(fy));
    float ax = fx - float(x0), ay = fy - float(y0);
    int w = tr.w, h = tr.h;
    auto at = [&](int x, int y) {
      x %= w;
      if (x < 0) x += w;
      y %= h;
      if (y < 0) y += h;
      return float(tr.height[size_t(y) * size_t(w) + size_t(x)]) * (1.f / 127.f);
    };
    float top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * ax;
    float bot = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * ax;
    return top + (bot - top) * ay;
  }

  void add(const SurfTri &t) {
    uint32_t id = uint32_t(tris.size());
    float x0 = fminf(t.p[0].x, fminf(t.p[1].x, t.p[2].x)),
          x1 = fmaxf(t.p[0].x, fmaxf(t.p[1].x, t.p[2].x)),
          z0 = fminf(t.p[0].z, fminf(t.p[1].z, t.p[2].z)),
          z1 = fmaxf(t.p[0].z, fmaxf(t.p[1].z, t.p[2].z));
    if (!(x1 - x0 < 600.f) || !(z1 - z0 < 600.f))
      return;
    tris.push_back(t);
    for (int x = int(floorf(x0 / CELL)); x <= int(floorf(x1 / CELL)); x++)
      for (int z = int(floorf(z0 / CELL)); z <= int(floorf(z1 / CELL)); z++)
        if (overlaps(t, x, z))
          grid[key(x, z)].push_back(id);
  }

  // Segment a -> a+d, nearest hit. Both sides count: scenery is often thin.
  bool ray(V3 a, V3 d, RayHit &hit) const {
    hit = {};
    V3 b = a + d;
    int x = int(floorf(a.x)), z = int(floorf(a.z)), xe = int(floorf(b.x)), ze = int(floorf(b.z));
    int sx = d.x > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
    float tdx = fabsf(d.x) > 1e-9f ? fabsf(CELL / d.x) : 1e30f,
          tdz = fabsf(d.z) > 1e-9f ? fabsf(CELL / d.z) : 1e30f;
    float tx = fabsf(d.x) > 1e-9f ? (float(x + (sx > 0)) - a.x) / d.x : 1e30f,
          tz = fabsf(d.z) > 1e-9f ? (float(z + (sz > 0)) - a.z) / d.z : 1e30f;
    for (int guard = 0; guard < 256; guard++) {
      auto it = grid.find(key(x, z));
      if (it != grid.end())
        for (uint32_t id : it->second)
          test(id, a, d, hit);
      float next = fminf(tx, tz);
      if (hit.tri >= 0 && hit.t <= next)
        break;
      if ((x == xe && z == ze) || next > 1.f)
        break;
      if (tx < tz)
        x += sx, tx += tdx;
      else
        z += sz, tz += tdz;
    }
    return hit.tri >= 0;
  }

private:
  static bool overlaps(const SurfTri &t, int cx, int cz) {
    float x0 = float(cx) - .01f, z0 = float(cz) - .01f, x1 = x0 + 1.02f, z1 = z0 + 1.02f;
    float area = (t.p[1].x - t.p[0].x) * (t.p[2].z - t.p[0].z) -
                 (t.p[1].z - t.p[0].z) * (t.p[2].x - t.p[0].x);
    float s = area < 0 ? -1.f : 1.f;
    if (fabsf(area) < 1e-7f)
      return true;
    for (int i = 0; i < 3; i++) {
      const V3 &a = t.p[i], &b = t.p[(i + 1) % 3];
      float nx = -(b.z - a.z) * s, nz = (b.x - a.x) * s;
      float px = nx > 0 ? x1 : x0, pz = nz > 0 ? z1 : z0;
      if (nx * (px - a.x) + nz * (pz - a.z) < 0)
        return false;
    }
    return true;
  }
  void test(uint32_t id, V3 a, V3 d, RayHit &hit) const {
    const SurfTri &t = tris[id];
    if (!alive(t))
      return;
    V3 e1 = t.p[1] - t.p[0], e2 = t.p[2] - t.p[0], q = cross(d, e2);
    float det = dot(e1, q);
    if (fabsf(det) < 1e-12f)
      return;
    float inv = 1.f / det;
    V3 s = a - t.p[0];
    float u = dot(s, q) * inv;
    if (u < -1e-5f || u > 1.00001f)
      return;
    V3 r = cross(s, e1);
    float v = dot(d, r) * inv;
    if (v < -1e-5f || u + v > 1.00001f)
      return;
    float k = dot(e2, r) * inv;
    if (k >= 0.f && k < hit.t)
      hit.t = k, hit.tri = int(id);
  }
};
