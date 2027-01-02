#include <windows.h>
#include <winhttp.h>

#include <MinHook.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include "../logs/log_trim.h"
#include "page_check.h"
#include "evr/core.h"
#include "evr/log_writer.h"

namespace evr {
namespace {

LogWriter g_logWriter;  // static, never freed: other threads log until the process is gone
char g_logPath[MAX_PATH] = {};

// Old days go at a run's first line, and what is too much whenever it is (logs/log_trim.h). A new file takes the old one's place, so
// a game that ends in the middle leaves one of the two.
void TrimLog(std::uint64_t size) {
  std::string kept;
  if (!evr_logs::Trimmed(g_logPath, size, &kept)) return;
  const std::string fresh = std::string(g_logPath) + ".new";
  HANDLE f = CreateFileA(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD wrote = 0;
  const bool ok = WriteFile(f, kept.data(), static_cast<DWORD>(kept.size()), &wrote, nullptr) && wrote == kept.size();
  CloseHandle(f);
  if (!ok || !MoveFileExA(fresh.c_str(), g_logPath, MOVEFILE_REPLACE_EXISTING)) DeleteFileA(fresh.c_str());  // somebody has it open
}

void WriteLog(const char* bytes, std::size_t size, void*) {
  static bool first = true;
  static ULONGLONG next = 0;  // after a try that did not work, not again at every line
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if ((first || GetTickCount64() >= next) && GetFileAttributesExA(g_logPath, GetFileExInfoStandard, &a)) {
    const std::uint64_t now = (std::uint64_t{a.nFileSizeHigh} << 32) | a.nFileSizeLow;
    if (first || now > evr_logs::kLogMost) {
      TrimLog(now);
      next = GetTickCount64() + 10000;
    }
  }
  first = false;
  // Opened anew for every batch: the player may delete or move the file while the game runs.
  HANDLE f = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD wrote = 0;
  WriteFile(f, bytes, static_cast<DWORD>(size), &wrote, nullptr);
  CloseHandle(f);
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// Hot paths check their pointers here: page by page (core/page_check.h), VirtualQuery only where that says no. Each
// thread keeps the ranges it found committed for one frame (16 ms); a check inside one of them needs no query. A cached
// answer is no staler than an uncached one already was by the time the caller read the memory.
struct RegionSeen {
  std::uintptr_t lo = 0, hi = 0;
  DWORD protect = 0;
  ULONGLONG at = 0;
};
constexpr int kRegionsKept = 8;
thread_local RegionSeen t_regions[kRegionsKept];
thread_local int t_regionNext = 0;

void Keep(std::uintptr_t lo, std::uintptr_t hi, DWORD protect, ULONGLONG now) {
  t_regions[t_regionNext] = {lo, hi, protect, now};
  t_regionNext = (t_regionNext + 1) % kRegionsKept;
}

// VirtualQuery calls on every thread, for the log's frame statistics (frame_pc.cpp).
std::atomic<unsigned> g_slowChecks{0};
std::atomic<std::uint64_t> g_slowTicks{0}, g_slowMost{0};

bool Query(std::uintptr_t p, MEMORY_BASIC_INFORMATION* mbi) {
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  const bool ok = VirtualQuery(reinterpret_cast<const void*>(p), mbi, sizeof(*mbi)) != 0;
  QueryPerformanceCounter(&b);
  const auto ticks = static_cast<std::uint64_t>(b.QuadPart - a.QuadPart);
  g_slowChecks.fetch_add(1, std::memory_order_relaxed);
  g_slowTicks.fetch_add(ticks, std::memory_order_relaxed);
  std::uint64_t most = g_slowMost.load(std::memory_order_relaxed);
  while (ticks > most && !g_slowMost.compare_exchange_weak(most, ticks, std::memory_order_relaxed)) {
  }
  return ok;
}

bool Region(const void* at, std::size_t length, DWORD wantMask) {
  if (at == nullptr) return false;
  auto p = reinterpret_cast<std::uintptr_t>(at);
  const std::uintptr_t end = p + length;
  if (end < p) return false;
  const ULONGLONG now = GetTickCount64();
  while (p < end) {
    bool known = false;
    for (RegionSeen& r : t_regions)
      if (r.hi != 0 && p >= r.lo && p < r.hi && now - r.at <= 16 && (r.protect & wantMask)) {
        p = r.hi;
        known = true;
        break;
      }
    if (known) continue;
#ifndef EVR_OLD_CHECKS
    DWORD protect = 0;
    if (const std::uintptr_t until = ResidentUntil(p, end, wantMask, &protect); until > p) {
      Keep(p & ~(kPage - 1), until, protect, now);
      p = until;
      continue;
    }
#endif
    MEMORY_BASIC_INFORMATION mbi{};
    if (!Query(p, &mbi)) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mbi.Protect & wantMask)) return false;
    const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    Keep(lo, lo + mbi.RegionSize, mbi.Protect, now);
    p = lo + mbi.RegionSize;
  }
  return true;
}

}  // namespace

void Log(LogLevel level, const char* format, ...) {
  char line[2048];
  va_list args;
  va_start(args, format);
  std::vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  SYSTEMTIME t;
  GetLocalTime(&t);
  const char* tag = level == LogLevel::Info ? "I" : level == LogLevel::Warning ? "W" : "E";
  char whole[sizeof(line) + 32];
  const int n = std::snprintf(whole, sizeof(whole), "%02d:%02d:%02d.%03d %s %s\r\n", t.wHour, t.wMinute, t.wSecond,
                              t.wMilliseconds, tag, line);
  if (n <= 0) return;
  static const bool threaded = [] {
    std::snprintf(g_logPath, sizeof(g_logPath), "%s\\evr-runtime.log", PluginsDir().c_str());
    return g_logWriter.Start(&WriteLog, nullptr);
  }();
  if (threaded) {
    g_logWriter.Push(whole, static_cast<std::size_t>(n));
  } else {
    WriteLog(whole, static_cast<std::size_t>(n), nullptr);
  }
}

void FlushLog(unsigned ms) { g_logWriter.Flush(ms); }
void FinishLog() { g_logWriter.Finish(); }

// Ends this run as the updater's relaunch does: a normal exit from here would run DLL detaches under the game's threads.
bool RestartGame() {
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    Log(LogLevel::Warning, "[EVR] restart: own path unknown");
    return false;
  }
  std::wstring dir(exe);
  dir.resize(dir.find_last_of(L"\\/"));
  std::wstring cmd = GetCommandLineW();
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    Log(LogLevel::Warning, "[EVR] restart: Echo not started (error %lu)", GetLastError());
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  FlushLog(2000);
  TerminateProcess(GetCurrentProcess(), 0);
  return true;
}

