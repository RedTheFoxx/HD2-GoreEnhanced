#pragma once
#include "material.h"
#include "surfaces.h"

// A square of world surface seen along one axis, holding a thin film of blood
// as a height field: free liquid on top (h), soaked or dried blood below (s).
constexpr int TN = 124;               // cells per side
constexpr float TC = .0025f;          // 2.5 mm cells
constexpr float TILE = TN * TC;       // 0.310 m
constexpr int TG = 2, TT = TN + 2 * TG; // texture gutter and size
constexpr float CELL_MM2 = TC * TC * 1e6f;
// Surface tension levels a film sideways even where gravity cannot.
constexpr float TENSION = .38f;
constexpr float NOWHERE = 1e30f;

struct TileVertex {
  V3 p, n;
  float u, v;   // blood texture
  float bu, bv; // texture of the game underneath
};
struct TileBatch {
  uint16_t tex;
  uint32_t first, count;
};

struct FilmParams {
  float dt = 1.f / 60.f;
  float mobility = .7f; // rho g / 3 mu, m/s per mm^2
  float thin = 1.f;     // fluidity relative to real blood; scales the speed limits below
  float contact = 1.f;  // grip of dry surfaces relative to reality
  void setViscosity(float relative) { thin = 1.f / relative, mobility = .7f * thin; }
  float ageRate = 1.f; // 1 = clots and dries in roughly ten minutes
};

inline float valueNoise(int x, int y, uint32_t seed) {
  return float(hash32(uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ seed) >> 8) *
         (1.f / 16777216.f);
}
inline float smoothNoise(float x, float y, uint32_t seed) {
  int ix = int(floorf(x)), iy = int(floorf(y));
  float fx = x - float(ix), fy = y - float(iy);
  fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
  return lerpf(lerpf(valueNoise(ix, iy, seed), valueNoise(ix + 1, iy, seed), fx),
               lerpf(valueNoise(ix, iy + 1, seed), valueNoise(ix + 1, iy + 1, seed), fx), fy);
}

// Tile space: u, v in the surface plane and w along the axis.
inline void toTile(int axis, V3 p, float &u, float &v, float &w) {
  if (axis == 0)
    u = p.z, v = p.y, w = p.x;
  else if (axis == 1)
    u = p.x, v = p.z, w = p.y;
  else
    u = p.x, v = p.y, w = p.z;
}
inline V3 fromTile(int axis, float u, float v, float w) {
  return axis == 0 ? V3{w, v, u} : axis == 1 ? V3{u, w, v} : V3{u, v, w};
}
inline int dominantAxis(V3 n) {
  float x = fabsf(n.x), y = fabsf(n.y) * 1.15f, z = fabsf(n.z);
  return y >= x && y >= z ? 1 : x >= z ? 0 : 2;
}

struct Drip {
  V3 p, n;
  float ml;
  float age;
};

// How readily one cell sheds liquid to a lower one. Returns mm transferred.
inline float filmFlow(float src, float dst, float dstSoaked, float dropM, float cell, float ny,
                      float pin, float age, const FilmParams &P,
                      float residue = 1.f) {
  float slope = dropM / cell;
  float sn = slope / sqrtf(1.f + slope * slope);
  if (dst < .012f && dstSoaked < .03f) {
    // A dry front only moves once weight behind it beats the contact line.
    float drive = src * 1e-3f * (.5f * ny * src * 1e-3f + sn * .010f) * 10388.f;
    if (drive < .017f * pin * P.contact)
      return 0;
  }
  float keep = (.035f + .03f * pin * P.contact * (1.f - sn)) * residue;
  float move = src - keep;
  if (move <= 0)
    return 0;
  float fluid = 1.f - 1.15f * age;
  if (fluid <= 0)
    return 0;
  float q = P.mobility * fluid * fluid * sn * src * src * src * P.dt / cell;
  // At most a share per step, so four neighbours never take more than there is;
  // thin blood falling straight down may hurry.
  float share = P.thin < 1.f ? .22f * P.thin : .22f + .26f * sn * fminf(P.thin - 1.f, 1.f);
  float cap = fminf(move * share, dropM * 200.f); // never overshoot the level surface
  return q < cap ? q : cap;
}
// Capillary spread inside the material.
inline float wickFlow(float si, float sj, float cap, float rate, float dt) {
  float from = si > sj ? si : sj;
  float sat = from / cap;
  if (sat < .22f)
    return 0;
  float d = rate * sat * dt;
  if (d > .2f)
    d = .2f;
  return (si - sj) * d;
}

