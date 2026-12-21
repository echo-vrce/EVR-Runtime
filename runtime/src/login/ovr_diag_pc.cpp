// PC backend for login/ovr_diag.h. Observe-only; see that header.
#include "login/ovr_diag.h"

#include <cstdint>
#include <cstring>

#include <windows.h>

#include "evr/core.h"
#include "evr/seh.h"

namespace evr_ovrdiag {
namespace {

// echovr.exe CNSProvider::LoadByName(slot, name, cfg, out) at VA 0x140606690.
using LoadByNameFn = std::uint64_t (*)(void* slot, const char* name, void* cfg, void* out);
constexpr std::uint64_t kLoadByNameVA = 0x140606690;
constexpr std::uint8_t kLoadByNamePrologue[16] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C,
                                                  0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x41};

// pnsovr.dll RadPlugin exports (RVA) and their 16-byte prologues.
constexpr std::uint32_t kSetAllocatorRva = 0xaf6b0;
constexpr std::uint8_t kSetAllocatorPro[16] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x37, 0x98, 0xFE,
                                               0xFF, 0x33, 0xC0, 0x48, 0x83, 0xC4, 0x28, 0xC3};
constexpr std::uint32_t kInitRva = 0xaf680;
constexpr std::uint8_t kInitPro[16] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x97, 0x07, 0x00,
                                       0x00, 0x33, 0xC0, 0x48, 0x83, 0xC4, 0x28, 0xC3};
constexpr std::uint32_t kMainRva = 0x974b0;
constexpr std::uint8_t kMainPro[16] = {0x40, 0x55, 0x53, 0x56, 0x57, 0x48, 0x8D, 0xAC,
                                       0x24, 0x58, 0xFE, 0xFF, 0xFF, 0x48, 0x81, 0xEC};
constexpr std::uint32_t kInitGlobalsRva = 0x970b0;
constexpr std::uint8_t kInitGlobalsPro[16] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                                              0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57};

// pnsovr memory-context globals (RVA): the explicit-TLS slot index, and the global memory context fallback.
constexpr std::uint32_t kTlsIndexRva = 0x34a578;
constexpr std::uint32_t kGlobalMemCtxRva = 0x346978;

using SetAllocatorFn = std::uint64_t (*)(void*);
using InitFn = std::uint64_t (*)(void*);
using MainFn = std::uint64_t (*)(void*);
using InitGlobalsFn = std::uint64_t (*)(void*, void*, void*);

LoadByNameFn g_loadByName = nullptr;
SetAllocatorFn g_setAllocator = nullptr;
InitFn g_init = nullptr;
MainFn g_main = nullptr;
InitGlobalsFn g_initGlobals = nullptr;
bool g_hooksTried = false;
bool g_standup = false;   // "ovr_standup": drive pnsovr's RadPlugin setup ourselves
bool g_setupDone = false; // drive the setup at most once
void* g_pnsovrCfg = nullptr;  // LoadByName's cfg arg for pnsovr; RadPluginMain's argument (engine passes it via rbp)

// echovr.exe global holding the net-service allocator the engine hands to RadPluginSetAllocator (VA 0x142098f38).
constexpr std::uint64_t kEngineAllocatorVA = 0x142098f38;

std::uint8_t* PnsovrBase() { return reinterpret_cast<std::uint8_t*>(GetModuleHandleW(L"pnsovr.dll")); }

std::uint32_t TlsIndex() {
  std::uint8_t* b = PnsovrBase();
  return b != nullptr ? *reinterpret_cast<std::uint32_t*>(b + kTlsIndexRva) : 0xFFFFFFFFu;
}
void* GlobalMemCtx() {
  std::uint8_t* b = PnsovrBase();
  return b != nullptr ? *reinterpret_cast<void**>(b + kGlobalMemCtxRva) : nullptr;
}

// Offset of a caught fault address within pnsovr.dll (0 when it is elsewhere), for logging.
unsigned long long PnsovrOffset(void* addr) {
  auto* b = PnsovrBase();
  if (b == nullptr || addr == nullptr) return 0;
  const auto a = reinterpret_cast<std::uintptr_t>(addr), base = reinterpret_cast<std::uintptr_t>(b);
  return a >= base ? static_cast<unsigned long long>(a - base) : 0;
}

std::uint64_t SetAllocatorHook(void* alloc) {
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] RadPluginSetAllocator thread=%lu alloc=%p", GetCurrentThreadId(), alloc);
  std::uint64_t r = 0;
  EVR_TRY { r = g_setAllocator(alloc); }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] RadPluginSetAllocator faulted 0x%lx", static_cast<unsigned long>(EVR_EXCEPTION_CODE()));
  }
  return r;
}

