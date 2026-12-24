// stray_effects.h: which particle effects play, wait and go.
#include <gtest/gtest.h>

#include <cstring>
#include <thread>
#include <vector>

#include "effects/stray_effects.h"

namespace {
using namespace evr_effects;

const void* const A = reinterpret_cast<const void*>(0x1000);
const void* const B = reinterpret_cast<const void*>(0x2000);
constexpr State kFree{}, kFollowing{true, true, true, true}, kLost{true, true, false, true}, kLostAlone{true, true, false, false},
    kNever{true, false, false, true};

TEST(StrayEffects, PlaysWhatFollowsNothingOrAnActorThatIsThere) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kFree, 0), Verdict::Play);
  EXPECT_EQ(s.Judge(A, kFollowing, 0), Verdict::Play);
  EXPECT_EQ(s.Judge(A, {true, true, true, false}, 0), Verdict::Play);  // fire and forget
}

// The Christmas lobby's teleport party after the lobby was left: its script is gone, so is its actor.
TEST(StrayEffects, TakesAwayWhatNobodyHolds) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kFollowing, 100), Verdict::Play);
  EXPECT_EQ(s.Judge(A, kLostAlone, 111), Verdict::Remove);
  EXPECT_EQ(s.Judge(A, kLostAlone, 122), Verdict::Remove);  // until the game has taken it
}

TEST(StrayEffects, AnActorThatWasNeverFoundIsNotWaitedFor) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kNever, 0), Verdict::Remove);
}

TEST(StrayEffects, AHeldEffectNeverPlaysWithoutItsActorAndWaitsAMoment) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kLost, 1000), Verdict::Wait);
  EXPECT_EQ(s.Judge(A, kLost, 1000 + kWaitMs - 1), Verdict::Wait);
  EXPECT_EQ(s.Judge(A, kLost, 1000 + kWaitMs), Verdict::Remove);
}

TEST(StrayEffects, AnActorThatComesBackStartsTheWaitAnew) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kLost, 1000), Verdict::Wait);
  EXPECT_EQ(s.Judge(A, kFollowing, 1100), Verdict::Play);
  EXPECT_EQ(s.Judge(A, kLost, 1300), Verdict::Wait);
  EXPECT_EQ(s.Judge(A, kLost, 1400), Verdict::Wait);
}

TEST(StrayEffects, AnotherEffectAtTheSameAddressIsNotBlamed) {
  StrayEffects s;
  EXPECT_EQ(s.Judge(A, kLost, 1000), Verdict::Wait);
  EXPECT_EQ(s.Judge(A, kLost, 1000 + kGapMs + 1), Verdict::Wait);
  EXPECT_EQ(s.Judge(B, kLost, 1000 + kGapMs + 2), Verdict::Wait);  // each has its own time
}

TEST(StrayEffects, ManyThreads) {
  StrayEffects s;
  std::vector<std::thread> all;
  std::atomic<int> removed{0};
  for (int t = 0; t < 8; ++t)
    all.emplace_back([&, t] {
      const void* mine = reinterpret_cast<const void*>(std::uintptr_t(t + 1) * 64);
      for (std::uint64_t now = 0; now <= 20 * kWaitMs; now += 10)
        if (s.Judge(mine, now % 1000 < 500 ? kLost : kFollowing, now) == Verdict::Remove) ++removed;
    });
  for (auto& t : all) t.join();
  EXPECT_GT(removed.load(), 0);
}

TEST(StrayEffects, WhatAScriptAskedFor) {
  alignas(8) unsigned char d[0x60];
  std::memset(d, 0xff, sizeof d);
  d[0xc] = 0;
  EXPECT_FALSE(CreateFollows(d));  // no actor named: a place in the world
  std::memset(d + 0x50, 1, 8);
  EXPECT_TRUE(CreateFollows(d));   // by name
  std::memset(d + 0x50, 0xff, 8), std::memset(d + 0x40, 1, 8);
  EXPECT_FALSE(CreateFollows(d));  // a reference to no actor: the game takes it as none named
  d[0x48] = 3;
  EXPECT_TRUE(CreateFollows(d));   // by reference
  d[0xc] = 1;
  EXPECT_FALSE(CreateFollows(d));  // left behind where the actor was

  std::memset(d, 0xff, sizeof d), std::memset(d + 0x1c, 0, 4);
  EXPECT_FALSE(SpawnFollows(d));
  std::memset(d + 0x20, 1, 8);
  EXPECT_TRUE(SpawnFollows(d));
  d[0x1c] = 1;
  EXPECT_FALSE(SpawnFollows(d));
}
}  // namespace
