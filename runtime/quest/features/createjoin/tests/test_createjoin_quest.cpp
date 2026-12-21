// Tests of the create/join feature on Quest: the stages and both transforms on the REAL Quest mnu_master_lowspec
// tables (directory in $EVR_U1_LEVELS; missing = failure). Stand-in: the resources registry (defined here, chaining
// in registration order as features/resources does).
#include <gtest/gtest.h>
#include <stdlib.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/createjoin/createjoin_pins.h"
#include "features/createjoin/createjoin_quest.h"
#include "menu/menu_page.h"

namespace cj = evr::quest::createjoin;
using Bytes = std::vector<std::uint8_t>;

struct Entry {
  std::uint64_t type, name;
  evr::ResourceTransform fn;
  void* user;
};
static std::vector<Entry> g_reg;
bool evr::RegisterResourceTransform(std::uint64_t type, std::uint64_t name, ResourceTransform fn, void* user,
                                    const char*) {
  g_reg.push_back({type, name, fn, user});
  return true;
}
bool evr::RegisterResourceOverride(std::uint64_t, std::uint64_t, const void*, std::size_t, const char*) { return false; }
static Bytes Serve(std::uint64_t type, std::uint64_t name, const Bytes& in, bool* served) {
  Bytes cur = in;
  *served = false;
  for (const Entry& e : g_reg) {
    if (e.type != type || e.name != name) continue;
    const void* out = nullptr;
    std::uint64_t n = 0;
    if (e.fn(cur.data(), cur.size(), &out, &n, e.user)) {
      cur.assign(static_cast<const std::uint8_t*>(out), static_cast<const std::uint8_t*>(out) + n);
      *served = true;
    }
  }
  return cur;
}
static Bytes Level(const char* cls) {
  const char* d = std::getenv("EVR_U1_LEVELS");
  if (d == nullptr) return {};
  std::ifstream f(std::string(d) + "/9f0d727d-54ba92c.mnu_master_lowspec." + cls + ".bin", std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(f), {});
}
// The 40-byte pose of `owner`'s only transform (menu_slots.h layout).
static Bytes Pose(const Bytes& t, std::uint64_t owner) {
  std::uint64_t n;
  std::memcpy(&n, t.data() + 0x28, 8);
  for (std::uint64_t i = 0; i < n; ++i) {
    std::uint64_t o;
    std::memcpy(&o, t.data() + 56 + i * 176 + 8, 8);
    if (o == owner) return Bytes(t.begin() + 56 + i * 176 + 0x20, t.begin() + 56 + i * 176 + 0x48);
  }
  return {};
}

class CreateJoin : public ::testing::Test {
 protected:
  std::string root;
  const std::uint64_t lvl = evr::Symbol64("mnu_master_lowspec");
  void SetUp() override {
    char t[] = "/tmp/evrcjXXXXXX";
    root = mkdtemp(t);
    cj::ResetForTests();
    g_reg.clear();
  }
  void TearDown() override {
    for (const char* f : {"/evr-on-createjoin", "/evr-off-createjoin", "/evr-look-createjoin"}) unlink((root + f).c_str());
    rmdir(root.c_str());
  }
  void On(const char* f) { std::fclose(std::fopen((root + "/" + f).c_str(), "w")); }
};

TEST_F(CreateJoin, OffFileRegistersNothing) {
  On("evr-off-createjoin");
  EXPECT_EQ(cj::Install(root), 0);
  EXPECT_TRUE(g_reg.empty());
}

TEST_F(CreateJoin, DefaultIsStageB) {  // no file at all: stage B (game/switches.h, 2026-12-21)
  EXPECT_EQ(cj::Install(root), 2);
}

