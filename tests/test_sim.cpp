// Offline checks of the blood simulation: no game, no graphics.
#include "../src/sim.h"
#include <chrono>
#include <stdio.h>
#include <stdlib.h>
#include <string>

static int failures;
#define CHECK(c, ...) \
  do { \
    if (!(c)) { \
      failures++; \
      printf("FAIL %s:%d %s  ", __FILE__, __LINE__, #c); \
      printf(__VA_ARGS__); \
      printf("\n"); \
    } \
  } while (0)

static void quad(SurfaceDb &db, V3 a, V3 b, V3 c, V3 d, uint8_t mat, V3 out) {
  auto tri = [&](V3 p, V3 q, V3 r) {
    SurfTri t{};
    t.p[0] = p, t.p[1] = q, t.p[2] = r;
    t.n = unit(cross(q - p, r - p));
    if (dot(t.n, out) < 0)
      t.n = -t.n;
    t.mat = mat;
    db.add(t);
  };
  tri(a, b, c);
  tri(a, c, d);
}
// Floor with a slope along x, and a wall facing -z.
static void room(Sim &s, float slope, uint8_t floorMat, uint8_t wallMat) {
  quad(s.world, {-6, -6 * slope, -6}, {6, 6 * slope, -6}, {6, 6 * slope, 6}, {-6, -6 * slope, 6},
       floorMat, {0, 1, 0});
  quad(s.world, {-6, -3, 1.5f}, {6, -3, 1.5f}, {6, 4, 1.5f}, {-6, 4, 1.5f}, wallMat, {0, 0, -1});
}

static AtlasInput dummy() { // a standing capsule, 1.8 m
  AtlasInput in;
  const int R = 24, H = 40;
  for (int y = 0; y <= H; y++)
    for (int a = 0; a <= R; a++) {
      float t = float(a) / R * 6.2831853f, k = float(y) / H;
      float r = .20f * sqrtf(fmaxf(0.f, 1 - powf(fabsf(2 * k - 1), 6)));
      V3 n{cosf(t), 0, sinf(t)};
      in.verts.push_back({{n.x * r, k * 1.8f, n.z * r}, n, float(a) / R, k});
    }
  for (int y = 0; y < H; y++)
    for (int a = 0; a < R; a++) {
      uint16_t i = uint16_t(y * (R + 1) + a), j = uint16_t(i + R + 1);
      for (uint16_t v : {i, uint16_t(i + 1), j, uint16_t(i + 1), uint16_t(j + 1), j})
        in.tris.push_back(v);
      in.triGroup.push_back(y > 33 ? 1 : 0), in.triGroup.push_back(y > 33 ? 1 : 0);
    }
  in.groupMat = {S_CLOTH, S_SKIN};
  return in;
}
static Body *addBody(Sim &s, const Atlas &a, const AtlasInput &in, M4 m) {
  auto b = std::make_unique<Body>();
  b->id = s.nextId++;
  b->init(&a);
  std::vector<V3> p, n;
  for (auto &v : in.verts)
    p.push_back(v.p), n.push_back(v.n);
  b->pose(p.data(), n.data(), m);
  s.bodies.push_back(std::move(b));
  return s.bodies.back().get();
}
static void ppm(const std::string &file, int w, int h, const std::vector<uint8_t> &rgb) {
  if (FILE *f = fopen(file.c_str(), "wb")) {
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb.data(), 1, rgb.size(), f);
    fclose(f);
  }
}
static void ink(float h, float s, uint8_t *o, float base) {
  float d = h + s;
  o[0] = uint8_t(base * (.1f + .9f * expf(-d * .9f)) * 255);
  o[1] = o[2] = uint8_t(base * expf(-d * 14.f) * 255);
}
static void dumpTiles(Sim &s, int axis, float u0, float v0, float u1, float v1, const std::string &f) {
  int w = int((u1 - u0) / TC), h = int((v1 - v0) / TC);
  std::vector<uint8_t> px(size_t(w) * size_t(h) * 3, 215);
  for (auto &t : s.tiles)
    if (t->axis == axis)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++) {
          int x = t->iu * TN + u - int(u0 / TC), y = t->iv * TN + v - int(v0 / TC);
          if (x < 0 || y < 0 || x >= w || y >= h || !t->has(Tile::at(u, v)))
            continue;
          ink(t->h[Tile::at(u, v)], t->s[Tile::at(u, v)], &px[(size_t(h - 1 - y) * size_t(w) + size_t(x)) * 3], .85f);
        }
  ppm(f, w, h, px);
}
static void dumpBody(const Body &b, const std::string &f) {
  std::vector<uint8_t> px(size_t(Atlas::SIZE) * Atlas::SIZE * 3, 40);
  for (size_t i = 0; i < b.h.size(); i++)
    ink(b.h[i], b.s[i], &px[size_t(b.atlas->pixel[i]) * 3], b.atlas->mat[i] == S_SKIN ? .95f : .75f);
  ppm(f, Atlas::SIZE, Atlas::SIZE, px);
}
static M4 identity() {
  M4 m{};
  for (int i = 0; i < 4; i++)
    m.m[i][i] = 1;
  return m;
}

