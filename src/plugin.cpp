// HD2 Gore Enhanced: hooks the game and feeds the blood simulation.
#include "scenery.h"
#include <algorithm>
#include <atomic>
#include <ctype.h>
#include <stdio.h>

using namespace engine;
uint8_t *engine::ls;

static HMODULE gSelf;
static Sim gSim;
static Renderer gRender;
static Scenery gScene;
static bool gEnabled = true, gVerbose;

// ---- characters -------------------------------------------------------------
struct SkinVertex {
  V3 p, n;
};
struct Link {
  void *visual, *vtbl, *frame, *actor;
  uint32_t bodyId = 0;
  std::string name;
  std::vector<SkinVertex> skin; // latest pose computed by the game, LOD 0
  std::vector<SkinVertex> bind;
  std::vector<uint16_t> twin;
  int skinned = -1;
  std::vector<V3> pos, normal;  // the same, split for the renderer
  bool fresh = false, everSkinned = false;
  int lastLod = 0;
  std::vector<uint16_t> groupTex;
  const Atlas *atlas = nullptr;
  int health = 1 << 30;
  bool dead = false;
  bool player = false, bandaged = false, cleanse = false;
  double touched = 0;
};
static std::vector<std::unique_ptr<Link>> gLinks;
static std::vector<std::unique_ptr<Atlas>> gAtlases;
static std::vector<HitEvent> gEvents;

// ---- worker -------------------------------------------------------------------
struct PoseUpdate {
  uint32_t body;
  std::vector<SkinVertex> skin;
  M4 world;
  bool dead, player = false;
};
struct NewBody {
  uint32_t id;
  AtlasInput input;
  uint32_t hash;
  bool player = false;
};
static struct {
  HANDLE wake = nullptr;
  std::atomic<bool> busy{false};
  float dt = 0;
  std::vector<PoseUpdate> poses;
  std::vector<NewBody> fresh;
  std::vector<HitEvent> hits;
  float stepMs = 0, worstMs = 0;
  double encodeMs = 0;
  int steps = 0, cycles = 0;
} gWork;
static double gNow; // game seconds
static float gPending;

static uint32_t hashInput(const AtlasInput &in) {
  uint32_t h = 2166136261u;
  auto eat = [&](const void *p, size_t n) {
    for (size_t i = 0; i < n; i++)
      h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
  };
  for (auto &v : in.verts)
    eat(&v, 12), eat(&v.u, 8);
  eat(in.tris.data(), in.tris.size() * 2);
  eat(in.triGroup.data(), in.triGroup.size());
  eat(in.groupMat.data(), in.groupMat.size());
  return h;
}

static void workOnce() {
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  for (NewBody &n : gWork.fresh) {
    const Atlas *atlas = nullptr;
    for (auto &x : gAtlases)
      if (x->hash == n.hash)
        atlas = x.get();
    if (!atlas) {
      auto x = std::make_unique<Atlas>();
      x->hash = n.hash;
      if (!x->build(n.input)) {
        core::log("[body] mesh could not be unwrapped");
        continue;
      }
      core::log("[body] unwrapped: %d charts, %u texels of %.1f mm", x->charts,
                unsigned(x->texel.size()), double(x->cell * 1000));
      atlas = x.get();
      gAtlases.push_back(std::move(x));
    }
    auto body = std::make_unique<Body>();
    body->id = n.id;
    body->player = n.player;
    body->init(atlas);
    body->blood.initial = body->blood.volume = gSim.rng.range(4700, 5600);
    body->blood.heartStops = gSim.rng.range(4, 11);
    body->touched = gSim.now;
    gSim.bodies.push_back(std::move(body));
  }
  gWork.fresh.clear();
  static std::vector<V3> p, n;
  for (PoseUpdate &u : gWork.poses)
    if (Body *b = gSim.body(u.body)) {
      if (b->atlas->sourceVerts != int(u.skin.size()))
        continue;
      p.resize(u.skin.size()), n.resize(u.skin.size());
      for (size_t i = 0; i < p.size(); i++)
        p[i] = u.skin[i].p, n[i] = u.skin[i].n;
      b->pose(p.data(), n.data(), u.world);
      b->player = u.player;
      b->blood.dead = u.dead;
    }
  for (const HitEvent &e : gWork.hits)
    gSim.hit(e);
  gWork.hits.clear();
  int steps = int(gWork.dt * 60.f + .5f);
  for (int i = 0; i < steps; i++)
    gSim.step(1 / 60.f);
  double c = Sim::clock();
  if (steps)
    for (auto &b : gSim.bodies)
      if (b->dirty)
        b->encode();
  gWork.encodeMs += (Sim::clock() - c) * 1e3;
  gWork.steps += steps, gWork.cycles++;
  QueryPerformanceCounter(&b);
  float ms = float(double(b.QuadPart - a.QuadPart) * 1000. / double(f.QuadPart));
  gWork.stepMs = gWork.stepMs * .95f + ms * .05f;
  if (ms > gWork.worstMs)
    gWork.worstMs = ms;
}
static DWORD WINAPI worker(void *) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  for (;;) {
    WaitForSingleObject(gWork.wake, INFINITE);
    workOnce();
    gWork.busy.store(false, std::memory_order_release);
  }
}
static bool idle() { return !gWork.busy.load(std::memory_order_acquire); }
static void waitIdle() {
  while (!idle())
    Sleep(0);
}

