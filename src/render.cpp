#include "render.h"
#include "core.h"
#include "shaders.inc"
#include <algorithm>

template <class T> static void drop(T *&p) {
  if (p)
    p->Release();
  p = nullptr;
}

// DXVK refuses shader model 3 on devices created through Direct3D 8, although
// the device behind it is complete. The refusal is one bit tested at the top of
// its shader creation routine: find that test, and lift the bit while our five
// shaders are created.
static uint8_t *shaderModelGate(IDirect3DDevice9 *d) {
  uint8_t *f = (*(uint8_t ***)d)[91]; // CreateVertexShader
  if (!core::readable(f, 0x200))
    return nullptr;
  for (int i = 0; i < 0x1f0; i++) {
    if (f[i] != 0xe8)
      continue;
    uint8_t *g = f + i + 5 + *(int32_t *)(f + i + 1);
    if (!core::readable(g, 0x180))
      continue;
    for (int k = 0; k < 0x140; k++) {
      uint32_t off = 0;
      if (g[k] == 0x0f && g[k + 1] == 0xb6 && (g[k + 2] & 0xc0) == 0x80 && (g[k + 2] & 7) != 4) {
        for (int j = k + 7; j < k + 40 && !off; j++) // movzx r, byte [device+off] ... and r, 2
          if (g[j] == 0x83 && (g[j + 1] & 0xf8) == 0xe0 && g[j + 2] == 2)
            memcpy(&off, g + k + 3, 4);
      } else if (g[k] == 0xf6 && (g[k + 1] & 0xf8) == 0x80 && (g[k + 1] & 7) != 4 && g[k + 6] == 2) {
        memcpy(&off, g + k + 2, 4); // test byte [device+off], 2
      }
      if (off > 0x1000 && off < 0x100000 && core::readable((uint8_t *)d + off, 1) &&
          (((uint8_t *)d)[off] & 2))
        return (uint8_t *)d + off;
    }
  }
  return nullptr;
}

