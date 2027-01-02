// Tests of the regions feature on Quest: the reply reading, the table edit (a table shaped like the wizard's, as
// runtime/tests/menu/test_region_labels.cpp builds it), the gates, and the requests against a stand-in Atlas (a
// transport of our own; the container runs with --network none). Stand-ins defined here: the resources registry,
// evr::ReadFile and evr::Http (the latter must never be reached: every test passes its own transport).
#include <gtest/gtest.h>
#include <stdlib.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "evr/core.h"
#include "evr/resources.h"
#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_logic.h"
#include "features/regions/regions_pins.h"
#include "features/regions/regions_quest.h"
#include "platform/platform.h"

namespace rg = evr::quest::regions;
using Bytes = std::vector<std::uint8_t>;

static evr::ResourceTransform g_fn = nullptr;
static std::uint64_t g_type = 0, g_name = 0;
bool evr::RegisterResourceTransform(std::uint64_t type, std::uint64_t name, ResourceTransform fn, void*, const char*) {
  g_type = type;
  g_name = name;
  g_fn = fn;
  return true;
}
bool evr::RegisterResourceOverride(std::uint64_t, std::uint64_t, const void*, std::size_t, const char*) { return false; }
std::string evr::ReadFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}
static int g_realHttp = 0;
evr::HttpReply evr::Http(const char*, const std::string&, const std::string&, const std::string&, std::size_t) {
  ++g_realHttp;
  return {};
}
int RealHttpCallsForTest() { return g_realHttp; }  // test_guild_row_quest.cpp checks it too

static const char* const kStock[] = {"US EAST", "US CENTRAL NORTH", "EU WEST", "ASIA SOUTH", "US WEST",
                                     "US CENTRAL SOUTH", "US EAST", "AUSTRALIA", "JAPAN", "EU CENTRAL", "LATIN AMERICA"};
static Bytes MakeTable() {  // the same shape as test_region_labels.cpp's
  std::vector<std::uint64_t> keys{evr_regions::kTableFirstKey};
  std::vector<std::string> texts{"ADVANCED"};
  for (std::size_t i = 0; i < evr_regions::kRegionCount; ++i) {
    keys.push_back(evr_regions::kRegionKeys[i]);
    texts.push_back(kStock[i]);
  }
  while (keys.size() < evr_regions::kTableCount) {
    keys.push_back(0x7000000000000000ULL + keys.size());
    texts.push_back("OTHER " + std::to_string(keys.size()));
  }
  Bytes t;
  auto put32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) t.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
  auto put64 = [&](std::uint64_t v) { for (int i = 0; i < 8; ++i) t.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
  put32(evr_regions::kTableCount);
  for (auto k : keys) put64(k);
  put32(evr_regions::kTableCount);
  std::uint32_t at = 0;
  for (const auto& s : texts) {
    put32(at);
    at += static_cast<std::uint32_t>(s.size() + 1);
  }
  put32(at);
  for (const auto& s : texts) t.insert(t.end(), s.c_str(), s.c_str() + s.size() + 1);
  return t;
}
static std::string Text(const Bytes& t, std::uint64_t key) {
  const evr_regions::Layout l = evr_regions::Parse(t.data(), t.size());
  const int i = evr_regions::KeyIndex(t.data(), l, key);
  return reinterpret_cast<const char*>(t.data() + l.poolAt + evr_regions::Read32(t.data() + l.offsetsAt + std::size_t(i) * 4));
}
// What the registry would hand the game for one load of the table.
static Bytes Load(const Bytes& in, bool* served) {
  const void* out = nullptr;
  std::uint64_t n = 0;
  *served = g_fn != nullptr && g_fn(in.data(), in.size(), &out, &n, nullptr);
  return *served ? Bytes(static_cast<const std::uint8_t*>(out), static_cast<const std::uint8_t*>(out) + n) : in;
}

