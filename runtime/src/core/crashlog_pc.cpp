// core/crashlog_pc.cpp: logs fatal exceptions to evr-runtime.log (PC). Written for EVR-Runtime.
//
// A vectored handler sees the exception before any frame handler, so it also sees first-chance faults the game
// recovers from; those are logged too, which is why the number of logged addresses is capped. The handler writes
// with its own CreateFile/WriteFile (no CRT, no runtime log lock: the fault may be inside the logger itself) and
// walks the faulting thread's stack with RtlLookupFunctionEntry / RtlVirtualUnwind from the exception context.
#include "evr/crashlog.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "evr/core.h"
#include "evr/frame.h"
#include "plugin_guard.h"

namespace evr {
namespace {

constexpr int kMaxReports = 6;    // distinct fault addresses logged per run
constexpr int kMaxFrames = 24;
std::atomic<int> g_reports{0};
std::uintptr_t g_seen[kMaxReports] = {};
char g_logPath[MAX_PATH] = {};

bool IsFatal(DWORD code) {
  switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case 0xC0000409:  // STATUS_STACK_BUFFER_OVERRUN (fast fail)
      return true;
    default:
      return false;
  }
}

/// "module+0xoffset" (or the raw address) into out.
void Where(std::uintptr_t addr, char* out, std::size_t n) {
  HMODULE m = nullptr;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCSTR>(addr), &m) &&
      m != nullptr) {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(m, path, MAX_PATH);
    const char* base = path;
    for (const char* c = path; *c; ++c)
      if (*c == 92 || *c == 47) base = c + 1;
    const std::uintptr_t off = addr - reinterpret_cast<std::uintptr_t>(m);
    // echovr.exe also as its static VA, which is what the handoff and the disassembly use.
    if (m == GetModuleHandleW(nullptr))
      std::snprintf(out, n, "%s+0x%llx (VA 0x%llx)", base, (unsigned long long)off,
                    (unsigned long long)(kImageBase + off));
    else
      std::snprintf(out, n, "%s+0x%llx", base, (unsigned long long)off);
  } else {
    std::snprintf(out, n, "0x%llx", (unsigned long long)addr);
  }
}

void Write(HANDLE f, const char* format, ...) {
  char line[1024];
  va_list args;
  va_start(args, format);
  int len = std::vsnprintf(line, sizeof(line) - 2, format, args);
  va_end(args);
  if (len < 0) return;
  if (len > static_cast<int>(sizeof(line)) - 3) len = static_cast<int>(sizeof(line)) - 3;
  line[len++] = '\r';
  line[len++] = '\n';
  DWORD wrote = 0;
  WriteFile(f, line, static_cast<DWORD>(len), &wrote, nullptr);
}

// Unwinds `c` frame by frame into the log.
void WriteStack(HANDLE f, const CONTEXT& c) {
  CONTEXT ctx = c;
  for (int i = 0; i < kMaxFrames && ctx.Rip != 0; ++i) {
    char frame[160];
    Where(ctx.Rip, frame, sizeof(frame));
    Write(f, "  #%02d %s", i, frame);
    DWORD64 imageBase = 0;
    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
    if (fn == nullptr) {  // leaf function: the return address is at [rsp]
      if (!IsReadable(reinterpret_cast<const void*>(ctx.Rsp), 8)) break;
      ctx.Rip = *reinterpret_cast<const DWORD64*>(ctx.Rsp);
      ctx.Rsp += 8;
      continue;
    }
    void* handlerData = nullptr;
    DWORD64 establisher = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &establisher, nullptr);
  }
}

std::atomic<DWORD> g_mainThread{0};  // the game's main thread (the frame callbacks run on it)

