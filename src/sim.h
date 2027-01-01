#pragma once
#include "body.h"
#include <chrono>
#include <memory>

// The whole blood simulation, free of any engine or graphics dependency.
struct Drop {
  V3 p, v;
  float d;        // diameter, m
  float age;      // 0 fresh .. 1 clotted
  float time;     // seconds in flight
  uint32_t body;  // where it came from, ignored at first
  uint32_t strand, seq; // consecutive drops of one jet
};

struct Mist {
  V3 p, v;
  float r0, r1; // start and end radius, m
  float age;    // seconds alive
  float life;   // lifetime, s
  float alpha;  // peak opacity (subtle)
  float rot;    // billboard angle, rad
  float spin;   // angular speed, rad/s
  float seed;   // noise uv seed (0..1)
  float dark;   // 0 fresh crimson .. 1 darker clotted
};

struct HitEvent {
  uint32_t body;
  V3 pos, dir;
  float damage;
  int kind; // 0 bullet, 1 blade or blunt, 2 blast, 3 fall
  int zone;
  bool dead;
};

struct SimConfig {
  float amount = 1.f;     // scales every volume
  float clotting = 1.f;   // time scale of clotting and drying
  float jets = 1.f;
  float mist = 1.f;       // scales impact mist opacity/presence; 0 disables
  int maxTiles = 768, maxDrops = 3000, maxBodies = 24, maxMists = 256;
};

struct Sim {
  SimConfig cfg;
  FilmParams film;
  SurfaceDb world;
  std::vector<std::unique_ptr<Tile>> tiles;
  std::vector<std::unique_ptr<Tile>> freed; // handed back so the renderer can drop its copy
  std::unordered_map<uint64_t, std::vector<Tile *>> tileMap;
  std::vector<std::unique_ptr<Body>> bodies;
  std::vector<Drop> drops;
  std::vector<Mist> mists;
  Rng rng;
  double now = 0;
  uint32_t nextId = 1;
  float shed = 0; // ml that left bodies, for tests and the log
  float airborneLost = 0;
  double cost[4] = {}; // seconds spent on bodies, drops, tiles, tile borders
  // Geometry arrives region by region; blood waits at the edge of the known world.
  static constexpr float REGION = 4.f;
  bool useRegions = false;
  std::unordered_map<uint64_t, bool> regions; // true = imported
  std::vector<std::pair<int, int>> wanted;
  bool regionReady(V3 p) {
    if (!useRegions)
      return true;
    int x = int(floorf(p.x / REGION)), z = int(floorf(p.z / REGION));
    auto it = regions.find(SurfaceDb::key(x, z));
    if (it != regions.end())
      return it->second;
    regions[SurfaceDb::key(x, z)] = false;
    wanted.push_back({x, z});
    return false;
  }

  void clear() {
    for (auto &t : tiles)
      freed.push_back(std::move(t));
    tiles.clear();
    tileMap.clear();
    drops.clear();
    mists.clear();
    world.clear();
    regions.clear();
    wanted.clear();
    now = 0;
  }
  Body *body(uint32_t id) {
    for (auto &b : bodies)
      if (b->id == id)
        return b.get();
    return nullptr;
  }

  // ---- wounds --------------------------------------------------------------
  void hit(const HitEvent &e) {
    Body *b = body(e.body);
    if (!b || !b->posed)
      return;
    b->touched = now;
    V3 dir = unit(e.dir, {0, 0, 1});
    if (e.kind == 2) {
      int n = 5 + int(rng.unit() * 5.f);
      for (int i = 0; i < n; i++) {
        V3 target{rng.range(b->lo.x, b->hi.x), rng.range(b->lo.y, b->hi.y),
                  rng.range(b->lo.z, b->hi.z)};
        V3 d = unit(dir + rng.ball() * .45f);
        Body::Hit h;
        if (b->ray(target - d * 1.5f, d * 3.f, h))
          open(*b, h, d, e, .55f, false);
      }
      return;
    }
    if (e.kind == 3)
      return;
    Body::Hit in;
    V3 a = e.pos - dir * .8f, d = dir * 1.9f;
    bool ok = b->ray(a, d, in);
    for (int i = 0; i < 24 && !ok; i++) { // the game tests capsules, not the mesh
      V3 off = rng.ball() * (.03f + .012f * float(i));
      ok = b->ray(a + off, d, in);
    }
    if (!ok)
      return;
    open(*b, in, dir, e, 1.f, false);
    if (e.kind == 0) {
      Body::Hit out;
      V3 p = b->at(in.tri, in.b0, in.b1);
      V3 o = unit(dir + rng.ball() * .10f);
      if (rng.unit() < .72f && b->ray(p + o * .03f, o * .75f, out, true))
        open(*b, out, o, e, 1.f, true);
    }
  }

