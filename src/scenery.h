#pragma once
#include "engine.h"
#include "render.h"
#include <string>

// Reads the visible scenery out of LS3DF, region by region, on the main thread.
struct Scenery {
  struct Visual {
    void *frame;
    float x0, x1, z0, z1;
    uint16_t obj;
    bool done;
  };
  struct Moving { // doors, vehicles: stains follow their frame
    void *frame, *vtbl;
    M4 inverse, last;
    std::string name;
    bool lost = false;
  };
  std::vector<Visual> visuals;
  std::vector<Moving> moving; // index 0 unused: static scenery
  std::vector<TextureRef> textures;
  std::unordered_map<void *, uint16_t> textureIndex;
  std::unordered_map<uint64_t, uint8_t> triangleMat; // from the game's collision tree
  std::unordered_map<void *, uint8_t> frameMat;
  void *root = nullptr;
  double listed = -1e9;
  uint32_t imported = 0;
  bool verbose = false;

  void clear() {
    visuals.clear(), moving.clear(), moving.push_back({});
    for (auto &t : textures)
      if (t.tex)
        t.tex->Release();
    textures.clear(), textureIndex.clear(), triangleMat.clear(), frameMat.clear();
    root = nullptr;
    listed = -1e9;
    imported = 0;
  }

  // IDirect3DTexture8 is a thin wrapper; the D3D9 object is one of its members.
  static IDirect3DTexture9 *unwrap(void *tex8) {
    if (!tex8 || !core::readable(tex8, 64))
      return nullptr;
    static uint8_t *lo = nullptr, *hi = nullptr;
    if (!lo) {
      lo = (uint8_t *)GetModuleHandleA("d3d9.dll");
      if (!lo)
        return nullptr;
      auto *nt = (IMAGE_NT_HEADERS *)(lo + ((IMAGE_DOS_HEADER *)lo)->e_lfanew);
      hi = lo + nt->OptionalHeader.SizeOfImage;
    }
    for (int i = 1; i < 16; i++) {
      void *p = ((void **)tex8)[i];
      if (!core::readable(p, 4))
        continue;
      uint8_t *vt = *(uint8_t **)p;
      if (vt < lo || vt >= hi)
        continue;
      IDirect3DTexture9 *t = nullptr;
      if (SUCCEEDED(((IUnknown *)p)->QueryInterface(IID_IDirect3DTexture9, (void **)&t)) && t)
        return t;
    }
    return nullptr;
  }
  static float rgb565Lum(uint16_t c) {
    float r = float((c >> 11) & 31) * (1.f / 31.f);
    float g = float((c >> 5) & 63) * (1.f / 63.f);
    float b = float(c & 31) * (1.f / 31.f);
    return .299f * r + .587f * g + .114f * b;
  }
  static void extractTextureRelief(IDirect3DTexture9 *tex, SurfaceDb::TexRelief &out) {
    if (!tex)
      return;
    DWORD levels = tex->GetLevelCount();
    if (!levels)
      return;
    UINT lvl = 0;
    D3DSURFACE_DESC desc{};
    for (UINT i = 0; i < levels; i++) {
      if (FAILED(tex->GetLevelDesc(i, &desc)))
        return;
      lvl = i;
      if (desc.Width <= 128 && desc.Height <= 128)
        break;
    }
    if (desc.Width < 2 || desc.Height < 2 || desc.Width > 2048 || desc.Height > 2048)
      return;
    D3DFORMAT fmt = desc.Format;
    bool dxt1 = fmt == D3DFMT_DXT1, dxt35 = fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT5;
    bool okFmt = dxt1 || dxt35 || fmt == D3DFMT_A8R8G8B8 || fmt == D3DFMT_X8R8G8B8 ||
                 fmt == D3DFMT_R8G8B8 || fmt == D3DFMT_R5G6B5 || fmt == D3DFMT_A1R5G5B5 ||
                 fmt == D3DFMT_X1R5G5B5 || fmt == D3DFMT_A4R4G4B4;
    if (!okFmt)
      return;
    D3DLOCKED_RECT lr{};
    if (FAILED(tex->LockRect(lvl, &lr, nullptr, D3DLOCK_READONLY)) || !lr.pBits)
      return;
    const int W = int(desc.Width), H = int(desc.Height);
    std::vector<float> lum(size_t(W) * size_t(H), .5f);
    const uint8_t *bits = (const uint8_t *)lr.pBits;
    if (dxt1 || dxt35) {
      int bw = (W + 3) / 4, bh = (H + 3) / 4;
      int bstride = dxt1 ? 8 : 16;
      int coff = dxt1 ? 0 : 8;
      for (int by = 0; by < bh; by++) {
        const uint8_t *brow = bits + size_t(by) * size_t(lr.Pitch);
        for (int bx = 0; bx < bw; bx++) {
          const uint8_t *blk = brow + size_t(bx) * size_t(bstride) + coff;
          uint16_t c0 = uint16_t(blk[0] | (blk[1] << 8));
          uint16_t c1 = uint16_t(blk[2] | (blk[3] << 8));
          uint32_t idx = uint32_t(blk[4]) | (uint32_t(blk[5]) << 8) |
                         (uint32_t(blk[6]) << 16) | (uint32_t(blk[7]) << 24);
          float l0 = rgb565Lum(c0), l1 = rgb565Lum(c1);
          float pal[4];
          pal[0] = l0;
          pal[1] = l1;
          if (c0 > c1 || dxt35) {
            pal[2] = (2.f * l0 + l1) * (1.f / 3.f);
            pal[3] = (l0 + 2.f * l1) * (1.f / 3.f);
          } else {
            pal[2] = .5f * (l0 + l1);
            pal[3] = .5f * (l0 + l1);
          }
          for (int py = 0; py < 4; py++) {
            int y = by * 4 + py;
            if (y >= H)
              break;
            for (int px = 0; px < 4; px++) {
              int x = bx * 4 + px;
              if (x < W)
                lum[size_t(y) * size_t(W) + size_t(x)] = pal[(idx >> ((py * 4 + px) * 2)) & 3];
            }
          }
        }
      }
    } else {
      for (int y = 0; y < H; y++) {
        const uint8_t *row = bits + size_t(y) * size_t(lr.Pitch);
        for (int x = 0; x < W; x++) {
          float r = .5f, g = .5f, b = .5f;
          if (fmt == D3DFMT_A8R8G8B8 || fmt == D3DFMT_X8R8G8B8) {
            b = float(row[x * 4 + 0]) * (1.f / 255.f);
            g = float(row[x * 4 + 1]) * (1.f / 255.f);
            r = float(row[x * 4 + 2]) * (1.f / 255.f);
          } else if (fmt == D3DFMT_R8G8B8) {
            b = float(row[x * 3 + 0]) * (1.f / 255.f);
            g = float(row[x * 3 + 1]) * (1.f / 255.f);
            r = float(row[x * 3 + 2]) * (1.f / 255.f);
          } else if (fmt == D3DFMT_R5G6B5) {
            uint16_t c;
            memcpy(&c, row + x * 2, 2);
            lum[size_t(y) * size_t(W) + size_t(x)] = rgb565Lum(c);
            continue;
          } else if (fmt == D3DFMT_A1R5G5B5 || fmt == D3DFMT_X1R5G5B5) {
            uint16_t c;
            memcpy(&c, row + x * 2, 2);
            r = float((c >> 10) & 31) * (1.f / 31.f);
            g = float((c >> 5) & 31) * (1.f / 31.f);
            b = float(c & 31) * (1.f / 31.f);
          } else if (fmt == D3DFMT_A4R4G4B4) {
            uint16_t c;
            memcpy(&c, row + x * 2, 2);
            r = float((c >> 8) & 15) * (1.f / 15.f);
            g = float((c >> 4) & 15) * (1.f / 15.f);
            b = float(c & 15) * (1.f / 15.f);
          }
          lum[size_t(y) * size_t(W) + size_t(x)] = .299f * r + .587f * g + .114f * b;
        }
      }
    }
    tex->UnlockRect(lvl);
    // 3x3 wrap smooth vs 9-tap separable wrap box blur -> relative height [-1, 1].
    std::vector<float> smooth(size_t(W) * size_t(H)), tmp(size_t(W) * size_t(H)),
        mean(size_t(W) * size_t(H));
    auto wrap = [](int a, int n) {
      a %= n;
      return a < 0 ? a + n : a;
    };
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        float s = 0.f;
        for (int dy = -1; dy <= 1; dy++) {
          int yy = wrap(y + dy, H);
          for (int dx = -1; dx <= 1; dx++)
            s += lum[size_t(yy) * size_t(W) + size_t(wrap(x + dx, W))];
        }
        smooth[size_t(y) * size_t(W) + size_t(x)] = s * (1.f / 9.f);
      }
    for (int y = 0; y < H; y++) {
      const float *row = &lum[size_t(y) * size_t(W)];
      for (int x = 0; x < W; x++) {
        float s = 0.f;
        for (int k = -4; k <= 4; k++)
          s += row[wrap(x + k, W)];
        tmp[size_t(y) * size_t(W) + size_t(x)] = s * (1.f / 9.f);
      }
    }
    out.w = uint16_t(W);
    out.h = uint16_t(H);
    out.height.resize(size_t(W) * size_t(H));
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        float s = 0.f;
        for (int k = -4; k <= 4; k++)
          s += tmp[size_t(wrap(y + k, H)) * size_t(W) + size_t(x)];
        float m = s * (1.f / 9.f);
        size_t i = size_t(y) * size_t(W) + size_t(x);
        mean[i] = m;
        float rel = clampf((smooth[i] - m) / (m + .15f) * 2.2f, -1.f, 1.f);
        out.height[i] = int8_t(rel * 127.f);
      }
  }
  uint16_t textureId(engine::Material *m, SurfaceDb *db = nullptr) {
    void *t = engine::textureOf(m);
    auto it = textureIndex.find(t);
    uint16_t id;
    if (it != textureIndex.end()) {
      id = it->second;
    } else {
      TextureRef r;
      r.key = t;
      if (t && core::readable(t, 0x20))
        r.tex = unwrap(at<void *>(t, 8));
      id = uint16_t(textures.size());
      textures.push_back(r);
      textureIndex[t] = id;
    }
    if (db) {
      if (db->texReliefs.size() <= id)
        db->texReliefs.resize(size_t(id) + 1);
      if (db->texReliefs[id].height.empty() && textures[id].tex)
        extractTextureRelief(textures[id].tex, db->texReliefs[id]);
    }
    return id;
  }

  static uint64_t centroidKey(V3 a, V3 b, V3 c) {
    V3 s = a + b + c;
    auto q = [](float f) { return uint64_t(uint32_t(int(floorf(f * 32.f + .5f))) & 0x1fffff); };
    return q(s.x) << 42 | q(s.y) << 21 | q(s.z);
  }
  void readCollision() {
    using namespace engine;
    uint8_t *h = *(uint8_t **)kCollisionHeader;
    if (!core::readable(h, 164))
      return;
    struct Tri {
      uint32_t flags;
      const float *v[3];
      float plane[4];
    };
    uint32_t n = at<uint32_t>(h, 72);
    Tri *t = at<Tri *>(h, 76);
    if (n && n < 2000000 && core::readable(t, n * sizeof(Tri))) {
      triangleMat.reserve(n);
      for (uint32_t i = 0; i < n; i++) {
        if (t[i].flags & 0xa0)
          continue;
        V3 p[3];
        bool ok = true;
        for (int k = 0; k < 3 && ok; k++) {
          ok = readableCached(t[i].v[k]);
          if (ok)
            memcpy(&p[k], t[i].v[k], 12);
        }
        if (ok)
          triangleMat[centroidKey(p[0], p[1], p[2])] = substrateOfGameMaterial(t[i].flags >> 24);
      }
    }
    // Primitive shapes name the visual they stand for.
    static const struct { uint16_t count, table, size; } prims[] = {
        {88, 92, 32}, {80, 84, 192}, {112, 116, 32}, {104, 108, 160}, {96, 100, 32}, {128, 132, 544},
        {136, 140, 160}, {144, 148, 144}};
    for (auto &k : prims) {
      uint32_t c = at<uint32_t>(h, k.count);
      uint8_t *p = at<uint8_t *>(h, k.table);
      if (!c || c > 100000 || !core::readable(p, size_t(c) * k.size))
        continue;
      for (uint32_t i = 0; i < c; i++, p += k.size)
        frameMat[at<void *>(p, 4)] = substrateOfGameMaterial(at<uint32_t>(p, 0) >> 24);
    }
  }
  static bool readableCached(const void *p) {
    static uintptr_t page[1024];
    uintptr_t a = uintptr_t(p) >> 12, b = (uintptr_t(p) + 11) >> 12;
    if (page[a & 1023] == a && a == b)
      return true;
    if (!core::readable(p, 12))
      return false;
    if (a == b)
      page[a & 1023] = a;
    return true;
  }

  // Merged scenery keeps its vertices in world space and is drawn untransformed.
  static M4 drawMatrix(void *f) {
    if (!(at<uint32_t>(f, engine::fVisualFlags) & 0x40))
      return engine::worldMatrix(f);
    M4 m{};
    for (int i = 0; i < 4; i++)
      m.m[i][i] = 1;
    return m;
  }
  static bool worldBounds(void *f, float (&lo)[3], float (&hi)[3]) {
    const M4 m = engine::worldMatrix(f); // bounds stay local even for merged scenery
    const float *b = &at<float>(f, 0x1a0);
    for (int i = 0; i < 3; i++) {
      float l = m.m[3][i], h = l;
      for (int j = 0; j < 3; j++) {
        if (!(b[j] <= b[4 + j]) || !(b[j] > -1e5f) || !(b[4 + j] < 1e5f))
          return false;
        float a = b[j] * m.m[j][i], z = b[4 + j] * m.m[j][i];
        l += a < z ? a : z;
        h += a < z ? z : a;
      }
      lo[i] = l, hi[i] = h;
    }
    return true;
  }
  static M4 inverseOf(const M4 &a) {
    M4 r{};
    V3 x = rowOf(a, 0), y = rowOf(a, 1), z = rowOf(a, 2), t = rowOf(a, 3);
    float det = dot(x, cross(y, z)), k = fabsf(det) > 1e-12f ? 1 / det : 0;
    V3 c0 = cross(y, z) * k, c1 = cross(z, x) * k, c2 = cross(x, y) * k;
    float *m = r.m[0];
    m[0] = c0.x, m[1] = c1.x, m[2] = c2.x;
    m[4] = c0.y, m[5] = c1.y, m[6] = c2.y;
    m[8] = c0.z, m[9] = c1.z, m[10] = c2.z;
    m[12] = -dot(t, c0), m[13] = -dot(t, c1), m[14] = -dot(t, c2), m[15] = 1;
    return r;
  }

  void walk(void *f, int depth, bool dynamic) {
    using namespace engine;
    for (int guard = 0; f && guard < 100000 && depth < 40; f = at<void *>(f, fSibling), guard++) {
      if (!core::readable(f, 0x240))
        return;
      uint16_t kind = at<uint16_t>(f, fKind);
      if (kind == 10) // bones
        continue;
      bool dyn = dynamic || at<void *>(f, fUserData) != nullptr;
      if (void *a = kind == 9 ? actorOf(f) : nullptr)
        if (at<int>(a, aType) == kActorHuman)
          continue;
      if (kind == 1 && (at<uint32_t>(f, fFlags) & 1) && (dyn || shown(f)) &&
          at<uint16_t>(f, fVisualType) <= LIT_OBJECT)
        offer(f, dyn);
      if (void *c = at<void *>(f, fChild))
        walk(c, depth + 1, dyn);
    }
  }
  void offer(void *f, bool dyn) {
    using namespace engine;
    void *mesh = at<void *>(f, fMesh);
    if (!mesh || !core::readable(mesh, 0x4c) || at<uint32_t>(mesh, mLods) - 1 > 15)
      return;
    float lo[3], hi[3];
    if (!worldBounds(f, lo, hi))
      return;
    Visual v{f, lo[0], hi[0], lo[2], hi[2], 0, false};
    if (!strncmp(nameOf(f), "BORDER", 6)) // invisible fences of the playing field
      return;
    if (known.count(f))
      return;
    known[f] = true;
    if (dyn && moving.size() < 65000) {
      v.obj = uint16_t(moving.size());
      Moving m;
      m.frame = f, m.vtbl = at<void *>(f, 0), m.name = nameOf(f);
      m.last = worldMatrix(f);
      m.inverse = inverseOf(m.last);
      moving.push_back(m);
    }
    visuals.push_back(v);
  }
  std::unordered_map<void *, bool> known;

  void list(double now) {
    void *sc = engine::scene();
    if (!sc)
      return;
    if (triangleMat.empty() && frameMat.empty())
      readCollision();
    for (size_t k : {size_t(0x1f8), size_t(0x200)}) {
      void *r = at<void *>(sc, k);
      if (r && core::readable(r, 0x240))
        if (void *c = at<void *>(r, engine::fChild))
          walk(c, 0, false);
    }
    listed = now;
    core::log("[scene] %u visuals, %u collision triangles, %u shapes", unsigned(visuals.size()),
              unsigned(triangleMat.size()), unsigned(frameMat.size()));
  }

  void import(Sim &sim, int rx, int rz) {
    float x0 = float(rx) * Sim::REGION - .3f, z0 = float(rz) * Sim::REGION - .3f,
          x1 = x0 + Sim::REGION + .6f, z1 = z0 + Sim::REGION + .6f;
    for (Visual &v : visuals) {
      if (v.done || v.x1 < x0 || v.x0 > x1 || v.z1 < z0 || v.z0 > z1)
        continue;
      v.done = true;
      importVisual(sim, v);
    }
    sim.regions[SurfaceDb::key(rx, rz)] = true;
  }

  static const uint8_t *lockVertices(void *vb, bool &locked) {
    locked = false;
    if (void *p = at<void *>(vb, 0))
      return (const uint8_t *)p;
    auto *d = at<engine::Buffer8 *>(vb, 0x18);
    BYTE *p = nullptr;
    if (d && SUCCEEDED(d->Lock(0, 0, &p, engine::kReadOnly)))
      locked = true;
    return p;
  }
  static void unlockVertices(void *vb, bool locked) {
    if (locked)
      at<engine::Buffer8 *>(vb, 0x18)->Unlock();
  }

  void importVisual(Sim &sim, const Visual &v) {
    using namespace engine;
    uint32_t before = imported;
    const char *why = readVisual(sim, v);
    if (verbose)
      core::log("  scenery %s: %u triangles %s", nameOf(v.frame), imported - before, why);
  }
  const char *readVisual(Sim &sim, const Visual &v) {
    using namespace engine;
    void *lod = at<void *>(at<void *>(v.frame, fMesh), mLod);
    if (!lod || !core::readable(lod, 0x60))
      return "no mesh";
    void *vb = at<void *>(lod, lVb);
    uint32_t nv = at<uint32_t>(lod, lVertices), ng = at<uint32_t>(lod, lGroups);
    if (!vb || !core::readable(vb, 0x1c) || !nv || nv > 65535 || !ng || ng > 512)
      return "odd mesh";
    uint32_t stride = at<uint32_t>(vb, 0x14);
    if (stride < 32 || stride > 64)
      return "stride";
    bool vl;
    const uint8_t *vp = lockVertices(vb, vl);
    if (!vp)
      return "lock";
    vp += size_t(at<uint32_t>(lod, lBase)) * stride;
    if (!core::readable(vp, size_t(nv) * stride)) {
      unlockVertices(vb, vl);
      return "unreadable";
    }
    const M4 m = drawMatrix(v.frame);
    std::vector<uint8_t> copy(vp, vp + size_t(nv) * stride);
    unlockVertices(vb, vl);
    uint8_t fallback = S_GENERIC;
    auto fm = frameMat.find(v.frame);
    if (fm != frameMat.end())
      fallback = fm->second;
    FaceGroup *g = at<FaceGroup *>(lod, lFirstGroup);
    for (uint32_t k = 0; g && k < ng && core::readable(g, sizeof *g); k++, g = g->next) {
      if (!g->triangles || g->triangles > 65535 || !g->indexBuffer || !g->material ||
          (g->material->flags & (kBlended | kAlphaTested)))
        continue;
      BYTE *ip = nullptr;
      auto *ib = (engine::Buffer8 *)g->indexBuffer;
      if (FAILED(ib->Lock(g->firstIndex * 2, g->triangles * 6, &ip, engine::kReadOnly)) || !ip)
        continue;
      std::vector<uint16_t> idx(g->triangles * 3);
      memcpy(idx.data(), ip, idx.size() * 2);
      ib->Unlock();
      uint16_t tex = textureId(g->material, &sim.world);
      uint8_t byName = substrateOfName(textureName(g->material->texture));
      for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        SurfTri t{};
        V3 vn{};
        bool ok = true;
        for (int j = 0; j < 3; j++) {
          uint32_t q = idx[i + size_t(j)];
          if (q >= nv) {
            ok = false;
            break;
          }
          const float *f = (const float *)&copy[q * stride];
          t.p[j] = xformPoint({f[0], f[1], f[2]}, m);
          vn += xformDir({f[3], f[4], f[5]}, m);
          t.uv[j][0] = f[6], t.uv[j][1] = f[7];
        }
        V3 c = cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
        if (!ok || len2(c) < 1e-12f || !finite3(t.p[0]) || !finite3(t.p[1]) || !finite3(t.p[2]))
          continue;
        t.n = unit(c);
        if (dot(t.n, vn) < 0)
          t.n = -t.n;
        t.tex = tex, t.obj = v.obj;
        auto it = triangleMat.find(centroidKey(t.p[0], t.p[1], t.p[2]));
        t.mat = it != triangleMat.end() ? it->second : fallback != S_GENERIC ? fallback : byName;
        sim.world.add(t);
        imported++;
      }
    }
    return "";
  }
  // Only a hint for scenery without a collision material.
  static uint8_t substrateOfName(const char *n) {
    auto has = [&](const char *w) {
      for (const char *p = n; *p; p++) {
        size_t i = 0;
        while (w[i] && p[i] && toupper(uint8_t(p[i])) == w[i])
          i++;
        if (!w[i])
          return true;
      }
      return false;
    };
    if (has("SNIH") || has("SNOW")) return S_SNOW;
    if (has("PISEK") || has("SAND")) return S_SAND;
    if (has("DREV") || has("WOOD") || has("PRKN")) return S_WOOD;
    if (has("PLECH") || has("METAL") || has("KOV")) return S_METAL;
    if (has("BETON")) return S_CONCRETE;
    if (has("SKLO") || has("GLASS")) return S_GLASS;
    if (has("TRAV") || has("GRASS")) return S_GRASS;
    if (has("KOBER")) return S_CARPET;
    return S_GENERIC;
  }

  // Current motion of a moving object relative to when it was read.
  bool motion(uint16_t obj, M4 &out) {
    if (!obj || obj >= moving.size())
      return true;
    Moving &m = moving[obj];
    if (m.lost)
      return false;
    if (!core::readable(m.frame, 0x240) || at<void *>(m.frame, 0) != m.vtbl ||
        m.name != engine::nameOf(m.frame)) {
      m.lost = true;
      return false;
    }
    if (!engine::shown(m.frame))
      return false;
    out = mul(m.inverse, engine::worldMatrix(m.frame));
    return true;
  }
};