struct Tile {
  int axis, sign, iu, iv;
  uint16_t obj;
  uint32_t id;
  bool awake = false, dirty = false, geometryDirty = true, used = false, settled = false;
  int calm = 0;
  bool due = false;
  uint32_t duePace = 1;
  uint32_t pace = 1;      // steps every so many ticks: slow films need no fine time step
  float peak = 0, wickClock = 0;
  float seedW = 0;
  int u0 = TN, u1 = -1, v0 = TN, v1 = -1; // cells holding blood
  Tile *nb[4] = {};                       // -u, +u, -v, +v
  uint8_t nbTried = 0;
  double touched = 0, uploaded = 0;
  float volume = 0; // ml
  V3 center, normal;
  std::vector<TileVertex> verts;
  std::vector<TileBatch> batches;
  void *gpu = nullptr;

  float depth[TN * TN];
  float h[TN * TN];
  float s[TN * TN];
  uint8_t age[TN * TN];
  uint8_t mat[TN * TN];
  int8_t bump[TN * TN]; // 0.025 mm steps
  uint8_t grip[TN * TN]; // contact line strength around that of the material, 32 = 1

  static int at(int u, int v) { return v * TN + u; }
  bool has(int i) const { return depth[i] < 1e29f; }
  float heightOf(int i, int v) const {
    return (axis == 1 ? depth[i] : (float(iv * TN + v) + .5f) * TC) + float(bump[i]) * 2.5e-5f;
  }
  V3 worldOf(int u, int v) const {
    int i = at(u, v);
    return fromTile(axis, (float(iu * TN + u) + .5f) * TC, (float(iv * TN + v) + .5f) * TC,
                    depth[i]);
  }
  void include(int u, int v) {
    if (u < u0) u0 = u;
    if (u > u1) u1 = u;
    if (v < v0) v0 = v;
    if (v > v1) v1 = v;
  }
  void add(int u, int v, float mm, float newAge) {
    int i = at(u, v);
    float m = h[i] + s[i] * .5f;
    age[i] = uint8_t((float(age[i]) * m + newAge * 255.f * mm) / (m + mm + 1e-6f));
    h[i] += mm;
    volume += mm * CELL_MM2 * 1e-3f;
    include(u, v);
    awake = dirty = used = true;
    settled = false;
    calm = 0;
    pace = 1;
  }

  // Blood runs down in separate streams: a wet front breaks through where the
  // surface holds it least and drains its surroundings. Smooth materials have
  // long weak lines, rough ones an irregular maze. Coordinates are in world metres.
  uint8_t gripAt(const Substrate &m, float wu, float wv, float steep) const {
    float f = 100.f / m.comb, along = axis == 1 ? 1.f : .06f + .8f * m.stray * m.stray;
    float bend = (smoothNoise(wu * 11.25f, wv * 11.25f, 911u) - .5f) * .088f * m.stray;
    float n = smoothNoise((wu + bend) * f, wv * f * along, 401u) * .75f +
              smoothNoise(wu * 125.f, wv * 125.f * along, 577u) * .25f;
    float x = clampf((n - .34f) / .26f, 0, 1);
    x = x * x * (3 - 2 * x);
    return uint8_t(clampf(32.f * (1.f + steep * (x * 5.2f - .45f)), 4.f, 255.f));
  }

