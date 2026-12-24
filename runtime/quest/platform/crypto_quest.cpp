// Sha256Hex (crates/evr-http-quest, RustCrypto sha2) and Ed25519 (Monocypher 4.0.2, the PC build's library and
// function): CONTRACT.md § Crypto.
#include <cstdint>
#include <string>

extern "C" {
#include "monocypher-ed25519.h"
}

#include "features/profiler/stopwatch.h"
#include "platform/evr_http_quest.h"
#include "platform/platform.h"

namespace evr {

std::string Sha256Hex(const std::string& bytes) {
  quest::profiler::Scope timed(quest::profiler::kHash);
  std::uint8_t digest[32] = {};
  evr_sha256(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), digest);
  static const char* hex = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (std::uint8_t b : digest) {
    out += hex[b >> 4];
    out += hex[b & 15];
  }
  return out;
}

bool Ed25519(const std::uint8_t* sig, const std::uint8_t* key, const std::string& msg) {
  return crypto_ed25519_check(sig, key, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()) == 0;
}

}  // namespace evr
