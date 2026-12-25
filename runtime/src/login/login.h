// login/login.h: declares EVR-Runtime to Atlas in the game's own login request, as its "evr_runtime" object.
#pragma once

#include <string>

namespace evr_login {

/// The social messages we understand, as Atlas counts them (PC and Quest). 1: it sends us party requests and keeps the list
/// of players we met. The friend presence messages that come with it have no listener here; the game drops them.
inline constexpr int kSocialLevel = 1;

/// Hooks the login-service send so the login profile carries {"evr_runtime":{version,build,commit,platform,channel,
/// social}}.
bool Install();

/// This boot's update channel, "stable" or "beta" (the loader asks Atlas for it). Empty while it is not known yet.
std::string UpdateChannel();

/// SHA-256 as 64 small hex digits; empty when Windows cannot (PC).
std::string Sha256Hex(const std::string& s);

}  // namespace evr_login
