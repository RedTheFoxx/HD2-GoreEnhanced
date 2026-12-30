#pragma once
#include "material.h"
#include "vec.h"
#include <algorithm>
#include <string.h>
#include <unordered_map>
#include <vector>

// Automatic unwrap of a character mesh. The game's own UVs overlap and mirror,
// so blood gets its own chart layout: each texel belongs to one place on the
// body and knows its four neighbours, even across chart borders.
struct AtlasInput {
  struct Vertex {
    V3 p, n;
    float u, v;
  };
  std::vector<Vertex> verts;
  std::vector<uint16_t> tris;     // 3 per triangle
  std::vector<uint8_t> triGroup;  // game face group
  std::vector<uint8_t> groupMat;  // SubstrateId, 255 = never bloodied
};

struct Atlas {
  static constexpr int SIZE = 768, PAD = 3;
  struct Vertex {
    uint16_t src;
    float u, v;   // blood atlas
    float bu, bv; // game texture
  };
  struct Texel {
    uint16_t tri;
    uint8_t b0, b1; // barycentric of corners 0 and 1, /255
  };
  uint32_t hash = 0;
  int sourceVerts = 0, charts = 0;
  float cell = .004f; // metres per texel
  std::vector<Vertex> verts;
  std::vector<uint16_t> index; // 3 per triangle, same order as input
  std::vector<uint16_t> srcIndex;
  std::vector<uint8_t> triGroup, groupMat;
  std::vector<Texel> texel;
  std::vector<int32_t> pixel;    // texel -> pixel
  std::vector<int32_t> owner;    // pixel -> texel or -1
  std::vector<int32_t> nb;       // 4 per texel, -1 = none
  std::vector<uint8_t> mat;      // per texel
  std::vector<float> relief;     // folds and creases, metres: runs wander around them
  std::vector<uint8_t> grain;    // how readily the weave takes blood, 128 = average
  std::vector<uint32_t> gutter;  // pairs (pixel, texel)