LONG CALLBACK OnException(EXCEPTION_POINTERS* info) {
  if (info == nullptr || info->ExceptionRecord == nullptr || info->ContextRecord == nullptr)
    return EXCEPTION_CONTINUE_SEARCH;
  const EXCEPTION_RECORD& r = *info->ExceptionRecord;
  if (!IsFatal(r.ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
  const auto at = reinterpret_cast<std::uintptr_t>(r.ExceptionAddress);
  const int slot = g_reports.load();
  if (slot >= kMaxReports) return EXCEPTION_CONTINUE_SEARCH;
  for (int i = 0; i < slot; ++i)
    if (g_seen[i] == at) return EXCEPTION_CONTINUE_SEARCH;
  const int mine = g_reports.fetch_add(1);
  if (mine >= kMaxReports) return EXCEPTION_CONTINUE_SEARCH;
  g_seen[mine] = at;
  FlushLog(500);  // what led up to it comes first, and is not lost if the game ends here

  HANDLE f = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return EXCEPTION_CONTINUE_SEARCH;
  SYSTEMTIME t;
  GetLocalTime(&t);
  char where[160];
  Where(at, where, sizeof(where));
  Write(f, "%02d:%02d:%02d.%03d E [EVR.CRASH] exception 0x%08lx at %s thread %lu", t.wHour, t.wMinute, t.wSecond,
        t.wMilliseconds, r.ExceptionCode, where, GetCurrentThreadId());
  if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
    const ULONG_PTR kind = r.ExceptionInformation[0];
    Write(f, "  %s of 0x%llx", kind == 0 ? "read" : kind == 1 ? "write" : kind == 8 ? "execute" : "access",
          (unsigned long long)r.ExceptionInformation[1]);
  }
  const CONTEXT& c = *info->ContextRecord;
  Write(f, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx", c.Rax, c.Rbx, c.Rcx, c.Rdx);
  Write(f, "  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx", c.Rsi, c.Rdi, c.Rbp, c.Rsp);
  Write(f, "  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx", c.R8, c.R9, c.R10, c.R11);
  Write(f, "  r12=%016llx r13=%016llx r14=%016llx r15=%016llx", c.R12, c.R13, c.R14, c.R15);

  WriteStack(f, c);
  // The game's deadlock watchdog (a thread of its own) writes to null on purpose when the main thread stopped
  // ("Deadlock detected!", 0x1401d38bd): its own stack says nothing. Where the main thread was stuck does.
  const auto exe = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
  const DWORD mainTid = g_mainThread.load();
  if (at == exe + 0x1d38bd && mainTid != 0 && mainTid != GetCurrentThreadId()) {
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, mainTid);
    if (th != nullptr) {
      if (SuspendThread(th) != static_cast<DWORD>(-1)) {
        CONTEXT m{};
        m.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(th, &m)) {
          Write(f, "  deadlock: the main thread (%lu) was here:", mainTid);
          WriteStack(f, m);
        }
        ResumeThread(th);
      }
      CloseHandle(th);
    }
  }
  CloseHandle(f);
  return EXCEPTION_CONTINUE_SEARCH;
}

// --- The plugin guard -------------------------------------------------------------------------------------------
// A crash that is really going to end the game reaches the unhandled-exception filter, after every frame handler of
// the game and of each plugin had its chance (EchoReplay, DiscTrajectory catch their own faults many times a second:
// those are not crashes and nobody is blamed for them). There the faulting address and the unwound stack are looked
// at. With a plugin on it (core/plugin_guard.h: from a "plugins" folder, also one another app injects from, or any DLL
// that hooked the game's code), the game is not let die: the stack is unwound to where the game (or
// the thread start) called into that plugin, and execution goes on there as if the plugin's function had returned 0.
// The plugin is switched off for the rest of the session: its hooks in the game's code are turned off, the function of
// it the game called returns at once from then on, and a crash in what is left of it is recovered the same way. The DLL
// itself stays in memory (its threads may still run in it). A notice lists it once Echo VR is closed. Nothing is changed on disk: the next start loads it as before.
// A crash with no plugin on the stack, or one whose stack can't be unwound to the game, still ends the game.
char g_exePath[MAX_PATH] = {}, g_gameDir[MAX_PATH] = {}, g_windowsDir[MAX_PATH] = {};  // lower case
char g_runtimePath[MAX_PATH] = {};
char g_sessionPath[MAX_PATH] = {};  // %TEMP%\evr-guard-<pid>.txt: the names the closing notice shows
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
thread_local bool t_inFilter = false;