bool Renderer::ready(IDirect3DDevice9 *d) {
  if (failed)
    return false;
  if (dev == d)
    return true;
  if (dev) // the game recreated its device: everything old is gone with it
    releaseAll();
  HRESULT h = S_OK;
  auto need = [&](HRESULT r, const char *what) {
    if (FAILED(r))
      core::log("[render] %s: %08lx", what, r);
    h |= r;
  };
  uint8_t *gate = nullptr;
  if (FAILED(d->CreateVertexShader(vsSurface, &vsSurf))) {
    gate = shaderModelGate(d);
    if (gate)
      *gate &= uint8_t(~2);
    need(d->CreateVertexShader(vsSurface, &vsSurf), "surface vertex shader");
  }
  need(d->CreateVertexShader(vsDrop, &vsDrp), "drop vertex shader");
  need(d->CreatePixelShader(psMultiply, &psMul), "blood shader");
  need(d->CreatePixelShader(psSpecular, &psSpec), "reflection shader");
  need(d->CreatePixelShader(psDrop, &psDrp), "drop shader");
  need(d->CreatePixelShader(psMist, &psMst), "mist shader");
  if (gate)
    *gate |= 2;
  static const D3DVERTEXELEMENT9 surf[] = {
      {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
      {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
      {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
      {0, 32, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 1},
      D3DDECL_END()};
  static const D3DVERTEXELEMENT9 drp[] = {
      {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
      {0, 12, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0},
      {0, 16, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_TEXCOORD, 0},
      {0, 28, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_TEXCOORD, 1},
      D3DDECL_END()};
  need(d->CreateVertexDeclaration(surf, &declSurf), "surface layout");
  need(d->CreateVertexDeclaration(drp, &declDrop), "drop layout");
  constexpr int N = 256;
  need(d->CreateTexture(N, N, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &noise,
                        nullptr), "noise texture");
  D3DLOCKED_RECT l;
  if (FAILED(h) || FAILED(noise->LockRect(0, &l, nullptr, 0))) {
    core::log("[render] shader or texture creation failed (%08lx)", h);
    failed = true;
    return false;
  }
  // Tileable fractal noise, one independent field per channel.
  for (int y = 0; y < N; y++)
    for (int x = 0; x < N; x++) {
      uint32_t c = 0;
      for (int k = 0; k < 4; k++) {
        float v = 0, w = .5f;
        for (int f = 8; f <= 128; f *= 2, w *= .5f) {
          float fx = float(x) * float(f) / N, fy = float(y) * float(f) / N;
          int ix = int(fx), iy = int(fy);
          float ax = fx - float(ix), ay = fy - float(iy);
          ax = ax * ax * (3 - 2 * ax), ay = ay * ay * (3 - 2 * ay);
          auto n = [&](int a, int b) { return valueNoise(a % f, b % f, uint32_t(k * 977 + f)); };
          v += w * lerpf(lerpf(n(ix, iy), n(ix + 1, iy), ax),
                         lerpf(n(ix, iy + 1), n(ix + 1, iy + 1), ax), ay);
        }
        c |= uint32_t(clampf((v / .96875f - .5f) * 1.5f + .5f, 0, 1) * 255.f) << (k * 8);
      }
      ((uint32_t *)((uint8_t *)l.pBits + y * l.Pitch))[x] = c;
    }
  noise->UnlockRect(0);
  noise->GenerateMipSubLevels();
  dev = d;
  return true;
}

void Renderer::releaseTile(Tile &t) {
  auto *g = static_cast<TileGpu *>(t.gpu);
  if (!g)
    return;
  drop(g->tex);
  drop(g->vb);
  delete g;
  t.gpu = nullptr;
}
void Renderer::releaseBody(Body *b) {
  auto it = bodyGpu.find(b);
  if (it == bodyGpu.end())
    return;
  drop(it->second.tex);
  drop(it->second.vb);
  drop(it->second.ib);
  bodyGpu.erase(it);
}
void Renderer::releaseAll() {
  while (!bodyGpu.empty())
    releaseBody(bodyGpu.begin()->first);
  drop(vsSurf), drop(vsDrp), drop(psMul), drop(psSpec), drop(psDrp), drop(psMst);
  drop(declSurf), drop(declDrop), drop(noise);
  dev = nullptr;
}

void Renderer::uploadTile(IDirect3DDevice9 *d, Tile &t) {
  auto *g = static_cast<TileGpu *>(t.gpu);
  if (!g) {
    g = new TileGpu{};
    t.gpu = g;
    if (FAILED(d->CreateTexture(TT, TT, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                &g->tex, nullptr)))
      g->tex = nullptr;
  }
  if (t.geometryDirty) {
    drop(g->vb);
    g->verts = uint32_t(t.verts.size());
    void *p;
    UINT bytes = UINT(t.verts.size() * sizeof(TileVertex));
    if (bytes && SUCCEEDED(d->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED,
                                                 &g->vb, nullptr)) &&
        SUCCEEDED(g->vb->Lock(0, 0, &p, 0))) {
      memcpy(p, t.verts.data(), bytes);
      g->vb->Unlock();
    }
    t.geometryDirty = false;
    t.verts.clear();
    t.verts.shrink_to_fit();
  }
  D3DLOCKED_RECT l;
  if (!g->tex || FAILED(g->tex->LockRect(0, &l, nullptr, 0)))
    return;
  struct Px {
    float r, g, b, a;
  };
  constexpr int BUF = TT + 2;
  static Px srcBuf[BUF * BUF], tmpBuf[BUF * BUF];
  auto sampleCell = [&](int u, int v) -> Px {
    const Tile *q = &t;
    int uu = u, vv = v;
    if (unsigned(uu) >= unsigned(TN) || unsigned(vv) >= unsigned(TN)) {
      if (uu < 0 && q->nb[0]) q = q->nb[0], uu += TN;
      else if (uu >= TN && q->nb[1]) q = q->nb[1], uu -= TN;
      if (vv < 0 && q->nb[2]) q = q->nb[2], vv += TN;
      else if (vv >= TN && q->nb[3]) q = q->nb[3], vv -= TN;
      if (unsigned(uu) >= unsigned(TN) || unsigned(vv) >= unsigned(TN)) {
        q = &t;
        uu = u;
        vv = v;
        if (vv < 0 && q->nb[2]) q = q->nb[2], vv += TN;
        else if (vv >= TN && q->nb[3]) q = q->nb[3], vv -= TN;
        if (uu < 0 && q->nb[0]) q = q->nb[0], uu += TN;
        else if (uu >= TN && q->nb[1]) q = q->nb[1], uu -= TN;
      }
      uu = uu < 0 ? 0 : uu >= TN ? TN - 1 : uu;
      vv = vv < 0 ? 0 : vv >= TN ? TN - 1 : vv;
    }
    int i = Tile::at(uu, vv);
    float r = sqrtf(fmaxf(q->h[i], 0.f) * .25f);
    float g = sqrtf(fmaxf(q->s[i], 0.f) * .2f);
    if (r > 1.f) r = 1.f;
    if (g > 1.f) g = 1.f;
    float b = float(q->age[i]) * (1.f / 255.f);
    float a = (q->mat[i] < S_COUNT && substrate(q->mat[i]).wick > .3f) ? 1.f : 0.f;
    return {r, g, b, a};
  };
  for (int y = 0; y < BUF; y++)
    for (int x = 0; x < BUF; x++)
      srcBuf[y * BUF + x] = sampleCell(x - 1 - TG, y - 1 - TG);
  // Separable 3-tap isotropic Gaussian [0.22, 0.56, 0.22] smooths grid contours cleanly.
  auto blend3 = [](const Px &p0, const Px &p1, const Px &p2) -> Px {
    float r = p0.r * .22f + p1.r * .56f + p2.r * .22f;
    float g = p0.g * .22f + p1.g * .56f + p2.g * .22f;
    float w0 = .22f * (p0.r + p0.g + 1e-4f), w1 = .56f * (p1.r + p1.g + 1e-4f),
          w2 = .22f * (p2.r + p2.g + 1e-4f);
    float invW = 1.f / (w0 + w1 + w2);
    float b = (p0.b * w0 + p1.b * w1 + p2.b * w2) * invW;
    float a = (p0.a * w0 + p1.a * w1 + p2.a * w2) * invW;
    return {r, g, b, a};
  };
  for (int y = 0; y < BUF; y++) {
    int row = y * BUF;
    tmpBuf[row] = srcBuf[row];
    for (int x = 1; x < BUF - 1; x++)
      tmpBuf[row + x] = blend3(srcBuf[row + x - 1], srcBuf[row + x], srcBuf[row + x + 1]);
    tmpBuf[row + BUF - 1] = srcBuf[row + BUF - 1];
  }
  for (int y = 0; y < TT; y++) {
    uint32_t *row = (uint32_t *)((uint8_t *)l.pBits + y * l.Pitch);
    int sy = y + 1;
    for (int x = 0; x < TT; x++) {
      int sx = x + 1;
      Px p = blend3(tmpBuf[(sy - 1) * BUF + sx], tmpBuf[sy * BUF + sx], tmpBuf[(sy + 1) * BUF + sx]);
      uint32_t r8 = uint32_t(clampf(p.r, 0.f, 1.f) * 255.f + .5f);
      uint32_t g8 = uint32_t(clampf(p.g, 0.f, 1.f) * 255.f + .5f);
      uint32_t b8 = uint32_t(clampf(p.b, 0.f, 1.f) * 255.f + .5f);
      uint32_t a8 = uint32_t(clampf(p.a, 0.f, 1.f) * 255.f + .5f);
      row[x] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
    }
  }
  g->tex->UnlockRect(0);
  g->tex->GenerateMipSubLevels();
  t.dirty = false;
  uploads++;
}

void Renderer::uploadBody(IDirect3DDevice9 *d, Body &b) {
  BodyGpu &g = bodyGpu[&b];
  const Atlas &a = *b.atlas;
  if (!g.tex) {
    d->CreateTexture(Atlas::SIZE, Atlas::SIZE, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8,
                     D3DPOOL_MANAGED, &g.tex, nullptr);
    d->CreateVertexBuffer(UINT(a.verts.size() * sizeof(TileVertex)), D3DUSAGE_WRITEONLY, 0,
                          D3DPOOL_MANAGED, &g.vb, nullptr);
    d->CreateIndexBuffer(UINT(a.index.size() * 2), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                         D3DPOOL_MANAGED, &g.ib, nullptr);
    void *p;
    if (!g.tex || !g.vb || !g.ib || FAILED(g.ib->Lock(0, 0, &p, 0)))
      return;
    memcpy(p, a.index.data(), a.index.size() * 2);
    g.ib->Unlock();
    for (uint32_t t = 0; t < a.triGroup.size(); t++) {
      uint8_t k = a.triGroup[t];
      if (a.groupMat[k] == 255)
        continue;
      if (g.ranges.empty() || g.ranges.back().group != k ||
          g.ranges.back().first + g.ranges.back().count != t * 3)
        g.ranges.push_back({k, t * 3, 0});
      g.ranges.back().count += 3;
    }
  }
  D3DLOCKED_RECT l;
  if (!g.tex || FAILED(g.tex->LockRect(0, &l, nullptr, 0)))
    return;
  for (int y = 0; y < Atlas::SIZE; y++)
    memcpy((uint8_t *)l.pBits + y * l.Pitch, &b.px[size_t(y) * Atlas::SIZE], Atlas::SIZE * 4);
  g.tex->UnlockRect(0);
  g.tex->GenerateMipSubLevels();
  uploads++;
}

void Renderer::setLights(const LightSet &l) {
  dev->SetPixelShaderConstantF(3, l.ambient, 1);
  dev->SetPixelShaderConstantF(4, l.sky, 1);
  dev->SetPixelShaderConstantF(5, l.pos[0], 4);
  dev->SetPixelShaderConstantF(9, l.color[0], 4);
}

void Renderer::draw(IDirect3DDevice9 *d, const std::vector<Tile *> &tiles,
                    const std::vector<BodyView> &bodies, const std::vector<Drop> &drops,
                    const std::vector<Mist> &mists, const std::vector<TextureRef> &textures,
                    const LightSet &dropLight, const LightSet &(*tileLight)(Tile &),
                    bool (*tileMatrix)(Tile &, M4 &)) {
  if (!ready(d))
    return;
  M4 view, proj;
  if (FAILED(d->GetTransform(D3DTS_VIEW, (D3DMATRIX *)&view)) ||
      FAILED(d->GetTransform(D3DTS_PROJECTION, (D3DMATRIX *)&proj)))
    return;
  IDirect3DStateBlock9 *saved = nullptr;
  if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved)
    return;
  auto columns = [](const M4 &m, float (&o)[4][4]) {
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
        o[i][j] = m.m[j][i];
  };
  M4 vp = mul(view, proj);
  float vpT[4][4], objT[4][4];
  columns(vp, vpT);
  V3 eye{};
  for (int i = 0; i < 3; i++)
    (&eye.x)[i] = -(view.m[3][0] * view.m[i][0] + view.m[3][1] * view.m[i][1] +
                    view.m[3][2] * view.m[i][2]);
  DWORD fogOn = 0, table = 0, vertexMode = 0, start = 0, end = 0, density = 0;
  d->GetRenderState(D3DRS_FOGENABLE, &fogOn);
  d->GetRenderState(D3DRS_FOGTABLEMODE, &table);
  d->GetRenderState(D3DRS_FOGVERTEXMODE, &vertexMode);
  d->GetRenderState(D3DRS_FOGSTART, &start);
  d->GetRenderState(D3DRS_FOGEND, &end);
  d->GetRenderState(D3DRS_FOGDENSITY, &density);
  DWORD mode = !fogOn ? 0 : table ? table : vertexMode;
  auto f = [](DWORD v) { float x; memcpy(&x, &v, 4); return x; };
  float fog[4] = {mode == D3DFOG_LINEAR ? 1.f : mode == D3DFOG_EXP ? 2.f : mode == D3DFOG_EXP2 ? 3.f : 0.f,
                  f(density), 1.f / fmaxf(f(end) - f(start), .001f), f(end)};

  d->SetVertexShader(vsSurf);
  d->SetVertexDeclaration(declSurf);
  d->SetVertexShaderConstantF(0, vpT[0], 4);
  d->SetVertexShaderConstantF(5, fog, 1);
  float eyeC[4] = {eye.x, eye.y, eye.z, .0022f};
  d->SetPixelShaderConstantF(0, eyeC, 1);
  static const DWORD states[][2] = {
      {D3DRS_ZENABLE, TRUE}, {D3DRS_ZFUNC, D3DCMP_LESSEQUAL}, {D3DRS_ZWRITEENABLE, FALSE},
      {D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_BLENDOP, D3DBLENDOP_ADD},
      {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
      {D3DRS_COLORWRITEENABLE, 7}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_FILLMODE, D3DFILL_SOLID},
      {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_DEPTHBIAS, 0},
      {D3DRS_SLOPESCALEDEPTHBIAS, 0}, {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_LIGHTING, FALSE}};
  for (auto &s : states)
    d->SetRenderState(D3DRENDERSTATETYPE(s[0]), s[1]);
  for (DWORD s = 0; s < 3; s++) {
    DWORD a = s ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP;
    d->SetSamplerState(s, D3DSAMP_ADDRESSU, a);
    d->SetSamplerState(s, D3DSAMP_ADDRESSV, a);
    d->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
    d->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(s, D3DSAMP_MAXANISOTROPY, 8);
    d->SetSamplerState(s, D3DSAMP_MIPMAPLODBIAS, 0);
    d->SetSamplerState(s, D3DSAMP_MAXMIPLEVEL, 0);
    d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, 0);
  }
  d->SetTexture(2, noise);

  auto pass = [&](bool spec) {
    d->SetPixelShader(spec ? psSpec : psMul);
    d->SetRenderState(D3DRS_SRCBLEND, spec ? D3DBLEND_ONE : D3DBLEND_DESTCOLOR);
    d->SetRenderState(D3DRS_DESTBLEND, spec ? D3DBLEND_ONE : D3DBLEND_SRCCOLOR);
  };
  auto base = [&](uint16_t tex) {
    IDirect3DTexture9 *t = tex < textures.size() ? textures[tex].tex : nullptr;
    float albedo[4] = {.22f, .20f, .17f, t ? 1.f : 0.f};
    d->SetTexture(1, t);
    d->SetPixelShaderConstantF(2, albedo, 1);
  };
  M4 id{};
  for (int i = 0; i < 4; i++)
    id.m[i][i] = 1;
  drawnTiles = 0;
  for (int spec = 0; spec < 2; spec++) {
    pass(spec);
    float tex[4] = {float(TT), 1.f / TT, TC, 3.1f}, pm[4] = {intensity, gloss, 0, 0};
    float vsEye[4] = {eye.x, eye.y, eye.z, .0022f};
    d->SetVertexShaderConstantF(4, vsEye, 1);
    d->SetPixelShaderConstantF(1, tex, 1);
    d->SetPixelShaderConstantF(13, pm, 1);
    for (auto &t : tiles) {
      auto *g = static_cast<TileGpu *>(t->gpu);
      if (!t->used || !g || !g->vb || !g->tex)
        continue;
      M4 m = id;
      if (!tileMatrix(*t, m))
        continue;
      V3 c = xformPoint(t->center, m);
      V3 dist = c - eye;
      float cw = c.x * vp.m[0][3] + c.y * vp.m[1][3] + c.z * vp.m[2][3] + vp.m[3][3];
      if (cw < -.6f || len2(dist) > 120.f * 120.f || (spec && (t->settled || len2(dist) > 45.f * 45.f)))
        continue;
      columns(m, objT);
      d->SetVertexShaderConstantF(8, objT[0], 4);
      d->SetTexture(0, g->tex);
      d->SetStreamSource(0, g->vb, 0, sizeof(TileVertex));
      if (spec)
        setLights(tileLight(*t));
      for (auto &b : t->batches) {
        base(b.tex);
        d->DrawPrimitive(D3DPT_TRIANGLELIST, b.first, b.count / 3);
      }
      drawnTiles++;
    }
    for (const BodyView &v : bodies) {
      auto it = bodyGpu.find(v.body);
      if (it == bodyGpu.end() || !it->second.vb || !it->second.tex || v.body->stained.empty())
        continue;
      BodyGpu &g = it->second;
      const Atlas &a = *v.body->atlas;
      if (!spec) {
        TileVertex *p;
        if (FAILED(g.vb->Lock(0, 0, (void **)&p, 0)))
          continue;
        for (size_t i = 0; i < a.verts.size(); i++) {
          const Atlas::Vertex &q = a.verts[i];
          p[i] = {v.pos[q.src], v.normal[q.src], q.u, q.v, q.bu, q.bv};
        }
        g.vb->Unlock();
      }
      float btex[4] = {float(Atlas::SIZE), 1.f / Atlas::SIZE, a.cell, 14.f},
            bpm[4] = {intensity, gloss, 1, 0}, bEye[4] = {eye.x, eye.y, eye.z, v.pull};
      d->SetVertexShaderConstantF(4, bEye, 1);
      d->SetPixelShaderConstantF(1, btex, 1);
      d->SetPixelShaderConstantF(13, bpm, 1);
      columns(v.world, objT);
      d->SetVertexShaderConstantF(8, objT[0], 4);
      d->SetTexture(0, g.tex);
      d->SetStreamSource(0, g.vb, 0, sizeof(TileVertex));
      d->SetIndices(g.ib);
      if (spec)
        setLights(v.light);
      for (auto &r : g.ranges) {
        base(r.group < v.groupTex->size() ? (*v.groupTex)[r.group] : uint16_t(0xffff));
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, UINT(a.verts.size()), r.first, r.count / 3);
      }
    }
  }
  if (!mists.empty())
    drawMist(mists, dropLight, eye);
  if (!drops.empty())
    drawDrops(drops, dropLight, eye);
  saved->Apply();
  saved->Release();
}