  int find(int tri, float b0, float b1) const {
    if (tri < 0 || size_t(tri) * 3 + 2 >= index.size())
      return -1;
    const Vertex &a = verts[index[size_t(tri) * 3]], &b = verts[index[size_t(tri) * 3 + 1]],
                 &c = verts[index[size_t(tri) * 3 + 2]];
    float b2 = 1 - b0 - b1;
    int x = int((a.u * b0 + b.u * b1 + c.u * b2) * float(SIZE)),
        y = int((a.v * b0 + b.v * b1 + c.v * b2) * float(SIZE));
    for (int r = 0; r < 4; r++)
      for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
          int X = x + dx, Y = y + dy;
          if ((abs(dx) != r && abs(dy) != r) || X < 0 || Y < 0 || X >= SIZE || Y >= SIZE)
            continue;
          int t = owner[size_t(Y) * SIZE + size_t(X)];
          if (t >= 0)
            return t;
        }
    return -1;
  }

  bool build(const AtlasInput &in) {
    const int nt = int(in.tris.size() / 3), nv = int(in.verts.size());
    if (nt < 1 || nv < 3 || in.triGroup.size() != size_t(nt))
      return false;
    sourceVerts = nv;
    triGroup = in.triGroup;
    groupMat = in.groupMat;
    srcIndex = in.tris;
    // Weld by position to recover the real surface behind texture seams.
    std::unordered_map<uint64_t, int> weld;
    std::vector<int> w(static_cast<size_t>(nv));
    for (int i = 0; i < nv; i++) {
      V3 p = in.verts[size_t(i)].p;
      auto q = [](float f) { return uint64_t(uint32_t(int(floorf(f * 5000.f + .5f))) & 0x1fffff); };
      uint64_t k = q(p.x) << 42 | q(p.y) << 21 | q(p.z);
      w[size_t(i)] = weld.emplace(k, i).first->second;
    }
    std::vector<V3> n(static_cast<size_t>(nt));
    std::vector<float> area(static_cast<size_t>(nt));
    std::unordered_map<uint64_t, std::vector<int>> edges;
    auto ekey = [](int a, int b) {
      return a < b ? uint64_t(a) << 32 | uint32_t(b) : uint64_t(b) << 32 | uint32_t(a);
    };
    V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (int t = 0; t < nt; t++) {
      const uint16_t *v = &in.tris[size_t(t) * 3];
      if (v[0] >= nv || v[1] >= nv || v[2] >= nv)
        return false;
      V3 a = in.verts[v[0]].p, b = in.verts[v[1]].p, c = in.verts[v[2]].p;
      V3 x = cross(b - a, c - a);
      area[size_t(t)] = len(x) * .5f;
      V3 vn = in.verts[v[0]].n + in.verts[v[1]].n + in.verts[v[2]].n;
      n[size_t(t)] = unit(dot(x, vn) < 0 ? -x : x, unit(vn));
      for (int k = 0; k < 3; k++)
        edges[ekey(w[v[k]], w[v[(k + 1) % 3]])].push_back(t);
      for (V3 p : {a, b, c}) {
        lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
        hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
      }
    }
    V3 ext = hi - lo;
    V3 up = ext.y >= ext.x && ext.y >= ext.z ? V3{0, 1, 0} : ext.z >= ext.x ? V3{0, 0, 1} : V3{1, 0, 0};

    std::vector<int> order(static_cast<size_t>(nt)), chartOf(static_cast<size_t>(nt), -1);
    for (int t = 0; t < nt; t++)
      order[size_t(t)] = t;
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return area[size_t(a)] > area[size_t(b)]; });
    struct Chart {
      V3 u, v;
      float minU, minV, w, h;
      int x, y;
      std::vector<int> tris;
    };
    std::vector<Chart> ch;
    for (int seed : order) {
      if (chartOf[size_t(seed)] >= 0 || usable(seed) == false)
        continue;
      Chart c;
      int id = int(ch.size());
      V3 sum = n[size_t(seed)] * area[size_t(seed)];
      c.tris.push_back(seed);
      chartOf[size_t(seed)] = id;
      for (size_t q = 0; q < c.tris.size(); q++) {
        const uint16_t *v = &in.tris[size_t(c.tris[q]) * 3];
        for (int k = 0; k < 3; k++)
          for (int o : edges[ekey(w[v[k]], w[v[(k + 1) % 3]])]) {
            if (chartOf[size_t(o)] >= 0 || !usable(o))
              continue;
            V3 m = unit(sum);
            if (dot(m, n[size_t(o)]) < .62f || dot(n[size_t(seed)], n[size_t(o)]) < .45f)
              continue;
            chartOf[size_t(o)] = id;
            sum += n[size_t(o)] * area[size_t(o)];
            c.tris.push_back(o);
          }
      }
      V3 m = unit(sum);
      V3 vv = up - m * dot(up, m);
      if (len2(vv) < .04f)
        vv = perpendicular(m);
      c.v = unit(vv);
      c.u = unit(cross(c.v, m));
      c.minU = c.minV = 1e9f;
      float mu = -1e9f, mv = -1e9f;
      for (int t : c.tris)
        for (int k = 0; k < 3; k++) {
          V3 p = in.verts[in.tris[size_t(t) * 3 + size_t(k)]].p;
          float a = dot(p, c.u), b = dot(p, c.v);
          c.minU = fminf(c.minU, a), c.minV = fminf(c.minV, b);
          mu = fmaxf(mu, a), mv = fmaxf(mv, b);
        }
      c.w = mu - c.minU, c.h = mv - c.minV;
      ch.push_back(std::move(c));
    }
    charts = int(ch.size());
    if (!charts)
      return false;
    std::vector<int> byH(ch.size());
    for (size_t i = 0; i < byH.size(); i++)
      byH[i] = int(i);
    std::sort(byH.begin(), byH.end(),
              [&](int a, int b) { return ch[size_t(a)].h > ch[size_t(b)].h; });
    // Skyline packing: each chart goes where it sits lowest.
    auto pack = [&](float c) {
      std::vector<int> sky(size_t(SIZE), 0);
      for (int i : byH) {
        Chart &k = ch[size_t(i)];
        int cw = int(k.w / c) + 2 + 2 * PAD, hh = int(k.h / c) + 2 + 2 * PAD;
        if (cw > SIZE)
          return false;
        int best = 1 << 30, at = 0;
        for (int x = 0; x + cw <= SIZE; x += 2) {
          int y = 0;
          for (int q = x; q < x + cw && y < best; q++)
            y = std::max(y, sky[size_t(q)]);
          if (y < best)
            best = y, at = x;
        }
        if (best + hh > SIZE)
          return false;
        for (int q = at; q < at + cw; q++)
          sky[size_t(q)] = best + hh;
        k.x = at + PAD, k.y = best + PAD;
      }
      return true;
    };
    float good = .02f, bad = .0015f;
    if (!pack(good))
      return false;
    for (int i = 0; i < 12; i++) {
      float mid = sqrtf(good * bad);
      if (pack(mid)) good = mid; else bad = mid;
    }
    pack(good);
    cell = good;

    index.assign(size_t(nt) * 3, 0);
    owner.assign(size_t(SIZE) * SIZE, -1);
    std::vector<int16_t> chartPix(size_t(SIZE) * SIZE, -1);
    std::unordered_map<uint32_t, uint16_t> split;
    for (int c = 0; c < charts; c++) {
      const Chart &k = ch[size_t(c)];
      for (int t : k.tris)
        for (int j = 0; j < 3; j++) {
          uint16_t src = in.tris[size_t(t) * 3 + size_t(j)];
          uint32_t key = uint32_t(c) << 16 | src;
          auto it = split.find(key);
          if (it == split.end()) {
            const auto &sv = in.verts[src];
            Vertex o;
            o.src = src;
            o.u = ((dot(sv.p, k.u) - k.minU) / cell + float(k.x) + .5f) / float(SIZE);
            o.v = ((dot(sv.p, k.v) - k.minV) / cell + float(k.y) + .5f) / float(SIZE);
            o.bu = sv.u, o.bv = sv.v;
            if (verts.size() >= 65535)
              return false;
            it = split.emplace(key, uint16_t(verts.size())).first;
            verts.push_back(o);
          }
          index[size_t(t) * 3 + size_t(j)] = it->second;
        }
    }
    // Texels: exact interior first, then a half-texel rim so edges are covered.
    for (int pass = 0; pass < 2; pass++)
      for (int c = 0; c < charts; c++)
        for (int t : ch[size_t(c)].tris)
          rasterTexels(t, int16_t(c), pass ? .75f : 0.f, chartPix);
    const size_t count = texel.size();
    if (!count)
      return false;
    std::vector<V3> pos(count), nor(count);
    for (size_t i = 0; i < count; i++) {
      const uint16_t *v = &in.tris[size_t(texel[i].tri) * 3];
      float a = float(texel[i].b0) / 255.f, b = float(texel[i].b1) / 255.f, g = 1 - a - b;
      pos[i] = in.verts[v[0]].p * a + in.verts[v[1]].p * b + in.verts[v[2]].p * g;
      nor[i] = n[texel[i].tri];
    }
    // Links inside charts, then stitches across chart borders.
    nb.assign(count * 4, -1);
    static const int DX[4] = {-1, 1, 0, 0}, DY[4] = {0, 0, -1, 1};
    std::unordered_map<uint64_t, std::vector<int>> rim;
    const float hs = cell * 2.5f;
    auto hk = [&](int x, int y, int z) {
      return uint64_t(uint32_t(x) & 0x1fffff) << 42 | uint64_t(uint32_t(y) & 0x1fffff) << 21 |
             (uint32_t(z) & 0x1fffff);
    };
    std::vector<uint8_t> isRim(count, 0);
    for (size_t i = 0; i < count; i++) {
      int px = pixel[i] % SIZE, py = pixel[i] / SIZE;
      for (int k = 0; k < 4; k++) {
        int X = px + DX[k], Y = py + DY[k];
        if (X < 0 || Y < 0 || X >= SIZE || Y >= SIZE)
          continue;
        size_t q = size_t(Y) * SIZE + size_t(X);
        if (owner[q] >= 0 && chartPix[q] == chartPix[size_t(pixel[i])])
          nb[i * 4 + size_t(k)] = owner[q];
        else
          isRim[i] = 1;
      }
      if (isRim[i])
        rim[hk(int(floorf(pos[i].x / hs)), int(floorf(pos[i].y / hs)), int(floorf(pos[i].z / hs)))]
            .push_back(int(i));
    }
    // A tunic hides the top of the trousers: blood must stay on the layer one can see.
    std::vector<V3> triLo(static_cast<size_t>(nt)), triHi(static_cast<size_t>(nt));
    for (int t = 0; t < nt; t++) {
      V3 a = in.verts[in.tris[size_t(t) * 3]].p, b = in.verts[in.tris[size_t(t) * 3 + 1]].p,
         c = in.verts[in.tris[size_t(t) * 3 + 2]].p;
      triLo[size_t(t)] = {std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})};
      triHi[size_t(t)] = {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})};
    }
    std::vector<int8_t> known(count, -1);
    auto covered = [&](int i) {
      int8_t &k = known[size_t(i)];
      if (k >= 0)
        return k == 1;
      k = 0;
      V3 d = nor[size_t(i)] * .035f, o = pos[size_t(i)] + nor[size_t(i)] * .0006f -
             up * (cell * 1.5f), e = o + d; // just below the seam, where layers differ
      for (int t = 0; t < nt && !k; t++) {
        const V3 &l = triLo[size_t(t)], &h = triHi[size_t(t)];
        if ((o.x < l.x && e.x < l.x) || (o.x > h.x && e.x > h.x) || (o.y < l.y && e.y < l.y) ||
            (o.y > h.y && e.y > h.y) || (o.z < l.z && e.z < l.z) || (o.z > h.z && e.z > h.z) ||
            t == texel[size_t(i)].tri || !usable(t) || dot(n[size_t(t)], nor[size_t(i)]) < .2f)
          continue;
        V3 p0 = in.verts[in.tris[size_t(t) * 3]].p, e1 = in.verts[in.tris[size_t(t) * 3 + 1]].p - p0,
           e2 = in.verts[in.tris[size_t(t) * 3 + 2]].p - p0, q = cross(d, e2);
        float det = dot(e1, q);
        if (fabsf(det) < 1e-13f)
          continue;
        V3 w = o - p0, r = cross(w, e1);
        float u = dot(w, q) / det, v = dot(d, r) / det, x = dot(e2, r) / det;
        k = u >= 0 && v >= 0 && u + v <= 1 && x > 0 && x < 1;
      }
      return k == 1;
    };
    struct Option {
      int16_t chart;
      float d;
      int o;
    };
    for (size_t i = 0; i < count; i++) {
      if (!isRim[i])
        continue;
      int16_t mine = chartPix[size_t(pixel[i])];
      const Chart &c = ch[size_t(mine)];
      for (int k = 0; k < 4; k++) {
        if (nb[i * 4 + size_t(k)] >= 0)
          continue;
        V3 want = pos[i] + (k < 2 ? c.u : c.v) * (k & 1 ? cell : -cell);
        int gx = int(floorf(want.x / hs)), gy = int(floorf(want.y / hs)),
            gz = int(floorf(want.z / hs));
        Option opt[6];
        int options = 0;
        for (int a = -1; a <= 1; a++)
          for (int b = -1; b <= 1; b++)
            for (int g = -1; g <= 1; g++) {
              auto it = rim.find(hk(gx + a, gy + b, gz + g));
              if (it == rim.end())
                continue;
              for (int o : it->second) {
                int16_t other = chartPix[size_t(pixel[size_t(o)])];
                float d = len2(pos[size_t(o)] - want);
                if (other == mine || d > cell * cell * 3.2f || dot(nor[size_t(o)], nor[i]) < -.3f)
                  continue;
                int q = 0;
                while (q < options && opt[q].chart != other)
                  q++;
                if (q == options && options < 6)
                  opt[options++] = {other, 1e9f, -1};
                if (q < options && d < opt[q].d)
                  opt[q].d = d, opt[q].o = o;
              }
            }
        float best = 1e9f;
        for (int q = 0; q < options; q++) {
          float d = opt[q].d + (options > 1 && covered(opt[q].o) ? 1.f : 0.f);
          if (d < best)
            best = d, nb[i * 4 + size_t(k)] = opt[q].o;
        }
      }
    }
    // Where a flap ends, blood continues on whatever the flap rests on.
    const float reach = .016f;
    std::unordered_map<uint64_t, std::vector<int>> under;
    auto place = [&](V3 p, int a, int b, int g) {
      return hk(int(floorf(p.x / reach)) + a, int(floorf(p.y / reach)) + b,
                int(floorf(p.z / reach)) + g);
    };
    for (size_t i = 0; i < count; i++)
      for (int k = 0; isRim[i] && k < 4; k++)
        if (nb[i * 4 + size_t(k)] < 0) {
          const Chart &c = ch[size_t(chartPix[size_t(pixel[i])])];
          V3 out = (k < 2 ? c.u : c.v) * (k & 1 ? 1.f : -1.f);
          if (dot(out, up) < -.5f)
            for (int q = 0; q < 27; q++)
              under[place(pos[i] + out * cell, q % 3 - 1, q / 3 % 3 - 1, q / 9 - 1)];
        }
    if (!under.empty())
      for (size_t i = 0; i < count; i++) {
        auto it = under.find(place(pos[i], 0, 0, 0));
        if (it != under.end())
          it->second.push_back(int(i));
      }
    for (size_t i = 0; i < count; i++)
      for (int k = 0; isRim[i] && k < 4; k++) {
        if (nb[i * 4 + size_t(k)] >= 0)
          continue;
        int16_t mine = chartPix[size_t(pixel[i])];
        const Chart &c = ch[size_t(mine)];
        V3 out = (k < 2 ? c.u : c.v) * (k & 1 ? 1.f : -1.f), want = pos[i] + out * cell;
        if (dot(out, up) >= -.5f)
          continue;
        float best = reach * reach;
        for (int q = 0; q < 27; q++) {
          auto it = under.find(place(want, q % 3 - 1, q / 3 % 3 - 1, q / 9 - 1));
          if (it == under.end())
            continue;
          for (int o : it->second)
            if (chartPix[size_t(pixel[size_t(o)])] != mine && dot(nor[size_t(o)], nor[i]) > .2f &&
                dot(pos[size_t(o)] - pos[i], up) < cell * .3f) {
              float d = len2(pos[size_t(o)] - want);
              if (d < best)
                best = d, nb[i * 4 + size_t(k)] = o;
            }
        }
      }
    mat.resize(count), relief.resize(count), grain.resize(count);
    for (size_t i = 0; i < count; i++) {
      mat[i] = groupMat[triGroup[texel[i].tri]];
      V3 p = pos[i];
      // Cloth folds hang mostly downwards, so the noise is stretched along the body.
      V3 q = mat[i] == S_CLOTH ? p - up * (dot(p, up) * .55f) : p;
      float folds = solidNoise(q * 26.f, 11u) - .5f, small = solidNoise(p * 95.f, 23u) - .5f;
      relief[i] = mat[i] == S_CLOTH ? folds * .030f + small * .0045f : folds * .008f + small * .0022f;
      float g = .5f + 1.1f * (solidNoise(q * 38.f, 5u) - .5f) + .7f * (solidNoise(p * 130.f, 7u) - .5f);
      grain[i] = uint8_t(clampf(g, 0, 1) * 255.f);
    }
    // Texture filtering must never read outside a chart.
    std::vector<int32_t> spread = owner;
    std::vector<int16_t> chartSpread = chartPix;
    for (int ring = 0; ring < PAD; ring++) {
      auto from = spread;
      auto cfrom = chartSpread;
      for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) {
          size_t q = size_t(y) * SIZE + size_t(x);
          if (from[q] >= 0)
            continue;
          for (int dy = -1; dy <= 1 && spread[q] < 0; dy++)
            for (int dx = -1; dx <= 1 && spread[q] < 0; dx++) {
              int X = x + dx, Y = y + dy;
              if (X < 0 || Y < 0 || X >= SIZE || Y >= SIZE)
                continue;
              size_t r = size_t(Y) * SIZE + size_t(X);
              if (from[r] >= 0) {
                spread[q] = from[r];
                chartSpread[q] = cfrom[r];
                gutter.push_back(uint32_t(q));
                gutter.push_back(uint32_t(from[r]));
              }
            }
        }
    }
    return true;
  }