TEST_F(CreateJoin, StageAIsADryRunOnTheQuestLevel) {
  On("evr-look-createjoin");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
  ASSERT_EQ(cj::Install(root), 1);
  ASSERT_EQ(g_reg.size(), 2u);
  EXPECT_EQ(g_reg[0].type, evr::Symbol64("CR15UIPage2CR"));
  EXPECT_EQ(g_reg[1].type, evr::Symbol64("CTransformCR"));
  for (const Entry& e : g_reg) EXPECT_EQ(e.name, lvl);
  for (const char* cls : {"CR15UIPage2CR", "CTransformCR"}) {
    const Bytes in = Level(cls);
    ASSERT_FALSE(in.empty()) << "real Quest table missing: " << cls;
    bool served = true;
    EXPECT_EQ(Serve(evr::Symbol64(cls), lvl, in, &served), in);
    EXPECT_FALSE(served);
  }
}

TEST_F(CreateJoin, StageBAddsBothCardsToTheThreeQuestHomePages) {
  On("evr-on-createjoin");
  ASSERT_EQ(cj::Install(root), 2);
  const Bytes in = Level("CR15UIPage2CR");
  ASSERT_EQ(in.size(), 81160u);
  bool served = false;
  const Bytes out = Serve(evr::Symbol64("CR15UIPage2CR"), lvl, in, &served);
  ASSERT_TRUE(served);
  EXPECT_EQ(out.size(), 81160u + 3 * 2 * (472 + 16 + 3 * 72));
  std::vector<evr_menu_page::Page> before, after;
  ASSERT_TRUE(evr_menu_page::Decode(in, &before));
  ASSERT_TRUE(evr_menu_page::Decode(out, &after));
  ASSERT_EQ(after.size(), before.size());
  int changed = 0;
  for (std::size_t i = 0; i < after.size(); ++i) {
    if (after[i].elements == before[i].elements) continue;
    ++changed;
    EXPECT_TRUE(i == 24 || i == 26 || i == 27) << i;
    EXPECT_EQ(after[i].elements, before[i].elements + 2);
    EXPECT_EQ(after[i].owners[after[i].elements - 2], cj::kCreateCard);
    EXPECT_EQ(after[i].owners[after[i].elements - 1], cj::kJoinCard);
  }
  EXPECT_EQ(changed, 3);
}

TEST_F(CreateJoin, StageBSwapsPlayAndJoinOnTheQuestTransforms) {
  On("evr-on-createjoin");
  ASSERT_EQ(cj::Install(root), 2);
  const Bytes in = Level("CTransformCR");
  bool served = false;
  const Bytes out = Serve(evr::Symbol64("CTransformCR"), lvl, in, &served);
  ASSERT_TRUE(served);
  ASSERT_EQ(out.size(), in.size());
  EXPECT_EQ(Pose(out, cj::kPlayCard), Pose(in, cj::kJoinCard));
  EXPECT_EQ(Pose(out, cj::kJoinCard), Pose(in, cj::kPlayCard));
  // 0.10.4: TUTORIALS and CREATE GAME trade places too (PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS).
  EXPECT_EQ(Pose(out, cj::kCreateCard), Pose(in, cj::kTutorialsCard));
  EXPECT_EQ(Pose(out, cj::kTutorialsCard), Pose(in, cj::kCreateCard));
  EXPECT_NE(Pose(in, cj::kCreateCard), Pose(in, cj::kTutorialsCard));
  // The PC level name matches nothing registered.
  Serve(evr::Symbol64("CTransformCR"), 0xAC360E41E4EDE056ULL, in, &served);
  EXPECT_FALSE(served);
}

TEST_F(CreateJoin, AnAlreadyEditedPageIsLeftAlone) {
  On("evr-on-createjoin");
  ASSERT_EQ(cj::Install(root), 2);
  bool served = false;
  const Bytes once = Serve(evr::Symbol64("CR15UIPage2CR"), lvl, Level("CR15UIPage2CR"), &served);
  ASSERT_TRUE(served);
  const Bytes twice = Serve(evr::Symbol64("CR15UIPage2CR"), lvl, once, &served);
  EXPECT_FALSE(served);
  EXPECT_EQ(twice, once);
}
