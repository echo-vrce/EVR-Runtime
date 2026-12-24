// root_args.h: the constant buffers a root signature leaves undefined, and when.
#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "core/root_args.h"

namespace {
using namespace evr_gpu;

void Put(std::vector<std::uint8_t>& b, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

/// A container with an RTS0 part that has these root parameter types.
std::vector<std::uint8_t> Blob(const std::vector<std::uint32_t>& types) {
  std::vector<std::uint8_t> b{'D', 'X', 'B', 'C'};
  for (int i = 0; i < 5; ++i) Put(b, 0);  // digest, version
  const auto length = static_cast<std::uint32_t>(24 + 12 * types.size());
  Put(b, 36 + 8 + length);
  Put(b, 1);
  Put(b, 36);
  b.insert(b.end(), {'R', 'T', 'S', '0'});
  Put(b, length);
  for (const std::uint32_t v : {2u, static_cast<std::uint32_t>(types.size()), 24u, 0u, 0u, 0u}) Put(b, v);
  for (const std::uint32_t t : types) {
    Put(b, t);
    Put(b, 0);
    Put(b, 0);
  }
  return b;
}

TEST(RootArgs, FindsTheConstantBuffersGivenByAddress) {
  const auto b = Blob({2, 2, 0, 1, 3, 4, 2});  // CBV, CBV, table, constants, SRV, UAV, CBV
  EXPECT_EQ(RootConstantBuffers(b.data(), b.size()), 0b1000011u);
}

TEST(RootArgs, JunkHasNone) {
  EXPECT_EQ(RootConstantBuffers(nullptr, 0), 0u);
  const auto good = Blob({2, 2});
  for (std::size_t n = 0; n < good.size(); ++n) {
    const std::vector<std::uint8_t> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n));
    EXPECT_EQ(RootConstantBuffers(cut.data(), cut.size()), 0u) << n;
  }
  auto many = good;
  many[36 + 8 + 4] = 200;  // more parameters than there are
  EXPECT_EQ(RootConstantBuffers(many.data(), many.size()), 0u);
}

TEST(RootArgs, OnlyANewRootSignatureLeavesThemUndefined) {
  const auto s = std::make_unique<RootSignatures>();
  int list = 0, other = 0, a = 0, b = 0, unknown = 0;
  s->Created(&a, 5);
  s->Created(&b, 3);
  EXPECT_EQ(s->Set(&list, &a), 5u);
  EXPECT_EQ(s->Set(&list, &a), 0u);  // the same again: what the game passed stays
  EXPECT_EQ(s->Set(&other, &a), 5u);
  EXPECT_EQ(s->Set(&list, &b), 3u);
  EXPECT_EQ(s->Set(&list, &a), 5u);
  s->Started(&list);
  EXPECT_EQ(s->Set(&list, &a), 5u);
  EXPECT_EQ(s->Set(&list, &unknown), 0u);
  EXPECT_EQ(s->Set(&list, &a), 5u);
  EXPECT_EQ(s->Set(&list, nullptr), 0u);
  EXPECT_EQ(s->Set(&list, &a), 5u);  // none in between: undefined again
}

TEST(RootArgs, AFullTableGivesNothing) {
  const auto t = std::make_unique<PointerTable<int, 8>>();
  int keys[9] = {};
  for (int i = 0; i < 8; ++i) {
    ASSERT_NE(t->At(&keys[i]), nullptr);
    t->At(&keys[i])->store(i);
  }
  for (int i = 0; i < 8; ++i) EXPECT_EQ(t->At(&keys[i])->load(), i);
  EXPECT_EQ(t->At(&keys[8]), nullptr);
}

}  // namespace
