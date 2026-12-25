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
#include "evr/seh.h"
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
  // The game frees a menu from its own threads: it can go between the check and the copy (a player's log, 2026-12-25).
  EVR_TRY {
    std::memcpy(out, at, length);
    return true;
  }
  EVR_EXCEPT(EXCEPTION_EXECUTE_HANDLER) {}
  return false;
}

bool SetText(void* canvas, std::uint32_t id, const char* text) { return evr_regions::SetCanvasText(canvas, id, text); }

bool RestartGame() { return evr::RestartGame(); }

}  // namespace platform

void Install() {
  evr::OnComponentEvent(&OnEvent);
  evr::OnFrame(&Frame);
  Start();
}

}  // namespace evr_config_switch
