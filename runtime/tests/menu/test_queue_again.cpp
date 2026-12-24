#include "menu/queue_again.h"

#include <gtest/gtest.h>

#include <array>

using evr_queue::Again;

namespace {
struct Game {
  std::array<std::uint8_t, 0x100> queues{}, social{}, arena{};
  std::uint64_t types[2] = {11, 22}, list[2] = {At(social), At(arena)};
  template <typename T> static std::uint64_t At(T& a) { return reinterpret_cast<std::uint64_t>(a.data()); }
  static void Put(std::uint64_t at, std::uint64_t v, std::size_t n = 8) { std::memcpy(reinterpret_cast<void*>(at), &v, n); }
  template <typename T = std::int32_t> static T Get(std::uint64_t at) {
    T v;
    std::memcpy(&v, reinterpret_cast<void*>(at), sizeof v);
    return v;
  }
  Game() {
    Put(At(queues) + 0x50, reinterpret_cast<std::uint64_t>(types));
    Put(At(queues) + 0x58, 2);
    Put(At(queues) + 0x68, reinterpret_cast<std::uint64_t>(list));
  }
  void Set(std::uint64_t q, std::int32_t state, std::int32_t place) {
    Put(q + 0x58, static_cast<std::uint32_t>(state), 4), Put(q + 0x5c, static_cast<std::uint32_t>(place), 4);
  }
  Again Search(std::uint64_t type) {
    return evr_queue::SearchAgain(At(queues), type, [](std::uint64_t at, void* out, std::size_t n) {
      return at > 0x1000 && (std::memcpy(out, reinterpret_cast<void*>(at), n), true);
    });
  }
};
}  // namespace

TEST(QueueAgain, TheSamePlaceIsSaidAgainInASecondSearch) {
  Game g;
  EXPECT_EQ(g.Search(11), Again::No);  // the first search: the game joins by itself
  Game::Put(Game::At(g.queues) + 0x80, Game::At(g.social));
  g.Set(Game::At(g.social), 1, 1);
  Game::Put(Game::At(g.social) + 0x60, 42, 4);
  Game::Put(Game::At(g.social) + 0x64, 5000, 4);  // asked just now
  Game::Put(Game::At(g.social) + 0x68, 77, 4);
  EXPECT_EQ(g.Search(11), Again::PlaceSaidAnew);
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x5c), -1);
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x58), 1);   // still in line
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x60), 42);  // the time stays on the bar
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x64), 0);   // asks at once: a lobby can be found before the next second
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x68), 77);
  EXPECT_EQ(g.Search(11), Again::No);                   // not known yet: nothing to do
}

TEST(QueueAgain, OnlyTheQueueSearchedFor) {
  Game g;
  Game::Put(Game::At(g.queues) + 0x80, Game::At(g.social));
  Game::Put(Game::At(g.queues) + 0x88, Game::At(g.arena));
  g.Set(Game::At(g.social), 1, 3), g.Set(Game::At(g.arena), 1, 2);
  EXPECT_EQ(g.Search(22), Again::PlaceSaidAnew);
  EXPECT_EQ(Game::Get(Game::At(g.social) + 0x5c), 3);
  EXPECT_EQ(g.Search(33), Again::No);  // a type without a queue
  g.Set(Game::At(g.social), 2, -1);    // its turn has come
  EXPECT_EQ(g.Search(11), Again::No);
}

TEST(QueueAgain, AQueueThatWasLeftIsJoinedAgain) {
  Game g;
  Game::Put(Game::At(g.queues) + 0x88, Game::At(g.arena));
  g.Set(Game::At(g.arena), 0, 1);
  EXPECT_EQ(g.Search(22), Again::JoinsAnew);
  EXPECT_EQ(Game::Get<std::uint64_t>(Game::At(g.queues) + 0x88), 0u);
}

TEST(QueueAgain, WhatCannotBeReadStays) {
  Game g;
  EXPECT_EQ(evr_queue::SearchAgain(0, 11, [](std::uint64_t, void*, std::size_t) { return true; }), Again::No);
  EXPECT_EQ(evr_queue::SearchAgain(Game::At(g.queues), 11, [](std::uint64_t, void*, std::size_t) { return false; }), Again::No);
  Game::Put(Game::At(g.queues) + 0x58, 1u << 20);
  EXPECT_EQ(g.Search(11), Again::No);
}