static const char kRegions[] = R"([
  {"code":"gb-eng-london","location":"London, ENG, GB","total":2,"ping_min_ms":40},
  {"code":"default","location":"","total":9,"ping_min_ms":1},
  {"code":"us-tx-dallas","location":"","total":1,"ping_min_ms":20},
  {"code":"de-he-frankfurt","location":"Frankfurt, HE, DE","total":0,"ping_min_ms":5},
  {"code":"gb-eng-london2","location":"London, ENG, GB","total":1,"ping_min_ms":90}])";
static const char kGuilds[] = R"({"active":"g2","guilds":[{"id":"g1","name":"One"},{"id":"g2","name":"Main"}]})";

TEST(RegionsLogic, ReadsAtlasRegionsBestPingFirstThenAuto) {
  rg::Live live;
  ASSERT_TRUE(rg::ReadRegions(kRegions, &live));
  EXPECT_EQ(live.labels, (std::vector<std::string>{"US Dallas", "GB London", "AUTO"}));
  EXPECT_EQ(live.codes.at("usdallas"), "us-tx-dallas");
  EXPECT_EQ(live.codes.at("gblondon"), "gb-eng-london");  // two codes, one name: the closer one
  EXPECT_EQ(live.codes.at("auto"), "default");
  EXPECT_FALSE(rg::ReadRegions("{}", &live));
  EXPECT_FALSE(rg::ReadRegions("", &live));
  EXPECT_EQ(live.labels.size(), 3u);  // untouched by a bad reply
}

TEST(RegionsLogic, RequestCarriesTheGuildOnlyWhenPicked) {
  EXPECT_EQ(rg::RegionsRequest(""), R"({"experience":"social"})");
  EXPECT_EQ(rg::RegionsRequest("g1"), R"({"experience":"social","group_id":"g1"})");
}

TEST(RegionsLogic, EditsOnlyTheStockWizardTable) {
  rg::Live live;
  ASSERT_TRUE(rg::ReadRegions(kRegions, &live));
  const Bytes t = MakeTable();
  Bytes out;
  std::vector<std::string> written;
  std::map<std::string, std::string> codes;
  ASSERT_TRUE(rg::EditTable(t.data(), t.size(), live, &out, &written, &codes));
  ASSERT_EQ(out.size(), t.size());
  for (auto key : evr_regions::kRegionKeys) {
    const std::string s = Text(out, key);
    EXPECT_TRUE(s == "US Dallas" || s == "GB London" || s == "AUTO") << s;
  }
  EXPECT_EQ(Text(out, evr_regions::kTableFirstKey), "ADVANCED");
  EXPECT_EQ(codes.at("gblondon"), "gb-eng-london");
  // Already edited (no stock slots), cut short, or not the table: refused.
  EXPECT_FALSE(rg::EditTable(out.data(), out.size(), live, &out, &written, &codes));
  EXPECT_FALSE(rg::EditTable(t.data(), t.size() - 1, live, &out, &written, &codes));
  Bytes other = t;
  other[4] ^= 1;
  EXPECT_FALSE(rg::EditTable(other.data(), other.size(), live, &out, &written, &codes));
}

class Regions : public ::testing::Test {
 protected:
  std::string root;
  std::vector<std::string> urls, bodies, bearers;
  evr::quest::invite::HttpFn atlas = [this](const char* m, const std::string& u, const std::string& bearer,
                                            const std::string& body, std::size_t) {
    urls.push_back(std::string(m) + " " + u);
    bodies.push_back(body);
    bearers.push_back(bearer);
    evr::HttpReply r;
    r.ok = true;
    r.status = 200;
    r.body = u.find("invite/guilds") != std::string::npos ? kGuilds : kRegions;
    return r;
  };
  void SetUp() override {
    char tmpl[] = "tmp/evr_regions_XXXXXX";
    root = mkdtemp(tmpl);
    rg::ResetForTests();
  }
  void TearDown() override {
    for (const char* f : {"evr-on-regions", "evr-off-regions", "evr-look-regions", "evr-invite-service"}) unlink((root + "/" + f).c_str());
    rmdir(root.c_str());
  }
  void Put(const char* f, const char* text = "") { std::ofstream(root + "/" + f) << text; }
};

TEST_F(Regions, OffByFileRegistersNothingNew) {
  Put("evr-off-regions");
  EXPECT_EQ(rg::InstallWith(root, atlas, false), 0);
}