std::uint64_t InitHook(void* module) {
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] RadPluginInit thread=%lu module=%p (tlsIndex before=0x%x)",
           GetCurrentThreadId(), module, TlsIndex());
  std::uint64_t r = 0;
  EVR_TRY { r = g_init(module); }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] RadPluginInit faulted 0x%lx", static_cast<unsigned long>(EVR_EXCEPTION_CODE()));
  }
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] RadPluginInit returned %llu (tlsIndex after=0x%x, globalMemCtx=%p)",
           static_cast<unsigned long long>(r), TlsIndex(), GlobalMemCtx());
  return r;
}

std::uint64_t MainHook(void* env) {
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] RadPluginMain thread=%lu env=%p", GetCurrentThreadId(), env);
  std::uint64_t r = 0;
  EVR_TRY { r = g_main(env); }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    void* at = EVR_EXCEPTION_ADDR();
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] RadPluginMain faulted 0x%lx at %p (pnsovr+0x%llx)",
             static_cast<unsigned long>(EVR_EXCEPTION_CODE()), at, PnsovrOffset(at));
  }
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] RadPluginMain returned %llu", static_cast<unsigned long long>(r));
  return r;
}

// "ovr_standup": the engine never runs pnsovr's RadPlugin setup, so the memory context is never created. Drive the
// minimal setup ourselves: RadPluginSetAllocator(engine allocator) then RadPluginInit(provider). Both are pnsovr
// exports; each is called inside the fault guard and logged, so a wrong argument becomes a clear log line, not a
// crash. `provider` is InitGlobals' own first argument (the provider object the engine passes in).
void DriveSetup(void* provider) {
  if (g_setupDone) return;
  g_setupDone = true;
  HMODULE m = GetModuleHandleW(L"pnsovr.dll");
  if (m == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] standup: pnsovr not loaded");
    return;
  }
  auto setAlloc = reinterpret_cast<SetAllocatorFn>(GetProcAddress(m, "RadPluginSetAllocator"));
  auto init = reinterpret_cast<InitFn>(GetProcAddress(m, "RadPluginInit"));
  void* allocator = nullptr;
  if (void* p = evr::ResolveVA(kEngineAllocatorVA); p != nullptr && evr::IsReadable(p, sizeof(void*)))
    allocator = *reinterpret_cast<void**>(p);
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] standup: setAlloc=%p init=%p engineAllocator=%p provider=%p",
           reinterpret_cast<void*>(setAlloc), reinterpret_cast<void*>(init), allocator, provider);
  if (setAlloc != nullptr && allocator != nullptr) {
    EVR_TRY {
      setAlloc(allocator);
      evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] standup: RadPluginSetAllocator ok");
    }
    EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
      evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] standup: RadPluginSetAllocator faulted 0x%lx",
               static_cast<unsigned long>(EVR_EXCEPTION_CODE()));
    }
  }
  if (init != nullptr) {
    EVR_TRY {
      const std::uint64_t r = init(provider);
      evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] standup: RadPluginInit returned %llu (tlsIndex now=0x%x)",
               static_cast<unsigned long long>(r), TlsIndex());
    }
    EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
      evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] standup: RadPluginInit faulted 0x%lx",
               static_cast<unsigned long>(EVR_EXCEPTION_CODE()));
    }
  }
  // RadPluginMain: the engine calls this (after Init) with the provider cfg; it runs ovr_PlatformInitializeWindows,
  // the entitlement check, and ovr_User_GetLoggedInUser (the true OVR-ORG id). Without it the provider's login state
  // stays null and a later provider method faults (the 0x9b190 crash).
  auto main = reinterpret_cast<MainFn>(GetProcAddress(m, "RadPluginMain"));
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] standup: RadPluginMain=%p cfg=%p", reinterpret_cast<void*>(main),
           g_pnsovrCfg);
  if (main != nullptr) {
    EVR_TRY {
      const std::uint64_t r = main(g_pnsovrCfg);
      evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] standup: RadPluginMain returned %llu", static_cast<unsigned long long>(r));
    }
    EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
      void* at = EVR_EXCEPTION_ADDR();
      auto* base = PnsovrBase();
      const std::uintptr_t off = (base != nullptr && at != nullptr)
                                     ? reinterpret_cast<std::uintptr_t>(at) - reinterpret_cast<std::uintptr_t>(base)
                                     : 0;
      evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] standup: RadPluginMain faulted 0x%lx at %p (pnsovr+0x%llx)",
               static_cast<unsigned long>(EVR_EXCEPTION_CODE()), at, static_cast<unsigned long long>(off));
    }
  }
}

