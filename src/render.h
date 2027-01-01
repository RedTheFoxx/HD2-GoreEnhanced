#pragma once
#include "sim.h"
#include <d3d9.h>

struct LightSet {
  float ambient[4] = {.3f, .3f, .3f, 0}, sky[4] = {.3f, .32f, .36f, 0};
  float pos[4][4] = {}, color[4][4] = {};
};
struct TextureRef {
  void *key = nullptr;             // engine texture object
  IDirect3DTexture9 *tex = nullptr; // null when it could not be resolved
};
struct BodyView { // what the renderer needs of one character this frame
  Body *body;
  const V3 *pos, *normal; // skinned, model space
  M4 world;
  LightSet light;
  const std::vector<uint16_t> *groupTex; // index in the texture table per face group
  float pull;
};

class Renderer {
public:
  float intensity = 1.f, gloss = 1.f;
  uint32_t drawnTiles = 0, uploads = 0;
  bool ready(IDirect3DDevice9 *d);
  void uploadTile(IDirect3DDevice9 *d, Tile &t);
  void uploadBody(IDirect3DDevice9 *d, Body &b);
  void releaseTile(Tile &t);
  void releaseBody(Body *b);
  void releaseAll();
  // tileLight(tile) and tileMatrix(tile, M4&) are supplied by the game side.
  void draw(IDirect3DDevice9 *d, const std::vector<Tile *> &tiles,
            const std::vector<BodyView> &bodies, const std::vector<Drop> &drops,
            const std::vector<Mist> &mists, const std::vector<TextureRef> &textures,
            const LightSet &dropLight, const LightSet &(*tileLight)(Tile &),
            bool (*tileMatrix)(Tile &, M4 &));

private:
  struct TileGpu {
    IDirect3DTexture9 *tex;
    IDirect3DVertexBuffer9 *vb;
    uint32_t verts;
  };
  struct BodyGpu {
    IDirect3DTexture9 *tex;
    IDirect3DVertexBuffer9 *vb;
    IDirect3DIndexBuffer9 *ib;
    struct Range {
      uint8_t group;
      uint32_t first, count;
    };
    std::vector<Range> ranges;
  };
  std::unordered_map<Body *, BodyGpu> bodyGpu;
  IDirect3DDevice9 *dev = nullptr;
  IDirect3DVertexShader9 *vsSurf = nullptr, *vsDrp = nullptr;
  IDirect3DPixelShader9 *psMul = nullptr, *psSpec = nullptr, *psDrp = nullptr, *psMst = nullptr;
  IDirect3DVertexDeclaration9 *declSurf = nullptr, *declDrop = nullptr;
  IDirect3DTexture9 *noise = nullptr;
  bool failed = false;
  struct DropVertex {
    V3 p;
    uint32_t color;
    float u, v, age;
    V3 side;
  };
  std::vector<DropVertex> dropVerts;
  std::vector<size_t> mistOrder;
  std::vector<int> next;                  // per drop, the following one in its jet
  std::unordered_map<uint32_t, int> heads; // per jet, the last drop seen
  void setLights(const LightSet &l);
  void drawMist(const std::vector<Mist> &mists, const LightSet &l, V3 eye);
  void drawDrops(const std::vector<Drop> &drops, const LightSet &l, V3 eye);
};