TEST_F(Regions, StageALooksOnlyAndSendsNothing) {
  Put("evr-look-regions");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
  Put("evr-invite-service", "http://127.0.0.1:9\n");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 1);
  EXPECT_EQ(g_type, rg::kTableType);
  EXPECT_EQ(g_type, 0x1f081c92d7eea2e1ULL);  // Symbol64("CLanguageTableResource"), the class LocalizedText asks for
  EXPECT_EQ(g_name, rg::kWizardTable);
  EXPECT_FALSE(rg::RefreshOnce());
  EXPECT_EQ(rg::RequestsForTest(), 0);
  EXPECT_TRUE(urls.empty());
  bool served = true;
  Load(MakeTable(), &served);
  EXPECT_FALSE(served);
}

TEST_F(Regions, StageBWithoutAddressOrTokenSendsNothing) {
  Put("evr-on-regions");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);  // no address file
  EXPECT_FALSE(rg::RefreshOnce());
  Put("evr-invite-service", "http://127.0.0.1:9\n");
  rg::ResetForTests();  // drops the token source
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  EXPECT_FALSE(rg::RefreshOnce());
  EXPECT_EQ(rg::RequestsForTest(), 0);
  EXPECT_TRUE(urls.empty());
  EXPECT_EQ(g_realHttp, 0);
}