constexpr int kMaxGuarded = 16;
constexpr int kMaxSwitchOffs = 32;  // crashes after which the rest of a plugin is still looked for
char g_guarded[kMaxGuarded][64] = {};
std::atomic<int> g_guardedCount{0};
std::atomic<int> g_recoveries{0};
std::atomic<bool> g_noticeDue{false};

bool IsGuarded(const char* name) {
  const int n = g_guardedCount.load();
  for (int i = 0; i < n && i < kMaxGuarded; ++i)
    if (lstrcmpiA(g_guarded[i], name) == 0) return true;
  return false;
}

bool ReadCode(std::uint64_t address, void* out, std::size_t n) {
  if (!IsReadable(reinterpret_cast<const void*>(address), n)) return false;
  std::memcpy(out, reinterpret_cast<const void*>(address), n);
  return true;
}

struct Span {
  std::uint64_t begin = 0, end = 0;
};

const IMAGE_NT_HEADERS64* Headers(HMODULE m) {
  const auto base = reinterpret_cast<std::uintptr_t>(m);
  return reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
}

Span SpanOf(HMODULE m) {
  const auto base = reinterpret_cast<std::uint64_t>(m);
  return {base, base + Headers(m)->OptionalHeader.SizeOfImage};
}

struct Hooks {
  int found = 0, off = 0;
  bool entry = false;  // one of them leads to the function asked about
};

/// The hooks of module `m` in the game's code, looked for at the start of each of its functions; with `off` they are
/// switched off where that is safe.
Hooks HooksOf(HMODULE m, std::uint64_t entry, bool off) {
  Hooks h;
  const HMODULE exe = GetModuleHandleW(nullptr);
  const auto base = reinterpret_cast<std::uint64_t>(exe);
  const Span span = SpanOf(m);
  const IMAGE_DATA_DIRECTORY& dir = Headers(exe)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  const auto* fn = reinterpret_cast<const RUNTIME_FUNCTION*>(base + dir.VirtualAddress);
  for (std::size_t i = 0; i < dir.Size / sizeof(*fn); ++i) {
    const std::uint64_t site = base + fn[i].BeginAddress;
    const auto* b = reinterpret_cast<const std::uint8_t*>(site);
    if (fn[i].BeginAddress == 0 || (b[0] != 0xE9 && b[0] != 0xEB && !(b[0] == 0xFF && b[1] == 0x25) && !(b[0] == 0x48 && b[1] == 0xB8)))
      continue;
    const plugin_guard::Lead lead = plugin_guard::LeadsInto(&ReadCode, site, span.begin, span.end);
    if (!lead.found) continue;
    ++h.found;
    h.entry = h.entry || lead.target == entry;
    const std::uint64_t on = off ? plugin_guard::MinHookWayOn(&ReadCode, lead.relay, span.begin, span.end) : 0;
    auto* to = reinterpret_cast<void*>(lead.relay + 6);
    DWORD was = 0;
    if (on == 0 || !VirtualProtect(to, 8, PAGE_EXECUTE_READWRITE, &was)) continue;
    InterlockedExchange64(static_cast<volatile LONG64*>(to), static_cast<LONG64>(on));
    VirtualProtect(to, 8, was, &was);
    ++h.off;
  }
  return h;
}

HMODULE ModuleAt(std::uintptr_t addr) {
  HMODULE m = nullptr;
  return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(addr), &m)
             ? m
             : nullptr;
}