int main(int argc, char **argv) {
  std::string out = argc > 1 ? argv[1] : "";
  AtlasInput in = dummy();
  Atlas atlas;
  auto t0 = std::chrono::steady_clock::now();
  CHECK(atlas.build(in), "atlas");
  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  printf("atlas: %d charts, %zu texels of %.2f mm, %.1f ms\n", atlas.charts, atlas.texel.size(),
         double(atlas.cell * 1000), ms);
  size_t orphans = 0;
  for (size_t i = 0; i < atlas.texel.size(); i++) {
    int links = 0;
    for (int k = 0; k < 4; k++)
      links += atlas.nb[i * 4 + size_t(k)] >= 0;
    orphans += links < 2;
  }
  CHECK(orphans * 200 < atlas.texel.size(), "%zu texels without neighbours", orphans);

  { // A puddle spreads on flat ground, keeps its volume and stays put.
    Sim s;
    room(s, 0, S_TILES, S_PLASTER);
    for (int i = 0; i < 400; i++)
      s.emit({{.3f + s.rng.gauss() * .004f, .3f, .2f + s.rng.gauss() * .004f}, {0, -.5f, 0}, .0052f, 0, 0, 0, 0, 0});
    float before = s.volumeInAir();
    for (int i = 0; i < 60 * 20; i++)
      s.step(1 / 60.f);
    float after = s.volumeOnTiles();
    CHECK(fabsf(after - before) < before * .03f, "%.2f -> %.2f ml", before, after);
    int cells = 0;
    float cx = 0;
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++)
          if (t->has(Tile::at(u, v)) && t->h[Tile::at(u, v)] > .05f)
            cells++, cx += t->worldOf(u, v).x;
    float area = float(cells) * CELL_MM2 * 1e-2f;
    printf("puddle: %.1f ml covers %.0f cm2, mean %.2f mm\n", after, area, after / area * 10);
    CHECK(area > 60 && area < 600, "area %.0f", area);
    CHECK(fabsf(cx / float(cells) - .3f) < .03f, "drifted to %.3f", cx / float(cells));
    // Isotropy check: diagonal vs cardinal radius ratio should stay close to 1.0.
    float card = 0, diag = 0;
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++)
          if (t->has(Tile::at(u, v)) && t->h[Tile::at(u, v)] > .05f) {
            V3 p = t->worldOf(u, v);
            float dx = p.x - .3f, dz = p.z - .2f, r = sqrtf(dx * dx + dz * dz);
            if (r < .02f)
              continue;
            float ax = fabsf(dx) / r, az = fabsf(dz) / r;
            if (ax > .96f || az > .96f) card = fmaxf(card, r);
            if (fabsf(ax - az) < .08f) diag = fmaxf(diag, r);
          }
    float ratio = card > 0 ? diag / card : 0.f;
    printf("isotropy: card=%.3f m diag=%.3f m ratio=%.2f\n", card, diag, ratio);
    CHECK(ratio > .85f && ratio < 1.15f, "puddle not isotropic: ratio=%.2f", ratio);
    if (!out.empty())
      dumpTiles(s, 1, 0, 0, .8f, .6f, out + "/puddle.ppm");
  }
  { // Visual-guided flow: a dark groove in texture relief channels blood further along x than z.
    Sim s;
    auto triUV = [&](V3 p, V3 q, V3 r, V3 out, uint8_t mat, uint16_t tex) {
      SurfTri t{};
      t.p[0] = p, t.p[1] = q, t.p[2] = r;
      t.n = unit(cross(q - p, r - p));
      if (dot(t.n, out) < 0)
        t.n = -t.n;
      for (int k = 0; k < 3; k++) {
        t.uv[k][0] = (t.p[k].x + .5f);
        t.uv[k][1] = (t.p[k].z + .5f);
      }
      t.mat = mat;
      t.tex = tex;
      s.world.add(t);
    };
    triUV({-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {0, 1, 0}, S_CONCRETE, 1);
    triUV({-1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, {0, 1, 0}, S_CONCRETE, 1);
    s.world.texReliefs.resize(2);
    SurfaceDb::TexRelief &tr = s.world.texReliefs[1];
    tr.w = 64, tr.h = 64;
    tr.height.assign(64 * 64, 60);
    for (int y = 0; y < 64; y++)
      if (abs(y - 32) <= 1)
        for (int x = 0; x < 64; x++)
          tr.height[size_t(y) * 64 + size_t(x)] = -120; // dark horizontal groove (~4.7 cm) at z = 0
    for (int k = 0; k < 60 * 20; k++) {
      if (k < 600 && k % 6 == 0)
        s.emit({{s.rng.gauss() * .002f, .03f, s.rng.gauss() * .002f}, {0, -.2f, 0}, .0045f, 0, 0, 0, 0, 0});
      s.step(1 / 60.f);
    }
    float rx = 0, rz = 0;
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++)
          if (t->has(Tile::at(u, v)) && t->h[Tile::at(u, v)] + t->s[Tile::at(u, v)] > .03f) {
            V3 p = t->worldOf(u, v);
            rx = fmaxf(rx, fabsf(p.x));
            rz = fmaxf(rz, fabsf(p.z));
          }
    printf("groove: extent x=%.3f m (along groove) vs z=%.3f m (across)\n", rx, rz);
    CHECK(rx > rz * 1.15f, "blood did not channel along groove: x=%.3f z=%.3f", rx, rz);
    if (!out.empty())
      dumpTiles(s, 1, -.35f, -.35f, .35f, .35f, out + "/groove.ppm");
  }
  { // On a slope the same volume runs downhill.
    Sim s;
    room(s, .25f, S_CONCRETE, S_PLASTER);
    float before = 0;
    for (int k = 0; k < 60 * 25; k++) {
      if (k < 600 && k % 2 == 0) {
        s.emit({{.6f + s.rng.gauss() * .004f, .5f, .2f + s.rng.gauss() * .004f}, {0, -.5f, 0}, .0045f, 0, 0, 0, 0, 0});
        before += Sim::dropVolume(.0045f);
      }
      s.step(1 / 60.f);
    }
    float lo = 9, hi = -9;
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++)
          if (t->has(Tile::at(u, v)) && t->h[Tile::at(u, v)] + t->s[Tile::at(u, v)] > .05f) {
            V3 p = t->worldOf(u, v);
            lo = fminf(lo, p.x), hi = fmaxf(hi, p.x);
          }
    printf("slope 25%%: runs from x=%.2f to x=%.2f\n", hi, lo);
    CHECK(lo < .30f, "did not run downhill: %.2f", lo);
    CHECK(hi < .75f, "ran uphill: %.2f", hi);
    float after = s.volumeOnTiles();
    CHECK(fabsf(after - before) < before * .05f, "%.2f -> %.2f ml", before, after);
    if (!out.empty())
      dumpTiles(s, 1, -.8f, -.2f, .9f, .6f, out + "/slope.ppm");
  }
  { // Spatter on a wall runs down and reaches the floor.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    float before = 0;
    for (int k = 0; k < 60 * 20; k++) {
      if (k < 200)
        for (int q = 0; q < 2; q++) {
          s.emit({{.2f, 1.0f, .9f}, unit(V3{0, 0, 1} + s.rng.ball() * .22f) * 5.f, .0042f, 0, 0, 0, 0, 0});
          before += Sim::dropVolume(.0042f);
        }
      s.step(1 / 60.f);
    }
    float wall = 0, floor = 0, low = 9;
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++) {
          int i = Tile::at(u, v);
          float m = (t->h[i] + t->s[i]) * CELL_MM2 * 1e-3f;
          (t->axis == 1 ? floor : wall) += m;
          if (t->axis == 2 && t->has(i) && t->h[i] + t->s[i] > .05f)
            low = fminf(low, t->worldOf(u, v).y);
        }
    printf("wall: %.1f ml stay, %.1f ml reach the floor, lowest run %.2f m\n", wall, floor, low);
    CHECK(low < .75f, "no run: %.2f", low);
    CHECK(fabsf(wall + floor + s.volumeInAir() - before) < before * .06f, "%.1f vs %.1f", wall + floor, before);
    if (!out.empty())
      dumpTiles(s, 2, -.5f, 0, .9f, 1.6f, out + "/wall.ppm");
  }
  { // Runs: separate streams on a wall, set by the material, viscosity and adhesion.
    struct Runs {
      int count = 0;
      float low = 9, area = 0;
    };
    auto pour = [&](uint8_t mat, float viscosity, float adhesion) {
      Sim s;
      s.rng.s = 12345;
      s.film.setViscosity(viscosity);
      s.film.contact = adhesion;
      room(s, 0, S_CONCRETE, mat);
      float before = 0;
      for (int k = 0; k < 60 * 20; k++) {
        if (k < 84) {
          s.emit({{.16f + s.rng.gauss() * .035f, 1.2f + s.rng.gauss() * .03f, 1.4f}, {0, 0, 3}, .0045f, 0, 0, 0, 0, 0});
          before += Sim::dropVolume(.0045f);
        }
        s.step(1 / 60.f);
      }
      float after = s.volumeOnTiles() + s.volumeInAir();
      CHECK(fabsf(after - before) < before * .05f, "material %d viscosity %.2f adhesion %.1f: %.2f -> %.2f ml", mat,
            double(viscosity), double(adhesion), double(before), double(after));
      Runs r;
      const int lw = int(.80f / TC) + 1;
      const int xOff = int(.24f / TC);
      std::vector<float> line(size_t(lw), 0.f);
      for (auto &t : s.tiles)
        for (int v = 0; v < TN && t->axis == 2; v++)
          for (int u = 0; u < TN; u++) {
            int i = Tile::at(u, v), x = t->iu * TN + u + xOff;
            if (!t->has(i) || t->h[i] + t->s[i] < .03f)
              continue;
            r.area += CELL_MM2 * .01f;
            r.low = fminf(r.low, t->worldOf(u, v).y);
            if (t->iv * TN + v == int(1.08f / TC) && x >= 0 && x < lw)
              line[size_t(x)] = 1;
          }
      for (size_t x = 1; x < line.size(); x++)
        r.count += line[x] > line[x - 1];
      return r;
    };
    Runs glass = pour(S_GLASS, 1, 1), stone = pour(S_STONE, 1, 1), canvas = pour(S_CANVAS, 1, 1);
    Runs thin = pour(S_GLASS, .25f, 1), thick = pour(S_GLASS, 4, 1), slick = pour(S_GLASS, 1, 0),
         sticky = pour(S_GLASS, 1, 4);
    printf("runs: glass %d to %.2f m, stone %d to %.2f m, canvas %d to %.2f m\n", glass.count, glass.low,
           stone.count, stone.low, canvas.count, canvas.low);
    CHECK(glass.count >= 3 && stone.count >= 3, "a sheet instead of runs: %d %d", glass.count, stone.count);
    CHECK(canvas.low > glass.low + .15f, "canvas %.2f glass %.2f", canvas.low, glass.low);
    CHECK(thin.low < glass.low - .1f && glass.low < thick.low - .1f, "viscosity: %.2f %.2f %.2f", thin.low, glass.low, thick.low);
    CHECK(slick.area > glass.area && glass.area > sticky.area, "adhesion: %.0f %.0f %.0f cm2", slick.area, glass.area, sticky.area);
  }
  { // A shot man: blood soaks the cloth, runs, spatters and pools.
    Sim s;
    room(s, .05f, S_SNOW, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    auto t1 = std::chrono::steady_clock::now();
    double worst = 0;
    for (int k = 0; k < 60 * 30; k++) {
      if (k == 5 || k == 60)
        s.hit({b->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
      if (k == 200)
        b->blood.dead = true;
      auto a = std::chrono::steady_clock::now();
      s.step(1 / 60.f);
      worst = fmax(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count());
    }
    double avg = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / 1800;
    float world = s.volumeOnTiles(), body = s.volumeOnBodies(), air = s.volumeInAir();
    printf("man: shed %.0f ml = body %.0f + world %.0f + air %.1f (+%.1f lost), %zu tiles, step %.2f ms avg %.2f max\n",
           s.shed, body, world, air, s.airborneLost, s.tiles.size(), avg, worst);
    CHECK(s.shed > 5, "no bleeding");
    CHECK(fabsf(s.shed - body - world - air - s.airborneLost) < s.shed * .08f + 1, "balance");
    CHECK(b->blood.volume <= b->blood.initial - s.shed + 1, "volume bookkeeping");
    CHECK(b->blood.arterial() < 5, "a dead heart still beats: %.0f", b->blood.arterial());
    if (!out.empty()) {
      dumpBody(*b, out + "/body.ppm");
      dumpTiles(s, 2, -1.2f, 0, 1.2f, 2.2f, out + "/exit.ppm");
      dumpTiles(s, 1, -1.f, -1.6f, 1.f, 1.5f, out + "/ground.ppm");
    }
  }
  { // Non-arterial zones never produce arterial wounds or jets.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    s.rng.s = 99991;
    const int nonArtZones[] = {0, 3, 5, 7, 9, 10, 11};
    for (int z : nonArtZones) {
      for (int i = 0; i < 6; i++) {
        b->wounds.clear();
        b->blood.volume = b->blood.initial;
        s.drops.clear();
        s.hit({b->id, {.02f, 1.2f, -.2f}, {0, 0, 1}, 50, 0, z, false});
        for (const Wound &w : b->wounds) {
          CHECK(w.vessel != ARTERIAL, "non-arterial zone %d opened artery", z);
          CHECK(w.jet == 0.f, "non-arterial zone %d has jet=%.3f", z, double(w.jet));
        }
        for (int k = 0; k < 120; k++)
          s.step(1 / 60.f);
        for (const Drop &d : s.drops)
          CHECK(d.strand == 0, "non-arterial zone %d emitted jet strand %u", z, d.strand);
      }
    }
    printf("non-arterial: 0 arterial wounds and 0 jet strands across 7 zones\n");
  }
  { // Arterial zones produce jets and much stronger impact spatter than non-arterial wounds.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    s.rng.s = 54321;
    // Measure non-arterial bullet impact (zone 0).
    s.drops.clear();
    s.hit({b->id, {.02f, 1.2f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
    size_t nonArtDrops = s.drops.size();
    float nonArtMaxV = 0.f;
    for (const Drop &d : s.drops)
      nonArtMaxV = fmaxf(nonArtMaxV, len(d.v));
    CHECK(nonArtDrops > 0, "non-arterial hit should still eject a few droplets");
    CHECK(nonArtMaxV < 6.f, "non-arterial max speed %.2f too high", double(nonArtMaxV));

    // Shoot arterial zones (1, 6, 8) until we hit an arterial wound with active pressure.
    bool sawArtWound = false, sawStrand = false;
    size_t artDrops = 0;
    float artMaxV = 0.f;
    for (int i = 0; i < 40 && !sawArtWound; i++) {
      b->wounds.clear();
      b->blood.volume = b->blood.initial;
      b->blood.dead = false;
      b->blood.mean = 93.f;
      s.drops.clear();
      int z = i % 3 == 0 ? 1 : i % 3 == 1 ? 6 : 8;
      s.hit({b->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, z, false});
      for (const Wound &w : b->wounds)
        if (w.vessel == ARTERIAL)
          sawArtWound = true;
      if (sawArtWound) {
        artDrops = s.drops.size();
        for (const Drop &d : s.drops)
          artMaxV = fmaxf(artMaxV, len(d.v));
        for (int k = 0; k < 180; k++) {
          s.step(1 / 60.f);
          for (const Drop &d : s.drops)
            if (d.strand != 0)
              sawStrand = true;
        }
      }
    }
    printf("spatter: non-art %zu drops (max %.1f m/s) vs art %zu drops (max %.1f m/s), strand=%d\n",
           nonArtDrops, double(nonArtMaxV), artDrops, double(artMaxV), int(sawStrand));
    CHECK(sawArtWound, "no arterial wound opened on arterial zones");
    CHECK(sawStrand, "arterial wound did not emit pulsating jet strand");
    CHECK(nonArtDrops * 2 < artDrops, "non-arterial drops %zu not < 50%% of arterial %zu", nonArtDrops, artDrops);
    CHECK(artMaxV > 9.f, "arterial max speed %.2f too low", double(artMaxV));
  }
  { // Bullet-impact blood mist works on both live enemies and dead ragdolls, and respects cfg.mist=0.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    s.rng.s = 77777;
    s.hit({b->id, {.02f, 1.2f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
    size_t liveMists = s.mists.size();
    CHECK(liveMists > 0, "live bullet hit did not spawn mist");
    float v0 = liveMists ? len(s.mists[0].v) : 0.f;
    for (int k = 0; k < 6; k++)
      s.step(1 / 60.f);
    float v1 = !s.mists.empty() ? len(s.mists[0].v) : 0.f;
    CHECK(v1 < v0, "mist did not slow under drag: %.2f -> %.2f", double(v0), double(v1));
    for (int k = 0; k < 90; k++)
      s.step(1 / 60.f);
    CHECK(s.mists.empty(), "mists did not expire cleanly: %zu left", s.mists.size());

    // Dead ragdoll after heart stopped: mist should still spawn, no arterial spray jet.
    b->blood.dead = true;
    b->blood.deadFor = b->blood.heartStops + 2.f;
    b->blood.update(1 / 60.f);
    b->wounds.clear();
    s.drops.clear();
    s.hit({b->id, {.02f, 1.2f, -.2f}, {0, 0, 1}, 50, 0, 1, true});
    CHECK(!s.mists.empty(), "dead ragdoll bullet hit did not spawn mist");
    float deadMaxV = 0.f;
    for (const Drop &d : s.drops)
      deadMaxV = fmaxf(deadMaxV, len(d.v));
    CHECK(deadMaxV < 6.f, "dead ragdoll emitted high-speed arterial spray: %.2f m/s", double(deadMaxV));

    // Disabled mist spawns nothing.
    s.mists.clear();
    s.cfg.mist = 0.f;
    s.hit({b->id, {.02f, 1.2f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
    CHECK(s.mists.empty(), "cfg.mist=0 still spawned %zu mists", s.mists.size());
    printf("mist: live %zu puffs (drag %.2f -> %.2f m/s), ragdoll ok, disabled ok\n",
           liveMists, double(v0), double(v1));
  }
  { // Player character: emits droplets and mist on every bullet hit, never arterial wounds or jets,
    // stains behave normally, and switching control to an already-wounded body suppresses jets.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    b->player = true;
    s.rng.s = 24680;
    const int testZones[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    size_t minDrops = 1 << 20;
    float maxPlayerV = 0.f;
    for (int z : testZones) {
      b->wounds.clear();
      b->blood.volume = b->blood.initial;
      s.drops.clear();
      s.mists.clear();
      s.hit({b->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, z, false});
      CHECK(!s.drops.empty(), "player hit in zone %d emitted no droplets", z);
      CHECK(!s.mists.empty(), "player hit in zone %d emitted no mist", z);
      if (s.drops.size() < minDrops)
        minDrops = s.drops.size();
      for (const Drop &d : s.drops)
        maxPlayerV = fmaxf(maxPlayerV, len(d.v));
      for (const Wound &w : b->wounds) {
        CHECK(w.vessel != ARTERIAL, "player zone %d opened arterial wound", z);
        CHECK(w.jet == 0.f, "player zone %d has jet=%.3f", z, double(w.jet));
      }
      for (int k = 0; k < 120; k++) {
        s.step(1 / 60.f);
        for (const Drop &d : s.drops)
          CHECK(d.strand == 0, "player zone %d emitted jet strand %u", z, d.strand);
      }
    }
    CHECK(maxPlayerV < 6.f, "player max droplet speed %.2f too high", double(maxPlayerV));
    CHECK(s.volumeOnBodies() > 0.f && !b->stained.empty(), "player body stains did not develop");

    // Pre-existing arterial wound stops jetting as soon as the player takes control.
    Body *sq = addBody(s, atlas, in, identity());
    sq->player = false;
    bool gotArt = false;
    for (int i = 0; i < 40 && !gotArt; i++) {
      sq->wounds.clear();
      sq->blood.volume = sq->blood.initial;
      sq->blood.dead = false;
      sq->blood.mean = 93.f;
      s.hit({sq->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, 1, false});
      for (const Wound &w : sq->wounds)
        if (w.vessel == ARTERIAL)
          gotArt = true;
    }
    CHECK(gotArt, "could not open arterial wound before switching to player");
    sq->player = true;
    s.drops.clear();
    for (int k = 0; k < 120; k++) {
      s.step(1 / 60.f);
      for (const Drop &d : s.drops)
        if (d.body == sq->id)
          CHECK(d.strand == 0, "switched-to player emitted jet strand %u", d.strand);
    }
    printf("player: min %zu drops/hit (max %.1f m/s), 0 arterial wounds, 0 jets (incl. switch)\n",
           minDrops, double(maxPlayerV));
  }
  { // Medkit clearBlood() wipes stains, film, soaked blood, wounds, and GPU pixels cleanly.
    Sim s;
    room(s, 0, S_CONCRETE, S_PLASTER);
    Body *b = addBody(s, atlas, in, identity());
    b->player = true;
    b->blood.initial = b->blood.volume = 5000.f;
    b->uploaded = 123.0;
    s.rng.s = 13579;
    s.hit({b->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
    for (int k = 0; k < 60; k++)
      s.step(1 / 60.f);
    b->encode();
    bool hadPx = false;
    for (uint32_t v : b->px)
      if (v) {
        hadPx = true;
        break;
      }
    CHECK(hadPx && s.volumeOnBodies() > 0.f && !b->wounds.empty(), "body was not bloodied before clear");

    b->clearBlood();
    CHECK(b->wounds.empty() && b->active.empty() && b->stained.empty() && b->damp.empty(),
          "lists not empty after clearBlood");
    CHECK(b->blood.volume == b->blood.initial, "blood volume not restored");
    CHECK(b->dirty && b->uploaded == 0.0, "body not marked for immediate re-upload");
    for (size_t i = 0; i < b->h.size(); i++)
      CHECK(b->h[i] == 0.f && b->s[i] == 0.f && b->age[i] == 0 && b->state[i] == 0,
            "nonzero body cell %zu after clearBlood", i);
    for (uint32_t v : b->px)
      CHECK(v == 0u, "nonzero px after clearBlood");

    for (int k = 0; k < 120; k++)
      s.step(1 / 60.f);
    b->encode();
    CHECK(s.volumeOnBodies() == 0.f, "blood reappeared after clearBlood");
    for (uint32_t v : b->px)
      CHECK(v == 0u, "px reappeared after clearBlood");

    // Subsequent hits bleed and stain normally again.
    s.hit({b->id, {.02f, 1.3f, -.2f}, {0, 0, 1}, 50, 0, 0, false});
    for (int k = 0; k < 30; k++)
      s.step(1 / 60.f);
    CHECK(s.volumeOnBodies() > 0.f && !b->wounds.empty(), "body did not bleed again after clearBlood");
    printf("medkit clear: all stains/wounds/px wiped, stays clean, re-bleeds ok\n");
  }
  { // Circulation: pressure falls with volume and the pulse is visible.
    Circulation c;
    float lo = 1e9f, hi = 0;
    for (int i = 0; i < 600; i++) {
      c.update(1 / 60.f);
      if (i > 300)
        lo = fminf(lo, c.arterial()), hi = fmaxf(hi, c.arterial());
    }
    printf("pulse: %.0f/%.0f mmHg at %.0f bpm\n", hi, lo, c.rate);
    CHECK(hi > 110 && hi < 150 && lo > 55 && lo < 90, "%.0f/%.0f", hi, lo);
    c.volume = 3400;
    for (int i = 0; i < 900; i++)
      c.update(1 / 60.f);
    CHECK(c.rate > 120 && c.mean < 60, "shock: %.0f bpm %.0f mmHg", c.rate, c.mean);
  }
  printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
  return failures != 0;
}
