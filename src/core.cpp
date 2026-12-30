#include "core.h"
#include <stdarg.h>
#include <stdio.h>
#include <wincrypt.h>

namespace core {
static wchar_t gIni[MAX_PATH], gLog[MAX_PATH], gDir[MAX_PATH];

void initPaths(HMODULE self) {
  wchar_t f[MAX_PATH];
  DWORD n = GetModuleFileNameW(self, f, MAX_PATH);
  if (!n || n >= MAX_PATH - 4)
    return;
  wchar_t *dot = wcsrchr(f, L'.'), *slash = wcsrchr(f, L'\\');
  if (!dot || !slash || dot < slash)
    return;
  *dot = 0;
  wcscpy(gIni, f);
  wcscat(gIni, L".ini");
  wcscpy(gLog, f);
  wcscat(gLog, L".log");
  slash[1] = 0;
  wcscpy(gDir, f);
  HANDLE h = CreateFileW(gLog, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (h != INVALID_HANDLE_VALUE)
    CloseHandle(h);
}
const wchar_t *iniPath() { return gIni; }
const wchar_t *directory() { return gDir; }

void log(const char *fmt, ...) {
  char s[1024];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(s, sizeof s - 2, fmt, ap);
  va_end(ap);
  if (n < 0)
    return;
  if (n > int(sizeof s) - 3)
    n = sizeof s - 3;
  s[n++] = '\r';
  s[n++] = '\n';
  HANDLE h = CreateFileW(gLog, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return;
  DWORD w;
  WriteFile(h, s, n, &w, nullptr);
  CloseHandle(h);
}

int iniInt(const wchar_t *key, int def, int lo, int hi) {
  int v = int(GetPrivateProfileIntW(L"Gore", key, def, gIni));
  return v < lo ? lo : v > hi ? hi : v;
}

bool sha256Matches(HMODULE module, const uint8_t (&expected)[32]) {
  wchar_t file[MAX_PATH];
  DWORD len = GetModuleFileNameW(module, file, MAX_PATH);
  if (!len || len >= MAX_PATH)
    return false;
  HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE)
    return false;
  HCRYPTPROV prov = 0;
  HCRYPTHASH hash = 0;
  BYTE buf[16384], sum[32];
  DWORD n = 0, size = sizeof sum;
  bool ok = CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
            CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash);
  while (ok) {
    ok = ReadFile(f, buf, sizeof buf, &n, nullptr) != 0;
    if (!ok || !n)
      break;
    ok = CryptHashData(hash, buf, n, 0) != 0;
  }
  ok = ok && CryptGetHashParam(hash, HP_HASHVAL, sum, &size, 0) && size == 32 &&
       !memcmp(sum, expected, 32);
  if (hash)
    CryptDestroyHash(hash);
  if (prov)
    CryptReleaseContext(prov, 0);
  CloseHandle(f);
  return ok;
}

// Buffers mapped by DXVK live outside Wine's VirtualQuery table, hence the
// IsBadReadPtr fallback.
bool readable(const void *p, size_t n) {
  if (uintptr_t(p) < 0x10000u || uintptr_t(p) + n < uintptr_t(p))
    return false;
  MEMORY_BASIC_INFORMATION m;
  if (VirtualQuery(p, &m, sizeof m) == sizeof m && m.State == MEM_COMMIT &&
      !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
      uintptr_t(p) + n <= uintptr_t(m.BaseAddress) + m.RegionSize)
    return true;
  return !IsBadReadPtr(p, n);
}

static bool writeCode(uintptr_t a, const void *src, size_t n) {
  DWORD old, tmp;
  if (!VirtualProtect((void *)a, n, PAGE_EXECUTE_READWRITE, &old))
    return false;
  memcpy((void *)a, src, n);
  VirtualProtect((void *)a, n, old, &tmp);
  FlushInstructionCache(GetCurrentProcess(), (void *)a, n);
  return true;
}
bool patchCall(uintptr_t site, void *replacement, uintptr_t *previous) {
  if (!readable((void *)site, 5) || *(uint8_t *)site != 0xe8)
    return false;
  *previous = site + 5 + *(int32_t *)(site + 1);
  int32_t rel = int32_t(uintptr_t(replacement) - site - 5);
  return writeCode(site + 1, &rel, 4);
}
bool patchPointer(uintptr_t slot, void *replacement, uintptr_t *previous) {
  if (!readable((void *)slot, 4))
    return false;
  *previous = *(uintptr_t *)slot;
  return writeCode(slot, &replacement, 4);
}
} // namespace core
