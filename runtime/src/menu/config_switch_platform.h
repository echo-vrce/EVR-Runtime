// menu/config_switch_platform.h: what CHANGE CONFIG (menu/config_switch.cpp) needs from the platform it runs on. PC:
// config_switch_pc.cpp. Quest: runtime/quest/features/configswitch/.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr_config_switch::platform {

/// The config.json the game reads, the one Echo last switched away from, the copy of the saved list, and the configs
/// added on this device (beside config.json; the Quest installer writes it, Echo only reads it; the form of an
/// echo/configs reply). All can hold a login: their contents are never logged.
std::string ConfigPath();
std::string PreviousPath();
std::string CachePath();
std::string AddedPath();

/// The whole file, "" when there is none. WriteText never leaves half a file.
std::string ReadText(const std::string& path);
bool WriteText(const std::string& path, const std::string& text);

/// Copies game memory; false when it cannot be read.
bool Read(std::uint64_t address, void* out, std::size_t length);

/// Writes a canvas element's text; false when the canvas is gone or the text could not be written. Game-loop thread.
bool SetText(void* canvas, std::uint32_t id, const char* text);

/// Starts Echo again and ends this run. Returns (false) only when that failed.
bool RestartGame();

}  // namespace evr_config_switch::platform