// ---- reading a character --------------------------------------------------------
static bool hasWord(const char *n, const char *w) {
  for (; *n; n++) {
    size_t i = 0;
    while (w[i] && n[i] && toupper(uint8_t(n[i])) == w[i])
      i++;
    if (!w[i])
      return true;
  }
  return false;
}
static uint8_t outfitMaterial(Material *m) {
  if (!m || (m->flags & (kBlended | kAlphaTested)))
    return 255;
  const char *n = textureName(textureOf(m));
  if (hasWord(n, "TEETH") || hasWord(n, "_E1") || hasWord(n, "_EB"))
    return 255;
  for (const char *p = n; p[0] && p[1] && p[2]; p++) // E_F015: faces
    if (p[0] == '_' && toupper(uint8_t(p[1])) == 'F' && isdigit(uint8_t(p[2])))
      return S_SKIN;
  if (hasWord(n, "HAND") || hasWord(n, "RUK") || hasWord(n, "RUC") || hasWord(n, "FACE") ||
      hasWord(n, "HEAD") || hasWord(n, "HLAV"))
    return S_SKIN;
  if (hasWord(n, "BOOT") || hasWord(n, "GLW") || hasWord(n, "BELT"))
    return S_LEATHER;
  if (hasWord(n, "HELM"))
    return S_METAL;
  return S_CLOTH;
}
static void *skinnedVisual(void *frame) {
  void *c = at<void *>(frame, fChild);
  for (int i = 0; c && i < 64 && core::readable(c, 0x240); i++, c = at<void *>(c, fSibling))
    if (at<uint16_t>(c, fKind) == 1 &&
        (at<uint16_t>(c, fVisualType) == SINGLE_MESH || at<uint16_t>(c, fVisualType) == SINGLE_MORPH))
      return c;
  return nullptr;
}
static bool readMesh(void *visual, AtlasInput &in, std::vector<uint16_t> &tex) {
  void *mesh = at<void *>(visual, fMesh);
  void *lod = mesh && core::readable(mesh, 0x4c) ? at<void *>(mesh, mLod) : nullptr;
  if (!lod || !core::readable(lod, 0x60))
    return false;
  void *vb = at<void *>(lod, lVb);
  uint32_t nv = at<uint32_t>(lod, lVertices), ng = at<uint32_t>(lod, lGroups);
  if (!vb || !core::readable(vb, 0x1c) || !nv || nv > 20000 || !ng || ng > 200 ||
      at<uint32_t>(vb, 0x14) != 32)
    return false;
  bool locked;
  const uint8_t *vp = Scenery::lockVertices(vb, locked);
  if (!vp)
    return false;
  vp += size_t(at<uint32_t>(lod, lBase)) * 32;
  bool ok = core::readable(vp, size_t(nv) * 32);
  if (ok) {
    in.verts.resize(nv);
    memcpy(in.verts.data(), vp, size_t(nv) * 32);
  }
  Scenery::unlockVertices(vb, locked);
  if (!ok)
    return false;
  FaceGroup *g = at<FaceGroup *>(lod, lFirstGroup);
  for (uint32_t k = 0; g && k < ng && core::readable(g, sizeof *g); k++, g = g->next) {
    in.groupMat.push_back(outfitMaterial(g->material));
    tex.push_back(gScene.textureId(g->material));
    if (gVerbose)
      core::log("  group %u: %s -> %u, %u triangles", k,
                g->material ? textureName(g->material->texture) : "?", in.groupMat.back(), g->triangles);
    if (!g->triangles || !g->indexBuffer)
      continue;
    BYTE *ip = nullptr;
    auto *ib = (engine::Buffer8 *)g->indexBuffer;
    if (FAILED(ib->Lock(g->firstIndex * 2, g->triangles * 6, &ip, engine::kReadOnly)) || !ip)
      return false;
    size_t old = in.tris.size();
    in.tris.resize(old + g->triangles * 3);
    memcpy(&in.tris[old], ip, g->triangles * 6);
    ib->Unlock();
    for (uint32_t i = 0; i < g->triangles; i++)
      in.triGroup.push_back(uint8_t(k));
  }
  return !in.tris.empty();
}