/// The base name of the plugin holding addr, or false.
bool PluginAt(std::uintptr_t addr, char* name, std::size_t n) {
  const HMODULE m = ModuleAt(addr);
  char path[MAX_PATH] = {};
  if (m == nullptr || GetModuleFileNameA(m, path, MAX_PATH) == 0) return false;
  const char* base = path;
  for (const char* c = path; *c; ++c)
    if (*c == 92 || *c == 47) base = c + 1;
  std::snprintf(name, n, "%s", base);
  CharLowerA(path);
  const plugin_guard::Kind kind = plugin_guard::KindOf(path, g_exePath, g_gameDir, g_windowsDir);
  if (kind == plugin_guard::Kind::kForeign) return IsGuarded(name) || HooksOf(m, 0, false).found > 0;
  return kind == plugin_guard::Kind::kPlugin;
}

/// One frame up from ctx; false when it can't go on.
bool Unwind(CONTEXT* ctx) {
  DWORD64 imageBase = 0;
  PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx->Rip, &imageBase, nullptr);
  if (fn == nullptr) {  // leaf function: the return address is at [rsp]
    if (!IsReadable(reinterpret_cast<const void*>(ctx->Rsp), 8)) return false;
    ctx->Rip = *reinterpret_cast<const DWORD64*>(ctx->Rsp);
    ctx->Rsp += 8;
    return ctx->Rip != 0;
  }
  void* handlerData = nullptr;
  DWORD64 establisher = 0;
  RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx->Rip, fn, ctx, &handlerData, &establisher, nullptr);
  return ctx->Rip != 0;
}

/// Finds the first plugin frame from the fault up, then the first frame above it outside that plugin: that
/// frame's context (its caller, right after the call into the plugin returned) goes in out, and the address in the
/// plugin's outermost frame in last. False when there is no plugin on the stack or no way back out of it.
// The game's own code: echovr.exe or a module EVR-Runtime ships (plugins\versions\...).
bool GameCodeAt(std::uintptr_t addr) {
  HMODULE m = nullptr;
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCSTR>(addr), &m) || m == nullptr)
    return false;
  if (m == GetModuleHandleW(nullptr)) return true;
  char path[MAX_PATH] = {};
  if (GetModuleFileNameA(m, path, MAX_PATH) == 0) return false;
  CharLowerA(path);
  return std::strstr(path, "\\plugins\\versions\\") != nullptr;
}

// A plugin is to blame only when the crash is in its code: the fault, or the first frames up to the first one in the
// game, are the plugin's (a frame in no module -- a jump to garbage -- or in a system DLL the plugin called is passed
// over). A crash in the game's own code with a plugin further down the stack (a plugin's hook of level loading
// calling the game, which then crashed on bad level data) is the game's: cutting the plugin's call short there left
// a level half loaded and the game hung ("Deadlock detected!", 2026-12-21).
bool WayOut(const CONTEXT& fault, char* name, std::size_t n, CONTEXT* out, std::uint64_t* last) {
  CONTEXT ctx = fault;
  bool inside = false;
  char here[MAX_PATH] = {};
  for (int i = 0; i < 64 && ctx.Rip != 0; ++i) {
    const bool plugin = PluginAt(ctx.Rip, here, sizeof(here));
    if (!inside && !plugin && GameCodeAt(ctx.Rip)) return false;  // the game's own crash
    if (!inside && plugin) {
      inside = true;
      std::snprintf(name, n, "%s", here);
    } else if (inside && (!plugin || lstrcmpiA(here, name) != 0)) {
      *out = ctx;
      return true;
    }
    if (inside) *last = ctx.Rip;
    if (!Unwind(&ctx)) return false;
  }
  return false;
}

