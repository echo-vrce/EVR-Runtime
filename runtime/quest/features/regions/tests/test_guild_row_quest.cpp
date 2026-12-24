// Tests of the GUILD row on Quest (guild_row_quest.h) against a stand-in of the canvas calls (CanvasName, SetText) and
// a stand-in Atlas transport. Linked with test_regions.cpp, which defines the registry / ReadFile / Http stand-ins.
#include <gtest/gtest.h>
#include <stdlib.h>
#include <unistd.h>

#include <cstdint>
#include <fstream>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "features/regions/guild_hint.h"
#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_quest.h"
#include "menu/guild_row.h"

namespace rg = evr::quest::regions;
namespace gr = evr_guild_row;
int RealHttpCallsForTest();

namespace {

// Three canvases: the row's, the picker's, and any other canvas that has elements with the same ids.
char g_rowObj, g_pickerObj, g_otherObj;
void* const kRow = &g_rowObj;
void* const kPicker = &g_pickerObj;
void* const kOther = &g_otherObj;
std::vector<std::tuple<void*, std::uint32_t, std::string>> g_writes;

// Stands in for the game's name function (guild_row_hooks.cpp GameCanvasAsset = rg::CanvasAssetId, whose offsets
// test CanvasAsset.ReadsTheResourceNameNotTheGenericDataName checks on a stand-in of the Quest layout).
std::uint64_t StandinName(void* c) {
  if (c == kRow) return gr::kRowCanvas;
  if (c == kPicker) return gr::kPickerCanvas;
  return 0x5555555555555555ULL;
}
std::uint32_t StandinSetText(void* c, std::uint32_t id, const char* text) {
  g_writes.emplace_back(c, id, text);
  return 1;
}
std::uint64_t W(void* p) { return reinterpret_cast<std::uint64_t>(p); }

const char kNone[] = R"({"active":"","guilds":[]})";
const char kOne[] = R"({"active":"g1","guilds":[{"id":"g1","name":"Solo"}]})";
const char kSeveral[] =
    R"({"active":"g2","guilds":[{"id":"g1","name":"First"},{"id":"g2","name":"  Main Guild Long Name "},{"id":"g3","name":"Third"}]})";

class GuildRow : public ::testing::Test {
 protected:
  std::string root;
  std::string guilds = kNone;
  std::vector<std::string> urls, bodies;
  evr::quest::invite::HttpFn atlas = [this](const char* m, const std::string& u, const std::string&,
                                            const std::string& body, std::size_t) {
    urls.push_back(std::string(m) + " " + u);
    bodies.push_back(body);
    evr::HttpReply r;
    r.ok = true;
    r.status = 200;
    r.body = u.find("invite/guilds") != std::string::npos ? guilds : std::string(R"([{"code":"us-tx-dallas","location":"","total":1,"ping_min_ms":20}])");
    return r;
  };
  void SetUp() override {
    char tmpl[] = "tmp/evr_guildrow_XXXXXX";
    root = mkdtemp(tmpl);
    rg::ResetForTests();
    rg::ResetRowForTests();
    rg::SetCanvasCallsForTest(&StandinName, &StandinSetText);
    g_writes.clear();
  }
  void TearDown() override {
    for (const char* f : {"evr-on-regions", "evr-look-regions", "evr-invite-service"}) unlink((root + "/" + f).c_str());
    rmdir(root.c_str());
  }
  void Put(const char* f, const char* text = "") { std::ofstream(root + "/" + f) << text; }
  // Stage B with all three pieces (switch, address, token), one worker round against the stand-in Atlas.
  void Arm(const char* list) {
    guilds = list;
    Put("evr-on-regions");
    Put("evr-invite-service", "http://127.0.0.1:9/\n");
    rg::SetTokenSource([] { return std::string("tok"); });
    ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
    ASSERT_TRUE(rg::RefreshOnce());
  }
  // The game hides (on = 0) the AI row's elements: a game type with no AI.
  void HideAiRow(std::uint64_t expectOn) {
    for (std::uint32_t e : gr::kRowElements) EXPECT_EQ(rg::FilterEnable(W(kRow), e, 0), expectOn) << e;
    EXPECT_EQ(rg::FilterEnable(W(kPicker), gr::kPickerElement, 0), expectOn);
  }
  std::vector<std::tuple<void*, std::uint32_t, std::string>> Frame() {
    g_writes.clear();
    rg::OnRowFrame();
    return g_writes;
  }
};

using Writes = std::vector<std::tuple<void*, std::uint32_t, std::string>>;

TEST_F(GuildRow, StageAOnlyLooks) {
  Put("evr-look-regions");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
  guilds = kSeveral;
  Put("evr-invite-service", "http://127.0.0.1:9/\n");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 1);
  EXPECT_FALSE(rg::RefreshOnce());
  HideAiRow(0);  // passed through unchanged
  EXPECT_TRUE(Frame().empty());
  EXPECT_FALSE(rg::RowIsGuildForTest());
  EXPECT_EQ(rg::FilterText(0, gr::kStockHint), nullptr);
  EXPECT_EQ(rg::ChosenGuild(), "");
  EXPECT_TRUE(urls.empty());
}