  void open(Body &b, const Body::Hit &h, V3 dir, const HitEvent &e, float scale, bool exit) {
    // Chances that a hit in this part opens a large vessel.
    // Verified from HD2 FUN_005a1c90: 0 torso, 1 head/neck/throat, 2/4 upper arms,
    // 3/5 forearms/hands, 6/8 thighs, 7/9 lower legs/feet, 10 other, 11 helmet.
    static const float ART[12] = {0.f, .38f, .24f, 0.f, .24f, 0.f, .34f, 0.f, .34f, 0.f, 0.f, 0.f};
    int zone = e.zone >= 0 && e.zone < 12 ? e.zone : 0;
    uint8_t mat = b.atlas->groupMat[b.atlas->triGroup[size_t(h.tri)]];
    bool cloth = !substrate(mat).skin;
    float r = rng.unit();
    Wound w{};
    w.tri = h.tri, w.b0 = h.b0, w.b1 = h.b1;
    float art = b.player ? 0.f : ART[zone] * (e.kind == 1 ? (zone == 1 ? 2.f : .7f) : 1.f) * scale;
    w.vessel = r < art ? ARTERIAL : r < art + .55f ? VENOUS : CAPILLARY;
    w.flow = w.vessel == ARTERIAL ? rng.range(8.f, 20.f)
             : w.vessel == VENOUS ? rng.range(.9f, 2.8f)
                                  : rng.range(.15f, .5f);
    w.flow *= scale * (exit ? 1.35f : 1.f) * cfg.amount;
    w.jet = w.vessel == ARTERIAL ? (cloth ? .38f : .70f) * cfg.jets : 0.f;
    w.width = exit ? rng.range(.009f, .016f) : rng.range(.005f, .008f);
    w.tx = rng.gauss() * .35f, w.tz = rng.gauss() * .35f;
    w.id = nextId++;
    if (b.wounds.size() < 40)
      b.wounds.push_back(w);

    V3 p = b.at(h.tri, h.b0, h.b1), n = b.normalAt(h.tri, h.b0, h.b1);
    int tx = b.atlas->find(h.tri, h.b0, h.b1);
    bool artJet = !b.player && w.vessel == ARTERIAL && b.blood.arterial() >= 25.f;
    float burst, airShare;
    if (artJet) {
      burst = (exit ? rng.range(2.5f, 6.f) : rng.range(.6f, 1.6f)) * scale * cfg.amount;
      if (e.kind == 1)
        burst *= .6f;
      airShare = e.kind == 1 ? .50f : .55f;
    } else {
      burst = (exit ? rng.range(1.2f, 2.8f) : rng.range(.4f, 1.0f)) * scale * cfg.amount;
      if (e.kind == 1)
        burst *= .6f;
      airShare = e.kind == 1 ? .15f : (exit ? .18f : .14f);
    }
    b.pour(tx, burst * (1.f - airShare), w.width * (exit ? 2.4f : 1.7f), 0, true, rng);
    lose(b, burst);
    // Fine spots around the hole.
    for (int i = 0; i < (exit ? 14 : 6); i++) {
      Body::Hit s;
      V3 o = p + n * .05f + rng.ball() * (exit ? .09f : .05f);
      if (b.ray(o, -n * .14f, s))
        b.pour(b.atlas->find(s.tri, s.b0, s.b1), rng.range(.001f, .012f), .002f, 0, false, rng);
    }
    if (e.kind == 0) {
      V3 mAxis = exit ? unit(dir * 1.15f + n * .35f) : unit(n * .75f - dir * .65f);
      puff(p, mAxis, exit, artJet, b.blood.dead || e.dead, scale);
    } else if (e.kind == 2) {
      puff(p, unit(n * .8f - dir * .3f), false, false, b.blood.dead || e.dead, scale * .5f);
    }
    if (e.kind == 1) {
      if (artJet)
        spray(b, p, unit(n + dir * -.2f), burst * airShare, .5f, 1.f, 3.f, 14, 20);
      else
        spray(b, p, unit(n + dir * -.2f), burst * airShare, .55f, .5f, 1.6f, 5, 4);
      return;
    }
    if (exit) { // forward spatter follows the bullet
      if (artJet)
        spray(b, p, unit(dir * 1.2f + n * .4f), burst * airShare, .34f, 3.f, 16.f, 80, 40);
      else
        spray(b, p, unit(dir * 1.1f + n * .45f), burst * airShare, .52f, 1.0f, 4.2f, 16, 8);
    } else { // back spatter: less, finer, towards the shooter
      if (artJet)
        spray(b, p, unit(n * .8f - dir * .7f), burst * airShare, .5f, 1.5f, 8.f, 28, 20);
      else
        spray(b, p, unit(n * .8f - dir * .6f), burst * airShare, .60f, .6f, 2.5f, 8, 4);
    }
  }

