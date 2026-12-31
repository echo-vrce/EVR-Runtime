#include "core/script_library.h"

#include <atomic>
#include <cstring>

namespace evr {
namespace {

// The script libraries we patch, by name. GetModuleHandleA takes the loader lock, which the game's
// streaming threads hold for milliseconds at a time: called four times every frame it cost 4-5 ms a frame in the
// lobby (EVR.PERF, 2026-12-21). So each library is looked up once and then kept current by the loader's own
// load/unload notification; a frame reads an atomic.
struct UnicodeName {
  USHORT length, maximum;
  PWSTR buffer;
};
struct DllNote {
  ULONG flags;
  const UnicodeName* fullName;
  const UnicodeName* baseName;
  PVOID base;
  ULONG size;
};
constexpr std::size_t kMaxCached = 8;
const char* g_cachedName[kMaxCached] = {};
std::atomic<HMODULE> g_cachedBase[kMaxCached];
std::atomic<std::size_t> g_cachedCount{0};
std::atomic<bool> g_watchingLibs{false};

bool SameName(const UnicodeName& n, const char* name) {
  const std::size_t chars = n.length / sizeof(wchar_t);
  if (n.buffer == nullptr || std::strlen(name) != chars) return false;
  for (std::size_t i = 0; i < chars; ++i) {
    wchar_t c = n.buffer[i];
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    if (c != static_cast<wchar_t>(name[i])) return false;
  }
  return true;
}

void CALLBACK OnLibraryNote(ULONG reason, const DllNote* data, PVOID) {
  if ((reason != 1 && reason != 2) || data == nullptr || data->baseName == nullptr) return;
  const std::size_t count = g_cachedCount.load(std::memory_order_acquire);
  for (std::size_t i = 0; i < count; ++i)
    if (SameName(*data->baseName, g_cachedName[i]))
      g_cachedBase[i].store(reason == 1 ? static_cast<HMODULE>(data->base) : nullptr, std::memory_order_release);
}

void WatchLibraries() {
  using Callback = void(CALLBACK*)(ULONG, const DllNote*, PVOID);
  using Register = LONG(NTAPI*)(ULONG, Callback, PVOID, PVOID*);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  auto reg = ntdll ? reinterpret_cast<Register>(GetProcAddress(ntdll, "LdrRegisterDllNotification")) : nullptr;
  static PVOID cookie = nullptr;
  g_watchingLibs.store(reg != nullptr && reg(0, &OnLibraryNote, nullptr, &cookie) >= 0);
}

}  // namespace

HMODULE CachedLibrary(const char* name) {
  static const bool once = (WatchLibraries(), true);
  (void)once;
  if (!g_watchingLibs.load()) return GetModuleHandleA(name);
  const std::size_t count = g_cachedCount.load(std::memory_order_relaxed);
  for (std::size_t i = 0; i < count; ++i)
    if (g_cachedName[i] == name) return g_cachedBase[i].load(std::memory_order_acquire);
  if (count == kMaxCached) return GetModuleHandleA(name);
  // First use: the name goes in before the count, so the notification sees it; then the one lookup.
  g_cachedName[count] = name;
  g_cachedBase[count].store(nullptr);
  g_cachedCount.store(count + 1, std::memory_order_release);
  HMODULE now = GetModuleHandleA(name);
  if (now != nullptr) g_cachedBase[count].store(now, std::memory_order_release);
  return g_cachedBase[count].load(std::memory_order_acquire);
}

bool WriteCode(std::uint8_t* at, const std::uint8_t* bytes, std::size_t n) {
  DWORD old = 0;
  if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
  std::memcpy(at, bytes, n);
  VirtualProtect(at, n, old, &old);
  FlushInstructionCache(GetCurrentProcess(), at, n);
  return true;
}

}  // namespace evr
