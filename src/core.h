#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>
#include <string.h>

static_assert(sizeof(void *) == 4, "32-bit plugin");

namespace core {
void initPaths(HMODULE self);
void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const wchar_t *iniPath();
const wchar_t *directory(); // plugin folder with trailing backslash
bool sha256Matches(HMODULE module, const uint8_t (&expected)[32]);
int iniInt(const wchar_t *key, int def, int lo, int hi);

bool readable(const void *p, size_t n);

// Redirects a 5-byte `call rel32`. Whatever it currently targets (the game or
// another plugin) is returned so that hooks chain instead of fighting.
bool patchCall(uintptr_t site, void *replacement, uintptr_t *previous);
bool patchPointer(uintptr_t slot, void *replacement, uintptr_t *previous);
} // namespace core

template <class T> inline T &at(void *p, size_t off) {
  return *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off);
}
template <class T> inline const T &at(const void *p, size_t off) {
  return *reinterpret_cast<const T *>(static_cast<const uint8_t *>(p) + off);
}