  void lose(Body &b, float ml) {
    if (ml > b.blood.volume)
      ml = b.blood.volume;
    b.blood.volume -= ml;
    shed += ml;
  }

  static float dropVolume(float d) { return .5236f * d * d * d * 1e6f; } // ml
  static float dropSize(float ml) { return cbrtf(ml / .5236f) * 1e-2f; }

  void spray(Body &b, V3 p, V3 axis, float ml, float cone, float v0, float v1, int count,
             int maxGouts = 40) {
    float left = ml;
    for (int i = 0; i < count && left > 0; i++) {
      // Many fine droplets, few large ones; the small ones fly fastest.
      float k = rng.unit();
      float d = (.35f + 3.2f * k * k * k) * 1e-3f;
      float vol = dropVolume(d);
      if (i == count - 1 && left < .2f)
        d = dropSize(left), vol = left;
      if (vol > left)
        vol = left, d = dropSize(left);
      left -= vol;
      V3 dir = unit(axis + rng.ball() * cone);
      float speed = lerpf(v1, v0, sqrtf(k)) * rng.range(.55f, 1.f);
      emit({p + dir * .012f, dir * speed, d, 0, 0, b.id, 0, 0});
    }
    if (left > 0) { // heavier gouts carry what is left
      int n = 1 + int(left / .06f);
      n = n > maxGouts ? maxGouts : n;
      for (int i = 0; i < n; i++) {
        V3 dir = unit(axis + rng.ball() * cone * 1.1f);
        emit({p + dir * .012f, dir * rng.range(v0 * .4f, v0 * 1.3f), dropSize(left / float(n)), 0,
              0, b.id, 0, 0});
      }
    }
  }
  void puff(V3 p, V3 axis, bool exit, bool arterial, bool deadBody, float scale) {
    if (cfg.mist <= 0.f || cfg.maxMists <= 0)
      return;
    int count = exit ? (arterial ? 6 : 4) : (arterial ? 4 : 3);
    float strength = clampf(cfg.mist, 0.f, 2.f) * clampf(scale, .3f, 1.5f);
    float dark = deadBody ? .55f : 0.f;
    for (int i = 0; i < count; i++) {
      float frac = count > 1 ? float(i) / float(count - 1) : .5f;
      V3 d = unit(axis + rng.ball() * (exit ? .42f : .55f));
      float speed =
          (exit ? lerpf(.75f, arterial ? 2.8f : 2.0f, frac) : lerpf(.45f, 1.35f, frac)) *
          rng.range(.75f, 1.2f);
      float r0 = exit ? rng.range(.035f, .065f) : rng.range(.025f, .045f);
      float r1 = (exit ? rng.range(.18f, .32f) : rng.range(.13f, .22f)) * (arterial ? 1.15f : 1.f);
      float life = exit ? rng.range(.36f, .62f) : rng.range(.28f, .48f);
      float alpha = (exit ? rng.range(.20f, .30f) : rng.range(.16f, .25f)) *
                    (arterial ? 1.15f : 1.f) * (deadBody ? .88f : 1.f) * strength;
      alpha = clampf(alpha, 0.f, .48f);
      if (int(mists.size()) >= cfg.maxMists)
        mists.erase(mists.begin());
      mists.push_back({p + d * rng.range(.01f, .035f), d * speed, r0, r1, 0.f, life, alpha,
                       rng.range(0.f, 6.2831853f), rng.range(-1.4f, 1.4f), rng.unit(), dark});
    }
  }
  void stepMists(float dt) {
    size_t keep = 0;
    float drag = expf(-6.5f * dt);
    for (size_t i = 0; i < mists.size(); i++) {
      Mist m = mists[i];
      m.age += dt;
      if (m.age >= m.life)
        continue;
      m.v = m.v * drag + V3{0, -.32f * dt, 0};
      m.p += m.v * dt;
      m.rot += m.spin * dt;
      mists[keep++] = m;
    }
    mists.resize(keep);
  }
  void emit(const Drop &d) {
    if (int(drops.size()) < cfg.maxDrops)
      drops.push_back(d);
    else
      airborneLost += dropVolume(d.d);
  }