  // Fills depth/material from triangles, starting at (su, sv, sw) and staying
  // on the same sheet of surface; also cuts the matching drawable mesh.
  bool build(const SurfaceDb &db, float su, float sv, float sw) {
    float lou = float(iu) * TILE, lov = float(iv) * TILE;
    std::vector<float> cand(size_t(TN) * TN, NOWHERE);
    for (int i = 0; i < TN * TN; i++) {
      depth[i] = NOWHERE;
      h[i] = s[i] = 0;
      age[i] = 0;
      mat[i] = 255;
      bump[i] = 0;
      grip[i] = 32;
    }
    std::vector<uint32_t> list;
    gather(db, lou, lov, sw, list);
    struct Item {
      uint32_t t;
      float a, b, c;
    };
    std::vector<Item> items;
    for (uint32_t id : list) {
      const SurfTri &t = db.tris[id];
      float q[3][3];
      for (int k = 0; k < 3; k++)
        toTile(axis, t.p[k], q[k][0], q[k][1], q[k][2]);
      float det = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) -
                  (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]);
      if (fabsf(det) < 1e-9f)
        continue;
      Item it;
      it.t = id;
      it.a = ((q[1][2] - q[0][2]) * (q[2][1] - q[0][1]) -
              (q[2][2] - q[0][2]) * (q[1][1] - q[0][1])) / det;
      it.b = ((q[1][0] - q[0][0]) * (q[2][2] - q[0][2]) -
              (q[2][0] - q[0][0]) * (q[1][2] - q[0][2])) / det;
      it.c = q[0][2] - it.a * q[0][0] - it.b * q[0][1];
      items.push_back(it);
    }
    float seedA = 0, seedB = 0, best = 1e9f;
    for (auto &it : items) {
      float d = fabsf(it.a * su + it.b * sv + it.c - sw);
      if (d < best && inside(db.tris[it.t], su, sv, .01f))
        best = d, seedA = it.a, seedB = it.b;
    }
    std::vector<uint32_t> owner(size_t(TN) * TN, 0xffffffffu);
    for (auto &it : items) {
      const SurfTri &t = db.tris[it.t];
      raster(t, lou, lov, [&](int u, int v) {
        float cu = lou + (float(u) + .5f) * TC, cv = lov + (float(v) + .5f) * TC;
        float w = it.a * cu + it.b * cv + it.c;
        float dist = sqrtf((cu - su) * (cu - su) + (cv - sv) * (cv - sv));
        float want = sw + clampf(seedA, -1, 1) * (cu - su) + clampf(seedB, -1, 1) * (cv - sv);
        float off = fabsf(w - want);
        if (off > .05f + dist * .75f)
          return;
        int i = at(u, v);
        // Of two sheets lying on each other the outer one is the visible one.
        float score = off - float(sign) * w * (off < .06f ? 1.f : 0.f);
        if (off < .06f)
          score = -10.f - float(sign) * w * .01f;
        if (owner[size_t(i)] == 0xffffffffu || score < cand[size_t(i)]) {
          cand[size_t(i)] = score;
          owner[size_t(i)] = it.t;
          depth[i] = w;
          mat[i] = t.mat;
        }
      });
    }
    int count = 0;
    const float lean = axis == 1 ? fminf(sqrtf(seedA * seedA + seedB * seedB), .3f) : .3f;
    for (int v = 0; v < TN; v++)
      for (int u = 0; u < TN; u++) {
        int i = at(u, v);
        if (!has(i))
          continue;
        count++;
        float wu = (float(iu * TN + u) + .5f) * TC, wv = (float(iv * TN + v) + .5f) * TC;
        float tr = 0.f;
        uint32_t tid = owner[size_t(i)];
        if (tid != 0xffffffffu) {
          const SurfTri &t = db.tris[tid];
          if (t.tex < db.texReliefs.size() && !db.texReliefs[t.tex].height.empty()) {
            float q[3][3];
            for (int k = 0; k < 3; k++)
              toTile(axis, t.p[k], q[k][0], q[k][1], q[k][2]);
            float det = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) -
                        (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]);
            if (fabsf(det) > 1e-9f) {
              float b1 = ((wu - q[0][0]) * (q[2][1] - q[0][1]) -
                          (q[2][0] - q[0][0]) * (wv - q[0][1])) / det;
              float b2 = ((q[1][0] - q[0][0]) * (wv - q[0][1]) -
                          (wu - q[0][0]) * (q[1][1] - q[0][1])) / det;
              float b0 = 1.f - b1 - b2;
              float bu = t.uv[0][0] * b0 + t.uv[1][0] * b1 + t.uv[2][0] * b2;
              float bv = t.uv[0][1] * b0 + t.uv[1][1] * b1 + t.uv[2][1] * b2;
              tr = db.sampleRelief(t.tex, bu, bv);
            }
          }
        }
        const Substrate &m = substrate(mat[i]);
        if (axis == 1) {
          // Smooth multi-scale floor undulations + visual texture relief (grooves < 0, ridges > 0).
          float rough = clampf((m.pinning - .5f) * 1.0f, .18f, 1.3f) * (1.f + (1.5f + 4.0f * m.stray) * lean);
          float k = (smoothNoise(wu * 5.5f, wv * 5.5f, 77u) - .5f) * 1.2f +
                    (smoothNoise(wu * 16.f, wv * 16.f, 131u) - .5f) * .5f;
          float texAmp = clampf(.35f + .75f * m.stray, .25f, 1.15f); // mm
          float mm = k * rough * .45f + tr * texAmp;
          bump[i] = int8_t(clampf(mm * 40.f, -120.f, 120.f));
          float gNoise = smoothNoise(wu * 9.f, wv * 9.f, 401u) * .65f +
                         smoothNoise(wu * 28.f, wv * 28.f, 577u) * .35f;
          float gVal = 32.f * (1.f + (gNoise - .5f) * .35f + tr * .32f);
          grip[i] = uint8_t(clampf(gVal, 8.f, 96.f));
        } else {
          // Contact line hysteresis makes runs wander, the more so on a slope.
          float rough = clampf((m.pinning - .5f) * 1.1f, .22f, 1.6f) * (1.f + (3.f + 9.f * m.stray) * lean);
          float k = (smoothNoise(wu * 22.5f, wv * 22.5f, 77u) - .5f) * 1.5f +
                    (smoothNoise(wu * 77.5f, wv * 77.5f, 131u) - .5f) * .8f;
          float texAmp = clampf(.25f + .6f * m.stray, .2f, .9f);
          bump[i] = int8_t(clampf((k * rough * 1.0f + tr * texAmp) * 40.f, -120.f, 120.f));
          float g = float(gripAt(m, wu, wv, lean / .3f)) * (1.f + tr * .28f);
          grip[i] = uint8_t(clampf(g, 4.f, 255.f));
        }
      }
    if (count < 1)
      return false;
    int mid = -1, bestR = 1 << 30;
    for (int v = 0; v < TN; v += 4)
      for (int u = 0; u < TN; u += 4)
        if (has(at(u, v))) {
          int r = (u - TN / 2) * (u - TN / 2) + (v - TN / 2) * (v - TN / 2);
          if (r < bestR)
            bestR = r, mid = at(u, v);
        }
    if (mid < 0)
      for (int i = 0; i < TN * TN && mid < 0; i++)
        if (has(i))
          mid = i;
    center = fromTile(axis, lou + TILE * .5f, lov + TILE * .5f, depth[mid]);
    mesh(db, owner, lou, lov);
    return true;
  }

