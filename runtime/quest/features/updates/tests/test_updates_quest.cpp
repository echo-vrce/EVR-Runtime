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
#include <map>
#include <string>
#include <vector>

#include "evr/events.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/actors/actors_quest.h"
#include "features/actors/tests/fake_spaces.h"
#include "features/resources/resources_core.h"
#include "features/updates/updates_quest.h"
#include "features/updates/updates_status.h"
#include "updates/news_texture.h"
#include "updates/offer_art.h"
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

static evr::ResourceTransform g_picture;
static std::map<std::uint32_t, std::pair<evr::ResourceTransform, void*>> g_offered;  // by buffer
bool evr::quest::resources::RegisterQuestTransform(std::uint64_t, std::uint64_t name, std::uint32_t index, ResourceTransform fn,
                                                   void* user, const char*) {
  if (name == evr_offer_art::kOfferTexture) return g_offered[index] = {fn, user}, true;
  EXPECT_EQ(name, evr::Symbol64("ui_mnu_news_latest"));
  EXPECT_EQ(index, 1u);
  g_picture = fn;
  return true;
}

// ---- stand-in loader ----
static std::string g_json;
static int g_start, g_skip, g_relaunch;
static std::size_t Status(char* b, std::size_t cap) {
  if (g_json.size() <= cap) std::memcpy(b, g_json.data(), g_json.size());
  return g_json.size();
}
static int Start() { return ++g_start, 0; }
static int Skip() { return ++g_skip, 0; }
static int Relaunch() { return ++g_relaunch, 0; }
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
    char t[] = "tmp/evru1XXXXXX";
    root = mkdtemp(t);
    uq::ResetForTests();
    evr::quest::actors::ResetForTests();
    uq::SetSynchronousForTests(true);
    g_reg.clear();
    g_json = kOffer;
    g_start = g_skip = g_relaunch = 0;
  }
  void TearDown() override {
    for (const char* f : {"/evr-on-updates", "/evr-off-updates", "/evr-look-updates"}) unlink((root + f).c_str());
    rmdir(root.c_str());
  }
  void On(const char* f) { std::fclose(std::fopen((root + "/" + f).c_str(), "w")); }
  int Install() {
    uq::Loader l;
    l.status = Status, l.start = Start, l.skip = Skip, l.relaunch = Relaunch;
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
  EXPECT_EQ(g_start + g_skip + g_relaunch, 0);
}

std::map<std::uint64_t, std::string> g_written;
int g_writes = 0;
bool Write(std::uint64_t actor, std::uint64_t item, const std::string& text) {
  EXPECT_EQ(actor, 0x777CF8CEEC9BFD21ULL);  // the card is never written, it may not be loaded
  g_written[item] = text;
  return ++g_writes, true;
}

