// cdn/cdn_sig.h: Ed25519 signature verification for the public CDN manifest (manifest.json.sig) and detached
// per-package signatures (<path>.sig), pure logic shared by PC and Quest.
//
// Wire formats (produced by EchoVR-CDN-Publisher's `cdn-sign` in the `cdn-signing` GitHub Environment):
//   manifest.json.sig:
//     {"manifest_meta": "<JSON>", "sigs": [{"key": "CDN1", "sig": "<b64 ed25519>"}]}
//     manifest_meta: {"schema": 1, "domain": "evr-cdn-manifest", "serial": N, "manifest_sha256": "<64 hex>", "signed_at": unix_s}
//   <path>.sig:
//     {"package": "<JSON>", "sigs": [{"key": "CDN1", "sig": "<b64 ed25519>"}]}
//     package: {"schema": 1, "domain": "evr-cdn-package", "path": "<cdn path>", "sha256": "<64 hex>", "size": N,
//               "content_hashes": {"pack.json": "<64 hex>", ...}, "signed_at": unix_s}
//
// Monotonic `serial` prevents rollback without a hard expiration timeout (new installs always work even if no PR
// was merged recently). `content_hashes` commits to unpacked pack files (pack.json, or evr_cdn.json + data/rad15/...)
// so already-unpacked packs can be verified in-place without redownloading any archive bytes.
//
// Header only, no platform code, no exceptions escape. Tests: tests/cdn/test_cdn_sig.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "cdn/cdn_index.h"
#include "cdn/cdn_manifest.h"