private:
  static float solidNoise(V3 p, uint32_t seed) {
    int ix = int(floorf(p.x)), iy = int(floorf(p.y)), iz = int(floorf(p.z));
    float f[3] = {p.x - float(ix), p.y - float(iy), p.z - float(iz)}, sum = 0;
    for (float &k : f)
      k = k * k * (3 - 2 * k);
    for (int c = 0; c < 8; c++) {
      int a = c & 1, b = c >> 1 & 1, d = c >> 2;
      uint32_t h = hash32(uint32_t(ix + a) * 73856093u ^ uint32_t(iy + b) * 19349663u ^
                          uint32_t(iz + d) * 83492791u ^ seed);
      sum += float(h >> 8) * (1.f / 16777216.f) * (a ? f[0] : 1 - f[0]) * (b ? f[1] : 1 - f[1]) *
             (d ? f[2] : 1 - f[2]);
    }
    return sum;
  }
  bool usable(int t) const { return groupMat[triGroup[size_t(t)]] != 255; }
  void rasterTexels(int t, int16_t chart, float grow, std::vector<int16_t> &chartPix) {
    float x[3], y[3];
    for (int k = 0; k < 3; k++) {
      const Vertex &v = verts[index[size_t(t) * 3 + size_t(k)]];
      x[k] = v.u * float(SIZE) - .5f, y[k] = v.v * float(SIZE) - .5f;
    }
    float det = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (fabsf(det) < 1e-5f)
      return;
    float l[3];
    for (int k = 0; k < 3; k++) {
      int a = (k + 1) % 3, b = (k + 2) % 3;
      l[k] = sqrtf((x[b] - x[a]) * (x[b] - x[a]) + (y[b] - y[a]) * (y[b] - y[a])) / fabsf(det);
    }
    int x0 = std::max(0, int(floorf(std::min({x[0], x[1], x[2]}) - grow))),
        x1 = std::min(SIZE - 1, int(ceilf(std::max({x[0], x[1], x[2]}) + grow))),
        y0 = std::max(0, int(floorf(std::min({y[0], y[1], y[2]}) - grow))),
        y1 = std::min(SIZE - 1, int(ceilf(std::max({y[0], y[1], y[2]}) + grow)));
    for (int Y = y0; Y <= y1; Y++)
      for (int X = x0; X <= x1; X++) {
        size_t q = size_t(Y) * SIZE + size_t(X);
        if (owner[q] >= 0)
          continue;
        float px = float(X), py = float(Y);
        float b1 = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) / det;
        float b2 = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) / det;
        float b0 = 1 - b1 - b2;
        if (b0 < -grow * l[0] - 1e-4f || b1 < -grow * l[1] - 1e-4f || b2 < -grow * l[2] - 1e-4f)
          continue;
        b0 = clampf(b0, 0, 1), b1 = clampf(b1, 0, 1), b2 = clampf(b2, 0, 1);
        float s = b0 + b1 + b2;
        int i0 = int(b0 / s * 255.f + .5f), i1 = int(b1 / s * 255.f + .5f);
        if (i0 + i1 > 255)
          i1 = 255 - i0;
        owner[q] = int32_t(texel.size());
        chartPix[q] = chart;
        texel.push_back({uint16_t(t), uint8_t(i0), uint8_t(i1)});
        pixel.push_back(int32_t(q));
      }
  }
};