static Link *linkOf(void *visual) {
  for (auto &l : gLinks)
    if (l->visual == visual)
      return l.get();
  return nullptr;
}
static bool alive(const Link &l) {
  return core::readable(l.visual, 0x260) && at<void *>(l.visual, 0) == l.vtbl &&
         l.name == nameOf(l.visual) && at<void *>(l.visual, fParent) == l.frame;
}
static void askPose(Link &l) { // let the game skin LOD 0 now; hookSkin records it
  if (at<void *>(l.visual, fInstances))
    ((void(__thiscall *)(void *, int))(*(void ***)l.visual)[0xc8 / 4])(l.visual, 0);
}
static Link *attach(void *actor) {
  void *frame = at<void *>(actor, aFrame);
  if (!frame || !core::readable(frame, 0x240))
    return nullptr;
  void *v = skinnedVisual(frame);
  if (!v)
    return nullptr;
  if (Link *l = linkOf(v)) {
    l->actor = actor;
    l->player = isPlayer(actor);
    return l;
  }
  auto l = std::make_unique<Link>();
  l->visual = v, l->vtbl = at<void *>(v, 0), l->frame = frame, l->actor = actor;
  l->name = nameOf(v);
  l->health = at<int>(actor, aHealth);
  l->player = isPlayer(actor);
  NewBody n;
  n.player = l->player;
  if (!readMesh(v, n.input, l->groupTex)) {
    core::log("[body] %s: unsupported mesh", l->name.c_str());
    return nullptr;
  }
  static uint32_t ids = 0x40000000;
  n.id = l->bodyId = ids++;
  n.hash = hashInput(n.input);
#ifdef GORE_DUMP_MESH
  if (FILE *f = fopen("gore_mesh.bin", "wb")) { // input of tests/bench.cpp
    uint32_t c[4] = {uint32_t(n.input.verts.size()), uint32_t(n.input.tris.size()),
                     uint32_t(n.input.triGroup.size()), uint32_t(n.input.groupMat.size())};
    fwrite(c, 4, 4, f);
    fwrite(n.input.verts.data(), 32, c[0], f);
    fwrite(n.input.tris.data(), 2, c[1], f);
    fwrite(n.input.triGroup.data(), 1, c[2], f);
    fwrite(n.input.groupMat.data(), 1, c[3], f);
    fclose(f);
  }
#endif
  l->skin.resize(n.input.verts.size());
  l->bind.resize(n.input.verts.size());
  for (size_t i = 0; i < l->bind.size(); i++)
    l->bind[i] = {n.input.verts[i].p, n.input.verts[i].n};
  gLinks.push_back(std::move(l));
  Link *r = gLinks.back().get();
  waitIdle();
  gWork.fresh.push_back(std::move(n));
  askPose(*r);
  return r;
}

// ---- lights -----------------------------------------------------------------------
static void lightAt(V3 p, void *visual, LightSet &o) {
  o = {};
  void *camera = at<void *>(ls, kCamera), *sector = nullptr;
  if (camera && core::readable(camera, 0x3f0))
    sector = at<void *>(camera, cSector);
  if (sector && core::readable(sector, 0x1a4)) {
    uint32_t c = at<uint32_t>(sector, sAmbient);
    for (int i = 0; i < 3; i++)
      o.ambient[i] = float(c >> (16 - 8 * i) & 255) / 255.f;
  }
  int n = at<int>(ls, kLightCount);
  void **list = at<void **>(ls, kLights);
  struct Pick { float w; const float *l; int kind; } best[4] = {};
  if (n <= 0 || n > 4096 || !core::readable(list, size_t(n) * 4))
    n = 0;
  int own = visual ? at<int>(visual, fLightCount) : -1;
  if (own < 0 || own > 8)
    own = -1;
  for (int q = 0; q < (own >= 0 ? own : n); q++) {
    int i = own >= 0 ? at<uint16_t>(visual, fLightIndex + size_t(q) * 2) : q;
    if (i >= n)
      continue;
    void *g = list[i];
    if (!core::readable(g, 0x260) || (own < 0 && !(at<uint32_t>(g, fFlags) & 1)))
      continue;
    int kind = at<int>(g, gKind);
    if (kind < 1 || kind > 3)
      continue;
    if (own < 0) { // only lights assigned to the sector we are looking at
      uint32_t c = at<uint32_t>(g, gSectorCount);
      void **s = at<void **>(g, gSectors);
      bool in = false;
      if (c && c < 256 && core::readable(s, c * 4))
        for (uint32_t k = 0; k < c; k++)
          in |= s[k] == sector;
      if (!in)
        continue;
    }
    const float *l = &at<float>(g, gLight);
    float w = l[1] * .3f + l[2] * .6f + l[3] * .1f;
    if (kind != 3) {
      V3 d = V3{l[13], l[14], l[15]} - p;
      float r = len(d);
      if (r >= l[19])
        continue;
      w *= 1.f / (l[21] + l[22] * r + l[23] * r * r + .01f);
      if (kind == 2) {
        float c = dot(unit(d), unit(V3{-l[16], -l[17], -l[18]}));
        w *= clampf((c - cosf(l[25] * .5f)) * 6, 0, 1);
      }
      w = fminf(w, 2.f);
    }
    if (w < .01f)
      continue;
    for (int k = 0; k < 4; k++)
      if (w > best[k].w) {
        for (int j = 3; j > k; j--)
          best[j] = best[j - 1];
        best[k] = {w, l, kind};
        break;
      }
  }
  for (int k = 0; k < 4 && best[k].l; k++) {
    const float *l = best[k].l;
    float lum = l[1] * .3f + l[2] * .6f + l[3] * .1f + 1e-4f;
    for (int c = 0; c < 3; c++)
      o.color[k][c] = l[1 + c] * (best[k].kind == 3 ? 1.f : fminf(best[k].w / lum, 1.5f));
    if (best[k].kind == 3)
      for (int c = 0; c < 3; c++)
        o.pos[k][c] = -l[16 + c];
    else {
      for (int c = 0; c < 3; c++)
        o.pos[k][c] = l[13 + c];
      o.pos[k][3] = 1.f / fmaxf(l[19], .1f);
    }
  }
  // The sky, seen in the reflections, is roughly what the fog fades to.
  for (int c = 0; c < 3; c++)
    o.sky[c] = fminf(o.ambient[c] * 1.5f + .02f + o.color[0][c] * .25f, 1.f);
}