bool IsReadable(const void* at, std::size_t length) {
  return Region(at, length, PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

bool IsWritable(void* at, std::size_t length) {
  return Region(at, length, PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

SlowChecks TakeSlowChecks() {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const double ms = static_cast<double>(f.QuadPart) / 1000.0;
  return {g_slowChecks.exchange(0), static_cast<double>(g_slowTicks.exchange(0)) / ms, static_cast<double>(g_slowMost.exchange(0)) / ms};
}

std::uintptr_t GameBase() { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }

void* ResolveVA(std::uint64_t va) {
  const std::uintptr_t base = GameBase();
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (va < kImageBase || va - kImageBase >= nt->OptionalHeader.SizeOfImage) return nullptr;
  return reinterpret_cast<void*>(base + static_cast<std::uintptr_t>(va - kImageBase));
}

bool CheckBytes(const void* at, const std::uint8_t* bytes, std::size_t length) {
  return IsReadable(at, length) && std::memcmp(at, bytes, length) == 0;
}

namespace {
std::mutex g_slotsMutex;
std::map<void*, void**> g_slots;  // target -> its hook's `original`
}  // namespace

void** HookOriginalSlot(void* target) {
  std::lock_guard<std::mutex> lock(g_slotsMutex);
  auto it = g_slots.find(target);
  return it == g_slots.end() ? nullptr : it->second;
}

bool Hook(void* target, void* detour, void** original, const char* name) {
  static const MH_STATUS init = MH_Initialize();
  (void)init;
  MH_STATUS s = MH_CreateHook(target, detour, original);
  if (s == MH_OK) s = MH_EnableHook(target);
  if (s == MH_OK && original != nullptr) {
    std::lock_guard<std::mutex> lock(g_slotsMutex);
    g_slots[target] = original;
  }
  Log(s == MH_OK ? LogLevel::Info : LogLevel::Error, "[EVR.HOOK] %s %s (%s)", name, s == MH_OK ? "installed" : "FAILED",
      MH_StatusToString(s));
  return s == MH_OK;
}

HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload,
               std::size_t maxBytes) {
  HttpReply reply;
  const std::wstring wurl = Wide(url);
  URL_COMPONENTS uc{sizeof(uc)};
  wchar_t host[256]{}, path[2048]{};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 256;
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = 2048;
  wchar_t extra[2048]{};
  uc.lpszExtraInfo = extra;
  uc.dwExtraInfoLength = 2048;
  if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return reply;
  HINTERNET s = WinHttpOpen(L"evr-runtime", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
  if (!s) return reply;
  WinHttpSetTimeouts(s, 10000, 10000, 20000, 20000);
  HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
  const std::wstring target = std::wstring(path) + extra;
  HINTERNET r = c ? WinHttpOpenRequest(c, Wide(method).c_str(), target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                  : nullptr;
  if (r) {
    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!bearer.empty()) headers += L"Authorization: Bearer " + Wide(bearer) + L"\r\n";
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
    const bool sent = WinHttpSendRequest(r, headers.c_str(), static_cast<DWORD>(-1),
                                         payload.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(payload.data()),
                                         static_cast<DWORD>(payload.size()), static_cast<DWORD>(payload.size()), 0) &&
                      WinHttpReceiveResponse(r, nullptr);
    if (sent) {
      DWORD status = 0, len = sizeof(status);
      WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                          &len, WINHTTP_NO_HEADER_INDEX);
      reply.status = static_cast<long>(status);
      reply.ok = true;
      for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(r, &avail) || avail == 0) break;
        if (reply.body.size() + avail > maxBytes) {
          reply.ok = false;
          break;
        }
        const std::size_t at = reply.body.size();
        reply.body.resize(at + avail);
        DWORD got = 0;
        if (!WinHttpReadData(r, reply.body.data() + at, avail, &got)) {
          reply.ok = false;
          break;
        }
        reply.body.resize(at + got);
      }
    }
    WinHttpCloseHandle(r);
  }
  if (c) WinHttpCloseHandle(c);
  WinHttpCloseHandle(s);
  return reply;
}

std::string GameDir() {
  char p[MAX_PATH]{};
  GetModuleFileNameA(nullptr, p, MAX_PATH);
  std::string s(p);
  return s.substr(0, s.find_last_of("\\/"));
}
std::string PluginsDir() { return GameDir() + "\\plugins"; }
std::string CdnDir() { return GameDir() + "\\CDN"; }
std::string ContentDir() { return PluginsDir() + "\\content"; }

}  // namespace evr
