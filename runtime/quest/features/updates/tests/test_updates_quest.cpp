// Tests of the UPDATES feature's Quest glue: the status reader, the stages, the level edits on the REAL Quest
// mnu_master_lowspec tables (directory in $EVR_U1_LEVELS; missing = failure, never a skip), the panel's buttons, the
// text filter. Stand-ins: the resources registry (this file defines evr::RegisterResourceTransform, chaining in
// registration order as features/resources does) and the loader's five exports.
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
#include "features/updates/updates_quest.h"
#include "features/updates/updates_status.h"
#include "updates/updates_level.h"

namespace uq = evr::quest::updates;
namespace up = evr_updates_panel;
namespace ul = evr_updates_level;
using Bytes = std::vector<std::uint8_t>;

// ---- stand-in registry ----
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
// The registry's walk: each matching transform on the previous output. *served = any transform served.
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

// ---- stand-in loader ----
static std::string g_json;
static int g_start, g_skip, g_relaunch, g_bootok;
static std::size_t Status(char* b, std::size_t cap) {
  if (g_json.size() <= cap) std::memcpy(b, g_json.data(), g_json.size());
  return g_json.size();
}
static int Start() { return ++g_start, 0; }
static int Skip() { return ++g_skip, 0; }
static int Relaunch() { return ++g_relaunch, 0; }
static int BootOk() { return ++g_bootok, 0; }
static const char* kOffer =
    R"({"state":"offer","version":"1.2.3","title":"","error":"","notes":["new maps","fixes"],"files":3,"bytes":1048576,"done":0,"total":0,"relaunch":true,"skipped":false})";

static Bytes Level(const char* cls) {
  const char* d = std::getenv("EVR_U1_LEVELS");
  if (d == nullptr) return {};
  std::ifstream f(std::string(d) + "/9f0d727d-54ba92c.mnu_master_lowspec." + cls + ".bin", std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(f), {});
}
static float F(const Bytes& b, std::size_t at) {
  float v;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}

class Updates : public ::testing::Test {
 protected:
  std::string root;
  void SetUp() override {
    char t[] = "/tmp/evru1XXXXXX";
    root = mkdtemp(t);
    uq::ResetForTests();
    uq::SetSynchronousForTests(true);
    g_reg.clear();
    g_json = kOffer;
    g_start = g_skip = g_relaunch = g_bootok = 0;
  }
  void TearDown() override {
    for (const char* f : {"/evr-on-updates", "/evr-off-updates", "/evr-look-updates"}) unlink((root + f).c_str());
    rmdir(root.c_str());
  }
  void On(const char* f) { std::fclose(std::fopen((root + "/" + f).c_str(), "w")); }
  int Install() {
    uq::Loader l;
    l.status = Status, l.start = Start, l.skip = Skip, l.relaunch = Relaunch, l.bootOk = BootOk;
    return uq::Install(root, &l);
  }
  std::uint64_t Send(const char* name) {
    std::uint64_t ev[5] = {evr::Symbol64(name), 1, 0x0000FFFFFFFF0003ULL, 0, ~0ULL};
    uq::OnComponentEvent(0x1000, reinterpret_cast<std::uint64_t>(ev));
    return ev[0];
  }
};

TEST(UpdatesStatus, ReadsEveryFieldThePcReads) {
  up::Status s;
  ASSERT_TRUE(uq::ParseStatus(kOffer, &s));
  EXPECT_EQ(s.state, up::State::kOffer);
  EXPECT_EQ(s.version, "1.2.3");
  ASSERT_EQ(s.notes.size(), 2u);
  EXPECT_EQ(s.notes[1], "fixes");
  EXPECT_EQ(s.files, 3u);
  EXPECT_EQ(s.bytes, 1048576u);
  EXPECT_TRUE(s.relaunch);
  EXPECT_FALSE(s.skipped);
}

