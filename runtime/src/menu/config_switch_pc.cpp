// menu/config_switch_pc.cpp: CHANGE CONFIG on PC (config_switch_platform.h): files in the game's _local folder, and a
// restart with this run's command line.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "evr/core.h"
#include "evr/events.h"
#include "evr/frame.h"
#include "menu/config_switch.h"
#include "menu/config_switch_platform.h"
#include "menu/regions.h"

namespace evr_config_switch {
namespace platform {
namespace {

std::string LocalDir() {
  std::string dir = evr::PluginsDir();  // <game>\bin\win10\plugins
  for (int up = 0; up < 3; ++up) {
    const std::size_t cut = dir.find_last_of("\\/");
    if (cut == std::string::npos) return {};
    dir.resize(cut);
  }
  return dir + "\\_local";
}

}  // namespace

std::string ConfigPath() { return LocalDir() + "\\config.json"; }
std::string PreviousPath() { return LocalDir() + "\\config.json.evr-prev"; }
std::string CachePath() { return LocalDir() + "\\evr-configs.json"; }
std::string AddedPath() { return LocalDir() + "\\evr-configs-added.json"; }

std::string ReadText(const std::string& path) {
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

bool WriteText(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".evr-tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  if (std::fclose(f) != 0 || !ok) return false;
  return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool Read(std::uint64_t address, void* out, std::size_t length) {
  const auto* at = reinterpret_cast<const void*>(address);
  if (!evr::IsReadable(at, length)) return false;
  std::memcpy(out, at, length);
  return true;
}

bool SetText(void* canvas, std::uint32_t id, const char* text) { return evr_regions::SetCanvasText(canvas, id, text); }

// Ends this run as the updater's relaunch does: a normal exit from here would run DLL detaches under the game's threads.
bool RestartGame() {
  wchar_t exe[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: own path unknown");
    return false;
  }
  std::wstring dir(exe);
  dir.resize(dir.find_last_of(L"\\/"));
  std::wstring cmd = GetCommandLineW();
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.CONFIG] restart: Echo not started (error %lu); config.json is written",
             GetLastError());
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  TerminateProcess(GetCurrentProcess(), 0);
  return true;
}

}  // namespace platform

void Install() {
  evr::OnComponentEvent(&OnEvent);
  evr::OnFrame(&Frame);
  Start();
}

}  // namespace evr_config_switch
