// Sign-in on the Quest: what a player who just installed needs to get in (login_core.h says how it works).
//
// On by default. `evr-off-login` in the EVR folder: nothing below happens (no default config, no request, no hook).
// `evr-look-login`: the hooks only log that they were reached.
#pragma once

#include <cstdint>
#include <string>

#include "game/pins.h"

namespace evr::quest::login {

/// EvrRuntimeStart, before the game's library is loaded: writes the default config.json when a player's package has
/// none (never overwrites one, and leaves the test package alone), reads the stored session, starts the worker.
void Prepare(const std::string& root, const std::string& package, const char* version);

/// After game.cpp identified libr15.
void Install(void* libr15, std::uint64_t bias);

/// game.cpp DProviderCreate, after the original: libpnsovr is loaded from here on.
void OnProviderCreated();

/// Game-loop thread, once per frame: keeps the login-failed page's code current.
void OnFrame();

/// game.cpp DCreateConnection: the address to use instead of the game's own hard-coded one, or null.
const char* ApiAddress(const char* gameUrl);

/// The config's apiservice_host as an origin, or "". Set by Prepare.
std::string ApiHost();

/// game.cpp DTcpRaise: the login service answered LoginSuccess.
void OnLoginSuccess();

/// Whether the feature acts (not off, not only looking). Set by Prepare.
bool Acts();

/// A pinned function of `lib`, null (logged) when it is not what it should be.
void* ResolvePin(void* lib, std::uint64_t bias, const evr::quest::game::Pin& pin);

/// Social's session source: a valid access token or "", and the account it belongs to (0 = none). Never block.
std::string Token();
std::uint64_t Account();

}  // namespace evr::quest::login
