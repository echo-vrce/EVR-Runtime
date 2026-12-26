#include "cdn/cdn_sig.h"

#include <gtest/gtest.h>

extern "C" {
#include "monocypher-ed25519.h"
}

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace evr_cdn;

std::string B64Encode(const std::uint8_t* data, std::size_t len) {
  static const char* kTab = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < len; i += 3) {
    const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                            (i + 1 < len ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0) |
                            (i + 2 < len ? static_cast<std::uint32_t>(data[i + 2]) : 0);
    out += kTab[(v >> 18) & 63];
    out += kTab[(v >> 12) & 63];
    out += (i + 1 < len) ? kTab[(v >> 6) & 63] : '=';
    out += (i + 2 < len) ? kTab[v & 63] : '=';
  }
  return out;
}

struct Keypair {
  std::uint8_t sk[64]{};
  std::uint8_t pk[32]{};

  explicit Keypair(std::uint8_t fill) {
    std::uint8_t seed[32];
    std::memset(seed, fill, sizeof seed);
    crypto_ed25519_key_pair(sk, pk, seed);
  }

  PinnedKey pinned(const std::string& label) const { return {label, {pk, pk + 32}}; }

  std::string signB64(const std::string& msg) const {
    std::uint8_t sig[64]{};
    crypto_ed25519_sign(sig, sk, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size());
    return B64Encode(sig, 64);
  }
};

bool RealEd25519(const std::uint8_t* sig, const std::uint8_t* key, const std::string& msg) {
  return crypto_ed25519_check(sig, key, reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()) == 0;
}

const std::string kShaA(64, 'a');
const std::string kShaB(64, 'b');
const std::string kShaC(64, 'c');

TEST(CdnSig, ManifestVerifyThresholdAndMonotonicRollback) {
  const Keypair k1(11), k2(22), rogue(99);
  const std::vector<PinnedKey> pinned = {k1.pinned("CDN1"), k2.pinned("CDN2")};

  const std::string meta = nlohmann::json{
      {"schema", 1},
      {"domain", "evr-cdn-manifest"},
      {"serial", 5},
      {"manifest_sha256", kShaA},
      {"signed_at", 1700000000},
  }
                               .dump();
  const std::string env1 =
      nlohmann::json{{"manifest_meta", meta}, {"sigs", {{{"key", "CDN1"}, {"sig", k1.signB64(meta)}}}}}.dump();

  ManifestSig out;
  std::string err;
  ASSERT_TRUE(VerifyManifestSig(kShaA, env1, pinned, 1, 0, &RealEd25519, &out, &err)) << err;
  EXPECT_EQ(out.serial, 5u);
  ASSERT_EQ(out.signers.size(), 1u);
  EXPECT_EQ(out.signers[0], "CDN1");

  // Same serial allowed (re-sync of unchanged manifest), rollback strictly refused.
  EXPECT_TRUE(VerifyManifestSig(kShaA, env1, pinned, 1, 5, &RealEd25519, &out, &err));
  EXPECT_FALSE(VerifyManifestSig(kShaA, env1, pinned, 1, 6, &RealEd25519, &out, &err));
  EXPECT_EQ(err, "rollback");

  // Tampered manifest hash refused.
  EXPECT_FALSE(VerifyManifestSig(kShaB, env1, pinned, 1, 0, &RealEd25519, &out, &err));
  EXPECT_EQ(err, "sha256");

  // Threshold 2 fails with 1 sig, passes with 2 distinct pinned keys.
  EXPECT_FALSE(VerifyManifestSig(kShaA, env1, pinned, 2, 0, &RealEd25519, &out, &err));
  EXPECT_EQ(err, "signature");

  const std::string env2 =
      nlohmann::json{{"manifest_meta", meta},
                     {"sigs",
                      {{{"key", "CDN1"}, {"sig", k1.signB64(meta)}}, {{"key", "CDN2"}, {"sig", k2.signB64(meta)}}}}}
          .dump();
  ASSERT_TRUE(VerifyManifestSig(kShaA, env2, pinned, 2, 5, &RealEd25519, &out, &err)) << err;
  EXPECT_EQ(out.signers.size(), 2u);

  // Wrong key under valid label refused.
  const std::string forged =
      nlohmann::json{{"manifest_meta", meta}, {"sigs", {{{"key", "CDN1"}, {"sig", rogue.signB64(meta)}}}}}.dump();
  EXPECT_FALSE(VerifyManifestSig(kShaA, forged, pinned, 1, 0, &RealEd25519, &out, &err));
  EXPECT_EQ(err, "signature");
}