void Renderer::drawMist(const std::vector<Mist> &mists, const LightSet &l, V3 eye) {
  mistOrder.resize(mists.size());
  for (size_t i = 0; i < mists.size(); i++)
    mistOrder[i] = i;
  std::sort(mistOrder.begin(), mistOrder.end(), [&](size_t a, size_t b) {
    return len2(mists[a].p - eye) > len2(mists[b].p - eye);
  });
  dropVerts.clear();
  auto c8 = [](float v) { return uint32_t(clampf(v, 0, 1) * 255.f); };
  for (size_t idx : mistOrder) {
    const Mist &m = mists[idx];
    float t = clampf(m.age / fmaxf(m.life, 1e-4f), 0.f, 1.f);
    float rad = lerpf(m.r0, m.r1, 1.f - (1.f - t) * (1.f - t));
    float dist = len(m.p - eye);
    float nearFade = clampf((dist - .15f) / .30f, 0.f, 1.f);
    float env = clampf(t / .08f, 0.f, 1.f) * powf(1.f - t, 1.7f);
    float a = m.alpha * env * nearFade;
    if (a < .005f)
      continue;
    V3 light{l.ambient[0], l.ambient[1], l.ambient[2]};
    for (int k = 0; k < 4; k++) {
      V3 L{l.pos[k][0], l.pos[k][1], l.pos[k][2]};
      float att = 1;
      if (l.pos[k][3] > 0) {
        L = L - m.p;
        att = clampf(1 - len(L) * l.pos[k][3], 0, 1);
      }
      light += V3{l.color[k][0], l.color[k][1], l.color[k][2]} * (att * .65f);
    }
    uint32_t color = c8(a) << 24 | c8(light.x) << 16 | c8(light.y) << 8 | c8(light.z);
    V3 view = unit(m.p - eye, {0, 0, 1});
    V3 right = unit(cross(V3{0, 1, 0}, view), perpendicular(view));
    V3 up = cross(view, right);
    float cs = cosf(m.rot), sn = sinf(m.rot);
    V3 rx = (right * cs + up * sn) * rad, ry = (up * cs - right * sn) * rad;
    V3 side{m.seed, m.dark, 0.f};
    DropVertex v[4] = {{m.p - rx - ry, color, -1, -1, t, side},
                       {m.p + rx - ry, color, 1, -1, t, side},
                       {m.p - rx + ry, color, -1, 1, t, side},
                       {m.p + rx + ry, color, 1, 1, t, side}};
    for (int k : {0, 1, 2, 2, 1, 3})
      dropVerts.push_back(v[k]);
  }
  if (dropVerts.empty())
    return;
  dev->SetVertexShader(vsDrp);
  dev->SetPixelShader(psMst);
  dev->SetVertexDeclaration(declDrop);
  dev->SetTexture(2, noise);
  dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
  dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
  setLights(l);
  for (size_t i = 0; i < dropVerts.size(); i += 3 * 4096) {
    size_t n = dropVerts.size() - i;
    if (n > 3 * 4096)
      n = 3 * 4096;
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(n / 3), &dropVerts[i], sizeof(DropVertex));
  }
}