// Lane B14: one address for every feature. Without evr-invite-service the base is features/social's; with it, the file.
TEST_F(Regions, BaseFromSocialUnlessOwnFileExists) {
  Put("evr-on-regions");
  rg::SetTokenSource([] { return std::string("tok-social"); });
  rg::SetBaseSource([] { return std::string("http://127.0.0.1:7"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  ASSERT_TRUE(rg::RefreshOnce());
  ASSERT_GE(urls.size(), 1u);
  EXPECT_EQ(urls[0], "POST http://127.0.0.1:7/v2/rpc/invite/guilds?unwrap");
  EXPECT_EQ(bearers[0], "tok-social");
  urls.clear();
  Put("evr-invite-service", "http://127.0.0.1:9\n");
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  ASSERT_TRUE(rg::RefreshOnce());
  ASSERT_GE(urls.size(), 1u);
  EXPECT_EQ(urls[0], "POST http://127.0.0.1:9/v2/rpc/invite/guilds?unwrap");
  EXPECT_EQ(g_realHttp, 0);
}

TEST_F(Regions, StageBAsksAtlasAndServesTheLiveLabels) {
  Put("evr-on-regions");
  Put("evr-invite-service", "http://127.0.0.1:9/\n");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  bool served = true;
  Load(MakeTable(), &served);  // loaded before Atlas answered: stock labels
  EXPECT_FALSE(served);
  ASSERT_TRUE(rg::RefreshOnce());
  ASSERT_EQ(urls.size(), 2u);
  EXPECT_EQ(urls[0], "POST http://127.0.0.1:9/v2/rpc/invite/guilds?unwrap");
  EXPECT_EQ(bodies[0], "{}");
  EXPECT_EQ(urls[1], "POST http://127.0.0.1:9/v2/rpc/invite/regions?unwrap");
  EXPECT_EQ(bodies[1], R"({"experience":"social"})");
  EXPECT_EQ(bearers[1], "tok");
  const auto guilds = rg::GuildsForTest();
  ASSERT_EQ(guilds.size(), 2u);
  EXPECT_EQ(guilds[0].id, "g2");  // the active (main) guild first
  EXPECT_EQ(rg::ChosenGuild(), "");
  const Bytes out = Load(MakeTable(), &served);
  ASSERT_TRUE(served);
  EXPECT_EQ(Text(out, evr_regions::kRegionKeys[0]), "US Dallas");
  EXPECT_EQ(rg::CodeForLabel("GB London"), "gb-eng-london");
  EXPECT_EQ(rg::CodeForLabel("auto"), "default");
  EXPECT_EQ(rg::CodeForLabel("US WEST"), "");  // a stock label is not ours
  EXPECT_EQ(g_realHttp, 0);
}

// The REAL Quest table (lane F4: package 2b47aab238f60515_0, 795 B, md5 de4d27f8...) through the feature's transform,
// and the resource U2 had keyed on (type 0x321319f39ee54ff6, 2338 B, first word 0).
static Bytes ReadBytes(const char* name) {
  std::ifstream f(std::string("runtime/quest/features/regions/tests/data/") + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(f), {});
}
TEST_F(Regions, RealQuestTableAcceptedAndEditedInPlace) {
  const Bytes t = ReadBytes("stock.langtable.073874ec44073724.bin");
  ASSERT_EQ(t.size(), 795u);
  const evr_regions::Layout l = evr_regions::Parse(t.data(), t.size());
  ASSERT_TRUE(l.ok);
  EXPECT_EQ(l.size, t.size());
  EXPECT_EQ(evr_regions::StockSlots(t.data(), l).size(), 11u);
  Put("evr-on-regions");
  Put("evr-invite-service", "http://127.0.0.1:9/\n");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  ASSERT_TRUE(rg::RefreshOnce());  // 3 labels: US Dallas, GB London, AUTO
  ASSERT_EQ(rg::LabelsForTest().size(), 3u);
  bool served = false;
  const Bytes out = Load(t, &served);
  ASSERT_TRUE(served);
  ASSERT_EQ(out.size(), 795u);
  const evr_regions::Layout lo = evr_regions::Parse(out.data(), out.size());
  ASSERT_TRUE(lo.ok);
  EXPECT_EQ(lo.size, out.size());
  for (auto key : evr_regions::kRegionKeys) {
    const std::string s = Text(out, key);
    EXPECT_TRUE(s == "US Dallas" || s == "GB London" || s == "AUTO") << s;
  }
  EXPECT_EQ(Text(out, evr_regions::kTableFirstKey), "ADVANCED");
  EXPECT_EQ(Text(out, evr_guild_row::kRowLabelKey), "AI DIFFICULTY");  // the rest of the table untouched
  // CodeForShownRegion: the SERVER REGION value the game looked up last, through the GUILD row's lookup observer.
  rg::ResetRowForTests();
  EXPECT_EQ(rg::CodeForShownRegion(), "");
  rg::OnLookup(rg::kWizardTable, evr_regions::kRegionKeys[0]);
  EXPECT_EQ(rg::CodeForShownRegion(), rg::CodeForLabel(Text(out, evr_regions::kRegionKeys[0])));
  EXPECT_NE(rg::CodeForShownRegion(), "");
  rg::OnLookup(0x1234, evr_regions::kRegionKeys[1]);  // another table: ignored
  EXPECT_EQ(rg::CodeForShownRegion(), rg::CodeForLabel(Text(out, evr_regions::kRegionKeys[0])));
  EXPECT_EQ(g_realHttp, 0);
}
TEST_F(Regions, TheWizardOptionResourceIsRefused) {
  const Bytes w = ReadBytes("stock.wizard.321319f39ee54ff6.bin");
  ASSERT_EQ(w.size(), 2338u);
  ASSERT_EQ(evr_regions::Read32(w.data()), 0u);  // first word 0: not a language table
  Put("evr-on-regions");
  Put("evr-invite-service", "http://127.0.0.1:9/\n");
  rg::SetTokenSource([] { return std::string("tok"); });
  ASSERT_EQ(rg::InstallWith(root, atlas, false), 2);
  ASSERT_TRUE(rg::RefreshOnce());
  bool served = true;
  const Bytes out = Load(w, &served);
  EXPECT_FALSE(served);
  EXPECT_EQ(out, w);
}
TEST(RegionsReply, ARowOfWrongTypesIsLeftOut) {
  rg::Live live;
  ASSERT_TRUE(rg::ReadRegions(R"([{"code":null,"total":1},{"code":"us-tx-dallas","total":2,"ping_min_ms":null},
      {"code":"gb-london","location":"London","total":1,"ping_min_ms":20}])", &live));
  EXPECT_EQ(live.labels.size(), 2u);  // London and AUTO
}