TEST(CdnSig, PackageVerifyAndUnpackedContentHashes) {
  const Keypair k1(42);
  const std::vector<PinnedKey> pinned = {k1.pinned("CDN1")};

  const std::string pkgBody = nlohmann::json{
      {"schema", 1},
      {"domain", "evr-cdn-package"},
      {"path", "pc/prod/cosmetics.zip"},
      {"sha256", kShaA},
      {"size", 4096},
      {"content_hashes",
       {{"evr_cdn.json", kShaB}, {"data/rad15/win10/manifests/0123456789abcdef", kShaC}}},
      {"signed_at", 1700000000},
  }
                                  .dump();
  const std::string sigJson =
      nlohmann::json{{"package", pkgBody}, {"sigs", {{{"key", "CDN1"}, {"sig", k1.signB64(pkgBody)}}}}}.dump();

  PackageSig pkg;
  std::string err;
  ASSERT_TRUE(VerifyPackageSig(sigJson, "pc/prod/cosmetics.zip", kShaA, pinned, 1, &RealEd25519, &pkg, &err)) << err;
  EXPECT_EQ(pkg.size, 4096u);
  EXPECT_EQ(pkg.contentHashes.size(), 2u);

  // Cross-channel swap (dev vs prod) refused.
  EXPECT_FALSE(VerifyPackageSig(sigJson, "pc/dev/cosmetics.zip", kShaA, pinned, 1, &RealEd25519, &pkg, &err));
  EXPECT_EQ(err, "path");

  // SHA mismatch refused.
  EXPECT_FALSE(VerifyPackageSig(sigJson, "pc/prod/cosmetics.zip", kShaB, pinned, 1, &RealEd25519, &pkg, &err));
  EXPECT_EQ(err, "sha256");

  // Unpacked pack in-place verification (zero-redownload migration).
  std::map<std::string, std::string> disk = {
      {"evr_cdn.json", kShaB},
      {"data/rad15/win10/manifests/0123456789abcdef", kShaC},
  };
  auto hasher = [&](const std::string& rel) { return disk.count(rel) ? disk[rel] : std::string(); };
  EXPECT_TRUE(VerifyUnpackedPack(pkg, "evr_cdn.json", {"data/rad15/win10/manifests/0123456789abcdef"}, hasher, &err))
      << err;

  // Tampered evr_cdn.json refused.
  disk["evr_cdn.json"] = kShaA;
  EXPECT_FALSE(VerifyUnpackedPack(pkg, "evr_cdn.json", {"data/rad15/win10/manifests/0123456789abcdef"}, hasher, &err));
  disk["evr_cdn.json"] = kShaB;

  // Extra unlisted data/ file dropped on disk refused.
  EXPECT_FALSE(VerifyUnpackedPack(
      pkg, "evr_cdn.json",
      {"data/rad15/win10/manifests/0123456789abcdef", "data/rad15/win10/manifests/fedcba9876543210"}, hasher, &err));
}

TEST(CdnSig, VerifiesExactOutputProducedByRustCdnSignCli) {
  // Exact manifest.json.sig and map.kfclvl.sig emitted by EchoVR-CDN-Publisher's `cdn-sign`
  // (ed25519-dalek) for deterministic seed [7; 32], verified here by EVR-Runtime's Monocypher.
  const Keypair k7(7);
  const std::vector<PinnedKey> pinned = {k7.pinned("CDN1")};

  const char* kRustManifestSig = R"({
  "manifest_meta": "{\"schema\":1,\"domain\":\"evr-cdn-manifest\",\"serial\":7,\"manifest_sha256\":\"ead8263fcc6088f3c368b69c356807c51036fa34ba3255e778719376c6ba1d69\",\"signed_at\":1798269749}",
  "sigs": [
    {
      "key": "CDN1",
      "sig": "uXXlsYLhWRFLvjBAAo1Jydz0a/cC515TZ9wPEpqJttYPpfa4EpeVddneI7lKcZSQcPxC7ubZHT1U+wfkCv2ABQ=="
    }
  ]
})";
  const char* kRustPkgSig = R"({
  "package": "{\"schema\":1,\"domain\":\"evr-cdn-package\",\"path\":\"pc/prod/map.kfclvl\",\"sha256\":\"d68213050fc61298535670da683926999c514f1a8ce53ab3ea1b2927eed09892\",\"size\":17,\"content_hashes\":{},\"signed_at\":1798269749}",
  "sigs": [
    {
      "key": "CDN1",
      "sig": "Z0ryksbddHXrq1sjwbBfwkyuH+AJHPGe+t/XQCF67Jee5WgVYVfBiXaw2jRE5AKWcI0TRPvETfKA1Y7aXuXIAw=="
    }
  ]
})";

  ManifestSig msig;
  PackageSig psig;
  std::string err;
  ASSERT_TRUE(VerifyManifestSig("ead8263fcc6088f3c368b69c356807c51036fa34ba3255e778719376c6ba1d69", kRustManifestSig,
                                pinned, 1, 7, &RealEd25519, &msig, &err))
      << err;
  EXPECT_EQ(msig.serial, 7u);
  ASSERT_TRUE(VerifyPackageSig(kRustPkgSig, "pc/prod/map.kfclvl",
                               "d68213050fc61298535670da683926999c514f1a8ce53ab3ea1b2927eed09892", pinned, 1,
                               &RealEd25519, &psig, &err))
      << err;
  EXPECT_EQ(psig.size, 17u);
}

}  // namespace