// ---- frame exchange ------------------------------------------------------------------
static void *gSceneSeen, *gTreeSeen;
static std::vector<Drop> gDropView;
static std::vector<Mist> gMistView;
// What is drawn while the worker changes the lists; tiles it drops stay alive in gSim.freed.
static std::vector<Tile *> gTileView;
static std::vector<Body *> gBodyList;
static std::vector<BodyView> gBodyViews;
static std::unordered_map<uint32_t, LightSet> gTileLight;
static double gLightClock;

static void resetMission() {
  waitIdle();
  gSim.clear();
  for (auto &t : gSim.freed)
    gRender.releaseTile(*t);
  gSim.freed.clear();
  for (auto &b : gSim.bodies)
    gRender.releaseBody(b.get());
  gSim.bodies.clear();
  gLinks.clear();
  gEvents.clear();
  gWork.fresh.clear(), gWork.hits.clear(), gWork.poses.clear();
  gScene.clear();
  gScene.known.clear();
  gDropView.clear();
  gMistView.clear();
  gTileView.clear();
  gBodyList.clear();
  gBodyViews.clear();
  gTileLight.clear();
  gPending = 0;
}
static const char *gRestored; // the game went back in time without changing scene
static uintptr_t gRestore, gResetActors;
static void __cdecl hookRestore() {
  gRestored = "saved game restored";
  ((void(__cdecl *)())gRestore)();
}
static void __fastcall hookResetActors(void *manager, void *, uint32_t full) {
  gRestored = "mission restarted";
  ((void(__thiscall *)(void *, uint32_t))gResetActors)(manager, full);
}
static bool missionCurrent() {
  if (gRestored) {
    resetMission();
    core::log("[scene] %s: blood cleared", gRestored);
    gRestored = nullptr;
  }
  void *s = scene(), *t = *(void **)kCollisionHeader;
  if (s != gSceneSeen || t != gTreeSeen) {
    if (gSceneSeen || gTreeSeen)
      resetMission();
    gSceneSeen = s, gTreeSeen = t;
  }
  return s && t;
}

static void dropLink(size_t i) { // idle only
  uint32_t id = gLinks[i]->bodyId;
  for (size_t k = 0; k < gSim.bodies.size(); k++)
    if (gSim.bodies[k]->id == id) {
      gRender.releaseBody(gSim.bodies[k].get());
      gSim.bodies.erase(gSim.bodies.begin() + long(k));
      break;
    }
  gLinks.erase(gLinks.begin() + long(i));
}

