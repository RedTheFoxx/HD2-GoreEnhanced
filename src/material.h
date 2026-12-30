#pragma once
#include <stdint.h>

// How a surface reacts to blood. Thicknesses are millimetres of blood
// (1 mm = 1 L/m2), rates are per second.
struct Substrate {
  float capacity;  // most blood the surface can soak up
  float absorb;    // soaking speed, mm/s
  float wick;      // capillary spread through the material, cells^2/s
  float pinning;   // contact line strength: how thick a dry edge gets before moving
  float spread;    // stain diameter relative to a smooth hard surface
  float drying;    // relative drying speed
  uint8_t skin;    // living skin: beads and runs, barely soaks
  float comb;      // usual distance between two runs on a steep face, cm
  float stray;     // 0 = runs fall straight, 1 = the texture makes them wander
};

enum SubstrateId : uint8_t {
  S_GENERIC, S_METAL, S_GLASS, S_WOOD, S_SNOW, S_ICE, S_CARPET, S_STONE, S_SAND, S_SOIL,
  S_FOREST, S_ROAD, S_GRAVEL, S_GRASS, S_CONCRETE, S_PLASTER, S_CANVAS, S_WATER, S_TILES,
  S_PAPER, S_MUD, S_LEATHER, S_CLOTH, S_SKIN, S_RUBBER, S_COUNT
};

inline const Substrate &substrate(uint8_t id) {
  static const Substrate t[S_COUNT] = {
      /* generic  */ {.20f, .010f, 0.f, 1.0f, .95f, 1.f, 0, 1.90f, 0.45f},
      /* metal    */ {.015f, .020f, 0.f, .75f, 1.05f, 1.1f, 0, 2.50f, 0.12f},
      /* glass    */ {.010f, .020f, 0.f, .60f, 1.10f, 1.1f, 0, 2.80f, 0.15f},
      /* wood     */ {.35f, .012f, .05f, 1.1f, .95f, 1.f, 0, 1.50f, 0.08f},
      /* snow     */ {5.0f, .90f, .55f, 1.6f, .70f, .15f, 0, 1.40f, 1.00f},
      /* ice      */ {.05f, .010f, 0.f, .70f, 1.10f, .2f, 0, 2.60f, 0.20f},
      /* carpet   */ {2.2f, .35f, .90f, 1.6f, .75f, .7f, 0, 1.20f, 0.80f},
      /* stone    */ {.30f, .012f, .02f, 1.1f, .95f, 1.f, 0, 1.90f, 0.95f},
      /* sand     */ {3.5f, .55f, .25f, 1.7f, .70f, 1.4f, 0, 1.20f, 1.00f},
      /* soil     */ {2.4f, .12f, .15f, 1.5f, .80f, 1.f, 0, 1.30f, 1.00f},
      /* forest   */ {2.4f, .20f, .10f, 1.7f, .75f, .9f, 0, 1.30f, 1.00f},
      /* road     */ {.80f, .030f, .03f, 1.3f, .90f, 1.f, 0, 1.60f, 0.80f},
      /* gravel   */ {2.0f, .22f, .05f, 1.8f, .80f, 1.f, 0, 1.30f, 1.00f},
      /* grass    */ {1.6f, .10f, .05f, 1.7f, .75f, .9f, 0, 1.20f, 1.00f},
      /* concrete */ {.45f, .018f, .04f, 1.15f, .95f, 1.f, 0, 1.70f, 0.60f},
      /* plaster  */ {.50f, .022f, .06f, 1.1f, .95f, 1.f, 0, 1.90f, 0.40f},
      /* canvas   */ {.70f, .10f, .90f, 1.0f, .90f, 1.f, 0, 1.60f, 0.30f},
      /* water    */ {.60f, .60f, 6.0f, .1f, 1.60f, 0.f, 0, 2.00f, 0.00f},
      /* tiles    */ {.03f, .010f, 0.f, .70f, 1.05f, 1.f, 0, 2.50f, 0.12f},
      /* paper    */ {.40f, .12f, .70f, 1.0f, .90f, 1.2f, 0, 1.80f, 0.20f},
      /* mud      */ {1.5f, .060f, .10f, 1.3f, .90f, .5f, 0, 1.50f, 0.80f},
      /* leather  */ {.10f, .012f, .05f, .85f, 1.00f, 1.f, 0, 1.80f, 0.35f},
      /* cloth    */ {.80f, .45f, 1.1f, 1.2f, .85f, .8f, 0, 1.60f, 0.35f},
      /* skin     */ {.020f, .010f, 0.f, .70f, 1.00f, 1.f, 1, 2.00f, 0.30f},
      /* rubber   */ {.020f, .010f, 0.f, .80f, 1.00f, 1.f, 0, 2.20f, 0.20f},
  };
  return t[id < S_COUNT ? id : 0];
}

// Rows of the game's own material table (tables of 1.12, Czech names).
inline uint8_t substrateOfGameMaterial(unsigned m) {
  if (m >= 11 && m <= 20) return S_METAL;
  if (m >= 21 && m <= 30) return S_WOOD;
  if (m == 31 || m == 32 || m == 70 || m == 100) return S_WATER;
  if (m == 33 || m == 37) return S_ICE;
  if (m >= 34 && m <= 36) return S_SNOW;
  if (m == 38) return S_CARPET;
  if (m == 39 || m == 40) return S_STONE;
  if (m == 41 || m == 42 || m == 94) return S_SAND;
  if (m == 43 || m == 44 || m == 95) return S_SOIL;
  if (m == 45 || m == 67 || m == 87) return S_CANVAS;
  if (m == 46 || m == 47) return S_FOREST;
  if (m == 48) return S_ROAD;
  if (m == 49 || m == 97) return S_GRAVEL;
  if (m == 50 || m == 92 || m == 98 || m == 99) return S_GRASS;
  if (m == 51 || m == 52) return S_STONE;
  if (m >= 53 && m <= 55) return S_CONCRETE;
  if (m >= 56 && m <= 61) return S_PLASTER;
  if (m == 62 || m == 63) return S_GLASS;
  if (m == 64 || m == 65) return S_STONE;
  if (m == 74) return S_WOOD;
  if (m == 75 || m == 78 || m == 79 || m == 90) return S_METAL;
  if (m >= 80 && m <= 84) return S_TILES;
  if (m == 85 || m == 89) return S_PAPER;
  if (m == 86 || m == 93) return S_MUD;
  if (m == 88) return S_LEATHER;
  if (m == 91) return S_SNOW;
  if (m == 96) return S_WOOD;
  return S_GENERIC;
}
