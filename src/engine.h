#pragma once
#include "core.h"
#include "vec.h"

// Hidden & Dangerous 2: Sabre Squadron 1.12 (GOG). Every address below was
// established on HD2_SabreSquadron.exe 1eebde47... and LS3DF.dll 12c61eed...;
// the plugin refuses to start on anything else.
namespace engine {
constexpr uintptr_t kHumanDamageSlot = 0x8112b4;  // human vtable +0xD4 -> 0x5A1C90
constexpr uintptr_t kHumanDamage = 0x5a1c90;
constexpr uintptr_t kTickSite = 0x69b4ad;         // mission tick, ecx = dt in ms
constexpr uintptr_t kSession = 0x8ae8f4;          // -> session, +0x18 = scene
// Calls that draw the original blood: damage functions, bleeding timer, corpses
constexpr uintptr_t kNativeDrop[2] = {0x5a19e7, 0x5a223b};                              // ret 8
constexpr uintptr_t kNativeWound = 0x7b88d3; // paints a splat over the uniform texture, ret 0xc
constexpr uintptr_t kNativePuff[2] = {0x5a1b0b, 0x5a2394};                              // ret 0xc
constexpr uintptr_t kNativeBleed[2] = {0x5a05b4, 0x5a064b}; // a stain under the wounded every 1.5 to 2.5 s, ret 8
constexpr uintptr_t kNativePool[2] = {0x787688, 0x7876b6};  // the pool under the dead, ret 0xc
// Restoring a saved game: the game drops its own pools before reading the saved ones.
// A quick reload keeps scene and scenery, so nothing else tells it happened.
constexpr uintptr_t kRestoreSite = 0x78bc95;
// Restarting a mission keeps them too: the actor manager resets every actor in place.
constexpr uintptr_t kResetActorsSlot = 0x8100d4; // -> 0x4762F0, thiscall, ret 4
constexpr uintptr_t kResetActors = 0x4762f0;
constexpr uintptr_t kModeFlags = 0x982100;        // 7 = local single player
constexpr uintptr_t kLocalPlayerId = 0x982104;
constexpr uintptr_t kCollision = 0x8cb480;        // collision world object
constexpr uintptr_t kCollisionHeader = 0x8cb864;  // loaded tree.klz header

// LS3DF.dll, relative to its load address
constexpr uintptr_t kSkinSite = 0x53385;          // call to the CPU skinning loop
constexpr uintptr_t kSkinSlots[2] = {0x9c5f8 + 0xc8, 0x9c510 + 0xc8};
constexpr uintptr_t kQueueSlots[2] = {0x9c5f8 + 0x94, 0x9c510 + 0x94};
constexpr uintptr_t kDecalSites[2] = {0x601c3, 0x615c7}; // between opaque and alpha
constexpr uintptr_t kDevice = 0xd216c;            // IDirect3DDevice8*
constexpr uintptr_t kScene = 0xd1278;             // scene being rendered
constexpr uintptr_t kNested = 0xd1298;            // non-zero for mirrors and sky
constexpr uintptr_t kCamera = 0xd127c;

enum Visual : uint16_t { OBJECT, LIT_OBJECT, SINGLE_MESH, SINGLE_MORPH };

// I3D_frame
constexpr size_t fWorld = 0x40, fFlags = 0xe0, fUserData = 0xec, fKind = 0xf8, fVisualType = 0xfa,
                 fParent = 0x108, fChild = 0x10c, fSibling = 0x110, fName = 0xe8, fMesh = 0x1e0,
                 fVisualFlags = 0x1d0, fInstances = 0x224;
// Human actor
constexpr size_t aId = 0x10, aType = 0x18, aFrame = 0x20, aBody = 0xb0, aHealth = 0xec,
                 aSide = 0x19c;
constexpr size_t bController = 0x48; // offset inside aBody; 1 = player-controlled in SP
constexpr int kActorHuman = 3;

extern uint8_t *ls; // LS3DF.dll base

inline void *scene() {
  void *s = *(void **)kSession;
  return s ? at<void *>(s, 0x18) : nullptr;
}
inline void updateWorldMatrix(void *frame) {
  if (!(at<uint8_t>(frame, fFlags) & 0x20))
    ((void(__thiscall *)(void *))(ls + 0x1e390))(frame);
}
inline const M4 &worldMatrix(void *frame) {
  updateWorldMatrix(frame);
  return at<M4>(frame, fWorld);
}
// A frame is drawn only when its whole ancestry is switched on.
inline bool shown(void *frame) {
  for (int guard = 0; frame && guard < 40; guard++, frame = at<void *>(frame, fParent))
    if (!(at<uint32_t>(frame, fFlags) & 1))
      return false;
  return true;
}
inline const char *nameOf(void *frame) {
  const char *n = at<const char *>(frame, fName);
  return n ? n : "";
}
// vb: [0] locked pointer, +0x14 stride, +0x18 IDirect3DVertexBuffer8*
struct VbObject {
  void *locked;
  uint32_t flags, unk8, unkC, unk10, stride;
  void *buffer;
};
// The part shared by IDirect3DVertexBuffer8 and IDirect3DIndexBuffer8. d3d8.h
// cannot be included next to d3d9.h.
struct Buffer8 {
  virtual HRESULT __stdcall QueryInterface(const void *, void **) = 0;
  virtual ULONG __stdcall AddRef() = 0;
  virtual ULONG __stdcall Release() = 0;
  virtual HRESULT __stdcall GetDevice(void **) = 0;
  virtual HRESULT __stdcall SetPrivateData(const void *, const void *, DWORD, DWORD) = 0;
  virtual HRESULT __stdcall GetPrivateData(const void *, void *, DWORD *) = 0;
  virtual HRESULT __stdcall FreePrivateData(const void *) = 0;
  virtual DWORD __stdcall SetPriority(DWORD) = 0;
  virtual DWORD __stdcall GetPriority() = 0;
  virtual void __stdcall PreLoad() = 0;
  virtual int __stdcall GetType() = 0;
  virtual HRESULT __stdcall Lock(UINT offset, UINT size, BYTE **data, DWORD flags) = 0;
  virtual HRESULT __stdcall Unlock() = 0;
};
constexpr DWORD kReadOnly = 0x10;

struct Material {
  void *vtbl;
  uint32_t unk4, flags;
  void *texture; // name at +0x18, IDirect3DTexture8* at +8
};
struct FaceGroup {
  void *vtbl;
  Material *material;
  uint32_t triangles;
  FaceGroup *next;
  uint32_t unk10;
  void *indexBuffer; // IDirect3DIndexBuffer8*
  uint32_t firstIndex;
};
// Mesh LOD
constexpr size_t lVb = 0x34, lBase = 0x3c, lVertices = 0x54, lGroups = 0x58, lFirstGroup = 0x5c;
constexpr size_t mLods = 0x44, mLod = 0x48;
// Material flags
constexpr uint32_t kBlended = 0xc0000080u, kAlphaTested = 0x20000000u, kTextureOnDemand = 0x4000000u;
// Lights: array of frames, D3DLIGHT8 at +0x1f0, sectors at +0x120
constexpr uintptr_t kLights = 0xd13bc, kLightCount = 0xd13c4;
constexpr size_t gKind = 0x164, gSectors = 0x120, gSectorCount = 0x128, gLight = 0x1f0;
constexpr size_t fLightCount = 0x204, fLightIndex = 0x1f4;
constexpr size_t sAmbient = 0x19c, cSector = 0x3e4; // sector ambient, camera sector
constexpr uintptr_t kMaterials = 0x97b9b4;

inline void *actorOf(void *frame) {
  void *u = at<void *>(frame, fUserData);
  if (!u || !core::readable(u, 4))
    return nullptr;
  void *a = at<void *>(u, 0);
  return a && core::readable(a, 0x200) && at<void *>(a, aFrame) == frame ? a : nullptr;
}
inline bool isPlayer(void *actor) {
  if (!actor || !core::readable(actor, 0x200))
    return false;
  void *body = at<void *>(actor, aBody);
  if (!body || !core::readable(body, 0x50))
    return false;
  if ((*(uint32_t *)kModeFlags & 7) == 7)
    return at<int>(body, bController) == 1;
  return at<uint32_t>(actor, aId) == *(uint32_t *)kLocalPlayerId;
}
inline void *textureOf(Material *m) {
  if (!m)
    return nullptr;
  if (m->flags & kTextureOnDemand)
    ((void(__stdcall *)(void *))(*(void ***)m)[0x44 / 4])(m);
  return m->texture;
}
inline const char *textureName(void *tex) {
  const char *n = tex ? at<const char *>(tex, 0x18) : nullptr;
  return n && core::readable(n, 2) ? n : "";
}
} // namespace engine
