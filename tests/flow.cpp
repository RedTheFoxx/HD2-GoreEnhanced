// Developer tool: throws the same blood on a wall of each material and shows how
// it runs. Usage: flow out.ppm [viscosity %] [adhesion %] [ml] [seconds]
#include "../src/sim.h"
#include <stdio.h>
#include <stdlib.h>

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
int main(int argc, char **argv) {
  static const struct { uint8_t id; const char *name; } mats[] = {
      {S_GLASS, "glass"}, {S_METAL, "metal"}, {S_TILES, "tiles"}, {S_WOOD, "wood"},
      {S_PLASTER, "plaster"}, {S_CONCRETE, "concrete"}, {S_STONE, "stone"},
      {S_SOIL, "soil"}, {S_CANVAS, "canvas"}};
  const int N = 9, W = int(.32f / TC), H = int(1.20f / TC);
  const float visc = argc > 2 ? float(atof(argv[2])) / 100.f : 1.f,
              grip = argc > 3 ? float(atof(argv[3])) / 100.f : 1.f,
              ml = argc > 4 ? float(atof(argv[4])) : 14.f, secs = argc > 5 ? float(atof(argv[5])) : 25.f;
  std::vector<uint8_t> px(size_t(W * N * H * 3), 215);
  for (int m = 0; m < N; m++) {
    Sim s;
    s.rng.s = 12345;
    s.film.setViscosity(visc);
    s.film.contact = grip;
    quad(s.world, {-2, -2, 0}, {2, -2, 0}, {2, 3, 0}, {-2, 3, 0}, mats[m].id, {0, 0, -1});
    float d = .0045f, left = ml;
    for (int i = 0; i < int(secs * 60); i++) {
      for (int k = 0; k < 4 && left > 0; k++, left -= Sim::dropVolume(d))
        s.emit({{.16f + s.rng.gauss() * .035f, 1.08f + s.rng.gauss() * .03f, -.05f}, {0, 0, 3.f}, d, 0, 0, 0, 0, 0});
      s.step(1 / 60.f);
    }
    // Runs are counted on a line 12 cm under the splash.
    int runs = 0, wet = 0;
    float low = 9, area = 0;
    std::vector<float> line(size_t(W), 0.f);
    for (auto &t : s.tiles)
      for (int v = 0; v < TN; v++)
        for (int u = 0; u < TN; u++) {
          int i = Tile::at(u, v);
          if (!t->has(i))
            continue;
          float f = t->h[i] + t->s[i];
          int x = t->iu * TN + u, y = t->iv * TN + v;
          if (f > .03f)
            area += CELL_MM2 * .01f, low = fminf(low, float(y) * TC);
          if (x < 0 || y < 0 || x >= W || y >= H)
            continue;
          if (y == int(.96f / TC))
            line[size_t(x)] = f;
          uint8_t *o = &px[size_t((H - 1 - y) * W * N + m * W + x) * 3];
          o[0] = uint8_t(215 * (.1f + .9f * expf(-f * .9f)));
          o[1] = o[2] = uint8_t(215 * expf(-f * 14.f));
        }
    for (int x = 1; x < W; x++) {
      wet += line[size_t(x)] > .03f;
      runs += line[size_t(x)] > .03f && line[size_t(x - 1)] <= .03f;
    }
    printf("%-9s %2d runs, %4.1f mm wide, down to %5.1f cm, %4.0f cm2\n", mats[m].name, runs,
           double(runs ? wet * TC * 1000 / float(runs) : 0), double((1.08f - low) * 100), double(area));
  }
  if (FILE *f = fopen(argc > 1 ? argv[1] : "flow.ppm", "wb")) {
    fprintf(f, "P6\n%d %d\n255\n", W * N, H);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
  }
}