static void exchange(IDirect3DDevice9 *d) {
  if (!idle())
    return;
  if (gLinks.empty() && gSim.tiles.empty() && gSim.drops.empty() && gSim.mists.empty())
    return;
  for (auto &t : gSim.freed) {
    gTileLight.erase(t->id);
    gRender.releaseTile(*t);
  }
  gSim.freed.clear();
  gSim.useRegions = true;

  gWork.poses.clear();
  for (size_t i = 0; i < gLinks.size();) {
    Link &l = *gLinks[i];
    if (!alive(l)) {
      dropLink(i);
      continue;
    }
    bool actorOk = core::readable(l.actor, 0x200) && at<void *>(l.actor, aFrame) == l.frame;
    int hp = actorOk ? at<int>(l.actor, aHealth) : 0;
    bool healed = actorOk && hp > l.health && hp > 0;
    if (actorOk)
      l.health = hp;
    l.dead = !actorOk || hp <= 0;
    l.player = actorOk && isPlayer(l.actor);
    if (healed) {
      if (l.player) {
        l.cleanse = true;
        gEvents.erase(std::remove_if(gEvents.begin(), gEvents.end(),
                                     [&](const HitEvent &e) { return e.body == l.bodyId; }),
                      gEvents.end());
      } else {
        l.bandaged = true;
      }
    }
    if (Body *b = gSim.body(l.bodyId)) {
      b->player = l.player;
      b->blood.dead = l.dead;
      if (l.cleanse) {
        b->clearBlood();
        l.cleanse = false;
        l.bandaged = false;
        if (gVerbose)
          core::log("[body] %s: medkit cleared blood", l.name.c_str());
      } else if (l.bandaged) {
        for (Wound &w : b->wounds)
          w.age += 1200;
        l.bandaged = false;
      }
    }
    if (l.lastLod != 0)
      askPose(l);
    if (!shown(l.visual)) { // taken off the scene: neither bleeds nor stops drops
      if (Body *b = gSim.body(l.bodyId))
        b->posed = false;
      l.fresh = false;
    } else if (l.fresh) {
      PoseUpdate u;
      u.body = l.bodyId;
      u.skin = l.skin;
      u.world = worldMatrix(l.visual);
      u.dead = l.dead, u.player = l.player;
      gWork.poses.push_back(std::move(u));
      l.fresh = false;
    }
    i++;
  }
  while (int(gLinks.size()) > gSim.cfg.maxBodies) {
    size_t old = 0;
    for (size_t i = 1; i < gLinks.size(); i++)
      if (gLinks[i]->touched < gLinks[old]->touched)
        old = i;
    dropLink(old);
  }
  // Scenery around everyone who bleeds, then wherever blood is flying.
  if (gScene.moving.empty())
    gScene.moving.push_back({});
  bool need = !gSim.wanted.empty();
  for (auto &l : gLinks) {
    const M4 &m = worldMatrix(l->visual);
    for (int k = 0; k < 9; k++)
      gSim.regionReady({m.m[3][0] + float(k % 3 - 1) * Sim::REGION, 0,
                        m.m[3][2] + float(k / 3 - 1) * Sim::REGION});
  }
  need |= !gSim.wanted.empty();
  if (need) {
    if (gNow - gScene.listed > 20.)
      gScene.list(gNow);
    for (int k = 0; k < 4 && !gSim.wanted.empty(); k++) {
      auto r = gSim.wanted.back();
      gSim.wanted.pop_back();
      gScene.import(gSim, r.first, r.second);
    }
  }
  // Ghosts of things that drove away must not catch blood.
  static size_t cursor = 0;
  gSim.world.deadObj.resize(gScene.moving.size(), 0);
  for (int k = 0; k < 24 && gScene.moving.size() > 1; k++) {
    cursor = cursor + 1 < gScene.moving.size() ? cursor + 1 : 1;
    M4 m{};
    m.m[0][0] = m.m[1][1] = m.m[2][2] = m.m[3][3] = 1;
    bool ok = gScene.motion(uint16_t(cursor), m);
    gSim.world.deadObj[cursor] = !ok || fabsf(m.m[3][0]) + fabsf(m.m[3][1]) + fabsf(m.m[3][2]) > .02f ||
                                 fabsf(m.m[0][0] - 1) > .001f;
  }

  if (gRender.ready(d)) {
    static size_t next = 0;
    const double now = Sim::clock(); // films creep: 20 images a second are plenty
    int budget = 14;
    for (size_t k = 0; k < gSim.tiles.size() && budget; k++) {
      Tile &t = *gSim.tiles[(next + k) % gSim.tiles.size()];
      if (t.used && (!t.gpu || (t.dirty && now - t.uploaded > .05))) {
        t.uploaded = now;
        gRender.uploadTile(d, t);
        budget--;
      }
      if (!budget)
        next = (next + k + 1) % gSim.tiles.size();
    }
    static size_t nextBody = 0;
    int bodies = 3;
    for (size_t k = 0; k < gSim.bodies.size() && bodies; k++) {
      Body &b = *gSim.bodies[(nextBody + k) % gSim.bodies.size()];
      if (b.dirty && (b.uploaded == 0 || now - b.uploaded > .04)) {
        b.uploaded = now;
        gRender.uploadBody(d, b);
        b.dirty = false;
        bodies--;
        if (!bodies)
          nextBody = (nextBody + k + 1) % gSim.bodies.size();
      }
    }
  }
  gDropView = gSim.drops;
  gMistView = gSim.mists;
  gTileView.clear(), gBodyList.clear();
  for (auto &t : gSim.tiles)
    gTileView.push_back(t.get());
  for (auto &b : gSim.bodies)
    gBodyList.push_back(b.get());

  // Hits wait until their body exists, has a pose and stands on known ground.
  size_t keep = 0;
  for (HitEvent &e : gEvents) {
    Body *b = gSim.body(e.body);
    if (b && b->posed && gSim.wanted.empty())
      gWork.hits.push_back(e);
    else if (std::any_of(gLinks.begin(), gLinks.end(), [&](auto &l) { return l->bodyId == e.body; }))
      gEvents[keep++] = e;
  }
  gEvents.resize(keep);
  // Game time arrives in lumps of 100 ms; hand it out smoothly, at the pace of the clock.
  static double last = 0;
  static float credit = 0;
  double t = Sim::clock();
  credit = fminf(credit + fminf(float(t - last), .1f) * (gPending > .14f ? 1.4f : 1.f),
                 gPending < 1 / 60.f ? 1 / 60.f : .1f);
  last = t;
  gWork.dt = fminf(gPending, credit);
  int whole = int(gWork.dt * 60.f + 1e-3f);
  gWork.dt = float(whole) / 60.f;
  credit -= gWork.dt;
  gPending = fminf(gPending - gWork.dt, .3f);
  if (!whole && gWork.fresh.empty() && gWork.poses.empty() && gWork.hits.empty())
    return;
  gWork.busy.store(true, std::memory_order_release);
  SetEvent(gWork.wake);
}

static const LightSet &tileLight(Tile &t) {
  auto it = gTileLight.find(t.id);
  if (it == gTileLight.end()) {
    it = gTileLight.emplace(t.id, LightSet{}).first;
    lightAt(t.center + t.normal * .1f, nullptr, it->second);
  }
  return it->second;
}
static bool tileMatrix(Tile &t, M4 &m) { return !t.obj || gScene.motion(t.obj, m); }