  void bleed(Body &b, float dt) {
    Circulation &c = b.blood;
    c.update(dt);
    if (!b.posed)
      return;
    float top = b.hi.y, height = b.hi.y - b.lo.y;
    float left = clampf((.45f - c.lost()) / .30f, 0, 1);
    for (Wound &w : b.wounds) {
      w.age += dt;
      bool arterial = !b.player && w.vessel == ARTERIAL;
      float tau = arterial ? 420.f : w.vessel == VENOUS ? 210.f : 70.f;
      w.clot = 1 - expf(-w.age * cfg.clotting / tau);
      float open = 1 - w.clot;
      if (open < .03f || c.volume < 1200)
        continue;
      V3 p = b.at(w.tri, w.b0, w.b1), n = b.normalAt(w.tri, w.b0, w.b1);
      // Blood standing above the wound keeps draining it, heart or not.
      float column = clampf(top - p.y, 0, height) * 78.f * .22f * left; // mmHg
      float q;
      if (arterial)
        q = sqrtf((c.arterial() + column * .5f) / 93.f);
      else
        q = sqrtf(((c.dead ? 0.f : 6.f + 4.f * c.beat) * clampf(c.mean / 60.f, 0, 1) + column) / 10.f) * .8f;
      float flow = (b.player && w.vessel == ARTERIAL) ? fminf(w.flow, 2.8f * cfg.amount) : w.flow;
      float ml = flow * q * open * dt;
      if (ml <= 0)
        continue;
      lose(b, ml);
      float jet = b.player ? 0.f : w.jet * clampf((c.arterial() - 22.f) / 40.f, 0, 1) * (.35f + .65f * open);
      if (jet > .02f) {
        w.debt += ml * jet;
        ml *= 1 - jet;
        float v = .50f * sqrtf(2.f * c.arterial() * 133.3f / 1060.f);
        V3 t = perpendicular(n), u = cross(n, t);
        V3 axis = unit(n + t * w.tx + u * w.tz);
        float size = .0036f * (.75f + .5f * c.beat), vol = dropVolume(size);
        int count = int(w.debt / vol);
        count = count > 10 ? 10 : count;
        for (int i = 0; i < count; i++) {
          w.debt -= vol;
          float back = dt * (float(count - i) - .5f) / float(count); // oldest first
          // The torn vessel flutters: the stream wanders instead of scattering.
          float wob = float(now - double(back)) * 23.f + float(w.id);
          V3 dir = unit(axis + t * (.035f * sinf(wob)) + u * (.035f * sinf(wob * 1.37f)) +
                        rng.ball() * .003f);
          // Already in flight for that long, gravity included.
          V3 fall{0, -9.81f * back, 0};
          Drop d{p + dir * (.008f + v * back) + fall * (.5f * back), dir * v + fall,
                 size * rng.range(.97f, 1.03f), 0, back, b.id, w.id, 0};
          d.seq = w.seq++;
          emit(d);
        }
        // Part of it breaks into a loose spray around the stream.
        if (rng.unit() < .25f * c.beat)
          emit({p + axis * .01f, unit(axis + rng.ball() * .22f) * v * rng.range(.6f, 1.05f),
                rng.range(.0008f, .0018f), 0, 0, b.id, 0, 0});
      }
      int tx = b.atlas->find(w.tri, w.b0, w.b1);
      b.pour(tx, ml, w.width, 0, true, rng);
      b.touched = now;
    }
  }