std::uint64_t InitGlobalsHook(void* a, void* b, void* c) {
  std::uint32_t idx = TlsIndex();
  void* perThread = (idx != 0xFFFFFFFFu) ? TlsGetValue(idx) : nullptr;
  void* global = GlobalMemCtx();
  evr::Log(evr::LogLevel::Info,
           "[EVR.OVRDIAG] InitGlobals thread=%lu tlsIndex=0x%x perThreadCtx=%p globalMemCtx=%p",
           GetCurrentThreadId(), idx, perThread, global);
  if (perThread == nullptr && g_standup) {
    DriveSetup(a);
    idx = TlsIndex();
    perThread = (idx != 0xFFFFFFFFu) ? TlsGetValue(idx) : nullptr;
    evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] after standup: tlsIndex=0x%x perThreadCtx=%p", idx, perThread);
  }
  if (perThread == nullptr) {
    // This is the known crash: InitGlobals does `mov rcx,[TlsGetValue(idx)]` with no null-check. Do not call it.
    evr::Log(evr::LogLevel::Warning,
             "[EVR.OVRDIAG] per-thread memory context is null; skipping InitGlobals to avoid the 0x97112 crash");
    return 0;
  }
  std::uint64_t r = 0;
  EVR_TRY { r = g_initGlobals(a, b, c); }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] InitGlobals faulted 0x%lx", static_cast<unsigned long>(EVR_EXCEPTION_CODE()));
  }
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] InitGlobals returned %llu", static_cast<unsigned long long>(r));
  return r;
}

template <std::size_t N>
void HookExport(std::uint8_t* base, std::uint32_t rva, const std::uint8_t (&pro)[N], void* detour, void** orig,
                const char* name) {
  std::uint8_t* t = base + rva;
  if (!evr::IsReadable(t, N) || !evr::CheckBytes(t, pro, N)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] %s prologue mismatch at +0x%x; not hooked", name, rva);
    return;
  }
  evr::Hook(t, detour, orig, name);
}

void InstallPnsovrHooks() {
  if (g_hooksTried) return;
  g_hooksTried = true;
  HMODULE m = LoadLibraryW(L"pnsovr.dll");
  if (m == nullptr) m = GetModuleHandleW(L"pnsovr.dll");
  if (m == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.OVRDIAG] pnsovr not loaded; nothing hooked");
    return;
  }
  auto base = reinterpret_cast<std::uint8_t*>(m);
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] pnsovr base=%p; installing RadPlugin instrumentation", base);
  HookExport(base, kSetAllocatorRva, kSetAllocatorPro, reinterpret_cast<void*>(&SetAllocatorHook),
             reinterpret_cast<void**>(&g_setAllocator), "RadPluginSetAllocator (diag)");
  HookExport(base, kInitRva, kInitPro, reinterpret_cast<void*>(&InitHook), reinterpret_cast<void**>(&g_init),
             "RadPluginInit (diag)");
  HookExport(base, kMainRva, kMainPro, reinterpret_cast<void*>(&MainHook), reinterpret_cast<void**>(&g_main),
             "RadPluginMain (diag)");
  HookExport(base, kInitGlobalsRva, kInitGlobalsPro, reinterpret_cast<void*>(&InitGlobalsHook),
             reinterpret_cast<void**>(&g_initGlobals), "InitGlobals (diag)");
}

std::uint64_t LoadByNameHook(void* slot, const char* name, void* cfg, void* out) {
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] LoadByName name=%s thread=%lu cfg=%p", name ? name : "(null)",
           GetCurrentThreadId(), cfg);
  if (name != nullptr && std::strcmp(name, "pnsovr") == 0) {
    g_pnsovrCfg = cfg;
    InstallPnsovrHooks();
  }
  return g_loadByName(slot, name, cfg, out);
}

}  // namespace

bool Install(bool standup) {
  g_standup = standup;
  evr::Log(evr::LogLevel::Info, "[EVR.OVRDIAG] enabled (%s)",
           standup ? "driving pnsovr RadPlugin setup" : "observe-only RadPlugin instrumentation");
  return evr::HookVA(kLoadByNameVA, kLoadByNamePrologue, reinterpret_cast<void*>(&LoadByNameHook),
                     reinterpret_cast<void**>(&g_loadByName), "CNSProvider::LoadByName (OVR diag)");
}

}  // namespace evr_ovrdiag