static void drawAll(IDirect3DDevice9 *d) {
  gBodyViews.clear();
  LightSet dropLight;
  bool haveDrop = false;
  for (auto &lp : gLinks) {
    Link &l = *lp;
    if (!l.everSkinned || !alive(l))
      continue;
    Body *b = nullptr;
    for (Body *x : gBodyList)
      if (x->id == l.bodyId)
        b = x;
    if (!b)
      continue;
    BodyView v;
    v.body = b;
    v.world = worldMatrix(l.visual);
    lightAt({v.world.m[3][0], v.world.m[3][1], v.world.m[3][2]}, l.visual, v.light);
    if (!haveDrop || l.touched > gNow - 1)
      dropLight = v.light, haveDrop = true;
    if (!shown(l.visual))
      continue;
    l.pos.resize(l.skin.size()), l.normal.resize(l.skin.size());
    for (size_t i = 0; i < l.skin.size(); i++)
      l.pos[i] = l.skin[i].p, l.normal[i] = l.skin[i].n;
    v.pos = l.pos.data(), v.normal = l.normal.data();
    v.groupTex = &l.groupTex;
    v.pull = l.lastLod ? .006f : .0016f;
    gBodyViews.push_back(v);
  }
  if (gNow > gLightClock + 2) { // lamps can be shot out, light refreshed slowly
    gTileLight.clear();
    gLightClock = gNow;
  }
  gRender.draw(d, gTileView, gBodyViews, gDropView, gMistView, gScene.textures, dropLight, tileLight,
               tileMatrix);
}

// ---- hooks --------------------------------------------------------------------------
static IDirect3DDevice9 *device9() {
  static void *seen;
  static IDirect3DDevice9 *dev;
  void *d8 = at<void *>(ls, kDevice);
  if (d8 == seen)
    return dev;
  seen = d8;
  dev = nullptr;
  uint8_t *lo = (uint8_t *)GetModuleHandleA("d3d9.dll");
  if (!d8 || !lo)
    return nullptr;
  size_t size = ((IMAGE_NT_HEADERS *)(lo + ((IMAGE_DOS_HEADER *)lo)->e_lfanew))->OptionalHeader.SizeOfImage;
  for (int i = 1; i < 64 && !dev; i++) {
    void *p = ((void **)d8)[i];
    if (!core::readable(p, 4))
      continue;
    uint8_t *vt = *(uint8_t **)p;
    if (vt < lo || vt >= lo + size)
      continue;
    IDirect3DDevice9 *q = nullptr;
    if (SUCCEEDED(((IUnknown *)p)->QueryInterface(IID_IDirect3DDevice9, (void **)&q)) && q) {
      dev = q;
      q->Release(); // the game keeps it alive
    }
  }
  core::log(dev ? "[render] D3D9 device found" : "[render] no D3D9 device: DXVK is required");
  return dev;
}

static uintptr_t gDecal[2];
static double gFrameMs;
static unsigned gFrames;
static double seconds() {
  LARGE_INTEGER f, t;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&t);
  return double(t.QuadPart) / double(f.QuadPart);
}
static void frame() {
  if (!gEnabled || at<uint8_t>(ls, kNested))
    return;
  void *sc = at<void *>(ls, kScene);
  if (!sc || sc != scene() || !missionCurrent())
    return;
  IDirect3DDevice9 *d = device9();
  if (!d)
    return;
  double t0 = seconds();
  exchange(d);
  if (!gLinks.empty() || !gTileView.empty() || !gDropView.empty() || !gMistView.empty())
    drawAll(d);
  gFrameMs += (seconds() - t0) * 1000;
  gFrames++;
  static double said = 0;
  if (gVerbose && gNow > said + 5 && idle()) {
    said = gNow;
    core::log("[state] tris=%u wanted=%u waiting=%u posed=%d t=%.0f bodies=%u tiles=%u drawn=%u drops=%u mists=%u shed=%.0f ml worker %.2f/%.1f ms uploads=%u",
              gScene.imported, unsigned(gSim.wanted.size()), unsigned(gEvents.size()),
              !gSim.bodies.empty() && gSim.bodies[0]->posed, gNow, unsigned(gLinks.size()), unsigned(gSim.tiles.size()), gRender.drawnTiles,
              unsigned(gDropView.size()), unsigned(gMistView.size()), double(gSim.shed), double(gWork.stepMs), double(gWork.worstMs),
              gRender.uploads);
    size_t awake = 0;
    for (auto &t : gSim.tiles)
      awake += t->awake;
    core::log("        cost per second: bodies %.1f drops %.1f tiles %.1f borders %.1f ms, %u awake",
              gSim.cost[0] * 200, gSim.cost[1] * 200, gSim.cost[2] * 200, gSim.cost[3] * 200, unsigned(awake));
    static double wall = 0;
    double w = seconds();
    for (auto &l : gLinks)
      core::log("        %s lod %d", l->name.c_str(), l->lastLod);
    core::log("        %.0f fps, %.2f ms per frame spent in the mod on the game thread",
              gFrames / (w - wall), gFrameMs / (gFrames ? gFrames : 1));
    core::log("        %d steps in %d cycles, encoding %.0f ms", gWork.steps, gWork.cycles, gWork.encodeMs);
    gWork.steps = gWork.cycles = 0, gWork.encodeMs = 0;
    wall = w, gFrames = 0, gFrameMs = 0;
    memset(gSim.cost, 0, sizeof gSim.cost);
    gWork.worstMs = 0, gRender.uploads = 0;
  }
}
static void __fastcall hookDecalA(void *s) {
  ((void(__fastcall *)(void *))gDecal[0])(s);
  frame();
}
static void __fastcall hookDecalB(void *s) {
  ((void(__fastcall *)(void *))gDecal[1])(s);
  frame();
}