void Renderer::drawDrops(const std::vector<Drop> &drops, const LightSet &l, V3 eye) {
  dropVerts.clear();
  float r = l.ambient[0], g = l.ambient[1], b = l.ambient[2];
  auto quad = [&](V3 a, V3 c, float ra, float rc, float age) {
    V3 mid = (a + c) * .5f, axis = c - a, view = unit(mid - eye);
    V3 side = cross(axis, view);
    float sl = len(side);
    side = sl > 1e-7f ? side * (1 / sl) : perpendicular(view);
    V3 along = unit(axis, perpendicular(view));
    V3 light{r, g, b};
    for (int k = 0; k < 4; k++) {
      V3 L{l.pos[k][0], l.pos[k][1], l.pos[k][2]};
      float att = 1;
      if (l.pos[k][3] > 0) {
        L = L - mid;
        att = clampf(1 - len(L) * l.pos[k][3], 0, 1);
      }
      light += V3{l.color[k][0], l.color[k][1], l.color[k][2]} * (att * .55f);
    }
    auto c8 = [](float v) { return uint32_t(clampf(v, 0, 1) * 255.f); };
    // Below a pixel wide, fade instead of flickering.
    float px = len(mid - eye) * .00055f, fade = clampf(fminf(ra, rc) / px, .12f, 1.f);
    float wa = fmaxf(ra, px), wc = fmaxf(rc, px);
    uint32_t color = c8(fade) << 24 | c8(light.x) << 16 | c8(light.y) << 8 | c8(light.z);
    V3 p0 = a - along * wa, p1 = c + along * wc;
    DropVertex v[4] = {{p0 - side * wa, color, -1, -1, age, side},
                       {p0 + side * wa, color, 1, -1, age, side},
                       {p1 - side * wc, color, -1, 1, age, side},
                       {p1 + side * wc, color, 1, 1, age, side}};
    for (int k : {0, 1, 2, 2, 1, 3})
      dropVerts.push_back(v[k]);
  };
  // Drops of a jet are drawn joined to the one emitted just after them.
  next.assign(drops.size(), -1);
  heads.clear();
  for (size_t i = 0; i < drops.size(); i++) {
    if (!drops[i].strand)
      continue;
    auto h = heads.emplace(drops[i].strand, int(i));
    if (h.second)
      continue;
    if (drops[size_t(h.first->second)].seq + 1 == drops[i].seq)
      next[size_t(h.first->second)] = int(i);
    h.first->second = int(i);
  }
  auto stream = [&](size_t i) { // radius of the liquid drawn out to the next drop, 0 = broken
    if (next[i] < 0 || drops[i].time > .45f)
      return 0.f;
    const Drop &q = drops[i];
    V3 gap = drops[size_t(next[i])].p - q.p;
    float l = len(gap);
    if (l > .11f || fabsf(dot(gap, q.v)) < .85f * l * len(q.v))
      return 0.f;
    // Swells and necks grow along the stream until it beads up.
    float bead = 1 + (q.seq % 3 ? -.4f : .7f) * clampf(q.time * 2.4f, 0, 1);
    return fminf(1.5f * bead * sqrtf(q.d * q.d * q.d / (6.f * fmaxf(l, q.d * .5f))), q.d * .6f);
  };
  for (size_t i = 0; i < drops.size(); i++) {
    const Drop &q = drops[i];
    float rad = q.d * .5f, r0 = stream(i);
    if (r0 > 0) {
      float r1 = stream(size_t(next[i]));
      quad(q.p, drops[size_t(next[i])].p, r0, r1 > 0 ? r1 : r0, q.age);
    } else {
      quad(q.p - q.v * (1 / 190.f), q.p, rad * .85f, rad, q.age);
    }
  }
  dev->SetVertexShader(vsDrp);
  dev->SetPixelShader(psDrp);
  dev->SetVertexDeclaration(declDrop);
  dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
  dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
  setLights(l);
  for (size_t i = 0; i < dropVerts.size(); i += 3 * 4096) {
    size_t n = dropVerts.size() - i;
    if (n > 3 * 4096)
      n = 3 * 4096;
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, UINT(n / 3), &dropVerts[i], sizeof(DropVertex));
  }
}