namespace evr_cdn {

inline constexpr int kManifestSigSchema = 1;
inline constexpr int kPackageSigSchema = 1;
inline constexpr const char* kManifestSigDomain = "evr-cdn-manifest";
inline constexpr const char* kPackageSigDomain = "evr-cdn-package";

/// Option 4A one-launch upgrade grace: before the first signed manifest sync completes (`manifestSerial == 0`),
/// pre-existing unpacked local packs without a `pack.sig` remain usable on Launch #1 while the background worker
/// fetches `.sig`s and verifies them in place (zero redownload). Flip to false in Phase 4 to remove legacy grace.
inline constexpr bool kAllowLegacyUnsignedLocal = true;

struct ManifestSig {
  std::uint64_t serial = 0;
  std::uint64_t signedAt = 0;
  std::string manifestSha256;
  std::vector<std::string> signers;
};

struct PackageSig {
  std::string path;
  std::string sha256;
  std::uint64_t size = 0;
  std::uint64_t signedAt = 0;
  std::map<std::string, std::string> contentHashes;  // member rel path -> lowercase sha256
  std::vector<std::string> signers;
};

/// Companion `.sig` URL for a manifest or package URL (`.../manifest.json` -> `.../manifest.json.sig`).
inline std::string SigUrl(const std::string& url) { return url + ".sig"; }

namespace sig_detail {

inline bool VerifyEnvelopeSigs(const nlohmann::json& sigs, const std::string& message,
                               const std::vector<PinnedKey>& pinned, std::size_t threshold, const Verifier& verify,
                               std::vector<std::string>* signers) {
  signers->clear();
  if (!sigs.is_array() || threshold == 0 || pinned.empty()) return false;
  for (const auto& s : sigs) {
    if (!s.is_object() || !s.contains("key") || !s["key"].is_string() || !s.contains("sig") || !s["sig"].is_string())
      continue;
    const std::string label = s["key"].get<std::string>();
    const std::vector<std::uint8_t> raw = Base64(s["sig"].get<std::string>());
    if (raw.size() != 64) continue;
    for (const PinnedKey& k : pinned) {
      if (k.label != label || k.publicKey.size() != 32) continue;
      bool seen = false;
      for (const std::string& d : *signers) seen = seen || d == label;
      if (!seen && verify(raw.data(), k.publicKey.data(), message)) signers->push_back(label);
    }
  }
  return signers->size() >= threshold;
}

}  // namespace sig_detail

/// Verifies `manifest.json.sig` against the SHA-256 of exact `manifest.json` bytes, pinned keys, threshold,
/// and minimum monotonic `serial`. `error` gets a short reason on failure.
inline bool VerifyManifestSig(const std::string& manifestSha256, const std::string& sigJson,
                              const std::vector<PinnedKey>& pinned, std::size_t threshold, std::uint64_t minSerial,
                              const Verifier& verify, ManifestSig* out, std::string* error) {
  const nlohmann::json env = nlohmann::json::parse(sigJson, nullptr, false);
  if (!env.is_object() || !env.contains("manifest_meta") || !env["manifest_meta"].is_string() ||
      !env.contains("sigs") || !env["sigs"].is_array()) {
    if (error != nullptr) *error = "malformed";
    return false;
  }
  const std::string body = env["manifest_meta"].get<std::string>();
  std::vector<std::string> signers;
  if (!sig_detail::VerifyEnvelopeSigs(env["sigs"], body, pinned, threshold, verify, &signers)) {
    if (error != nullptr) *error = "signature";
    return false;
  }
  const nlohmann::json meta = nlohmann::json::parse(body, nullptr, false);
  if (!meta.is_object()) {
    if (error != nullptr) *error = "malformed";
    return false;
  }
  if (!meta.contains("schema") || !meta["schema"].is_number_integer() ||
      meta["schema"].get<long long>() != kManifestSigSchema) {
    if (error != nullptr) *error = "schema";
    return false;
  }
  if (Text(meta, "domain") != kManifestSigDomain) {
    if (error != nullptr) *error = "domain";
    return false;
  }
  if (!meta.contains("serial") || !meta["serial"].is_number_unsigned()) {
    if (error != nullptr) *error = "serial";
    return false;
  }
  const std::uint64_t serial = meta["serial"].get<std::uint64_t>();
  if (serial == 0) {
    if (error != nullptr) *error = "serial";
    return false;
  }
  if (serial < minSerial) {
    if (error != nullptr) *error = "rollback";
    return false;
  }
  const std::string wantSha = Lower(Text(meta, "manifest_sha256"));
  const std::string haveSha = Lower(manifestSha256);
  if (!IsSha256Hex(wantSha) || wantSha != haveSha) {
    if (error != nullptr) *error = "sha256";
    return false;
  }
  if (out != nullptr) {
    ManifestSig r;
    r.serial = serial;
    r.signedAt = meta.contains("signed_at") && meta["signed_at"].is_number_unsigned()
                     ? meta["signed_at"].get<std::uint64_t>()
                     : 0;
    r.manifestSha256 = wantSha;
    r.signers = std::move(signers);
    *out = std::move(r);
  }
  return true;
}

/// Verifies a detached `<path>.sig` envelope against expected `path` (if non-empty), expected `sha256`, pinned keys,
/// and threshold.
inline bool VerifyPackageSig(const std::string& sigJson, const std::string& expectedPath,
                             const std::string& expectedSha256, const std::vector<PinnedKey>& pinned,
                             std::size_t threshold, const Verifier& verify, PackageSig* out, std::string* error) {
  const nlohmann::json env = nlohmann::json::parse(sigJson, nullptr, false);
  if (!env.is_object() || !env.contains("package") || !env["package"].is_string() || !env.contains("sigs") ||
      !env["sigs"].is_array()) {
    if (error != nullptr) *error = "malformed";
    return false;
  }
  const std::string body = env["package"].get<std::string>();
  std::vector<std::string> signers;
  if (!sig_detail::VerifyEnvelopeSigs(env["sigs"], body, pinned, threshold, verify, &signers)) {
    if (error != nullptr) *error = "signature";
    return false;
  }
  const nlohmann::json pkg = nlohmann::json::parse(body, nullptr, false);
  if (!pkg.is_object()) {
    if (error != nullptr) *error = "malformed";
    return false;
  }
  if (!pkg.contains("schema") || !pkg["schema"].is_number_integer() ||
      pkg["schema"].get<long long>() != kPackageSigSchema) {
    if (error != nullptr) *error = "schema";
    return false;
  }
  if (Text(pkg, "domain") != kPackageSigDomain) {
    if (error != nullptr) *error = "domain";
    return false;
  }
  const std::string path = Text(pkg, "path");
  if (!SafePath(path) || (!expectedPath.empty() && path != expectedPath)) {
    if (error != nullptr) *error = "path";
    return false;
  }
  const std::string sha = Lower(Text(pkg, "sha256"));
  const std::string wantSha = Lower(expectedSha256);
  if (!IsSha256Hex(sha) || (!wantSha.empty() && sha != wantSha)) {
    if (error != nullptr) *error = "sha256";
    return false;
  }
  PackageSig r;
  r.path = path;
  r.sha256 = sha;
  r.size = pkg.contains("size") && pkg["size"].is_number_unsigned() ? pkg["size"].get<std::uint64_t>() : 0;
  r.signedAt = pkg.contains("signed_at") && pkg["signed_at"].is_number_unsigned()
                   ? pkg["signed_at"].get<std::uint64_t>()
                   : 0;
  if (pkg.contains("content_hashes")) {
    if (!pkg["content_hashes"].is_object()) {
      if (error != nullptr) *error = "content_hashes";
      return false;
    }
    for (const auto& [member, hval] : pkg["content_hashes"].items()) {
      if (!SafePath(member) || !hval.is_string()) {
        if (error != nullptr) *error = "content_hashes";
        return false;
      }
      const std::string lh = Lower(hval.get<std::string>());
      if (!IsSha256Hex(lh)) {
        if (error != nullptr) *error = "content_hashes";
        return false;
      }
      r.contentHashes[member] = lh;
    }
  }
  r.signers = std::move(signers);
  if (out != nullptr) *out = std::move(r);
  return true;
}

/// Verifies an unpacked pack directory in place against the signed `content_hashes` inside `pkg`:
/// - `requiredIndex` ("pack.json" for Quest content packs, "evr_cdn.json" for posters/cosmetics packs) must be
///   present in `pkg.contentHashes` and match on disk.
/// - Every entry in `pkg.contentHashes` must match `hashFile(member)` on disk.
/// - Every `data/rad15/...` file present on disk (`diskDataFiles`) must be listed in `pkg.contentHashes`
///   (prevents dropping an extra unsigned package set into an unpacked cosmetics pack).
inline bool VerifyUnpackedPack(const PackageSig& pkg, const std::string& requiredIndex,
                               const std::vector<std::string>& diskDataFiles,
                               const std::function<std::string(const std::string&)>& hashFile, std::string* error) {
  if (!requiredIndex.empty() && pkg.contentHashes.count(requiredIndex) == 0) {
    if (error != nullptr) *error = "missing " + requiredIndex + " in signed content_hashes";
    return false;
  }
  for (const auto& [member, wantSha] : pkg.contentHashes) {
    const std::string got = Lower(hashFile(member));
    if (got != wantSha) {
      if (error != nullptr) *error = member + " hash mismatch";
      return false;
    }
  }
  for (const std::string& dataFile : diskDataFiles) {
    if (pkg.contentHashes.count(dataFile) == 0) {
      if (error != nullptr) *error = "unlisted data file " + dataFile;
      return false;
    }
  }
  return true;
}

}  // namespace evr_cdn
