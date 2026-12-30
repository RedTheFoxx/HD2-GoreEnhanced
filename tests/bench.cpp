// Developer tool: runs the simulation on a character mesh dumped by a build made
// with GORE_FLAGS=-DGORE_DUMP_MESH, prints timings and writes front/back views.
// Usage: bench gore_mesh.bin outdir [seconds]
#include "../src/sim.h"
#include <chrono>
#include <stdio.h>
#include <string>
static double ms() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void view(const Body &b, const std::string &f, float side) {
  const int W = 520, H = 1000;
  std::vector<float> z(size_t(W * H), -1e9f);
  std::vector<uint8_t> px(size_t(W * H * 3), 235);
  V3 lo = b.lo, hi = b.hi;
  float s = float(H - 20) / (hi.y - lo.y), cx = (lo.x + hi.x) / 2;
  for (size_t i = 0; i < b.h.size(); i++) {
    V3 p = b.texelPos(int(i)), n = b.texelNormal(int(i));
    float d = p.z * side;
    if (n.z * side < 0)
      continue;
    int X = int((p.x - cx) * side * s + W / 2), Y = int((hi.y - p.y) * s + 10);
    float shade = .35f + .65f * fabsf(n.z), dd = b.h[i] + b.s[i];
    float base = b.atlas->mat[i] == S_SKIN ? .9f : b.atlas->mat[i] == S_LEATHER ? .35f : .7f;
    for (int y = Y; y <= Y + 2; y++)
      for (int x = X; x <= X + 2; x++)
        if (x >= 0 && y >= 0 && x < W && y < H && d > z[size_t(y * W + x)]) {
          z[size_t(y * W + x)] = d;
          uint8_t *o = &px[size_t(y * W + x) * 3];
          o[0] = uint8_t(255 * shade * base * (.15f + .85f * expf(-dd * 1.2f)));
          o[1] = o[2] = uint8_t(255 * shade * base * expf(-dd * 9.f));
        }
  }
  if (FILE *o = fopen(f.c_str(), "wb")) {
    fprintf(o, "P6\n%d %d\n255\n", W, H);
    fwrite(px.data(), 1, px.size(), o);
    fclose(o);
  }
}
int main(int argc, char **argv) {
  FILE *f = argc > 2 ? fopen(argv[1], "rb") : nullptr;
  uint32_t c[4];
  if (!f || fread(c, 4, 4, f) != 4)
    return 1;
  AtlasInput in;
  in.verts.resize(c[0]), in.tris.resize(c[1]), in.triGroup.resize(c[2]), in.groupMat.resize(c[3]);
  size_t got = fread(in.verts.data(), 32, c[0], f) + fread(in.tris.data(), 2, c[1], f) +
               fread(in.triGroup.data(), 1, c[2], f) + fread(in.groupMat.data(), 1, c[3], f);
  fclose(f);
  if (got != size_t(c[0]) + c[1] + c[2] + c[3])
    return 1;
  // The dump may predate a change of the outfit rules: only the boots are leather here.
  for (size_t i = 8; i < in.groupMat.size(); i++)
    if (in.groupMat[i] == S_LEATHER)
      in.groupMat[i] = S_CLOTH;
  Atlas a;
  double t = ms();
  if (!a.build(in))
    return 1;
  size_t open = 0, cross = 0;
  std::vector<int> chart(a.texel.size());
  for (size_t i = 0; i < a.nb.size(); i++) {
    open += a.nb[i] < 0;
    if (a.nb[i] >= 0) {
      int d = abs(a.pixel[size_t(a.nb[i])] - a.pixel[i / 4]);
      cross += d != 1 && d != Atlas::SIZE;
    }
  }
  printf("atlas %.1f ms, %d charts, %zu texels, %.2f mm; links: %zu stitched, %zu open\n", ms() - t,
         a.charts, a.texel.size(), double(a.cell * 1000), cross, open);
  Sim s;
  s.film.dt = 1 / 60.f;
  auto quad = [&](V3 p, V3 q, V3 r, uint8_t m) {
    SurfTri x{};
    x.p[0] = p, x.p[1] = q, x.p[2] = r, x.n = {0, 1, 0}, x.mat = m;
    s.world.add(x);
  };
  auto b = std::make_unique<Body>();
  b->id = 1;
  b->init(&a);
  std::vector<V3> p, n;
  for (auto &v : in.verts)
    p.push_back(v.p), n.push_back(v.n);
  M4 m{};
  for (int i = 0; i < 4; i++)
    m.m[i][i] = 1;
  b->pose(p.data(), n.data(), m);
  V3 lo = b->lo, hi = b->hi;
  printf("bounds %.2f %.2f %.2f .. %.2f %.2f %.2f\n", lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
  quad({-6, lo.y, -6}, {6, lo.y + .2f, 6}, {6, lo.y + .2f, -6}, S_CONCRETE);
  quad({-6, lo.y, -6}, {-6, lo.y, 6}, {6, lo.y + .2f, 6}, S_CONCRETE);
  Body *body = b.get();
  s.bodies.push_back(std::move(b));
  float secs = argc > 3 ? float(atof(argv[3])) : 20.f;
  float zc = (lo.z + hi.z) / 2, H = hi.y - lo.y;
  double total = 0, worst = 0, enc = 0;
  int steps = int(secs * 60);
  s.rng.s = 12345;
  for (int k = 0; k < steps; k++) {
    if (k == 5)
      s.hit({1, {.03f, lo.y + H * .72f, zc}, {0, 0, 1}, 50, 0, 0, false});
    if (k == 90)
      s.hit({1, {-.08f, lo.y + H * .64f, zc}, {0, 0, -1}, 50, 0, 0, false});
    if (k == 150)
      s.hit({1, {.0f, lo.y + H * .94f, zc}, {0, 0, 1}, 50, 0, 1, false});
    double q = ms();
    s.step(1 / 60.f);
    q = ms() - q;
    total += q;
    worst = fmax(worst, q);
    q = ms();
    body->encode();
    enc += ms() - q;
  }
  printf("step %.2f ms avg, %.2f worst; encode %.2f; active %zu, stained %zu, tiles %zu, shed %.0f ml, on body %.0f\n",
         total / steps, worst, enc / steps, body->active.size(), body->stained.size(), s.tiles.size(), s.shed,
         s.volumeOnBodies());
  printf("bodies %.0f drops %.0f tiles %.0f borders %.0f ms total\n", s.cost[0] * 1e3, s.cost[1] * 1e3,
         s.cost[2] * 1e3, s.cost[3] * 1e3);
  view(*body, std::string(argv[2]) + "/front.ppm", 1);
  view(*body, std::string(argv[2]) + "/back.ppm", -1);
}
