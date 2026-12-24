// maps/lobby_ask_pc.cpp: see lobby_ask.h.
#include "maps/lobby_ask.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

#include "evr/core.h"
#include "maps/gpu_guard_rules.h"
#include "maps/lobby_ask_rules.h"

namespace evr_maps {
namespace {

constexpr DWORD kAnswerMs = 500;  // the whole wait
constexpr DWORD kResendMs = 80;

std::mutex g_mutex;
JoinTracker g_joins;
std::atomic<bool> g_sendsSeen{false};
std::atomic<int> g_report{-1};
std::atomic<bool> g_inLobby{false};  // the lobby is the last level to play in that was loaded

struct Reply {
  bool answered = false;
  std::uint8_t grant = 0;
  DWORD ms = 0;
};

// From a socket of our own, so the game's never has a packet it does not know. connect() keeps other senders out.
Reply Ask(std::uint32_t ip, std::uint16_t port) {
  Reply r;
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return r;
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = ip;
  to.sin_port = port;
  u_long nonBlocking = 1;
  if (connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0 && ioctlsocket(s, FIONBIO, &nonBlocking) == 0) {
    LARGE_INTEGER seed;
    QueryPerformanceCounter(&seed);
    const std::uint32_t token = static_cast<std::uint32_t>(seed.QuadPart) * 2654435761u ^ GetCurrentProcessId();
    const AskPacket ask = MakeAsk(token, kWantChristmas);
    const ULONGLONG start = GetTickCount64();
    ULONGLONG nextSend = start;
    for (ULONGLONG now = start; !r.answered && now - start < kAnswerMs; now = GetTickCount64()) {
      if (now >= nextSend) {
        send(s, reinterpret_cast<const char*>(ask.data()), static_cast<int>(ask.size()), 0);
        nextSend = now + kResendMs;
      }
      fd_set readable;
      FD_ZERO(&readable);
      FD_SET(s, &readable);
      timeval wait{0, 20 * 1000};
      if (select(0, &readable, nullptr, nullptr, &wait) <= 0) continue;
      char in[64];
      const int n = recv(s, in, sizeof in, 0);
      if (n <= 0) {  // "port unreachable": nobody there (yet)
        Sleep(5);
        continue;
      }
      if (const auto grant = ReadAnswer(in, static_cast<std::size_t>(n), token)) {
        r.answered = true;
        r.grant = *grant;
      }
    }
    r.ms = static_cast<DWORD>(GetTickCount64() - start);
  }
  closesocket(s);
  return r;
}

std::string GuardPath() { return evr::PluginsDir() + "\\echomaps\\gpu-guard.json"; }

std::string LobbyMapKeyNow() {
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if (!GetFileAttributesExA((evr::PluginsDir() + "\\echomaps\\maps\\mpl_lobby_b2.kfclvl").c_str(), GetFileExInfoStandard, &a))
    return {};
  return LobbyMapKey(static_cast<std::uint64_t>(a.nFileSizeHigh) << 32 | a.nFileSizeLow,
                     static_cast<std::uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime);
}

GpuGuard ReadGuard() {
  std::string text;
  if (FILE* f = std::fopen(GuardPath().c_str(), "rb")) {
    char buf[1024];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return ReadGpuGuard(text);
}

}  // namespace

void OnGpuLost(const char* reason) {
  const std::string key = LobbyMapKeyNow();
  const GpuGuard before = ReadGuard();
  const GpuGuard after = AfterDeviceLost(before, g_report == 1 && g_inLobby, key, reason ? reason : "");
  if (after.off_for == before.off_for) return;
  if (FILE* f = std::fopen(GuardPath().c_str(), "wb")) {
    const std::string text = WriteGpuGuard(after);
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    evr::Log(evr::LogLevel::Warning,
             "[EVR.MAPS] the GPU was lost in the Christmas lobby (%s): the stock lobby loads until a new Christmas map or "
             "runtime fix is installed (echomaps\\gpu-guard.json)", after.reason.c_str());
  }
}

void OnLoaderLine(const char* line) {
  if (g_inLobby && line != nullptr && LeavesLobby(line)) g_inLobby = false;
}

void GameSendsSeen() { g_sendsSeen = true; }

void OnGameSend(std::uint32_t ip, std::uint16_t port, const void* data, int size) {
  if (size <= 0 || IsServerPing(data, static_cast<std::size_t>(size))) return;
  const std::lock_guard hold(g_mutex);
  g_joins.OnSend(static_cast<std::uint64_t>(ip) << 16 | port, GetTickCount64());
}

bool AllowReplacement(std::uint64_t level) {
  if (IsLobbyWing(level)) return g_report == 1;
  if (level != kLobbyLevel) return true;
  g_report = -1;
  g_inLobby = true;
  if (const GpuGuard guard = ReadGuard(); ChristmasOff(guard, LobbyMapKeyNow())) {
    g_report = 0;
    evr::Log(evr::LogLevel::Info,
             "[EVR.MAPS] lobby: stock (the Christmas lobby lost this GPU last time: %s; it gets another go with a new "
             "map or runtime fix, or delete echomaps\\gpu-guard.json)", guard.reason.c_str());
    return false;
  }
  std::uint64_t server = 0;
  {
    const std::lock_guard hold(g_mutex);
    server = g_joins.Joining(GetTickCount64());
  }
  if (server == 0) {
    evr::Log(evr::LogLevel::Info, "[EVR.MAPS] lobby: stock (%s)",
             g_sendsSeen ? "no game server to ask" : "EchoCombat is off, so the server cannot be asked");
    return false;
  }
  const Reply r = Ask(static_cast<std::uint32_t>(server >> 16), static_cast<std::uint16_t>(server));
  const bool yes = r.answered && (r.grant & kWantChristmas) != 0;
  if (r.answered) g_report = yes ? 1 : 0;
  evr::Log(evr::LogLevel::Info, "[EVR.MAPS] lobby: %s (the server %s, %lu ms)", yes ? "Christmas" : "stock",
           yes ? "hosts it" : r.answered ? "said no" : "did not answer: it only has the stock one", r.ms);
  return yes;
}

int LobbyToReport() { return g_report; }

}  // namespace evr_maps