TEST_F(GuildRow, TheGamesThreadsAskOnlyTheSourceThatNeverWaits) {
  Arm(kSeveral);
  static int waited, asked;
  waited = asked = 0;
  rg::SetTokenSource([] { return ++waited, std::string("tok"); });
  rg::SetTokenNow([] { return ++asked, std::string("tok"); });
  for (std::uint32_t e : gr::kRowElements) rg::FilterEnable(W(kRow), e, 0);
  EXPECT_GT(asked, 0);
  EXPECT_EQ(waited, 0);
}

TEST_F(GuildRow, StageBWithoutTokenOnlyLooks) {
  Put("evr-on-regions");
  Put("evr-invite-service", "http://127.0.0.1:9/\n");
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);  // no token source
  HideAiRow(0);
  rg::SetTokenSource([] { return std::string(); });  // a source with an empty token: still no
  HideAiRow(0);
  EXPECT_TRUE(Frame().empty());
  EXPECT_TRUE(urls.empty());
}

TEST_F(GuildRow, TypeWithAiKeepsTheStockRow) {
  Arm(kSeveral);
  for (std::uint32_t e : gr::kRowElements) EXPECT_EQ(rg::FilterEnable(W(kRow), e, 1), 1u);
  EXPECT_FALSE(rg::RowIsGuildForTest());
  EXPECT_TRUE(Frame().empty());
  EXPECT_EQ(rg::ChosenGuild(), "");
  EXPECT_EQ(rg::FilterText(0, gr::kStockHint), nullptr);
}

TEST_F(GuildRow, OnlyTheRowElementsAreForcedVisible) {
  Arm(kOne);
  EXPECT_EQ(rg::FilterEnable(W(kOther), gr::kRowElements[0], 0), 0u);  // same id, another canvas
  EXPECT_EQ(rg::FilterEnable(W(kRow), 50, 0), 0u);                      // another element of the row canvas
  EXPECT_EQ(rg::FilterEnable(W(kPicker), gr::kRowElements[1], 0), 0u);  // a row id on the picker canvas
  EXPECT_EQ(rg::FilterEnable(W(kRow), gr::kPickerElement, 0), 0u);      // the picker id on the row canvas
  EXPECT_FALSE(rg::RowIsGuildForTest());
  EXPECT_TRUE(Frame().empty());
}