  // ---- stains on the world ---------------------------------------------------
  static uint64_t tileKey(int axis, int sign, int iu, int iv) {
    return uint64_t(axis * 2 + (sign > 0)) << 60 | (uint64_t(uint32_t(iu) & 0x3fffffff) << 30) |
           (uint32_t(iv) & 0x3fffffff);
  }
  Tile *tileAt(int axis, int sign, uint16_t obj, int gu, int gv, float w, bool create) {
    int iu = floorDiv(gu, TN), iv = floorDiv(gv, TN);
    int cell = Tile::at(gu - iu * TN, gv - iv * TN);
    auto &bucket = tileMap[tileKey(axis, sign, iu, iv)];
    for (Tile *t : bucket)
      if (t->obj == obj && t->has(cell) && fabsf(t->depth[cell] - w) < .06f)
        return t;
    if (!create)
      return nullptr;
    for (Tile *t : bucket)
      if (t->obj == obj && !t->has(cell) && fabsf(t->seedW - w) < .06f)
        return nullptr;
    if (bucket.size() >= 8)
      return nullptr;
    if (int(tiles.size()) >= cfg.maxTiles)
      evict();
    auto t = std::make_unique<Tile>();
    t->axis = axis, t->sign = sign, t->iu = iu, t->iv = iv, t->obj = obj;
    t->id = nextId++;
    t->seedW = w;
    t->touched = now;
    t->build(world, (float(gu) + .5f) * TC, (float(gv) + .5f) * TC, w);
    Tile *r = t.get();
    tileMap[tileKey(axis, sign, iu, iv)].push_back(r);
    tiles.push_back(std::move(t));
    return r->has(cell) && fabsf(r->depth[cell] - w) < .06f ? r : nullptr;
  }
  static int floorDiv(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }

  void evict() {
    size_t best = tiles.size();
    double oldest = 1e300;
    for (size_t i = 0; i < tiles.size(); i++) {
      double score = tiles[i]->touched + (tiles[i]->used ? 0 : -1e6) + (tiles[i]->awake ? 1e6 : 0) +
                     double(tiles[i]->volume) * 8.0;
      if (score < oldest)
        oldest = score, best = i;
    }
    if (best < tiles.size())
      removeTile(best);
  }
  void removeTile(size_t i) {
    Tile *t = tiles[i].get();
    auto &bucket = tileMap[tileKey(t->axis, t->sign, t->iu, t->iv)];
    bucket.erase(std::remove(bucket.begin(), bucket.end(), t), bucket.end());
    for (auto &o : tiles)
      for (auto &n : o->nb)
        if (n == t)
          n = nullptr, o->nbTried = 0;
    freed.push_back(std::move(tiles[i]));
    tiles.erase(tiles.begin() + long(i));
  }