void LogLine(const char* format, const char* name, unsigned long code, unsigned long long at) {
  FlushLog(500);
  HANDLE l = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (l == INVALID_HANDLE_VALUE) return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  char line[600];
  std::snprintf(line, sizeof(line), format, name, code, at);
  Write(l, "%02d:%02d:%02d.%03d E [EVR.GUARD] %s", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
  CloseHandle(l);
}

/// The start of the function holding `address` (its unwind info may be split in chained parts), or 0.
std::uint64_t FunctionStart(std::uint64_t address) {
  DWORD64 base = 0;
  const RUNTIME_FUNCTION* fn = RtlLookupFunctionEntry(address, &base, nullptr);
  for (int i = 0; fn != nullptr && i < 32; ++i) {
    const auto* info = reinterpret_cast<const std::uint8_t*>(base + fn->UnwindData);
    if (((info[0] >> 3) & UNW_FLAG_CHAININFO) == 0) return base + fn->BeginAddress;
    fn = reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + 2 * ((info[2] + 1) & ~1));
  }
  return 0;
}

/// Switches a plugin off: its hooks in the game's code, and the function of it that the game called (`last` is in it,
/// `back` is where it returns to) when the game was handed its address: it returns 0 at once from now on.
void SwitchOff(const char* name, std::uint64_t last, std::uint64_t back) {
  const HMODULE m = ModuleAt(last);
  if (m == nullptr) return;
  const std::uint64_t entry = FunctionStart(last);
  const Hooks hooks = HooksOf(m, entry, true);
  const Span exe = SpanOf(GetModuleHandleW(nullptr)), span = SpanOf(m);
  bool skipped = false;
  if (entry != 0 && !hooks.entry && back >= exe.begin && back < exe.end &&
      !plugin_guard::CalledAHooked(&ReadCode, back, span.begin, span.end)) {
    constexpr std::uint8_t kReturnZero[] = {0x33, 0xC0, 0xC3};  // xor eax, eax; ret
    auto* at = reinterpret_cast<void*>(entry);
    DWORD was = 0;
    if (VirtualProtect(at, sizeof(kReturnZero), PAGE_EXECUTE_READWRITE, &was)) {
      std::memcpy(at, kReturnZero, sizeof(kReturnZero));
      VirtualProtect(at, sizeof(kReturnZero), was, &was);
      FlushInstructionCache(GetCurrentProcess(), at, sizeof(kReturnZero));
      skipped = true;
    }
  }
  char line[200];
  std::snprintf(line, sizeof(line), "%%s is switched off: %d of its %d hooks in the game are off, its callback is %s", hooks.off,
                hooks.found, skipped ? "skipped" : "left");
  LogLine(line, name, 0, 0);
}

/// The guard's answer to an exception that is going to end the game: with a plugin on the stack, the context is
/// moved to where the game called into the plugin (as if it returned 0) and true comes back; false otherwise.
bool Recover(EXCEPTION_POINTERS* info) {
  char name[MAX_PATH] = {};
  CONTEXT back;
  std::uint64_t last = 0;
  if (info == nullptr || info->ExceptionRecord == nullptr || info->ContextRecord == nullptr ||
      info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW ||
      (info->ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) ||
      !WayOut(*info->ContextRecord, name, sizeof(name), &back, &last) || g_recoveries.fetch_add(1) >= 100000)
    return false;
  const auto code = info->ExceptionRecord->ExceptionCode;
  const auto at = reinterpret_cast<unsigned long long>(info->ExceptionRecord->ExceptionAddress);
  if (!IsGuarded(name)) {
    const int slot = g_guardedCount.load();
    if (slot < kMaxGuarded) {
      std::snprintf(g_guarded[slot], sizeof(g_guarded[slot]), "%s", name);
      g_guardedCount.store(slot + 1);
    }
    HANDLE f = CreateFileA(g_sessionPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
      Write(f, "%s", name);
      CloseHandle(f);
    }
    g_noticeDue.store(true);
    LogLine("%s crashed the game (exception 0x%08lx at %llx): the game goes on without it this session", name, code, at);
    SwitchOff(name, last, back.Rip);
  } else if (g_recoveries.load() <= kMaxSwitchOffs) {
    SwitchOff(name, last, back.Rip);  // the game reached it another way: that one goes too
  }
  back.Rax = 0;  // what the plugin's function "returned"
  std::memset(&back.Xmm0, 0, sizeof(back.Xmm0));
  *info->ContextRecord = back;
  return true;
}

LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* info) {
  if (t_inFilter) return EXCEPTION_CONTINUE_SEARCH;  // another filter chained back to us
  t_inFilter = true;
  LONG r = EXCEPTION_CONTINUE_SEARCH;
  if (Recover(info)) r = EXCEPTION_CONTINUE_EXECUTION;
  else if (g_previousFilter != nullptr && g_previousFilter != &OnUnhandled) r = g_previousFilter(info);
  t_inFilter = false;
  return r;
}

// The game catches a crash itself before Windows' last-chance filter: its main loop's __except filter funclet
// (0x141678360) calls 0x1401cef00(text, text, EXCEPTION_POINTERS*), which writes RAD_CRASHDUMP and has the game
// end; its own top-level filter 0x1401cee70(EXCEPTION_POINTERS*) does the same. Seen 2026-12-21: the guard's
// last-chance filter ran 1.6 s after the dump, too late. So the guard answers inside both, first.
using MainFilterFn = LONG (*)(const char*, const char*, EXCEPTION_POINTERS*);
using TopFilterFn = LONG (*)(EXCEPTION_POINTERS*);
MainFilterFn g_mainFilter = nullptr;
TopFilterFn g_topFilter = nullptr;
constexpr std::uint64_t kMainFilterVA = 0x1401cef00, kTopFilterVA = 0x1401cee70;
constexpr std::uint8_t kMainFilterBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x60};
constexpr std::uint8_t kTopFilterBytes[] = {0x48, 0x83, 0xEC, 0x38, 0xBA, 0x01, 0x00, 0x00, 0x00, 0x33, 0xC0};

LONG GameMainFilter(const char* a, const char* b, EXCEPTION_POINTERS* info) {
  if (!t_inFilter) {
    t_inFilter = true;
    const bool back = Recover(info);
    t_inFilter = false;
    if (back) return EXCEPTION_CONTINUE_EXECUTION;
  }
  return g_mainFilter(a, b, info);
}

LONG GameTopFilter(EXCEPTION_POINTERS* info) {
  if (!t_inFilter) {
    t_inFilter = true;
    const bool back = Recover(info);
    t_inFilter = false;
    if (back) return EXCEPTION_CONTINUE_EXECUTION;
  }
  return g_topFilter(info);
}

/// Once a plugin was switched off: a small watcher (rundll32 on this DLL's EvrCrashNotice) waits for Echo VR to
/// close and then shows which plugins crashed. Started from a frame, never from inside the exception.
void StartNotice() {
  if (!g_noticeDue.exchange(false)) return;
  static bool started = false;
  if (started) return;
  started = true;
  char cmd[MAX_PATH * 2 + 64];
  std::snprintf(cmd, sizeof(cmd), "rundll32.exe \"%s\",EvrCrashNotice %lu", g_runtimePath, GetCurrentProcessId());
  STARTUPINFOA si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    Log(LogLevel::Warning, "[EVR.GUARD] couldn't start the closing notice (error %lu)", GetLastError());
  }
}

/// Keeps the guard first in line: the game and other plugins set their own filter after us (ours chains to theirs).
void KeepFilter() {
  if (g_mainThread.load() == 0) g_mainThread.store(GetCurrentThreadId());
  static ULONGLONG at = 0;
  const ULONGLONG now = GetTickCount64();
  if (g_noticeDue.load()) StartNotice();
  if (now - at < 2000) return;
  at = now;
  LPTOP_LEVEL_EXCEPTION_FILTER was = SetUnhandledExceptionFilter(&OnUnhandled);
  if (was != &OnUnhandled) {
    g_previousFilter = was;
    static int said = 0;
    if (said++ < 4) Log(LogLevel::Info, "[EVR.GUARD] crash guard first again (it chains to %p)", reinterpret_cast<void*>(was));
  }
}

}  // namespace