TEST_F(GuildRow, NoAiNoGuildsShowsMainGuild) {
  Arm(kNone);
  HideAiRow(1);
  EXPECT_TRUE(rg::RowIsGuildForTest());
  EXPECT_EQ(Frame(), (Writes{{kRow, gr::kLabelElement, "GUILD"}, {kRow, gr::kValueElement, "MAIN GUILD"}}));
  EXPECT_TRUE(Frame().empty());  // written once until something changes
  EXPECT_EQ(rg::ChosenGuild(), "");  // no list: Atlas uses the main guild
  EXPECT_STREQ(rg::FilterText(0, gr::kStockHint), gr::kHint);
  EXPECT_EQ(rg::FilterText(0, "SERVER REGION"), nullptr);
}

TEST_F(GuildRow, NoAiOneGuild) {
  Arm(kOne);
  HideAiRow(1);
  EXPECT_EQ(Frame(), (Writes{{kRow, gr::kLabelElement, "GUILD"}, {kRow, gr::kValueElement, "Solo"}}));
  EXPECT_EQ(rg::ChosenGuild(), "g1");
}

TEST_F(GuildRow, NoAiSeveralGuildsMainFirst) {
  Arm(kSeveral);
  HideAiRow(1);
  EXPECT_EQ(Frame(), (Writes{{kRow, gr::kLabelElement, "GUILD"}, {kRow, gr::kValueElement, gr::Shown("Main Guild Long Name")}}));
  EXPECT_EQ(rg::ChosenGuild(), "g2");
  // The next worker round asks for the picked guild's regions (only the stand-in Atlas is ever asked).
  ASSERT_TRUE(rg::RefreshOnce());
  EXPECT_EQ(bodies.back(), R"({"experience":"social","group_id":"g2"})");
  for (const std::string& u : urls) EXPECT_EQ(u.rfind("POST http://127.0.0.1:9/v2/rpc/invite/", 0), 0u) << u;
  EXPECT_EQ(RealHttpCallsForTest(), 0);
  // The type changes to one with AI: the stock row again, no guild sent, the hint back to stock.
  for (std::uint32_t e : gr::kRowElements) EXPECT_EQ(rg::FilterEnable(W(kRow), e, 1), 1u);
  EXPECT_EQ(rg::ChosenGuild(), "");
  EXPECT_EQ(rg::FilterText(0, gr::kStockHint), nullptr);
}

TEST_F(GuildRow, RightArrowStepsToTheNextGuild) {
  Arm(kSeveral);
  HideAiRow(1);
  Frame();
  EXPECT_EQ(rg::FilterEnable(W(kRow), gr::kRightArrowHover, 1), 1u);  // hover shown: not a click yet
  EXPECT_EQ(rg::RowPickForTest(), 0);
  rg::FilterEnable(W(kRow), gr::kRightArrowHover, 1);  // shown again while shown: a click
  EXPECT_EQ(rg::RowPickForTest(), 1);
  EXPECT_EQ(rg::ChosenGuild(), "g1");  // main g2 first, then g1, g3 in Atlas's order
  EXPECT_EQ(Frame(), (Writes{{kRow, gr::kLabelElement, "GUILD"}, {kRow, gr::kValueElement, "First"}}));
}

// Lane B13: the canvas test's name in the game is the canvas's ASSET id, *(*(canvas+8)+0x38), not CanvasName()'s
// *(*(res+0x70)) (the generic "canvas" every canvas data starts with). A stand-in of the Quest layout: a canvas whose
// +8 is its resource, a resource whose +0x38 is the asset id and whose +0x70 points at data starting with "canvas".
TEST(CanvasAsset, ReadsTheResourceNameNotTheGenericDataName) {
  constexpr std::uint64_t kGenericCanvas = 0x41d2c43c1435060dULL;  // echo-symbols: "canvas"
  std::uint64_t data[4] = {kGenericCanvas, 0, 0, 0};
  std::uint64_t res[32] = {};
  res[rg::kResourceNameOffset / 8] = gr::kRowCanvas;
  res[0x70 / 8] = reinterpret_cast<std::uint64_t>(data);
  std::uint64_t canvas[8] = {};
  canvas[rg::kCanvasResourceOffset / 8] = reinterpret_cast<std::uint64_t>(res);
  EXPECT_EQ(rg::CanvasAssetId(canvas), gr::kRowCanvas);
  std::uint64_t bare[8] = {};  // no resource yet
  EXPECT_EQ(rg::CanvasAssetId(bare), 0u);
  EXPECT_EQ(rg::CanvasAssetId(nullptr), 0u);
}

}  // namespace