  void splat(V3 p, int tri, V3 vel, float d, float age) {
    const SurfTri &t = world.tris[size_t(tri)];
    V3 n = t.n;
    int axis = dominantAxis(n);
    float comp = axis == 0 ? n.x : axis == 1 ? n.y : n.z;
    int sign = comp >= 0 ? 1 : -1;
    const Substrate &m = substrate(t.mat);
    float speed = len(vel), sinA = clampf(fabsf(dot(vel, n)) / (speed + 1e-6f), .16f, 1);
    // Maximum spread of an impacting drop, from its Weber number.
    float we = 1060.f * speed * speed * sinA * d / .058f;
    float beta = clampf(.55f * powf(we + 1.f, .25f), 1.25f, 4.2f) * m.spread;
    float width = d * beta, length = width / sinA;
    if (length > width * 5.f)
      length = width * 5.f;
    float u, v, w, du, dv, dw;
    toTile(axis, p, u, v, w);
    toTile(axis, vel, du, dv, dw);
    float dl = sqrtf(du * du + dv * dv);
    if (dl > 1e-5f)
      du /= dl, dv /= dl;
    else
      du = 1, dv = 0;
    // Plane of the triangle gives the depth around the impact.
    float nu, nv, nw;
    toTile(axis, t.n, nu, nv, nw);
    float gu = -nu / nw, gv = -nv / nw;
    float a = length * .5f, b = width * .5f;
    float ml = dropVolume(d);
    uint32_t seed = rng.next();
    int R = int(ceilf(a / TC)) + 1;
    int cu = int(floorf(u / TC)), cv = int(floorf(v / TC));
    struct Cell {
      Tile *t;
      int u, v;
      float w;
    };
    static thread_local std::vector<Cell> cells;
    cells.clear();
    float total = 0;
    const float ph = float(seed & 1023) * .0061f;
    for (int y = cv - R; y <= cv + R; y++)
      for (int x = cu - R; x <= cu + R; x++) {
        float px = (float(x) + .5f) * TC - u, py = (float(y) + .5f) * TC - v;
        float lx = px * du + py * dv, ly = -px * dv + py * du;
        // The trailing end of an oblique stain is drawn out to a point.
        float taper = lx > 0 ? 1.f - .45f * (1 - sinA) * lx / a : 1.f;
        float ang = atan2f(ly * a, lx * b);
        float edge = 1.f + .10f * sinf(ang * 3 + ph) + .08f * sinf(ang * 7 + ph * 3) +
                     .07f * sinf(ang * 13 + ph * 5);
        float rr = sqrtf((lx / a) * (lx / a) + (ly / (b * taper)) * (ly / (b * taper))) / edge;
        float soft = TC * .75f / b; // anti-aliasing for stains near the cell size
        float k = clampf((1.f + soft - rr) / (2.f * soft), 0, 1);
        if (k <= .02f)
          continue;
        Tile *q = tileAt(axis, sign, t.obj, x, y, w + gu * px + gv * py, true);
        if (!q)
          continue;
        k *= .75f + .35f * rr * rr;
        cells.push_back({q, x - q->iu * TN, y - q->iv * TN, k});
        total += k;
      }
    if (total <= 0)
      return;
    float mm = ml * 1e3f / (CELL_MM2 * total);
    for (auto &c : cells) {
      c.t->add(c.u, c.v, mm * c.w, age);
      c.t->touched = now;
    }
    // Secondary droplets thrown out by a hard impact.
    if (we > 160.f && d > .0016f) {
      int count = 1 + int(rng.unit() * clampf(we / 260.f, 1, 6));
      for (int i = 0; i < count; i++) {
        V3 r = rng.ball();
        V3 out = unit(r - n * dot(r, n) + (vel - n * dot(vel, n)) * (.6f / (speed + .01f)));
        emit({p + n * .003f, out * speed * rng.range(.12f, .35f) + n * rng.range(.2f, .8f),
              d * rng.range(.16f, .32f), age, 0, 0, 0, 0});
      }
    }
  }

  // ---- flight ---------------------------------------------------------------
  void fly(float dt) {
    size_t keep = 0, count = drops.size();
    for (size_t i = 0; i < count; i++) {
      Drop d = drops[i];
      // Drag that settles at the measured terminal speed of each size.
      float mm = d.d * 1e3f, vt = 9.2f * (1 - expf(-.62f * mm)) + .15f;
      float speed = len(d.v);
      V3 acc = V3{0, -9.81f, 0} - d.v * (9.81f * speed / (vt * vt));
      V3 nv = d.v + acc * dt;
      if (speed > 1.f && dot(nv, d.v) < 0)
        nv = d.v * .2f;
      V3 move = (d.v + nv) * (.5f * dt);
      if (!regionReady(d.p + move) || !regionReady(d.p)) {
        d.time += dt;
        if (d.time < 3.f)
          drops[keep++] = d;
        else
          airborneLost += dropVolume(d.d);
        continue;
      }
      d.v = nv;
      d.time += dt;
      bool gone = d.time > 6.f || !finite3(d.p) || d.p.y < -500.f;
      if (gone) {
        airborneLost += dropVolume(d.d);
        continue;
      }
      RayHit wh;
      bool onWorld = world.ray(d.p, move, wh);
      Body *hitBody = nullptr;
      Body::Hit bh;
      for (auto &b : bodies) {
        if (!b->posed || (b->id == d.body && d.time < .10f))
          continue;
        Body::Hit h;
        if (b->ray(d.p, move, h) && h.t < (onWorld ? wh.t : 1.f) && (!hitBody || h.t < bh.t))
          hitBody = b.get(), bh = h;
      }
      if (hitBody) {
        hitBody->pour(hitBody->atlas->find(bh.tri, bh.b0, bh.b1), dropVolume(d.d), d.d * 1.1f,
                      d.age, false, rng);
        continue;
      }
      if (onWorld) {
        splat(d.p + move * wh.t, wh.tri, d.v, d.d, d.age);
        continue;
      }
      d.p += move;
      if (keep < i)
        drops[keep] = d;
      else
        drops[i] = d;
      keep++;
    }
    // Splashes were appended behind the original range.
    for (size_t i = count; i < drops.size(); i++)
      drops[keep++] = drops[i];
    drops.resize(keep);
  }