static uintptr_t gTick;
static void __fastcall hookTick(int dt, uint8_t b) {
  ((void(__fastcall *)(int, uint8_t))gTick)(dt, b);
  if (dt > 0 && dt < 1000) {
    gNow += dt * .001;
    gPending += float(dt) * .001f;
  }
}

static uintptr_t gSkinSlot[2], gSkinLoop;
static void *gSkinning;
static int gSkinningLod;
template <int N> static void __fastcall hookSkinSlot(void *self, void *, int lod) {
  void *a = gSkinning;
  int b = gSkinningLod;
  gSkinning = self, gSkinningLod = lod;
  ((void(__thiscall *)(void *, int))gSkinSlot[N])(self, lod);
  gSkinning = a, gSkinningLod = b;
}
static void __fastcall hookSkinLoop(float *dst, int stride, const float *src, int count,
                                    const uint8_t *weights, void *matrices, const uint8_t *parents) {
  auto original = (void(__fastcall *)(float *, int, const float *, int, const uint8_t *, void *,
                                      const uint8_t *))gSkinLoop;
  original(dst, stride, src, count, weights, matrices, parents);
  if (gLinks.empty() || !gSkinning)
    return;
  Link *l = linkOf(gSkinning);
  if (!l)
    return;
  l->lastLod = gSkinningLod;
  if (gSkinningLod == 0 && count > 0 && count <= int(l->skin.size())) {
    original(&l->skin[0].p.x, sizeof(SkinVertex), src, count, weights, matrices, parents);
    // Past the skinned range come copies made for texture seams: find their originals.
    if (l->skinned != count) {
      l->skinned = count;
      l->twin.assign(l->skin.size() - size_t(count), 0);
      for (size_t i = size_t(count); i < l->skin.size(); i++) {
        float best = 1e9f;
        for (size_t k = 0; k < size_t(count); k++) {
          float d = len2(l->bind[k].p - l->bind[i].p) + 1e-5f * len2(l->bind[k].n - l->bind[i].n);
          if (d < best)
            best = d, l->twin[i - size_t(count)] = uint16_t(k);
        }
      }
    }
    for (size_t i = size_t(count); i < l->skin.size(); i++)
      l->skin[i] = l->skin[l->twin[i - size_t(count)]];
    l->fresh = l->everSkinned = true;
  }
}

static uintptr_t gDamage;
static void __fastcall hookDamage(void *actor, void *, int type, float damage, float *pos, float *dir,
                                  void *attacker, int zone) {
  float p[3] = {pos ? pos[0] : 0, pos ? pos[1] : 0, pos ? pos[2] : 0},
        v[3] = {dir ? dir[0] : 0, dir ? dir[1] : 0, dir ? dir[2] : 1};
  int before = at<int>(actor, aHealth);
  ((void(__thiscall *)(void *, int, float, float *, float *, void *, int))gDamage)(
      actor, type, damage, pos, dir, attacker, zone);
  if (!gEnabled || !pos || !dir || at<int>(actor, aType) != kActorHuman)
    return;
  int kind;
  switch (type) {
  case 1: case 7: kind = 0; break;
  case 0xb: case 0xd: case 3: kind = 1; break;
  case 5: case 6: kind = 2; break;
  default: return;
  }
  int after = at<int>(actor, aHealth);
  if (before > 0 && after == before && damage >= 0) // refused by the game: friendly fire, godmode...
    return;
  if (!missionCurrent())
    return;
  Link *l = attach(actor);
  if (!l)
    return;
  l->touched = gNow;
  HitEvent e;
  e.body = l->bodyId;
  e.pos = {p[0], p[1], p[2]}, e.dir = {v[0], v[1], v[2]};
  e.damage = damage, e.kind = kind, e.zone = zone, e.dead = after <= 0;
  if (!finite3(e.pos) || !finite3(e.dir))
    return;
  if (type == 0xb)
    e.zone = 1; // silent kill: throat
  if (gEvents.size() >= 256) // men nobody has seen yet
    gEvents.erase(gEvents.begin());
  gEvents.push_back(e);
  if (gVerbose)
    core::log("[hit] %s type=%d damage=%.0f zone=%d health %d -> %d at %.2f %.2f %.2f", l->name.c_str(),
              type, double(damage), zone, before, after, double(p[0]), double(p[1]), double(p[2]));
}
static void __stdcall noDrop(void *, void *) {}
static void __stdcall noPuff(void *, void *, void *) {}