// 0.10.6 (regions_pc.cpp NoteCreated / Frame / WriteRowTexts): after a create the GUILD texts are written again every
// 100 ms for 3 s, into the row and into the SHARE INVITE page (elements 23/24 of the picker canvas).
namespace {
long long g_now = 10000;
long long FakeNow() { return g_now; }
bool g_pickerReloaded = false;  // the picker canvas pointer no longer names the picker (a reloaded menu)
std::uint64_t ReloadName(void* c) { return (c == kPicker && g_pickerReloaded) ? 0x6666666666666666ULL : StandinName(c); }
Writes Row(const char* v) { return Writes{{kRow, gr::kLabelElement, "GUILD"}, {kRow, gr::kValueElement, v}}; }
Writes RowAndShare(const char* v) {
  Writes w = Row(v);
  w.emplace_back(kPicker, gr::kShareLabelElement, "GUILD");
  w.emplace_back(kPicker, gr::kShareValueElement, v);
  return w;
}
}  // namespace

TEST_F(GuildRow, CreateRewritesRowAndSharePageForThreeSeconds) {
  rg::SetClockForTest(&FakeNow);
  Arm(kOne);
  HideAiRow(1);
  EXPECT_EQ(Frame(), Row("Solo"));
  EXPECT_TRUE(Frame().empty());
  rg::NoteCreated();
  EXPECT_EQ(Frame(), RowAndShare("Solo"));
  EXPECT_TRUE(Frame().empty());  // not again within 100 ms
  g_now += 100;
  EXPECT_EQ(Frame(), RowAndShare("Solo"));
  g_now += 2799;  // 2899 ms after the create
  EXPECT_EQ(Frame(), RowAndShare("Solo"));
  g_now += 101;  // 3000 ms: the window is over
  EXPECT_TRUE(Frame().empty());
  rg::SetClockForTest(nullptr);
}

TEST_F(GuildRow, CreateWithTheAiRowWritesNothing) {
  rg::SetClockForTest(&FakeNow);
  Arm(kOne);
  for (std::uint32_t e : gr::kRowElements) EXPECT_EQ(rg::FilterEnable(W(kRow), e, 1), 1u);
  rg::NoteCreated();
  EXPECT_TRUE(Frame().empty());
  g_now += 100;
  EXPECT_TRUE(Frame().empty());
  rg::SetClockForTest(nullptr);
}

TEST_F(GuildRow, SharePageOfAReloadedMenuIsNotWritten) {
  rg::SetClockForTest(&FakeNow);
  rg::SetCanvasCallsForTest(&ReloadName, &StandinSetText);
  Arm(kOne);
  HideAiRow(1);
  Frame();
  g_pickerReloaded = true;
  rg::NoteCreated();
  EXPECT_EQ(Frame(), Row("Solo"));  // the row only
  g_pickerReloaded = false;
  rg::SetClockForTest(nullptr);
}

TEST_F(GuildRow, SetCanvasTextGuards) {
  EXPECT_FALSE(rg::SetCanvasText(nullptr, 7, "x"));
  EXPECT_FALSE(rg::SetCanvasText(kRow, 7, nullptr));
  EXPECT_TRUE(rg::SetCanvasText(kRow, 7, "x"));
  EXPECT_EQ(g_writes, (Writes{{kRow, 7u, "x"}}));
  rg::SetCanvasCallsForTest(&StandinName, nullptr);
  EXPECT_FALSE(rg::SetCanvasText(kRow, 7, "x"));
}