  // Liquid leaving a surface: falls as a drop, or joins the ground right below.
  void shedDrips(const std::vector<Drip> &list, uint32_t from) {
    for (const Drip &q : list) {
      float ml = q.ml;
      V3 start = q.p + V3{0, from ? .05f : .002f, 0};
      RayHit h;
      V3 down{0, from ? -.16f : -.05f, 0};
      if (world.ray(start, down, h)) {
        splat(start + down * h.t, h.tri, {0, -.4f, 0}, dropSize(ml), q.age);
        continue;
      }
      int n = 1 + int(ml / .06f);
      for (int i = 0; i < n && i < 6; i++)
        emit({q.p + rng.ball() * .002f, // one after the other, as from a tap
              {rng.gauss() * .02f, -.05f - float(i) * .3f - rng.unit() * .15f, rng.gauss() * .02f},
              dropSize(ml / float(n)), q.age, 0, from, 0, 0});
    }
  }

  // ---- films ------------------------------------------------------------------
  void borders(Tile &t) {
    if (t.u1 < t.u0)
      return;
    static const int DU[4] = {-1, 1, 0, 0}, DV[4] = {0, 0, -1, 1};
    bool touch[4] = {t.u0 == 0, t.u1 == TN - 1, t.v0 == 0, t.v1 == TN - 1};
    bool nearEdge[4] = {t.u0 < TG, t.u1 >= TN - TG, t.v0 < TG, t.v1 >= TN - TG};
    float ny = t.axis == 1 ? float(t.sign) : 0.f;
    for (int k = 0; k < 4; k++) {
      Tile *o = t.nb[k];
      if (o && nearEdge[k]) {
        if (t.dirty && !o->dirty) o->dirty = true;
        else if (o->dirty && !t.dirty) t.dirty = true;
      }
      if (!touch[k] && !(o && o->awake))
        continue;
      if (o && o->awake && !(k & 1))
        continue; // the other tile handles this pair from its + side
      for (int e = 0; e < TN; e++) {
        int u = k == 0 ? 0 : k == 1 ? TN - 1 : e, v = k == 2 ? 0 : k == 3 ? TN - 1 : e;
        int uu = k == 0 ? TN - 1 : k == 1 ? 0 : e, vv = k == 2 ? TN - 1 : k == 3 ? 0 : e;
        int i = Tile::at(u, v), j = Tile::at(uu, vv);
        if (!t.has(i))
          continue;
        if (!o) {
          if (t.h[i] + t.s[i] < .05f || (t.nbTried >> k & 1))
            continue;
          t.nbTried |= uint8_t(1 << k);
          o = tileAt(t.axis, t.sign, t.obj, t.iu * TN + u + DU[k], t.iv * TN + v + DV[k],
                     t.depth[i], true);
          if (!o)
            continue;
          t.nb[k] = o;
          o->nb[k ^ 1] = &t;
        }
        auto pair = [&](int jIdx, int jv, float dist, float weight, bool diag) {
          if (!o->has(jIdx) || t.h[i] + o->h[jIdx] + t.s[i] + o->s[jIdx] < .012f)
            return;
          float fall = 0, d = o->depth[jIdx] - t.depth[i];
          float thr = (t.axis == 1 ? .010f : .014f) * (diag ? 1.414f : 1.f);
          if (fabsf(d) > thr) {
            if (ny <= 0 || fabsf(d) > .45f)
              return;
            fall = d;
          }
          float q = Tile::exchange(t, i, v, *o, jIdx, jv, fall, ny, film, t.h, o->h, dist, weight);
          if (!diag) {
            const Substrate &m = substrate(t.mat[i]);
            if (m.wick > 0 && o->mat[jIdx] == t.mat[i] && fall == 0.f) {
              constexpr float RATE_SCALE = (.004f / TC) * (.004f / TC);
              float s = wickFlow(t.s[i], o->s[jIdx], m.capacity, m.wick * RATE_SCALE, film.dt);
              t.s[i] -= s, o->s[jIdx] += s;
              q += fabsf(s);
            }
          }
          if (q > 1e-5f) {
            int ou = jIdx % TN, ov = jIdx / TN;
            if (t.h[i] + t.s[i] > 1e-4f)
              t.include(u, v);
            o->include(ou, ov);
            o->awake = o->dirty = o->used = t.dirty = true;
            o->settled = t.settled = false;
            if (q > 1e-3f)
              o->calm = t.calm = 0;
            if (q > .02f)
              o->pace = 1;
            o->touched = now;
          }
        };
        pair(j, vv, TC, 2.f / 3.f, false);
        for (int off : {-1, 1}) {
          int ee = e + off;
          if (ee < 0 || ee >= TN)
            continue;
          int jj = k < 2 ? Tile::at(uu, ee) : Tile::at(ee, vv);
          int jv = k < 2 ? ee : vv;
          pair(jj, jv, TC * 1.41421356f, 1.f / 3.f, true);
        }
      }
    }
  }

