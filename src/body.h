#pragma once
#include "atlas.h"
#include "tile.h"

// ---- Circulation -----------------------------------------------------------
enum Vessel : uint8_t { CAPILLARY, VENOUS, ARTERIAL };

struct Wound {
  int tri;
  float b0, b1;
  Vessel vessel;
  float flow;     // ml/s at normal pressure
  float jet;      // share leaving as a free jet
  float width;    // m
  float age = 0, clot = 0;
  float tx, tz;   // fixed tilt of the jet around the surface normal
  uint32_t id;
  float debt = 0; // blood owed to the next drops, ml
  uint32_t seq = 1; // next drop of the jet
};

struct Circulation {
  float volume = 5000, initial = 5000; // ml
  float rate = 78, mean = 93, phase = 0;
  float beat = 0;      // 0..1 systolic pulse
  bool dead = false;
  float deadFor = 0, heartStops = 6;
  float lost() const { return (initial - volume) / initial; }

  void update(float dt) {
    float l = lost();
    if (!dead) {
      // Tachycardia compensates up to about 30 % loss, then pressure collapses.
      float target = 78.f + 80.f * clampf(l / .30f, 0, 1);
      rate += (target - rate) * dt * .4f;
      float k = clampf((l - .15f) / .30f, 0, 1);
      mean = 93.f * (1 - k * k * (3 - 2 * k)) + 4.f;
    } else {
      deadFor += dt;
      float w = clampf(1 - deadFor / heartStops, 0, 1);
      mean = 93.f * w * w * (1 - clampf(l / .45f, 0, 1));
      rate = 60.f + 70.f * w;
      if (w <= 0) {
        beat = 0;
        return;
      }
    }
    phase += dt * rate / 60.f;
    phase -= floorf(phase);
    // Fast systolic rise, dicrotic decay.
    beat = phase < .12f ? phase / .12f : expf(-(phase - .12f) * 4.2f);
  }
  float arterial() const { return mean * (.68f + .75f * beat); } // mmHg
};

// ---- Blood on the body -----------------------------------------------------
struct Body {
  uint32_t id = 0;
  void *key = nullptr;      // engine visual
  const Atlas *atlas = nullptr;
  std::vector<float> h, s;
  std::vector<uint8_t> age, state; // state: 1 film, 2 stained, 4 soaking
  std::vector<int> active, stained, damp;
  std::vector<V3> p, n;     // posed vertices in world space
  struct Cluster {
    V3 lo, hi;
  };
  static constexpr int CLUSTER = 24;
  std::vector<Cluster> clusters;
  V3 lo{}, hi{};
  Circulation blood;
  std::vector<Wound> wounds;
  std::vector<uint32_t> px;
  bool dirty = false, posed = false, gone = false, player = false;
  double touched = 0, uploaded = 0;
  float ageClock = 0, soakClock = 0;

  void init(const Atlas *a) {
    atlas = a;
    size_t c = a->texel.size();
    h.assign(c, 0.f), s.assign(c, 0.f), age.assign(c, 0), state.assign(c, 0);
    active.clear(), stained.clear(), damp.clear(), wounds.clear();
    px.assign(size_t(Atlas::SIZE) * Atlas::SIZE, 0);
    dirty = true;
  }
  void clearBlood() {
    std::fill(h.begin(), h.end(), 0.f);
    std::fill(s.begin(), s.end(), 0.f);
    std::fill(age.begin(), age.end(), uint8_t(0));
    std::fill(state.begin(), state.end(), uint8_t(0));
    active.clear(), stained.clear(), damp.clear(), wounds.clear();
    std::fill(px.begin(), px.end(), uint32_t(0));
    blood.volume = blood.initial;
    blood.rate = 78.f;
    blood.mean = 93.f;
    blood.dead = false;
    blood.deadFor = 0.f;
    ageClock = 0.f;
    soakClock = 0.f;
    uploaded = 0;
    dirty = true;
  }
  float cellMl() const { return atlas->cell * atlas->cell * 1e3f; } // ml per mm