TEST_F(Updates, OpenPanelFollowsTheDownload) {
  On("evr-on-updates");
  ASSERT_EQ(Install(), 2);
  uq::UseTextWriter(&Write);
  g_written.clear();
  g_writes = 0;
  const auto frames = [] { for (int i = 0; i < 20; ++i) uq::OnFrame(); };
  const auto percent = [](int p) {
    g_json = R"({"state":"downloading","version":"0.10.12","done":)" + std::to_string(p * 1000) + R"(,"total":100000})";
  };
  percent(10);
  frames();
  EXPECT_EQ(g_writes, 0);  // closed: nothing is written
  Send("evt_news_info_clicked");
  frames();
  EXPECT_EQ(g_written[evr::Symbol64("righttext")], "DOWNLOADING 10%");
  // The pop-up's script writes its news line past FilterText, some frames after the open event: ours comes back.
  g_written[evr::Symbol64("bodytext1")] = "Check out the Echo VR Mission Logs";
  frames();
  EXPECT_EQ(g_written[evr::Symbol64("bodytext1")].rfind("10%", 0), 0u) << g_written[evr::Symbol64("bodytext1")];
  for (int i = 0; i < 10; ++i) frames();
  const int before = g_writes;
  frames();
  EXPECT_EQ(g_writes, before);  // later, unchanged texts are not written again
  percent(55);
  frames();
  EXPECT_EQ(g_written[evr::Symbol64("righttext")], "DOWNLOADING 55%");
  g_json = R"({"state":"staged","version":"0.10.12","relaunch":true})";
  frames();
  EXPECT_EQ(g_written[evr::Symbol64("righttext")], "RESTART NOW");
  Send("evt_left_btn_clicked");  // LATER closes it
  g_written.clear();
  percent(1);
  frames();
  EXPECT_TRUE(g_written.empty());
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

TEST_F(Updates, StageBTexts) {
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
}

// ---- the menu: the card, the relay and the pop-up in a loaded space ----
constexpr std::uint64_t kPopup = 0x777CF8CEEC9BFD21ULL, kRelay = 0x08324E714B4A21AAULL;
std::vector<std::string> g_game;  // what the feature did to it
bool g_answers = false;           // the home page is up: it opens the pop-up, whose script writes its texts
void Enable(void*, std::uint64_t ident) { g_game.push_back("on " + std::to_string(ident & 0xFFFF)); }
void Disable(void*, std::uint64_t ident) { g_game.push_back("off " + std::to_string(ident & 0xFFFF)); }
void SendToGame(void* space, const void* event, std::uint32_t) {
  std::uint64_t ev[5];
  std::memcpy(ev, event, sizeof ev);
  const evr::quest::actors::EventScope scope;
  scope.Dispatch(reinterpret_cast<std::uint64_t>(space), reinterpret_cast<std::uint64_t>(ev));
  EXPECT_EQ(ev[1], 77u);  // the space's id
  EXPECT_EQ(evr::EventSender(reinterpret_cast<std::uint64_t>(space), reinterpret_cast<std::uint64_t>(ev)), kRelay);
  g_game.push_back("open");
  if (g_answers) uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH");
}

class UpdatesMenu : public Updates {
 protected:
  fake::Space menu{{1, ul::kCard, kPopup, kRelay, 5}, 77};
  fake::Game game{&menu};
  void SetUp() override {
    Updates::SetUp();
    g_game.clear();
    g_answers = false;
    evr::quest::actors::InstallAt({&Enable, &Disable, &SendToGame});
    evr::quest::actors::OnFrame(game.game.data());
    ASSERT_EQ(Install(), 2);
  }
  void Frames(int n) { for (int i = 0; i < n; ++i) uq::OnFrame(); }
  std::uint64_t From(std::uint16_t index, const char* name) {
    std::uint64_t ev[5] = {evr::Symbol64(name), 77, evr::SenderWord(index), 0, ~0ULL};
    uq::OnComponentEvent(menu.at(), reinterpret_cast<std::uint64_t>(ev));
    return ev[0];
  }
  using Log = std::vector<std::string>;
};

TEST_F(UpdatesMenu, NoUpdateHidesTheCardAndOpensNothing) {
  for (const char* none : {R"({"state":"checking"})", R"({"state":"none"})", R"({"state":"none","error":"network: x"})"}) {
    g_json = none;
    Frames(400);
  }
  EXPECT_EQ(g_game, (Log{"off 1"}));
}

TEST_F(UpdatesMenu, AnUpdateShowsTheCardAndOpensThePanelOnce) {
  g_answers = true;
  g_json = R"({"state":"checking"})";
  Frames(300);
  EXPECT_EQ(g_game, (Log{"off 1"}));
  g_json = kOffer;
  Frames(2000);
  EXPECT_EQ(g_game, (Log{"off 1", "on 1", "open"}));
}

TEST_F(UpdatesMenu, OpensAgainOnlyWhileNothingAnswered) {
  Frames(500);
  EXPECT_EQ(g_game, (Log{"on 1", "open", "open"}));
  From(2, "evt_right_btn_clicked");  // it was open after all, and the player clicked
  Frames(3000);
  EXPECT_EQ(g_game.size(), 3u);
}

TEST_F(UpdatesMenu, GivesUpOpeningAfterFiveTries) {
  Frames(5000);
  EXPECT_EQ(g_game, (Log{"on 1", "open", "open", "open", "open", "open"}));
}

TEST_F(UpdatesMenu, ASkippedUpdateKeepsItsCardButDoesNotOpen) {
  g_json = R"({"state":"offer","version":"1.2.3","skipped":true})";
  Frames(1000);
  EXPECT_EQ(g_game, (Log{"on 1"}));
}

TEST_F(UpdatesMenu, HidesTheCardAgainWhenTheGameWakesIt) {
  g_json = R"({"state":"none"})";
  Frames(100);
  evr::quest::actors::AfterActor(menu.at(), evr::SenderWord(1), true);
  Frames(20);
  EXPECT_EQ(g_game, (Log{"off 1", "off 1"}));
}

TEST_F(UpdatesMenu, FollowsTheMenuOverALevelChange) {
  g_json = R"({"state":"none"})";
  Frames(100);
  fake::Put(&game.game, evr::quest::actors::kSpaceCount, std::uint64_t{0});  // in a match
  Frames(100);
  EXPECT_EQ(g_game.size(), 1u);
  fake::Put(&game.game, evr::quest::actors::kSpaceCount, std::uint64_t{1});  // back: a fresh menu, the card on again
  Frames(100);
  EXPECT_EQ(g_game, (Log{"off 1", "off 1"}));
}

TEST_F(UpdatesMenu, OnlyTheNewsPopupsButtonsAreOurs) {
  From(3, "evt_news_info_clicked");
  EXPECT_EQ(From(4, "evt_left_btn_clicked"), evr::Symbol64("evt_left_btn_clicked"));  // another pop-up, ours still open
  EXPECT_EQ(From(4, "evt_right_btn_clicked"), evr::Symbol64("evt_right_btn_clicked"));
  EXPECT_EQ(g_start + g_skip, 0);
  EXPECT_EQ(From(2, "evt_right_btn_clicked"), evr::Symbol64("evt_evr_updates_handled"));
  EXPECT_EQ(g_start, 1);
}

std::vector<std::string> g_cardTexts;
TEST_F(UpdatesMenu, ALateOfferRenamesTheCard) {
  g_cardTexts.clear();
  uq::UseTextWriter([](std::uint64_t actor, std::uint64_t, const std::string& t) {
    if (actor == ul::kCard) g_cardTexts.push_back(t);
    return true;
  });
  g_json = R"({"state":"checking"})";
  Frames(50);
  g_json = kOffer;
  Frames(200);
  EXPECT_EQ(g_cardTexts, (Log{"UPDATE"}));
}

std::string g_file;
TEST_F(Updates, TheReleasesPicture) {
  g_file = root + "/news.astc";
  uq::Loader l;
  l.status = Status, l.start = Start, l.skip = Skip, l.relaunch = Relaunch;
  l.find = [](const char* name, char* out, std::size_t n) -> std::size_t {
    EXPECT_STREQ(name, "news/ui_mnu_news_latest.astc");
    if (g_file.size() < n) std::memcpy(out, g_file.c_str(), g_file.size() + 1);
    return g_file.size();
  };
  for (const std::size_t size : {std::size_t{0}, std::size_t{100}, evr_news::kQuestBytes + 1, evr_news::kQuestBytes}) {
    uq::ResetForTests();
    evr::quest::actors::ResetForTests();
    g_picture = nullptr;
    if (size) std::ofstream(g_file, std::ios::binary) << std::string(size, 'x');
    uq::Install(root, &l);
    EXPECT_EQ(g_picture != nullptr, size == evr_news::kQuestBytes) << size;
  }
  const void* out = nullptr;
  std::uint64_t n = 0;
  EXPECT_FALSE(g_picture(nullptr, 5, &out, &n, nullptr));
  EXPECT_TRUE(g_picture(nullptr, evr_news::kQuestBytes, &out, &n, nullptr));
  EXPECT_EQ(n, evr_news::kQuestBytes);
  unlink(g_file.c_str());
}

std::vector<std::string> g_urls;
std::string g_body;
TEST_F(UpdatesMenu, ThePopupShowsTheOfferedReleasesPoster) {
  const std::uint64_t popup = evr_offer_art::kPopupPicture;
  for (const std::size_t size : {std::size_t{0}, evr_news::kQuestBytes}) {
    uq::ResetForTests();
    g_urls.clear();
    g_offered.clear();
    g_body.assign(size, 'p');
    uq::UseDownloader([](const std::string& url, std::size_t) { return g_urls.push_back(url), g_body; });
    ASSERT_EQ(Install(), 2);
    g_json = R"({"state":"offer","version":"0.11.16","title":"EVR-Runtime v0.11.16-beta"})";
    Frames(100);  // before the panel opens by itself
    EXPECT_EQ(g_urls, (Log{std::string(evr_offer_art::kReleases) + "/v0.11.16-beta/quest__news__ui_mnu_news_latest.astc"}));
    EXPECT_EQ(uq::PictureFor(popup, 7), 7u);  // not open
    From(3, "evt_news_info_clicked");
    EXPECT_EQ(uq::PictureFor(popup, 7), size ? evr_offer_art::kOfferTexture : evr_offer_art::kStockTexture);
    EXPECT_EQ(uq::PictureFor(8, 7), 7u);
    ASSERT_EQ(g_offered.size(), 2u);
    const void* out = nullptr;
    std::uint64_t n = 0;
    for (const auto& [buffer, t] : g_offered) {
      EXPECT_EQ(t.first(nullptr, 1, &out, &n, t.second), size != 0);
      if (size) EXPECT_EQ(n, buffer == 0 ? 248u : evr_news::kQuestBytes);
    }
    From(2, "evt_left_btn_clicked");
    EXPECT_EQ(uq::PictureFor(popup, 7), 7u);
  }
}

TEST_F(Updates, MissingLoaderKeepsStockTexts) {
  On("evr-on-updates");
  uq::Loader none;
  EXPECT_EQ(uq::Install(root, &none), 2);
  EXPECT_EQ(g_reg.size(), 3u);
  uq::OnFrame();
  EXPECT_EQ(uq::FilterText(evr::Symbol64("headertext"), "SELF-GOALING PATCH"), nullptr);
}