  static double clock() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  void step(float dt) {
    double c0 = clock();
    now += dt;
    tick++;
    // With a lot of liquid moving, films take turns at a coarser time step.
    size_t wet = 0, awake = 0;
    for (auto &b : bodies)
      wet += b->active.size();
    for (auto &t : tiles)
      awake += t->awake;
    const uint32_t turnsB = 1 + uint32_t(std::min<size_t>(wet / 16000, 3)),
                   turnsT = 1 + uint32_t(std::min<size_t>(awake / 40, 3));
    for (size_t i = 0; i < bodies.size(); i++) {
      auto &b = bodies[i];
      bleed(*b, dt);
      if ((tick + i) % turnsB == 0) {
        film.dt = dt * float(turnsB);
        drips.clear();
        b->step(film, drips, rng, delta, yCache, stamp, ++stampNow);
        shedDrips(drips, b->id);
      }
      b->ageClock += dt * cfg.clotting;
      if (b->ageClock > 1.f) {
        b->ageBy(b->ageClock, rng);
        b->ageClock = 0;
      }
    }
    double c1 = clock();
    fly(dt);
    stepMists(dt);
    double c2 = clock();
    tileDelta.resize(TN * TN);
    for (size_t i = 0; i < tiles.size(); i++) {
      Tile &t = *tiles[i];
      t.due = t.awake && (tick + t.id) % (turnsT * t.pace) == 0;
      if (!t.due)
        continue;
      drips.clear();
      t.duePace = t.pace;
      film.dt = dt * float(turnsT * t.pace);
      t.step(film, tileDelta.data(), drips, rng);
      if (!drips.empty()) {
        std::vector<Drip> own;
        own.swap(drips);
        shedDrips(own, 0);
      }
    }
    double c3 = clock();
    for (size_t i = 0; i < tiles.size(); i++)
      if (tiles[i]->due) {
        film.dt = dt * float(turnsT * tiles[i]->duePace);
        borders(*tiles[i]);
      }
    cost[0] += c1 - c0, cost[1] += c2 - c1, cost[2] += c3 - c2, cost[3] += clock() - c3;
    ageClock += dt * cfg.clotting;
    if (ageClock > 1.f) {
      for (auto &t : tiles)
        t->ageBy(ageClock);
      ageClock = 0;
    }
  }
  float volumeOnTiles() const {
    float v = 0;
    for (auto &t : tiles)
      for (int i = 0; i < TN * TN; i++)
        v += (t->h[i] + t->s[i]) * CELL_MM2 * 1e-3f;
    return v;
  }
  float volumeOnBodies() const {
    float v = 0;
    for (auto &b : bodies)
      for (size_t i = 0; i < b->h.size(); i++)
        v += (b->h[i] + b->s[i]) * b->cellMl();
    return v;
  }
  float volumeInAir() const {
    float v = 0;
    for (auto &d : drops)
      v += dropVolume(d.d);
    return v;
  }

private:
  float ageClock = 0;
  std::vector<Drip> drips;
  std::vector<float> delta, yCache, tileDelta;
  std::vector<uint32_t> stamp;
  uint32_t stampNow = 0, tick = 0;
};