void InstallCrashLog() {
  std::snprintf(g_logPath, sizeof(g_logPath), "%s\\evr-runtime.log", PluginsDir().c_str());
  const bool ok = AddVectoredExceptionHandler(1, &OnException) != nullptr;
  Log(ok ? LogLevel::Info : LogLevel::Warning, "[EVR.CRASH] crash logger %s", ok ? "installed" : "not installed");
  GetModuleFileNameA(nullptr, g_exePath, MAX_PATH);
  CharLowerA(g_exePath);
  std::snprintf(g_gameDir, sizeof(g_gameDir), "%s", g_exePath);
  if (char* cut = std::strrchr(g_gameDir, 92)) cut[1] = 0;
  GetWindowsDirectoryA(g_windowsDir, MAX_PATH - 1);
  CharLowerA(g_windowsDir);
  std::strcat(g_windowsDir, "\\");
  HMODULE self = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&InstallCrashLog), &self);
  GetModuleFileNameA(self, g_runtimePath, MAX_PATH);
  char temp[MAX_PATH] = {};
  GetTempPathA(MAX_PATH, temp);
  std::snprintf(g_sessionPath, sizeof(g_sessionPath), "%sevr-guard-%lu.txt", temp, GetCurrentProcessId());
  g_previousFilter = SetUnhandledExceptionFilter(&OnUnhandled);
  OnFrame(&KeepFilter);
  const bool main = HookVA(kMainFilterVA, kMainFilterBytes, reinterpret_cast<void*>(&GameMainFilter),
                           reinterpret_cast<void**>(&g_mainFilter), "the game's crash filter (main loop)");
  const bool top = HookVA(kTopFilterVA, kTopFilterBytes, reinterpret_cast<void*>(&GameTopFilter),
                          reinterpret_cast<void**>(&g_topFilter), "the game's crash filter (top level)");
  if (!main || !top) Log(LogLevel::Warning, "[EVR.GUARD] a game crash filter isn't hooked: a plugin crash there may still end the game");
  Log(LogLevel::Info, "[EVR.GUARD] crash guard on: a plugin that crashes the game is switched off for the session, the game goes on");
}

}  // namespace evr

// rundll32 entry (started by the guard): waits for Echo VR (the pid on the command line) to close, then names the
// plugins that crashed in it (the guard wrote them to %TEMP%\\evr-guard-<pid>.txt).
extern "C" __declspec(dllexport) void CALLBACK EvrCrashNotice(HWND, HINSTANCE, LPSTR cmdLine, int) {
  const DWORD pid = static_cast<DWORD>(std::strtoul(cmdLine != nullptr ? cmdLine : "0", nullptr, 10));
  if (HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
    WaitForSingleObject(game, INFINITE);
    CloseHandle(game);
  }
  char temp[MAX_PATH] = {}, path[MAX_PATH] = {};
  GetTempPathA(MAX_PATH, temp);
  std::snprintf(path, sizeof(path), "%sevr-guard-%lu.txt", temp, static_cast<unsigned long>(pid));
  std::string names;
  if (FILE* f = std::fopen(path, "rb")) {
    char line[260];
    while (std::fgets(line, sizeof(line), f)) {
      std::string n(line);
      while (!n.empty() && (n.back() == '\r' || n.back() == '\n')) n.pop_back();
      if (!n.empty() && names.find(n) == std::string::npos) names += "\n    " + n;
    }
    std::fclose(f);
  }
  DeleteFileA(path);
  if (names.empty()) names = "\n    (see evr-runtime.log)";
  const std::string body = "These mods crashed Echo VR this session and were switched off so the game could keep going:" +
                           names + "\n\nThey load again the next time you start Echo VR.";
  MessageBoxA(nullptr, body.c_str(), "EVR-Runtime: mods switched off", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
}