  void pose(const V3 *mp, const V3 *mn, const M4 &world) {
    size_t c = size_t(atlas->sourceVerts);
    p.resize(c), n.resize(c);
    lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f};
    for (size_t i = 0; i < c; i++) {
      p[i] = xformPoint(mp[i], world);
      n[i] = unit(xformDir(mn[i], world));
    }
    size_t nt = atlas->srcIndex.size() / 3;
    clusters.resize((nt + CLUSTER - 1) / CLUSTER);
    for (size_t k = 0; k < clusters.size(); k++) {
      V3 a{1e9f, 1e9f, 1e9f}, b{-1e9f, -1e9f, -1e9f};
      size_t e = std::min(nt, (k + 1) * CLUSTER) * 3;
      for (size_t j = k * CLUSTER * 3; j < e; j++) {
        V3 q = p[atlas->srcIndex[j]];
        a = {fminf(a.x, q.x), fminf(a.y, q.y), fminf(a.z, q.z)};
        b = {fmaxf(b.x, q.x), fmaxf(b.y, q.y), fmaxf(b.z, q.z)};
      }
      clusters[k] = {a, b};
      lo = {fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z)};
      hi = {fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z)};
    }
    posed = finite3(lo) && finite3(hi);
  }

  struct Hit {
    float t = 1.f;
    int tri = -1;
    float b0 = 0, b1 = 0;
  };
  // Nearest (or farthest, for exit wounds) crossing of a -> a+d.
  bool ray(V3 a, V3 d, Hit &hit, bool farthest = false) const {
    hit = {};
    if (farthest)
      hit.t = 0;
    if (!posed)
      return false;
    V3 e = a + d;
    V3 mn{fminf(a.x, e.x), fminf(a.y, e.y), fminf(a.z, e.z)},
        mx{fmaxf(a.x, e.x), fmaxf(a.y, e.y), fmaxf(a.z, e.z)};
    if (apart(mn, mx, lo, hi))
      return false;
    size_t nt = atlas->srcIndex.size() / 3;
    for (size_t k = 0; k < clusters.size(); k++) {
      if (apart(mn, mx, clusters[k].lo, clusters[k].hi))
        continue;
      size_t end = std::min(nt, (k + 1) * CLUSTER);
      for (size_t t = k * CLUSTER; t < end; t++) {
        if (atlas->groupMat[atlas->triGroup[t]] == 255)
          continue;
        const uint16_t *v = &atlas->srcIndex[t * 3];
        V3 p0 = p[v[0]], e1 = p[v[1]] - p0, e2 = p[v[2]] - p0, q = cross(d, e2);
        float det = dot(e1, q);
        if (fabsf(det) < 1e-13f)
          continue;
        float inv = 1.f / det;
        V3 o = a - p0;
        float u = dot(o, q) * inv;
        if (u < 0 || u > 1)
          continue;
        V3 r = cross(o, e1);
        float w = dot(d, r) * inv;
        if (w < 0 || u + w > 1)
          continue;
        float x = dot(e2, r) * inv;
        if (x < 0 || x > 1 || (farthest ? x <= hit.t : x >= hit.t))
          continue;
        hit.t = x, hit.tri = int(t), hit.b0 = 1 - u - w, hit.b1 = u;
      }
    }
    return hit.tri >= 0;
  }
  V3 at(int tri, float b0, float b1) const {
    const uint16_t *v = &atlas->srcIndex[size_t(tri) * 3];
    return p[v[0]] * b0 + p[v[1]] * b1 + p[v[2]] * (1 - b0 - b1);
  }
  V3 normalAt(int tri, float b0, float b1) const {
    const uint16_t *v = &atlas->srcIndex[size_t(tri) * 3];
    return unit(n[v[0]] * b0 + n[v[1]] * b1 + n[v[2]] * (1 - b0 - b1));
  }
  V3 texelPos(int i) const {
    const auto &t = atlas->texel[size_t(i)];
    return at(t.tri, float(t.b0) / 255.f, float(t.b1) / 255.f);
  }
  V3 texelNormal(int i) const {
    const auto &t = atlas->texel[size_t(i)];
    return normalAt(t.tri, float(t.b0) / 255.f, float(t.b1) / 255.f);
  }

  void wake(int i) {
    uint8_t &st = state[size_t(i)];
    if (!(st & 1)) {
      st |= 1;
      active.push_back(i);
    }
    stain(i);
  }
  void stain(int i) {
    uint8_t &st = state[size_t(i)];
    if (!(st & 2)) {
      st |= 2;
      stained.push_back(i);
    }
  }
  void dampen(int i) {
    uint8_t &st = state[size_t(i)];
    if (!(st & 4)) {
      st |= 4;
      damp.push_back(i);
    }
  }
  void add(int i, float mm, float newAge, bool soak) {
    size_t k = size_t(i);
    float m = h[k] + s[k] * .5f;
    age[k] = uint8_t((float(age[k]) * m + newAge * 255.f * mm) / (m + mm + 1e-6f));
    if (soak) { // blood coming through the fabric from below
      float room = capacity(k) - s[k];
      float q = mm < room ? mm : room > 0 ? room : 0;
      s[k] += q;
      mm -= q;
      if (substrate(atlas->mat[k]).wick > 0)
        dampen(i);
    }
    h[k] += mm;
    wake(i);
    dirty = true;
  }

  // Spreads ml over a patch of roughly the given radius (metres).
  void pour(int center, float ml, float radius, float newAge, bool soak, Rng &rng) {
    if (center < 0 || ml <= 0)
      return;
    float r = radius / atlas->cell;
    int want = int(3.1416f * r * r + .5f);
    want = want < 1 ? 1 : want > 700 ? 700 : want;
    patch.clear();
    patch.push_back(center);
    seen.clear();
    seen.push_back(center);
    // Randomised flood keeps the outline organic instead of diamond shaped.
    for (size_t k = 0; k < patch.size() && int(patch.size()) < want; k++)
      for (int d = 0; d < 4; d++) {
        int j = atlas->nb[size_t(patch[k]) * 4 + size_t(d)];
        if (j < 0 || rng.unit() < .35f)
          continue;
        bool dup = false;
        for (size_t q = patch.size() > 260 ? patch.size() - 260 : 0; q < patch.size() && !dup; q++)
          dup = patch[q] == j;
        if (!dup)
          patch.push_back(j);
      }
    float mm = ml / (cellMl() * float(patch.size()));
    for (int i : patch)
      add(i, mm, newAge, soak);
  }

  float texelY(int i, std::vector<float> &y, std::vector<uint32_t> &stamp, uint32_t now) const {
    size_t k = size_t(i);
    if (stamp[k] != now) {
      const auto &t = atlas->texel[k];
      const uint16_t *v = &atlas->srcIndex[size_t(t.tri) * 3];
      float a = float(t.b0) * (1.f / 255.f), b = float(t.b1) * (1.f / 255.f);
      y[k] = p[v[0]].y * a + p[v[1]].y * b + p[v[2]].y * (1 - a - b);
      stamp[k] = now;
    }
    return y[k];
  }

  // Film on skin and cloth. Every texel pushes liquid to its lower neighbours.
  void step(const FilmParams &P, std::vector<Drip> &drips, Rng &rng, std::vector<float> &delta,
            std::vector<float> &yc, std::vector<uint32_t> &stamp, uint32_t now) {
    if (!posed)
      return;
    size_t c = atlas->texel.size();
    if (delta.size() < c)
      delta.resize(c, 0.f), yc.resize(c), stamp.resize(c, 0);
    // The film moves fast, the fibres slowly: they do not need the same time step.
    soakClock += P.dt;
    if (soakClock > .1f) {
      soak(soakClock, yc, stamp, now);
      soakClock = 0;
    }
    if (active.empty())
      return;
    const float cell = atlas->cell;
    const size_t start = active.size();
    bool moved = false;
    for (size_t q = 0; q < start; q++) {
      int i = active[q];
      size_t k = size_t(i);
      const Substrate &m = substrate(atlas->mat[k]);
      float hi_ = h[k];
      if (hi_ <= .012f || age[k] > 222)
        continue;
      const int32_t *nb = &atlas->nb[k * 4];
      float yi = texelY(i, yc, stamp, now);
      const auto &tx = atlas->texel[k];
      const uint16_t *tv = &atlas->srcIndex[size_t(tx.tri) * 3];
      float na = float(tx.b0) * (1.f / 255.f), nc = float(tx.b1) * (1.f / 255.f);
      float ny = n[tv[0]].y * na + n[tv[1]].y * nc + n[tv[2]].y * (1 - na - nc);
      float up = ny > 0 ? ny : 0;
      bool lowest = true;
      for (int d = 0; d < 4; d++) {
        int j = nb[d];
        if (j < 0)
          continue;
        size_t jj = size_t(j);
        float dy = yi - texelY(j, yc, stamp, now);
        if (dy > cell * .10f)
          lowest = false;
        float drop = dy + (atlas->relief[k] - atlas->relief[jj]) +
                     (hi_ - h[jj]) * 1e-3f * (up > TENSION ? up : TENSION);
        if (drop <= 0)
          continue;
        // Cloth lets blood in along its weave; on skin and leather the pores part it into runs.
        float g = float(atlas->grain[jj]) / 255.f, ease = clampf((g - .38f) * 5.f, 0, 1);
        float jitter = m.wick > .5f ? 1.5f - 1.1f * g : .6f + 3.2f * (1.f - ease) * (1.f - up);
        float f = filmFlow(hi_, h[jj], s[jj] * (m.skin ? 1.f : .25f), drop, cell, up,
                           m.pinning * jitter, float(age[k]) / 255.f, P);
        if (f <= 0)
          continue;
        delta[k] -= f;
        delta[jj] += f;
        float mass = h[jj] + s[jj] * .5f;
        age[jj] = uint8_t((float(age[jj]) * mass + float(age[k]) * f) / (mass + f + 1e-6f));
        wake(j);
        moved = true;
      }
      // Beads gather at the lowest points and fall off.
      // Threads and folds hold unequal beads, so a hem does not let go all at once.
      float hold = .7f + .9f * float(atlas->grain[k]) / 255.f;
      if ((lowest && ny < .55f && hi_ > .75f * hold) || (ny < -.45f && hi_ > 1.25f * hold)) {
        float take = (hi_ + delta[k]) - .25f;
        if (take > .2f && rng.unit() < (hi_ > 3.f ? .3f : .05f)) {
          delta[k] -= take;
          for (int d = 0; d < 4; d++) {
            int j = nb[d];
            if (j < 0)
              continue;
            float x = h[size_t(j)] + delta[size_t(j)] - .3f;
            if (x > 0)
              delta[size_t(j)] -= x, take += x;
          }
          drips.push_back({texelPos(i), texelNormal(i), take * cellMl(), float(age[k]) / 255.f});
          moved = true;
        }
      }
    }
    size_t keep = 0;
    for (size_t q = 0; q < active.size(); q++) {
      int i = active[q];
      size_t k = size_t(i);
      const Substrate &m = substrate(atlas->mat[k]);
      float x = h[k] + delta[k];
      float change = fabsf(delta[k]);
      delta[k] = 0;
      if (x < 0)
        x = 0;
      float cap = capacity(k);
      if (x > 1e-4f && s[k] < cap) {
        float f = m.absorb * P.dt * (x < .05f ? 2.f : 1.f);
        if (f > x) f = x;
        if (f > cap - s[k]) f = cap - s[k];
        x -= f, s[k] += f;
        change += f;
        if (m.wick > 0)
          dampen(i);
      }
      h[k] = x;
      if (q >= start || change > 2e-5f || (x > .20f && age[k] < 222))
        active[keep++] = i;
      else
        state[k] &= uint8_t(~1);
    }
    active.resize(keep);
    if (moved)
      dirty = true;
  }

  float capacity(size_t k) const {
    const Substrate &m = substrate(atlas->mat[k]);
    return m.wick > 0 ? m.capacity * (.55f + .9f * float(atlas->grain[k]) / 255.f) : m.capacity;
  }

  // Fibres pull blood sideways, and a little more downwards.
  void soak(float dt, std::vector<float> &yc, std::vector<uint32_t> &stamp, uint32_t now) {
    size_t count = damp.size(), keep = 0;
    for (size_t q = 0; q < count; q++) {
      int i = damp[q];
      size_t k = size_t(i);
      const Substrate &m = substrate(atlas->mat[k]);
      float cap = capacity(k);
      bool busy = false;
      if (s[k] > .16f * cap && age[k] < 190) {
        float yi = texelY(i, yc, stamp, now), wet = 1.f - float(age[k]) / 190.f;
        for (int d = 0; d < 4; d++) {
          int j = atlas->nb[k * 4 + size_t(d)];
          if (j < 0 || substrate(atlas->mat[size_t(j)]).wick <= 0)
            continue;
          size_t jj = size_t(j);
          float si = s[k], capJ = capacity(jj), room = capJ - s[jj];
          if (room <= 1e-4f)
            continue;
          float sat = si / cap, g = float(atlas->grain[jj]) / 255.f;
          float weave = .08f + 2.6f * g * g;
          float lean = clampf((yi - texelY(j, yc, stamp, now)) / atlas->cell, -1.f, 1.f);
          float diff = sat - s[jj] / capJ, f = 0;
          if (diff > 0)
            f = diff * cap * fminf(m.wick * weave * sat * (1.f + .7f * lean) * dt, .2f);
          if (lean > 0 && sat > .5f)
            f += (sat - .5f) * cap * lean * weave * dt * .12f;
          f = fminf(fminf(f, room), si) * wet;
          if (f < 2e-5f)
            continue;
          s[k] -= f, s[jj] += f;
          float mass = h[jj] + s[jj];
          age[jj] = uint8_t((float(age[jj]) * mass + float(age[k]) * f) / (mass + f + 1e-6f));
          busy = true;
          dampen(j);
          stain(j);
        }
      }
      if (busy) {
        dirty = true;
        for (int d = 0; d < 4; d++) { // those behind can push again
          int j = atlas->nb[k * 4 + size_t(d)];
          if (j >= 0 && s[size_t(j)] > .16f * capacity(size_t(j)))
            dampen(j);
        }
        damp[keep++] = i;
      } else {
        state[k] &= uint8_t(~4);
      }
    }
    for (size_t q = count; q < damp.size(); q++)
      damp[keep++] = damp[q];
    damp.resize(keep);
  }

  void ageBy(float seconds, Rng &rng) {
    if (stained.empty())
      return;
    for (int i : stained) {
      size_t k = size_t(i);
      if (age[k] == 255)
        continue;
      const Substrate &m = substrate(atlas->mat[k]);
      float tau = (100.f + 400.f * fminf(h[k], 2.f) + 200.f * fminf(s[k], 1.f)) / m.drying;
      float a = float(age[k]) + 255.f * seconds / tau + rng.unit() - .5f;
      age[k] = uint8_t(clampf(a, float(age[k]), 255.f));
    }
    dirty = true;
  }

  // R = liquid, G = soaked, B = age, A = 255 where cloth-like.
  void encode() {
    const Atlas &a = *atlas;
    for (int i : stained) {
      size_t k = size_t(i);
      px[size_t(a.pixel[k])] = pack(h[k], s[k], age[k], substrate(a.mat[k]).wick > 1.f);
    }
    for (size_t g = 0; g + 1 < a.gutter.size(); g += 2)
      px[a.gutter[g]] = px[size_t(a.pixel[a.gutter[g + 1]])];
  }
  static uint32_t pack(float h, float s, uint8_t age, bool cloth) {
    int r = int(sqrtf(h * .25f) * 255.f + .5f), g = int(sqrtf(s * .2f) * 255.f + .5f);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    return (cloth ? 0xff000000u : 0u) | uint32_t(r) << 16 | uint32_t(g) << 8 | age;
  }

private:
  std::vector<int> patch, seen;
  static bool apart(V3 a0, V3 a1, V3 b0, V3 b1) {
    return a1.x < b0.x || b1.x < a0.x || a1.y < b0.y || b1.y < a0.y || a1.z < b0.z || b1.z < a0.z;
  }
};