static bool install() {
  static const uint8_t exeHash[32] = {0x1e, 0xeb, 0xde, 0x47, 0x10, 0xf8, 0x00, 0xf7, 0x12, 0xa0, 0x5b,
                                      0x1e, 0xce, 0xe2, 0xba, 0x86, 0x2c, 0x14, 0x4f, 0x47, 0x8d, 0xf8,
                                      0x9b, 0x58, 0xe5, 0x4c, 0x91, 0x2e, 0x85, 0x7e, 0xe7, 0x8c};
  static const uint8_t lsHash[32] = {0x12, 0xc6, 0x1e, 0xed, 0x2a, 0xec, 0x0c, 0x45, 0x70, 0x0a, 0xd0,
                                     0xa5, 0xdd, 0xfd, 0x7c, 0xbb, 0x3c, 0xbf, 0x0e, 0xa1, 0x5e, 0xc6,
                                     0x7d, 0xe1, 0x55, 0x79, 0x0b, 0xb2, 0x4e, 0x77, 0x56, 0xee};
  HMODULE l = GetModuleHandleA("LS3DF.dll");
  if (!l || !core::sha256Matches(GetModuleHandleA(nullptr), exeHash) || !core::sha256Matches(l, lsHash)) {
    core::log("[off] this version of the game is not supported; nothing was changed");
    return false;
  }
  ls = (uint8_t *)l;
  uintptr_t skip;
  bool ok = core::patchCall(uintptr_t(ls) + kDecalSites[0], (void *)hookDecalA, &gDecal[0]) &&
            core::patchCall(uintptr_t(ls) + kDecalSites[1], (void *)hookDecalB, &gDecal[1]) &&
            core::patchCall(uintptr_t(ls) + kSkinSite, (void *)hookSkinLoop, &gSkinLoop) &&
            core::patchPointer(uintptr_t(ls) + kSkinSlots[0], (void *)hookSkinSlot<0>, &gSkinSlot[0]) &&
            core::patchPointer(uintptr_t(ls) + kSkinSlots[1], (void *)hookSkinSlot<1>, &gSkinSlot[1]) &&
            core::patchCall(kTickSite, (void *)hookTick, &gTick) &&
            core::patchPointer(kHumanDamageSlot, (void *)hookDamage, &gDamage);
  if (!ok) {
    core::log("[off] an expected call site was missing");
    gEnabled = false;
    return false;
  }
  if (!core::patchCall(kRestoreSite, (void *)hookRestore, &gRestore))
    core::log("[scene] quick reloads will not clear the blood");
  if (at<uintptr_t>((void *)kResetActorsSlot, 0) != kResetActors ||
      !core::patchPointer(kResetActorsSlot, (void *)hookResetActors, &gResetActors))
    core::log("[scene] mission restarts will not clear the blood");
  if (core::iniInt(L"KeepOriginalBlood", 0, 0, 1) == 0) {
    for (uintptr_t s : kNativeDrop)
      core::patchCall(s, (void *)noDrop, &skip);
    for (uintptr_t s : kNativePuff)
      core::patchCall(s, (void *)noPuff, &skip);
    for (uintptr_t s : kNativeBleed)
      core::patchCall(s, (void *)noDrop, &skip);
    for (uintptr_t s : kNativePool)
      core::patchCall(s, (void *)noPuff, &skip);
    core::patchCall(kNativeWound, (void *)noPuff, &skip);
  }
  return true;
}

extern "C" __declspec(dllexport) void __cdecl InitializeASI() {
  static LONG once;
  if (InterlockedExchange(&once, 1))
    return;
  core::initPaths(gSelf);
  core::log("HD2 Gore Enhanced 1.0");
  if (!core::iniInt(L"Enabled", 1, 0, 1)) {
    core::log("[off] disabled in the ini file");
    return;
  }
  gVerbose = core::iniInt(L"Verbose", 0, 0, 1) != 0;
  gSim.cfg.amount = float(core::iniInt(L"BloodAmount", 100, 10, 400)) / 100.f;
  gSim.cfg.jets = float(core::iniInt(L"ArterialJets", 100, 0, 140)) / 100.f;
  gSim.cfg.mist = float(core::iniInt(L"BloodMist", 100, 0, 200)) / 100.f;
  gSim.cfg.clotting = float(core::iniInt(L"ClottingSpeed", 100, 0, 2000)) / 100.f;
  gSim.film.setViscosity(float(core::iniInt(L"Viscosity", 100, 25, 1000)) / 100.f);
  gSim.film.contact = float(core::iniInt(L"Adhesion", 100, 0, 400)) / 100.f;
  gSim.cfg.maxTiles = core::iniInt(L"MaxTiles", 768, 64, 2000);
  gSim.cfg.maxDrops = core::iniInt(L"MaxDrops", 3000, 200, 10000);
  gSim.cfg.maxBodies = core::iniInt(L"MaxBodies", 24, 2, 64);
  gScene.verbose = gVerbose;
  gRender.gloss = float(core::iniInt(L"Gloss", 100, 0, 300)) / 100.f;
  gRender.intensity = float(core::iniInt(L"Density", 100, 20, 300)) / 100.f;
  gSim.rng.s = GetTickCount() | 1;
  gScene.moving.push_back({});
  gWork.wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  if (!gWork.wake || !install())
    return;
  HANDLE t = CreateThread(nullptr, 1 << 20, worker, nullptr, 0, nullptr);
  if (!t) {
    gEnabled = false;
    core::log("[off] no worker thread");
    return;
  }
  CloseHandle(t);
  core::log("[on] hooks installed");
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, void *) {
  if (r == DLL_PROCESS_ATTACH) {
    gSelf = h;
    DisableThreadLibraryCalls(h);
  }
  return TRUE;
}
