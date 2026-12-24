// evr/launch_args.h: the switches the game was started with (`-server`, `-headless`, ...).
#pragma once

#include <windows.h>
#include <shellapi.h>

namespace evr {

/// Whether `name` is one of the arguments of `commandLine` (any case, whole argument; the program itself is not one).
inline bool HasArg(const wchar_t* commandLine, const wchar_t* name) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(commandLine, &argc);
  if (argv == nullptr) return false;
  bool found = false;
  for (int i = 1; i < argc && !found; ++i) found = _wcsicmp(argv[i], name) == 0;
  LocalFree(argv);
  return found;
}

/// The same for this process.
inline bool HasArg(const wchar_t* name) { return HasArg(GetCommandLineW(), name); }

/// Whether the loader keeps this game up to date by itself (`-autoupdate`). It takes the switch off the command line,
/// which the game would refuse, and leaves this variable, which a restart hands on (crates/evr-loader).
inline bool AutoUpdates() { return GetEnvironmentVariableW(L"EVR_AUTOUPDATE", nullptr, 0) != 0; }

}  // namespace evr
