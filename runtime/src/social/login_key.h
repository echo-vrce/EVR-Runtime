// social/login_key.h: how a game that logged in without a password gets the player's Atlas token.
//
// Most players have no password in the game's config: the login shows a code, they enter it once, and from then on their
// headset or PC is linked. So the runtime makes a secret for this run and declares its SHA-256 in the login ("evr_runtime"
// object, "login_key"). Atlas's POST /evr/runtime/token gives whoever shows the secret itself a token for the player of the
// login that declared it. The secret is sent there and nowhere else, and never logged. The game logs its login request,
// which is why only the hash is in it. PC and Quest.
#pragma once

#include <atomic>
#include <cstdint>
#include <random>
#include <string>

namespace evr_social::login_key {

inline constexpr std::uint64_t kPendingRetryMs = 4000;      // the login is under way, or its code not entered yet
inline constexpr std::uint64_t kOldServerRetryMs = 600000;  // an Atlas that does not know the key

/// 64 hex digits, the same for the whole run.
inline const std::string& Secret() {
  static const std::string secret = [] {
    std::random_device random;  // the system's own (rand_s, /dev/urandom)
    std::string s;
    for (int i = 0; i < 8; ++i)
      for (std::uint32_t v = random(), k = 0; k < 8; ++k, v >>= 4) s += "0123456789abcdef"[v & 15];
    return s;
  }();
  return secret;
}

inline std::atomic<bool>& DeclaredFlag() {
  static std::atomic<bool> declared{false};
  return declared;
}
/// A login with the hash in it has been sent.
inline bool Declared() { return DeclaredFlag().load(); }

/// What a refusal of the key means.
enum class Refusal { kPending, kOldServer, kUnreachable };
inline Refusal WhyRefused(bool answered, long status, const std::string& body) {
  if (!answered || status >= 500 || status == 429) return Refusal::kUnreachable;
  if (status == 401 && body.find("HTTP key required") == std::string::npos) return Refusal::kPending;
  return Refusal::kOldServer;
}

}  // namespace evr_social::login_key