private:
  bool inside(const SurfTri &t, float u, float v, float eps) const {
    float q[3][3];
    for (int k = 0; k < 3; k++)
      toTile(axis, t.p[k], q[k][0], q[k][1], q[k][2]);
    float area = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) -
                 (q[1][1] - q[0][1]) * (q[2][0] - q[0][0]);
    float sg = area < 0 ? -1.f : 1.f;
    for (int k = 0; k < 3; k++) {
      float *a = q[k], *b = q[(k + 1) % 3];
      float ex = b[0] - a[0], ey = b[1] - a[1];
      if ((ex * (v - a[1]) - ey * (u - a[0])) * sg < -eps * sqrtf(ex * ex + ey * ey))
        return false;
    }
    return true;
  }
  void gather(const SurfaceDb &db, float lou, float lov, float sw, std::vector<uint32_t> &out) {
    V3 a = fromTile(axis, lou, lov, sw - .55f), b = fromTile(axis, lou + TILE, lov + TILE, sw + .55f);
    for (int x = int(floorf(a.x)); x <= int(floorf(b.x)); x++)
      for (int z = int(floorf(a.z)); z <= int(floorf(b.z)); z++) {
        auto it = db.grid.find(SurfaceDb::key(x, z));
        if (it == db.grid.end())
          continue;
        for (uint32_t id : it->second) {
          const SurfTri &t = db.tris[id];
          if (!db.alive(t) || t.obj != obj)
            continue;
          float nn = (axis == 0 ? t.n.x : axis == 1 ? t.n.y : t.n.z) * float(sign);
          if (nn < .30f)
            continue;
          bool skip = false;
          for (int k = 0; k < 3 && !skip; k++) {
            float A[3] = {a.x, a.y, a.z}, B[3] = {b.x, b.y, b.z};
            float lo = 1e9f, hi = -1e9f;
            for (int j = 0; j < 3; j++) {
              float c = k == 0 ? t.p[j].x : k == 1 ? t.p[j].y : t.p[j].z;
              lo = fminf(lo, c), hi = fmaxf(hi, c);
            }
            skip = hi < A[k] || lo > B[k];
          }
          if (skip)
            continue;
          bool dup = false;
          for (uint32_t o : out)
            dup |= o == id;
          if (!dup)
            out.push_back(id);
        }
      }
  }
  template <class F> void raster(const SurfTri &t, float lou, float lov, F f) const {
    float q[3][3];
    float mnu = 1e9f, mxu = -1e9f, mnv = 1e9f, mxv = -1e9f;
    for (int k = 0; k < 3; k++) {
      toTile(axis, t.p[k], q[k][0], q[k][1], q[k][2]);
      q[k][0] = (q[k][0] - lou) / TC;
      q[k][1] = (q[k][1] - lov) / TC;
      mnu = fminf(mnu, q[k][0]), mxu = fmaxf(mxu, q[k][0]);
      mnv = fminf(mnv, q[k][1]), mxv = fmaxf(mxv, q[k][1]);
    }
    float area = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) -
                 (q[1][1] - q[0][1]) * (q[2][0] - q[0][0]);
    float sg = area < 0 ? -1.f : 1.f;
    int a0 = int(clampf(floorf(mnu), 0, TN - 1)), a1 = int(clampf(ceilf(mxu), 0, TN - 1)),
        b0 = int(clampf(floorf(mnv), 0, TN - 1)), b1 = int(clampf(ceilf(mxv), 0, TN - 1));
    if (mxu < 0 || mnu > TN || mxv < 0 || mnv > TN)
      return;
    float e[3][3];
    for (int k = 0; k < 3; k++) {
      float *a = q[k], *b = q[(k + 1) % 3];
      float ex = b[0] - a[0], ey = b[1] - a[1], l = sqrtf(ex * ex + ey * ey) + 1e-9f;
      e[k][0] = -ey * sg / l, e[k][1] = ex * sg / l;
      e[k][2] = -(e[k][0] * a[0] + e[k][1] * a[1]) + .05f;
    }
    for (int v = b0; v <= b1; v++)
      for (int u = a0; u <= a1; u++) {
        float x = float(u) + .5f, y = float(v) + .5f;
        if (e[0][0] * x + e[0][1] * y + e[0][2] >= 0 && e[1][0] * x + e[1][1] * y + e[1][2] >= 0 &&
            e[2][0] * x + e[2][1] * y + e[2][2] >= 0)
          f(u, v);
      }
  }

  struct ClipV {
    float w[3]; // barycentric
    float u, v;
  };
  void mesh(const SurfaceDb &db, const std::vector<uint32_t> &owner, float lou, float lov) {
    verts.clear();
    batches.clear();
    std::vector<uint32_t> ids;
    for (uint32_t o : owner)
      if (o != 0xffffffffu && (ids.empty() || ids.back() != o)) {
        bool dup = false;
        for (uint32_t k : ids)
          dup |= k == o;
        if (!dup)
          ids.push_back(o);
      }
    V3 sum{};
    for (size_t i = 0; i < ids.size(); i++) // group by texture
      for (size_t j = i + 1; j < ids.size(); j++)
        if (db.tris[ids[j]].tex < db.tris[ids[i]].tex) {
          uint32_t k = ids[i];
          ids[i] = ids[j], ids[j] = k;
        }
    for (uint32_t id : ids) {
      const SurfTri &t = db.tris[id];
      ClipV poly[12];
      int n = 3;
      for (int k = 0; k < 3; k++) {
        float w;
        poly[k] = {};
        poly[k].w[k] = 1;
        toTile(axis, t.p[k], poly[k].u, poly[k].v, w);
      }
      for (int side = 0; side < 4 && n; side++) {
        ClipV o[12];
        int m = 0;
        for (int k = 0; k < n; k++) {
          const ClipV &a = poly[k], &b = poly[(k + 1) % n];
          float da = clipDist(a, side, lou, lov), dbb = clipDist(b, side, lou, lov);
          if (da >= 0 && m < 12)
            o[m++] = a;
          if ((da >= 0) != (dbb >= 0) && m < 12) {
            float k2 = da / (da - dbb);
            ClipV c;
            for (int j = 0; j < 3; j++)
              c.w[j] = lerpf(a.w[j], b.w[j], k2);
            c.u = lerpf(a.u, b.u, k2), c.v = lerpf(a.v, b.v, k2);
            o[m++] = c;
          }
        }
        n = m;
        for (int k = 0; k < n; k++)
          poly[k] = o[k];
      }
      if (n < 3)
        continue;
      sum += t.n;
      if (batches.empty() || batches.back().tex != t.tex)
        batches.push_back({t.tex, uint32_t(verts.size()), 0});
      TileVertex q[12];
      for (int k = 0; k < n; k++) {
        const float *w = poly[k].w;
        q[k].p = t.p[0] * w[0] + t.p[1] * w[1] + t.p[2] * w[2];
        q[k].n = t.n;
        q[k].u = ((poly[k].u - lou) / TC + float(TG)) / float(TT);
        q[k].v = ((poly[k].v - lov) / TC + float(TG)) / float(TT);
        q[k].bu = t.uv[0][0] * w[0] + t.uv[1][0] * w[1] + t.uv[2][0] * w[2];
        q[k].bv = t.uv[0][1] * w[0] + t.uv[1][1] * w[1] + t.uv[2][1] * w[2];
      }
      for (int k = 1; k + 1 < n; k++) {
        verts.push_back(q[0]);
        verts.push_back(q[k]);
        verts.push_back(q[k + 1]);
        batches.back().count += 3;
      }
    }
    normal = unit(sum);
    geometryDirty = true;
  }
  static float clipDist(const ClipV &p, int side, float lou, float lov) {
    switch (side) {
    case 0: return p.u - lou;
    case 1: return lou + TILE - p.u;
    case 2: return p.v - lov;
    default: return lov + TILE - p.v;
    }
  }

