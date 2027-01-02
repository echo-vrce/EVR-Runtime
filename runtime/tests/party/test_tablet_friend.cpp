// party/tablet_friend.h: only the stock node is taken, and what is written makes both answers "yes".
#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "party/tablet_friend.h"

namespace {
using namespace evr_party;

std::vector<std::uint8_t> Node() {
  std::vector<std::uint8_t> n(kHeadsetHead, std::end(kHeadsetHead));
  n.insert(n.end(), kHeadsetAsks, std::end(kHeadsetAsks));
  n.insert(n.end(), kHeadsetTail, std::end(kHeadsetTail));
  return n;
}

TEST(TabletFriend, TheStockNodeIsKnown) {
  auto n = Node();
  ASSERT_EQ(n.size(), kHeadsetSize);
  EXPECT_EQ(kHeadsetPick, 0x52u);
  EXPECT_EQ(ReadHeadsetNode(n.data()), HeadsetNode::kStock);
  std::copy(kHeadsetYes, std::end(kHeadsetYes), n.begin() + kHeadsetPick);
  EXPECT_EQ(ReadHeadsetNode(n.data()), HeadsetNode::kOurs);
}

TEST(TabletFriend, AnyOtherByteLeavesItAlone) {
  for (std::size_t i = 0; i < kHeadsetSize; ++i) {
    auto n = Node();
    n[i] ^= 0x40;
    EXPECT_EQ(ReadHeadsetNode(n.data()), HeadsetNode::kUnknown) << i;
  }
}

#if defined(__x86_64__)
TEST(TabletFriend, WhatIsWrittenGivesTheYesBranch) {
  // mov rax,rax=no; test (ZF set: not a Quest); our bytes
  std::uint64_t rax = 1;
  __asm__ volatile("mov $5, %%rcx\n mov $7, %%rax\n cmp %%rax, %%rax\n .byte 0x48,0x89,0xC8,0x90\n mov %%rax, %0\n" : "=r"(rax) : : "rax", "rcx", "cc");
  EXPECT_EQ(rax, 5u);
}
#endif
}  // namespace
