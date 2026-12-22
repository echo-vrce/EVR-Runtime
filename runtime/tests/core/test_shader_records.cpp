// shader_records.h: only the exact shader a patch was made for changes, and the changed one is signed again.
#include <gtest/gtest.h>

#include <cstring>
#include <set>
#include <vector>

#include "core/shader_records.h"

namespace {
using namespace evr_gpu;

// A container with nothing in it but bytes to change.
std::vector<std::uint8_t> Container(std::size_t size = 200) {
  std::vector<std::uint8_t> s(size);
  for (std::size_t i = 0; i < size; ++i) s[i] = static_cast<std::uint8_t>(i * 7);
  std::memcpy(s.data(), "DXBC", 4);
  const Digest d = ContainerDigest(s.data() + 20, size - 20);
  std::memcpy(s.data() + 4, d.data(), d.size());
  return s;
}

Digest SignatureOf(const std::vector<std::uint8_t>& s) {
  Digest d{};
  std::memcpy(d.data(), s.data() + 4, d.size());
  return d;
}

TEST(ShaderRecords, ChangesTheBytesAndSignsAgain) {
  const auto before = Container();
  const PatchedByte bytes[] = {{20, 0xaa}, {199, 0x55}};
  const ShaderPatch patches[] = {{Digest{}, before.size(), {}}, {SignatureOf(before), before.size(), bytes}};
  const auto after = Patched(before.data(), before.size(), patches);
  ASSERT_EQ(after.size(), before.size());
  EXPECT_EQ(after[20], 0xaa);
  EXPECT_EQ(after[199], 0x55);
  EXPECT_EQ(SignatureOf(after), ContainerDigest(after.data() + 20, after.size() - 20));
  EXPECT_NE(SignatureOf(after), SignatureOf(before));
  for (std::size_t i = 20; i < before.size(); ++i)
    if (i != 20 && i != 199) EXPECT_EQ(after[i], before[i]) << i;
  EXPECT_TRUE(Patched(after.data(), after.size(), patches).empty());  // once
}

TEST(ShaderRecords, LeavesEveryOtherShader) {
  const auto good = Container();
  const PatchedByte bytes[] = {{20, 0xaa}};
  const ShaderPatch patches[] = {{SignatureOf(good), good.size(), bytes}};
  EXPECT_TRUE(Patched(nullptr, 0, patches).empty());
  EXPECT_TRUE(Patched(good.data(), 10, patches).empty());
  EXPECT_TRUE(Patched(good.data(), good.size() - 1, patches).empty());
  auto other = good;
  other[100] ^= 1;  // the same signature over other bytes
  EXPECT_TRUE(Patched(other.data(), other.size(), patches).empty());
  const auto longer = Container(204);
  EXPECT_TRUE(Patched(longer.data(), longer.size(), patches).empty());
  EXPECT_TRUE(WithGameRecords(good.data(), good.size()).empty());
}

TEST(ShaderRecords, NeverWritesOutsideTheShader) {
  const auto good = Container();
  for (const std::uint32_t at : {0u, 19u, 200u, 0xffffffffu}) {
    const PatchedByte bytes[] = {{at, 1}};
    const ShaderPatch patches[] = {{SignatureOf(good), good.size(), bytes}};
    EXPECT_TRUE(Patched(good.data(), good.size(), patches).empty()) << at;
  }
  for (const ShaderPatch& p : kRecordPatches) {
    std::set<std::uint32_t> seen;
    EXPECT_FALSE(p.bytes.empty());
    for (const PatchedByte& b : p.bytes) {
      EXPECT_GE(b.at, 20u);
      EXPECT_LT(b.at, p.size);
      EXPECT_TRUE(seen.insert(b.at).second) << b.at;
    }
  }
}

}  // namespace