public:
  bool linked(int i, int j, float &fall, bool diag = false) const {
    if (!has(j))
      return false;
    float d = depth[j] - depth[i];
    float sc = diag ? 1.414f : 1.f;
    fall = 0;
    if (axis != 1)
      return fabsf(d) < .014f * sc;
    if (fabsf(d) < .010f * sc)
      return true;
    fall = d;
    return sign > 0 && fabsf(d) < .45f;
  }

  // One explicit 8-neighbor isotropic step. Edges between tiles are handled by World.
  void step(const FilmParams &P, float *delta, std::vector<Drip> &drips, Rng &rng) {
    if (u1 < u0)
      return;
    int a0 = u0 > 0 ? u0 - 1 : 0, a1 = u1 < TN - 1 ? u1 + 1 : TN - 1, b0 = v0 > 0 ? v0 - 1 : 0,
        b1 = v1 < TN - 1 ? v1 + 1 : TN - 1;
    for (int v = b0; v <= b1; v++)
      memset(delta + at(a0, v), 0, size_t(a1 - a0 + 1) * sizeof(float));
    float moved = 0;
    int wet = 0;
    peak = 0;
    float ny = axis == 1 ? float(sign) : 0.f;
    constexpr float DIAG_D = TC * 1.41421356f;
    constexpr float W_CARD = 2.f / 3.f;
    constexpr float W_DIAG = 1.f / 3.f;
    for (int v = b0; v <= b1; v++) {
      const float *row = h + at(0, v), *below = v < b1 ? row + TN : nullptr;
      for (int u = a0; u <= a1; u++) {
        int i = at(u, v);
        if (!has(i))
          continue;
        float here = row[u];
        // Cardinal pairs: +u, +v
        if (u < a1 && here + row[u + 1] >= .012f) {
          float fall;
          if (linked(i, i + 1, fall, false)) {
            float q = exchange(*this, i, v, *this, i + 1, v, fall, ny, P, delta, delta, TC, W_CARD);
            moved += q;
            peak = fmaxf(peak, q);
          }
        }
        if (below && here + below[u] >= .012f) {
          float fall;
          if (linked(i, i + TN, fall, false)) {
            float q = exchange(*this, i, v, *this, i + TN, v + 1, fall, ny, P, delta, delta, TC, W_CARD);
            moved += q;
            peak = fmaxf(peak, q);
          }
        }
        // Diagonal pairs: (+1, +1), (-1, +1)
        if (below && u < a1 && here + below[u + 1] >= .012f) {
          float fall;
          if (linked(i, i + TN + 1, fall, true)) {
            float q = exchange(*this, i, v, *this, i + TN + 1, v + 1, fall, ny, P, delta, delta, DIAG_D, W_DIAG);
            moved += q;
            peak = fmaxf(peak, q);
          }
        }
        if (below && u > a0 && here + below[u - 1] >= .012f) {
          float fall;
          if (linked(i, i + TN - 1, fall, true)) {
            float q = exchange(*this, i, v, *this, i + TN - 1, v + 1, fall, ny, P, delta, delta, DIAG_D, W_DIAG);
            moved += q;
            peak = fmaxf(peak, q);
          }
        }
      }
    }
    const bool ceiling = axis == 1 && sign < 0;
    int nu0 = TN, nu1 = -1, nv0 = TN, nv1 = -1;
    float vol = 0;
    for (int v = b0; v <= b1; v++)
      for (int u = a0; u <= a1; u++) {
        int i = at(u, v);
        if ((h[i] == 0.f && delta[i] == 0.f && s[i] == 0.f) || !has(i))
          continue;
        const Substrate &m = substrate(mat[i]);
        float x = h[i] + delta[i];
        if (x < 0)
          x = 0;
        if (x > 1e-4f && s[i] < m.capacity) {
          float room = 1.f - s[i] / m.capacity;
          float q = m.absorb * (.25f + .75f * room) * P.dt * (x < .05f ? 2.f : 1.f);
          if (q > x) q = x;
          if (q > m.capacity - s[i]) q = m.capacity - s[i];
          x -= q;
          s[i] += q;
          if (q > 1e-6f)
            moved += q * .5f;
        }
        h[i] = x;
        if (x + s[i] > 1e-4f) {
          if (u < nu0) nu0 = u;
          if (u > nu1) nu1 = u;
          if (v < nv0) nv0 = v;
          if (v > nv1) nv1 = v;
          vol += x + s[i];
          wet++;
        }
        // Liquid reaching an edge or hanging from a ceiling falls off.
        if (x > .45f && age[i] < 200) {
          bool lip = ceiling ? x > .9f
                             : axis != 1 && v > 0 && !has(at(u, v - 1)) && x > .5f;
          if (lip && rng.unit() < .25f) {
            float take = x - .22f, ml = take * CELL_MM2 * 1e-3f;
            h[i] = .22f;
            for (int d = -1; d <= 1; d += 2) {
              int w = u + d;
              if (w < 0 || w >= TN || !has(at(w, v)) || h[at(w, v)] < .3f)
                continue;
              float q = h[at(w, v)] - .25f;
              h[at(w, v)] -= q;
              ml += q * CELL_MM2 * 1e-3f;
            }
            V3 n = axis == 0 ? V3{float(sign), 0, 0} : axis == 1 ? V3{0, float(sign), 0}
                                                                 : V3{0, 0, float(sign)};
            drips.push_back({worldOf(u, v) + n * .006f, n, ml, float(age[i]) / 255.f});
            moved += take;
          }
        }
      }
    wickClock += P.dt;
    if (wickClock > .12f) {
      wick(wickClock, a0, a1, b0, b1, moved);
      wickClock = 0;
      if (u1 >= u0) { // the soaked front may have crept outwards
        nu0 = std::min(nu0, a0), nu1 = std::max(nu1, a1);
        nv0 = std::min(nv0, b0), nv1 = std::max(nv1, b1);
      }
    }
    u0 = nu0, u1 = nu1, v0 = nv0, v1 = nv1;
    volume = vol * CELL_MM2 * 1e-3f;
    if (moved > 1e-3f)
      dirty = true;
    if (peak > .02f)
      pace = pace > 1 ? pace / 2 : 1;
    else if (peak < .005f)
      pace = pace < 8 ? pace * 2 : 8;
    calm = moved < 2e-3f + 4e-6f * float(wet) * float(pace) ? calm + 1 : 0;
    if (calm > 45)
      awake = false;
  }

  // Local wet neighbor support around cell idx (surface tension cohesion at contact line).
  static float wetSupport(const Tile &D, int idx) {
    int u = idx % TN, v = idx / TN;
    float w = 0.f;
    if (u > 0 && D.h[idx - 1] > .012f) w += 1.f;
    if (u < TN - 1 && D.h[idx + 1] > .012f) w += 1.f;
    if (v > 0 && D.h[idx - TN] > .012f) w += 1.f;
    if (v < TN - 1 && D.h[idx + TN] > .012f) w += 1.f;
    if (u > 0 && v > 0 && D.h[idx - TN - 1] > .012f) w += .5f;
    if (u < TN - 1 && v > 0 && D.h[idx - TN + 1] > .012f) w += .5f;
    if (u > 0 && v < TN - 1 && D.h[idx + TN - 1] > .012f) w += .5f;
    if (u < TN - 1 && v < TN - 1 && D.h[idx + TN + 1] > .012f) w += .5f;
    return w * (1.f / 6.f);
  }

  // Moves liquid between two neighbouring cells, possibly of different tiles.
  static float exchange(const Tile &A, int i, int vi, const Tile &B, int j, int vj, float fall,
                        float ny, const FilmParams &P, float *da, float *db,
                        float dist = TC, float weight = 1.f) {
    float yi = A.heightOf(i, vi), yj = B.heightOf(j, vj);
    float drop = fall != 0.f ? -fall * 4.f : (yi - yj) + (A.h[i] - B.h[j]) * 1e-3f * (ny > 0 ? 1.f : TENSION);
    bool fwd = drop > 0;
    const Tile &S = fwd ? A : B, &D = fwd ? B : A;
    int a = fwd ? i : j, b = fwd ? j : i;
    float src = S.h[a];
    if (src < .012f)
      return 0;
    const Substrate &m = substrate(D.mat[b]);
    float jitter;
    if (ny > 0) {
      // Floors: smooth spatial relief without pixel white noise, plus contact-line cohesion.
      jitter = clampf(1.f + float(D.bump[b]) * .005f, .65f, 1.45f) * float(D.grip[b]) * (1.f / 32.f);
      if (D.h[b] < .012f && D.s[b] < .03f) {
        float ws = wetSupport(D, b);
        jitter *= clampf(1.40f - 1.35f * ws, .18f, 1.35f);
      }
    } else {
      jitter = clampf(.92f + float(D.bump[b]) * .006f, .55f, 1.6f) * float(D.grip[b]) * (1.f / 32.f);
    }
    float q = filmFlow(src, D.h[b], D.s[b], fabsf(drop), dist, ny > 0 ? 1.f : 0.f,
                       m.pinning * jitter, float(S.age[a]) * (1.f / 255.f), P,
                       clampf(1.f - float(S.bump[a]) * .018f, .45f, 1.9f)) * weight;
    if (q <= 0)
      return 0;
    (fwd ? da : db)[a] -= q;
    (fwd ? db : da)[b] += q;
    Tile &T = const_cast<Tile &>(D);
    float mass = T.h[b] + T.s[b] * .5f;
    T.age[b] = uint8_t((float(T.age[b]) * mass + float(S.age[a]) * q) / (mass + q + 1e-6f));
    return q;
  }

  void wick(float dt, int a0, int a1, int b0, int b1, float &moved) {
    constexpr float RATE_SCALE = (.004f / TC) * (.004f / TC);
    for (int v = b0; v <= b1; v++)
      for (int u = a0; u <= a1; u++) {
        int i = at(u, v);
        float si = s[i];
        for (int k = 0; k < 2; k++) {
          if (k ? v == b1 : u == a1)
            continue;
          int j = k ? i + TN : i + 1;
          if ((si < .02f && s[j] < .02f) || mat[j] != mat[i] || !has(i))
            continue;
          const Substrate &m = substrate(mat[i]);
          if (m.wick <= 0 || fabsf(depth[j] - depth[i]) > .012f)
            continue;
          float wu = float(iu * TN + u) * TC, wv = float(iv * TN + v) * TC;
          float weave = .55f + .9f * smoothNoise(wu * 35.f + float(k) * 7.f, wv * 35.f, 313u ^ id);
          float q = wickFlow(s[i], s[j], m.capacity, m.wick * weave * RATE_SCALE, dt);
          s[i] -= q;
          s[j] += q;
          moved += fabsf(q) * .3f;
        }
      }
  }

  // Clotting and drying; cheap, run about once a second.
  void ageBy(float seconds) {
    if (settled || u1 < u0)
      return;
    bool young = false;
    for (int v = v0; v <= v1; v++)
      for (int u = u0; u <= u1; u++) {
        int i = at(u, v);
        if (age[i] == 255 || h[i] + s[i] < 1e-4f)
          continue;
        float tau = (90.f + 420.f * fminf(h[i], 2.f) + 120.f * fminf(s[i], 1.f)) /
                    (substrate(mat[i]).drying + 1e-3f);
        float a = float(age[i]) + 255.f * seconds / tau + valueNoise(i, int(touched), id) - .5f;
        age[i] = uint8_t(clampf(a, float(age[i]), 255.f));
        young |= age[i] < 255;
      }
    dirty = true;
    settled = !young;
  }
};