TEST(UpdatesStatus, EscapesUnknownKeysAndWhitespace) {
  up::Status s;
  ASSERT_TRUE(uq::ParseStatus(" { \"x\" : {\"a\":[1,2.5,-3,{\"b\":null}]}, \"error\":\"a\\\"b\\u00e9\\n\", "
                              "\"state\":\"failed\" , \"y\":true } ",
                              &s));
  EXPECT_EQ(s.state, up::State::kFailed);
  EXPECT_EQ(s.error, "a\"b?\n");
}

TEST(UpdatesStatus, RefusesBrokenInputAndLeavesOutUntouched) {
  up::Status s;
  s.version = "keep";
  for (const char* bad : {"", "{", "{\"state\":}", "{\"files\":-1}", "{\"files\":1.5}", "{\"files\":99999999999999999999}",
                          "{\"notes\":[1]}", "{\"state\":\"offer\"} x", "{\"a\":\"\\q\"}", "[]"})
    EXPECT_FALSE(uq::ParseStatus(bad, &s)) << bad;
  EXPECT_EQ(s.version, "keep");
}

TEST_F(Updates, OffFileRegistersNothing) {
  On("evr-off-updates");
  EXPECT_EQ(Install(), 0);
  EXPECT_TRUE(g_reg.empty());
  EXPECT_EQ(uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH"), nullptr);
}

TEST_F(Updates, DefaultIsStageB) {  // no file at all: stage B (game/switches.h, 2026-12-21)
  EXPECT_EQ(Install(), 2);
}

TEST_F(Updates, StageARegistersQuestLevelDryRunsAndServesNothing) {
  On("evr-look-updates");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
  ASSERT_EQ(Install(), 1);
  ASSERT_EQ(g_reg.size(), 3u);
  for (const Entry& e : g_reg) EXPECT_EQ(e.name, evr::Symbol64("mnu_master_lowspec"));
  EXPECT_EQ(g_reg[0].type, evr::Symbol64("CR15PointerMeshCR"));
  for (const char* cls : {"CR15PointerMeshCR", "CTransformCR", "CActorDataResource"}) {
    const Bytes in = Level(cls);
    ASSERT_FALSE(in.empty()) << "real Quest table missing: " << cls;
    bool served = true;
    EXPECT_EQ(Serve(evr::Symbol64(cls), evr::Symbol64("mnu_master_lowspec"), in, &served), in);
    EXPECT_FALSE(served) << cls;
  }
}

TEST_F(Updates, StageBEditsTheRealQuestTables) {
  On("evr-on-updates");
  ASSERT_EQ(Install(), 2);
  const std::uint64_t lvl = evr::Symbol64("mnu_master_lowspec");
  bool served = false;
  const Bytes pm = Serve(evr::Symbol64("CR15PointerMeshCR"), lvl, Level("CR15PointerMeshCR"), &served);
  ASSERT_TRUE(served);
  std::size_t entry = 0, count = 0;
  ASSERT_TRUE(ul::detail::Flat(pm, &entry, &count));
  const auto card = ul::detail::EntriesOf(pm, entry, count, ul::kCard);
  ASSERT_EQ(card.size(), 1u);
  EXPECT_FLOAT_EQ(F(pm, card[0] + 32), 2.1f * 0.6f);
  EXPECT_FLOAT_EQ(F(pm, card[0] + 36), 1.05f * 0.6f);
  const Bytes tr = Serve(evr::Symbol64("CTransformCR"), lvl, Level("CTransformCR"), &served);
  ASSERT_TRUE(served);
  ASSERT_TRUE(ul::detail::Flat(tr, &entry, &count));
  const auto t = ul::detail::EntriesOf(tr, entry, count, ul::kCard);
  ASSERT_EQ(t.size(), 1u);
  EXPECT_FLOAT_EQ(F(tr, t[0] + 0x30), -3.6f);
  EXPECT_FLOAT_EQ(F(tr, t[0] + 0x34), 1.31f);
  const Bytes adIn = Level("CActorDataResource");
  const Bytes ad = Serve(evr::Symbol64("CActorDataResource"), lvl, adIn, &served);
  EXPECT_TRUE(served);
  EXPECT_EQ(ad.size(), adIn.size());
  EXPECT_NE(ad, adIn);
  // The PC level name matches nothing registered here.
  Serve(evr::Symbol64("CTransformCR"), 0xAC360E41E4EDE056ULL, Level("CTransformCR"), &served);
  EXPECT_FALSE(served);
}

TEST_F(Updates, StageANeverRewritesAndNeverCallsTheLoader) {
  On("evr-look-updates");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
  ASSERT_EQ(Install(), 1);
  EXPECT_EQ(Send("evt_news_info_clicked"), evr::Symbol64("evt_news_info_clicked"));
  EXPECT_EQ(Send("evt_left_btn_clicked"), evr::Symbol64("evt_left_btn_clicked"));
  Send("evt_news_info_clicked");
  EXPECT_EQ(Send("evt_right_btn_clicked"), evr::Symbol64("evt_right_btn_clicked"));
  EXPECT_EQ(uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH 3"), nullptr);
  for (int i = 0; i < 700; ++i) uq::OnFrame();
  EXPECT_EQ(g_start + g_skip + g_relaunch + g_bootok, 0);
}

TEST_F(Updates, StageBPanelButtons) {
  On("evr-on-updates");
  ASSERT_EQ(Install(), 2);
  // A right click with no panel open is someone else's pop-up: untouched.
  EXPECT_EQ(Send("evt_right_btn_clicked"), evr::Symbol64("evt_right_btn_clicked"));
  EXPECT_EQ(g_start, 0);
  Send("evt_news_info_clicked");
  EXPECT_EQ(Send("evt_left_btn_clicked"), evr::Symbol64("evt_right_btn_clicked"));  // SKIP closes like CONTINUE
  EXPECT_EQ(g_skip, 1);
  Send("evt_news_info_clicked");
  EXPECT_EQ(Send("evt_right_btn_clicked"), evr::Symbol64("evt_evr_updates_handled"));  // UPDATE keeps it open
  EXPECT_EQ(g_start, 1);
  g_json = R"({"state":"none"})";
  for (int i = 0; i < 20; ++i) uq::OnFrame();
  Send("evt_news_info_clicked");
  EXPECT_EQ(Send("evt_right_btn_clicked"), evr::Symbol64("evt_right_btn_clicked"));  // nothing to do: game closes it
  EXPECT_EQ(g_start, 1);
}

TEST_F(Updates, StageBTextsAndBootOk) {
  On("evr-on-updates");
  ASSERT_EQ(Install(), 2);
  const char* h = uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH 3");
  ASSERT_NE(h, nullptr);
  EXPECT_STREQ(h, "UPDATE 1.2.3");
  EXPECT_EQ(uq::FilterText(evr::Symbol64("headertext"), "SOMETHING ELSE"), nullptr);
  EXPECT_EQ(uq::FilterText(evr::Symbol64("lefttext"), "LEARN MORE"), nullptr);  // only while our panel is open
  EXPECT_EQ(uq::FilterText(evr::Symbol64("tooltip"), "Open the hyperlink"), nullptr);
  Send("evt_news_info_clicked");
  ASSERT_NE(uq::FilterText(evr::Symbol64("lefttext"), "LEARN MORE"), nullptr);
  EXPECT_STREQ(uq::FilterText(evr::Symbol64("lefttext"), "LEARN MORE"), "SKIP");
  EXPECT_STREQ(uq::FilterText(evr::Symbol64("righttext"), "CONTINUE"), "UPDATE");
  EXPECT_STREQ(uq::FilterText(evr::Symbol64("tooltip"), "Open the hyperlink"), "");
  for (int i = 0; i < 599; ++i) uq::OnFrame();
  EXPECT_EQ(g_bootok, 0);
  uq::OnFrame();
  EXPECT_EQ(g_bootok, 1);
}

TEST_F(Updates, MissingLoaderKeepsStockTexts) {
  On("evr-on-updates");
  uq::Loader none;
  EXPECT_EQ(uq::Install(root, &none), 2);
  EXPECT_EQ(g_reg.size(), 3u);
  uq::OnFrame();
  EXPECT_EQ(uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH"), nullptr);
}
