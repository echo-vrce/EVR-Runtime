// SEND LOGS without the game: which log lines go into an upload (logs/log_pick.h), what the popup says and how it is built
// (logs/logs_page.h), the button on the FRIENDS panel, and the whole click-to-upload way against a stand-in log server.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <thread>

#include <nlohmann/json.hpp>

#include "evr/actors.h"
#include "evr/core.h"
#include "evr/ui_text.h"
#include "friends/friends_level.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_profile.h"
#include "logs/log_pick.h"
#include "logs/log_trim.h"
#include "logs/logs.h"
#include "logs/logs_button.h"
#include "logs/logs_page.h"

namespace {

using namespace evr_logs;

// 2026-12-28 12:00:00
const std::int64_t kNoon = DayNumber(2026, 12, 28) * kDay + 12 * 3600;

TEST(LogPick, KeepsTheLastDaysOfTheRuntimeLog) {
  EXPECT_EQ(DayNumber(1970, 1, 1), 0);
  EXPECT_EQ(DayNumber(2026, 12, 28), 1798416000 / kDay);
  const std::string log =
      "10:00:00.000 I three days ago\r\n"   // 25th
      "13:00:00.000 I on the 25th\r\n"
      "09:00:00.000 I on the 26th\r\n"
      "13:00:00.000 I later on the 26th\r\n"
      "09:00:00.000 I on the 27th\r\n"
      "23:59:59.000 I late on the 27th\r\n"
      "08:00:00.000 I today\r\n";
  const std::string one = PickRuntime(log, false, kNoon - 3600, kNoon, 1);
  EXPECT_EQ(one, "23:59:59.000 I late on the 27th\n08:00:00.000 I today\n");
  const std::string two = PickRuntime(log, false, kNoon - 3600, kNoon, 2);
  EXPECT_EQ(two.rfind("13:00:00.000 I later on the 26th\n", 0), 0u) << two;
  const std::string three = PickRuntime(log, false, kNoon - 3600, kNoon, 3);
  EXPECT_EQ(three.rfind("13:00:00.000 I on the 25th\n", 0), 0u) << three;
  EXPECT_EQ(PickRuntime(log, false, kNoon - 5 * kDay, kNoon, 3), "") << "a log nobody wrote to for five days";
}

TEST(LogPick, TheDateLineShowsDaysNobodyPlayed) {
  const std::string log = "10:00:00.000 I " + DateLine(2026, 12, 20) + "\n10:00:01.000 I an old run\n11:00:00.000 I " +
                          DateLine(2026, 12, 28) + "\n11:00:01.000 I today\n";
  // Without the dates, 10:00:01 before 11:00:00 looks like the same day.
  const std::string got = PickRuntime(log, false, kNoon, kNoon, 3);
  EXPECT_EQ(got.find("an old run") == std::string::npos, true) << got;
  EXPECT_NE(got.find("today"), std::string::npos);
}

TEST(LogPick, ThreadsALittleOutOfOrderAreNoNewDay) {
  const std::string log = "11:00:00.500 I a\n11:00:00.400 I b\n11:00:00.600 I c\n";
  EXPECT_EQ(PickRuntime(log, false, kNoon, kNoon, 1), log);
}

TEST(LogPick, OnlyLogLinesGoIn) {
  const std::string log = std::string("half a line\n  indented under nothing\n") + "11:00:00.000 E crash \x01\xC3\xA4\ttab\n  rax=1  \n\n   \n" +
                          "MZ\x90 not a log line\n11:00:01.000 X no such level\n11:00:02.000 I\n11:00:03.000 I fine";
  EXPECT_EQ(PickRuntime(log, false, kNoon, kNoon, 1), "11:00:00.000 E crash ??? tab\n  rax=1\n11:00:03.000 I fine\n");
  EXPECT_EQ(PickRuntime("11:00:00.000 I cut\n11:00:01.000 I whole\n", true, kNoon, kNoon, 1), "11:00:01.000 I whole\n");
}

TEST(LogPick, PrivateThingsAreTakenOut) {
  const std::string got = PickRuntime("11:00:00.000 I GET https://g.example.com/x?token=abc password=hunter2 ip 81.2.3.4:6792 "
                                      "account=123456789012345678 vent 0x46AC4BD5DB5B21BD\n", false, kNoon, kNoon, 1);
  for (const char* secret : {"example", "abc", "hunter2", "81.2", "123456789012345678"}) EXPECT_EQ(got.find(secret), std::string::npos) << got;
  EXPECT_NE(got.find("0x46AC4BD5DB5B21BD"), std::string::npos) << "the game's names stay: " << got;
}

TEST(LogPick, TheNewestPartWhenItIsTooMuch) {
  std::string log;
  for (int i = 0; i < 2000; ++i) {
    char b[96];
    std::snprintf(b, sizeof b, "11:%02d:%02d.000 %s\n", i / 60, i % 60, i % 2 != 0 ? "I [EVR.PERF] frames" : "I [EVR.LOBBY] step");
    log += b;
  }
  const std::string got = PickRuntime(log, false, kNoon, kNoon, 1, 20000);
  EXPECT_LE(got.size(), 20000u);
  EXPECT_NE(got.find("11:33:18.000"), std::string::npos);
  EXPECT_EQ(got.find("[EVR.PERF]"), std::string::npos) << "the frame reports go first";
}

TEST(LogPick, TheLoaderLogHasItsOwnTimes) {
  const std::string log = "1798000000 old\n1798459190 channel: stable\n  why\nchannel1798459190 : two at once\n1798459200 boot ok\n";
  EXPECT_EQ(PickLoader(log, false, 1798459300, 1), "1798459190 channel: stable\n  why\n1798459200 boot ok\n");
  EXPECT_EQ(PickLoader(log, false, 1798459300 + 9 * kDay, 3), "");
}

TEST(LogPick, NoiseGoesFirstWhenItIsTooMuch) {
  std::string log = "11:00:00.000 E [EVR.HOOK] tmpr FAILED\n";
  for (int i = 0; i < 2000; ++i) log += "11:00:01.000 I [EVR.EVENT] seen symbol=1\n11:00:01.000 I [EVR.ACTOR] enable 1\n11:00:01.000 I [EVR.PERF] fps\n";
  EXPECT_EQ(PickRuntime(log, false, kNoon, kNoon, 1, 20000), "11:00:00.000 E [EVR.HOOK] tmpr FAILED\n");
  EXPECT_NE(PickRuntime(log, false, kNoon, kNoon, 1).find("[EVR.ACTOR]"), std::string::npos) << "there is room";
}

TEST(LogTrim, KeepsWholeLinesOfThreeDays) {
  const auto kept = [](const std::string& l, bool cut, std::int64_t changed) { return l.substr(KeepFrom(l, cut, changed, kNoon)); };
  const std::string mid = "10:00:00.000 I two\r\n  under\r\n";
  EXPECT_EQ(kept(mid, false, kNoon), mid) << "nothing to cut";
  EXPECT_EQ(kept("cut off\r\n" + mid, true, kNoon), mid);
  EXPECT_EQ(kept(mid, false, kNoon - 5 * kDay), "") << "nobody played for five days";
  EXPECT_EQ(kept("", false, kNoon), "");
  std::string log;  // from four days ago to today
  for (int i = 0; i < 4; ++i) log += "11:00:00.000 I morning " + std::to_string(i) + "\r\n  under it\r\n18:00:00.000 I evening " + std::to_string(i) + "\r\n";
  log += "11:30:00.000 I today\r\n";
  EXPECT_EQ(kept(log, false, kNoon), log.substr(log.find("18:00:00.000 I evening 1")));
}

TEST(LogTrim, AFileOfOldAndNewLines) {
  const std::string path = (std::filesystem::temp_directory_path() / ("evr_trim_" + std::to_string(std::time(nullptr)) + ".log")).string();
  const auto stamp = [](std::int64_t back) {
    const std::time_t t = std::time(nullptr) - back;
    char b[32];
    std::strftime(b, sizeof b, "%H:%M:%S.000 I ", std::localtime(&t));
    return std::string(b);
  };
  const auto write = [&](const std::string& text) { std::ofstream(path, std::ios::binary) << text; };
  std::string kept;
  EXPECT_FALSE(Trimmed(path + "x", 0, &kept)) << "no file";
  const std::string line = stamp(60) + "line\r\n";
  write(line);
  EXPECT_FALSE(Trimmed(path, line.size(), &kept));
  std::string big;
  while (big.size() <= kLogMost) big += line;
  write(big);
  ASSERT_TRUE(Trimmed(path, big.size(), &kept));
  EXPECT_LE(kept.size(), kLogKeep);
  EXPECT_GT(kept.size(), kLogKeep - 100);
  EXPECT_EQ(kept.compare(0, line.size(), line), 0) << "begins with a whole line";
  write(line);
  std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - std::chrono::hours(100));
  ASSERT_TRUE(Trimmed(path, line.size(), &kept));
  EXPECT_EQ(kept, "") << "all of it is old";
  std::filesystem::remove(path);
}

/// A real log: LOGS_REAL=<file>. How long an upload's text takes, and what a start keeps.
TEST(LogTrim, ARealLog) {
  const char* path = std::getenv("LOGS_REAL");
  if (path == nullptr) GTEST_SKIP() << "set LOGS_REAL to a log";
  const auto now = WallClock(std::time(nullptr));
  const auto ms = [](auto from) { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count(); };
  auto t0 = std::chrono::steady_clock::now();
  std::string kept;
  ASSERT_TRUE(Trimmed(path, std::filesystem::file_size(path), &kept));
  std::printf("trim: %lld ms, %zu bytes kept\n", static_cast<long long>(ms(t0)), kept.size());
  t0 = std::chrono::steady_clock::now();
  const Tail t = ReadTail(path, 16u << 20);
  const std::string up = PickRuntime(t.text, t.cut, WallClock(t.changed), now, 3);
  std::printf("pick: %lld ms, %zu bytes\n", static_cast<long long>(ms(t0)), up.size());
  EXPECT_LE(up.size(), kRuntimeMost);
  if (const char* out = std::getenv("LOGS_REAL_OUT")) std::ofstream(out, std::ios::binary) << kept;
}

TEST(LogAddress, OnlyHttpsAndThisMachine) {
  for (const char* a : {"https://logs.example.com/upload", "http://127.0.0.1:8090/upload", "http://localhost/upload"}) EXPECT_TRUE(SafeAddress(a)) << a;
  for (const char* a : {"", "https://", "http://logs.example.com/upload", "http://127.0.0.1.example.com/", "http://localhost@example.com/", "ftp://x", "https://a b"})
    EXPECT_FALSE(SafeAddress(a)) << a;
}

TEST(LogPage, EveryTextFits) {
  for (int step = 0; step <= static_cast<int>(Step::kNoAnswer); ++step) {
    const Texts t = Say(static_cast<Step>(step), 3, 5u << 20, 7 * 86400, std::string(80, 'x'));
    EXPECT_LT(t.status.size(), page::kStatusBytes) << t.status;
    EXPECT_LT(t.detail.size(), page::kDetailBytes) << t.detail;
    EXPECT_LT(t.button.size(), page::kButtonBytes) << t.button;
    EXPECT_FALSE(t.status.empty());
  }
  EXPECT_EQ(Say(Step::kWait, 1, 0, 540, "").detail, "You can send again in 9 MINUTES.");
}

namespace uc = nevr_ui_canvas;
namespace fc = nevr_friends_canvas;

bool Stock(const char* name, uc::Canvas* c) {
  const char* dir = std::getenv("NEVR_UI_CANVAS_CORPUS");
  if (dir == nullptr) return false;
  std::ifstream f(std::string(dir) + "/" + name, std::ios::binary);
  const std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)), {});
  std::string why;
  return !b.empty() && uc::Decode(b.data(), b.size(), c, &why);
}
uc::Rect Resolved(const uc::Canvas& c, const char* name) {
  const std::int64_t at = c.Find(evr::Symbol64(name));
  EXPECT_GE(at, 0) << name;
  return at < 0 ? uc::Rect{} : uc::detail::Get<uc::Rect>(c.elements[static_cast<std::size_t>(at)].raw.data() + 20);
}

TEST(LogPage, OnTheStockPopup) {
  uc::Canvas stock, c;
  if (!Stock("0x363EE81EF36488DA.bin", &stock)) GTEST_SKIP() << "set NEVR_UI_CANVAS_CORPUS to the stock canvases";
  std::string why;
  ASSERT_TRUE(fc::BuildFriendProfile(stock, fc::StandardPictures(), &c, &why)) << why;
  const std::size_t before = c.elements.size();
  const uc::Rect name = Resolved(c, "headertext");
  ASSERT_TRUE(AddToPopup(&c, &why)) << why;
  const uc::Rect bar = Resolved(c, "logs_bar_bg"), now = Resolved(c, "headertext");
  EXPECT_GT(bar.x0, 24) << "inside the frame's white line";
  EXPECT_LT(bar.x1, page::kWidth - 24);
  EXPECT_NEAR(now.x1 - now.x0, name.x1 - name.x0, 33);
  for (const Under& u : UnderButtons()) {
    EXPECT_GE(c.Find(u.item), 0);
    EXPECT_GT(u.y, 200);
    EXPECT_LT(u.y, page::kHeight);
  }
  EXPECT_EQ(c.Find(evr::Symbol64("logs_page")), static_cast<std::int64_t>(before)) << "after everything else: drawn over it";
  const uc::Rect whole = Resolved(c, "logs_page");
  EXPECT_EQ(whole.x1 - whole.x0, static_cast<float>(c.authored_width()));
  EXPECT_EQ(whole.y1 - whole.y0, static_cast<float>(c.authored_height()));
  EXPECT_GE(whole.y0, static_cast<float>(c.authored_height())) << "out of sight until it is opened";
  // Only pictures the pop-up has loaded: any other one crashes the level.
  std::set<std::uint64_t> loaded;
  for (const auto& e : stock.elements)
    if (e.type() == uc::kSprite) loaded.insert(e.texture());
  for (std::size_t i = before; i < c.elements.size(); ++i)
    if (c.elements[i].type() == uc::kSprite) EXPECT_EQ(loaded.count(c.elements[i].texture()), 1u) << i;
  // The buttons under the page still take clicks: none of ours stands on one of them.
  for (const char* ours : {"logs_day1", "logs_day2", "logs_day3", "logs_send"}) {
    const uc::Rect a = Resolved(c, ours);
    EXPECT_GE(a.x0, 0) << ours;
    EXPECT_LE(a.x1, page::kWidth) << ours;
    for (const char* under : {"LeftButton", "tab_arena", "tab_combat"}) {
      const uc::Rect b = Resolved(c, under);
      EXPECT_FALSE(a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) << ours << " over " << under;
    }
  }
  for (const auto& b : nevr_friends_level::kProfileButtons) {
    EXPECT_GE(c.Find(evr::Symbol64(b.element)), 0) << b.element;
    EXPECT_GE(c.Find(evr::Symbol64(b.highlight)), 0) << b.highlight;
  }
  EXPECT_TRUE(uc::Problems(c).empty());
  uc::Canvas again;
  const auto bytes = uc::Encode(c);
  EXPECT_TRUE(uc::Decode(bytes.data(), bytes.size(), &again, &why)) << why;
  if (const char* out = std::getenv("LOGS_PAGE_OUT")) {  // for a picture of it (scratch only)
    std::ofstream f(out);
    for (std::size_t i = before; i < c.elements.size(); ++i) {
      const auto& e = c.elements[i];
      const uc::Rect r = uc::detail::Get<uc::Rect>(e.raw.data() + 20);
      const auto k = e.colour();
      f << nlohmann::json{{"i", i}, {"parent", e.parent()}, {"type", e.type()}, {"rect", {r.x0, r.y0, r.x1, r.y1}}, {"colour", k}, {"text", e.type() == uc::kText ? c.Text(e) : ""},
                          {"size", e.type() == uc::kText ? e.font_size() : 0}, {"ax", uc::detail::Get<float>(e.raw.data() + 156)}, {"name", e.name()}} << "\n";
    }
  }
}

Bytes StockTable(const char* type) {
  const char* dir = std::getenv("NEVR_MNU_MASTER_DIR");
  if (dir == nullptr) return {};
  std::ifstream f(std::string(dir) + "/" + type + "Win10/mnu_master.bin", std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(f)), {});
}

TEST(LogButton, StandsBetweenLegalAndQuit) {
  const Bytes transforms = StockTable("CTransformCR"), actors = StockTable("CActorDataResource"), scripts = StockTable("CScriptCR");
  if (transforms.empty()) GTEST_SKIP() << "set NEVR_MNU_MASTER_DIR to the stock menu's tables";
  Bytes out;
  std::string why;
  ASSERT_TRUE(PlaceInTransforms(transforms, &out, &why)) << why;
  const auto y = [&](const Bytes& b, std::uint64_t actor) {
    std::size_t entry = 0, count = 0;
    EXPECT_TRUE(nevr_friends_level::detail::Flat(b, &entry, &count));
    return nevr_friends_level::detail::Get<float>(b, nevr_friends_level::detail::EntriesOf(b, entry, count, actor).at(0) + 0x34);
  };
  EXPECT_EQ(y(out, kButton), y(transforms, kQuit));
  EXPECT_NEAR(y(out, kLegal) - y(out, kButton), y(out, kButton) - y(out, kQuit), 1e-4);
  EXPECT_GT(y(out, kQuit) - y(out, kFriendsList), 0.35f) << "a Quest shows FRIENDS LIST under it";
  EXPECT_EQ(out.size(), transforms.size());
  ASSERT_TRUE(PlaceInActorData(actors, &out, &why)) << why;
  EXPECT_EQ(out.size(), actors.size());
  std::size_t changed = 0;
  for (std::size_t i = 0; i < out.size(); ++i) changed += out[i] != actors[i];
  EXPECT_GT(changed, 0u);
  EXPECT_LE(changed, 12u) << "three heights and nothing else";

  ASSERT_TRUE(NameInScripts(scripts, &out, &why)) << why;
  EXPECT_EQ(out.size(), scripts.size());
  const auto has = [](const Bytes& b, const std::string& t) { return std::search(b.begin(), b.end(), t.begin(), t.end()) != b.end(); };
  EXPECT_TRUE(has(out, kLabel));
  EXPECT_TRUE(has(out, kTooltip));
  EXPECT_FALSE(NameInScripts(out, &out, &why)) << "a table we do not know stays as it is";
  EXPECT_FALSE(NameInScripts(Bytes(100, 0), &out, &why));
  EXPECT_FALSE(PlaceInActorData(Bytes(800, 0), &out, &why));
  ASSERT_TRUE(NamePageElement(StockTable("CR15UIPage2ElementCR"), &out, &why)) << why;
}

// The Quest's own page table (the PC's has the same pages): EVR_QUEST_MENU_TABLES, runtime/quest/tests/make_tables.py.
TEST(LogButton, IsOnTheHomePagesAndNoPageLosesItsBack) {
  const char* dir = std::getenv("EVR_QUEST_MENU_TABLES");
  if (dir == nullptr) GTEST_SKIP() << "set EVR_QUEST_MENU_TABLES";
  std::ifstream f(std::string(dir) + "/9f0d727d-54ba92c.mnu_master_lowspec.CR15UIPage2CR.bin", std::ios::binary);
  const Bytes in((std::istreambuf_iterator<char>(f)), {});
  Bytes out;
  std::string why;
  ASSERT_TRUE(PutOnPages(in, &out, &why)) << why;
  std::vector<evr_menu_page::Page> before, after;
  ASSERT_TRUE(evr_menu_page::Decode(in, &before));
  ASSERT_TRUE(evr_menu_page::Decode(out, &after));
  ASSERT_EQ(before.size(), after.size());
  int homes = 0;
  for (std::size_t p = 0; p < before.size(); ++p) {
    auto want = before[p].owners;
    std::replace(want.begin(), want.end(), kButton, kOtherBack);
    if (std::count(want.begin(), want.end(), kQuit) != 0) want.push_back(kButton), ++homes;
    EXPECT_EQ(after[p].owners, want) << p;
  }
  EXPECT_EQ(homes, 4);
  EXPECT_FALSE(PutOnPages(out, &out, &why)) << "not twice";
}

}  // namespace

// ---- the whole way, over stand-ins of the menu and the log server ----

namespace {
std::map<std::uint64_t, std::string> g_texts;
std::map<std::uint64_t, std::array<float, 2>> g_places;
std::atomic<std::uint64_t> g_now{1000000};
std::string g_token = "the-token";
std::mutex g_httpMutex;
struct Sent {
  std::string method, url, bearer, body;
};
std::vector<Sent> g_sent;
evr::HttpReply g_reply;
std::atomic<bool> g_hold{false};
std::vector<std::string> g_log;
}  // namespace

namespace evr {
void Log(LogLevel, const char* format, ...) {
  char b[2048];
  va_list a;
  va_start(a, format);
  std::vsnprintf(b, sizeof b, format, a);
  va_end(a);
  std::lock_guard<std::mutex> lock(g_httpMutex);
  g_log.push_back(b);
}
UiTextResult PostUiText(std::uint64_t, std::uint64_t item, const std::string& text) { return g_texts[item] = text, UiTextResult::Queued; }
UiTextResult PostUiMove(std::uint64_t, std::uint64_t item, float x, float y) { return g_places[item] = {x, y}, UiTextResult::Queued; }
HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload, std::size_t) {
  while (g_hold) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  std::lock_guard<std::mutex> lock(g_httpMutex);
  g_sent.push_back({method, url, bearer, payload});
  return g_reply;
}
std::vector<std::array<std::uint64_t, 5>> g_events;
int ActorIndex(std::uint64_t, std::uint64_t actor) { return actor == 0x08324E714B4A21AAULL ? 16 : -1; }  // the page of the cards
std::vector<std::uint64_t> g_turnedOn;
bool SetActorEnabled(std::uint64_t, std::uint64_t actor, bool on) {
  if (on) g_turnedOn.push_back(actor);
  return true;
}
bool SendComponentEvent(std::uint64_t, const void* event) {
  g_events.emplace_back();
  std::memcpy(g_events.back().data(), event, 40);
  return true;
}
}  // namespace evr
namespace evr_social {
std::string Token() { return g_token; }
}
namespace nevr_friends_platform {
std::uint64_t NowMs() { return g_now; }
bool Read(std::uint64_t, void* out, std::size_t n) { return std::memset(out, 7, n), true; }
bool RewriteWord(std::uint64_t at, std::uint64_t v) { return *reinterpret_cast<std::uint64_t*>(at) = v, true; }
}  // namespace nevr_friends_platform
namespace nevr_menu_friends_profile {
bool IsProfileEvent(std::uint64_t s) { return s == evr::Symbol64("evt_nevr_profile_tab_arena") || s == evr::Symbol64("evt_nevr_profile_tab_combat"); }
}  // namespace nevr_menu_friends_profile

namespace {

constexpr std::uint64_t kPopup = nevr_menu_friends_profile::kPopupActor;

/// Sends a click; what its symbol is afterwards.
std::uint64_t Click(const char* event, std::uint64_t sender, bool* ours = nullptr) {
  std::uint64_t words[5] = {evr::Symbol64(event), 0, 0, 0, 0};
  const bool taken = OnEvent(1, reinterpret_cast<std::uint64_t>(words), words[0], sender);
  if (ours != nullptr) *ours = taken;
  return words[0];
}
std::string Shown(const char* item) { return g_texts[evr::Symbol64(item)]; }
bool PageIn() { return g_places.count(evr::Symbol64("logs_page")) != 0 && g_places[evr::Symbol64("logs_page")][1] == 0; }
bool Until(const std::function<bool()>& f) {
  for (int i = 0; i < 1000; ++i) {
    OnFrame();
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}
std::size_t Requests() {
  std::lock_guard<std::mutex> lock(g_httpMutex);
  return g_sent.size();
}

TEST(SendLogs, FromTheClickToTheAnswer) {
  Settings set;
  bool ours = true;
  EXPECT_TRUE(SafeAddress(kAddress));
  Install(set);
  EXPECT_TRUE(Offered()) << "everyone's address, without a setting";
  set.address = "http://logs.example.com/upload";
  Install(set);
  EXPECT_FALSE(Offered()) << "the token does not go out in the open";
  Click("evt_evr_logs_open_clicked", kButton, &ours);
  EXPECT_FALSE(ours) << "no address: no button";

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("evr_logs_" + std::to_string(std::time(nullptr)));
  std::filesystem::create_directories(dir);
  set.address = "https://logs.example.com/upload";
  set.runtimeLog = (dir / "evr-runtime.log").string();
  set.loaderLog = (dir / "evr-loader.log").string();
  set.version = "1.0.8";
  const std::time_t t = std::time(nullptr) - 60;
  char when[32];
  std::strftime(when, sizeof when, "%H:%M:%S", std::localtime(&t));
  std::ofstream(set.runtimeLog, std::ios::binary) << when << ".000 E [EVR.HOOK] FAILED \\path \"x\"\r\ngarbage\r\n";
  std::ofstream(set.loaderLog, std::ios::binary) << t << " boot ok\n";
  Install(set);
  ASSERT_TRUE(Offered());
  MenuShows();
  OnFrame();
  EXPECT_FALSE(PageIn());
  // The page of joining may have left the BACK of the settings off: SETTINGS turns it on, and stays the game's click.
  EXPECT_TRUE(evr::g_turnedOn.empty());
  EXPECT_EQ(Click("evt_btn_clicked", 0x05CE113632359CE3ULL, &ours), evr::Symbol64("evt_btn_clicked"));
  EXPECT_FALSE(ours);
  OnFrame(), OnFrame();
  EXPECT_EQ(evr::g_turnedOn, std::vector<std::uint64_t>{kOtherBack});
  // Clicks of the profile are the profile's while our page is not there.
  Click("evt_left_btn_clicked", kPopup, &ours);
  EXPECT_FALSE(ours);

  EXPECT_EQ(Click("evt_evr_logs_open_clicked", kButton, &ours), evr::Symbol64("evt_evr_logs_handled"));
  EXPECT_TRUE(ours);
  UnderButtons()[0] = {77, 215, 1100};
  OnFrame();
  EXPECT_GT(g_places[77][1], page::kHeight) << "a profile's button stands below the canvas under our page";
  // The pop-up opens on the card's click as the page of the cards on the right passes it on, and only so.
  ASSERT_EQ(evr::g_events.size(), 1u);
  EXPECT_EQ(evr::g_events[0][0], evr::Symbol64("evt_discord_btn_clicked"));
  EXPECT_EQ(evr::g_events[0][2] & 0xFFFF, 16u);
  EXPECT_EQ(evr::g_events[0][3], 0x2FD3868C5D7B458EULL);
  EXPECT_TRUE(PageIn());
  EXPECT_EQ(Shown("logs_status"), "READY");
  EXPECT_EQ(Shown("logs_send_txt"), "UPLOAD");
  for (const char* under : {"evt_left_btn_clicked", "evt_right_btn_clicked", "evt_nevr_profile_tab_arena"})
    EXPECT_EQ(Click(under, kPopup, &ours), evr::Symbol64("evt_evr_logs_handled")) << under << ": the button under our page";
  Click("evt_evr_logs_day3_clicked", kPopup);
  OnFrame();
  EXPECT_EQ(Shown("logs_detail"), "Sends the logs of the last 3 days.");
  EXPECT_EQ(g_places[evr::Symbol64("logs_pick")][0], page::TileLeft(3));

  // Two clicks are one upload.
  g_hold = true;
  g_reply = {};
  g_reply.ok = true;
  g_reply.status = 200;
  g_reply.body = R"x({"ok":true,"found":"[EVR.HOOK] FAILED (1x)"})x";
  Click("evt_evr_logs_send_clicked", kPopup);
  Click("evt_evr_logs_send_clicked", kPopup);
  ASSERT_TRUE(Until([] { return Shown("logs_status").rfind("SENDING", 0) == 0; }));
  EXPECT_EQ(g_places[evr::Symbol64("logs_bar")][1], page::kBarTop);
  Click("evt_evr_logs_day1_clicked", kPopup);  // too late to change it
  g_hold = false;
  ASSERT_TRUE(Until([] { return Shown("logs_status") == "SENT. THANK YOU!"; }));
  EXPECT_EQ(Shown("logs_detail"), "Found: [EVR.HOOK] FAILED (1x)");
  EXPECT_EQ(g_places[evr::Symbol64("logs_bar")][1], page::kHidden);
  Click("evt_evr_logs_send_clicked", kPopup);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  ASSERT_EQ(Requests(), 1u) << "sent once";
  const Sent sent = g_sent[0];
  EXPECT_EQ(sent.method + " " + sent.url + " " + sent.bearer, "POST https://logs.example.com/upload the-token");
  const auto j = nlohmann::json::parse(sent.body);
  EXPECT_EQ(j["days"], 3);
  EXPECT_EQ(j["platform"], "pc");
  EXPECT_EQ(j["files"][0]["text"], std::string(when) + ".000 E [EVR.HOOK] FAILED \\path \"x\"\n");
  EXPECT_EQ(j["files"][1]["name"], "evr-loader.log");
  if (const char* out = std::getenv("LOGS_BODY_OUT")) std::ofstream(out, std::ios::binary) << sent.body;

  // CLOSE closes by the game's own click; a profile then has its pop-up back.
  EXPECT_EQ(Click("evt_middle_btn_clicked", kPopup), evr::Symbol64("evt_middle_btn_clicked"));
  Click("evt_left_btn_clicked", kPopup, &ours);
  EXPECT_FALSE(ours);
  ProfileOpens();
  OnFrame();
  EXPECT_FALSE(PageIn());
  EXPECT_EQ(g_places[77][1], 1100) << "and is back in its place on a profile";

  // The server says wait: nothing is sent until then.
  g_reply.status = 429;
  g_reply.body = R"({"ok":false,"error":"wait","wait":120})";
  Click("evt_evr_logs_open_clicked", kButton);
  OnFrame();
  EXPECT_TRUE(PageIn());
  Click("evt_evr_logs_send_clicked", kPopup);
  ASSERT_TRUE(Until([] { return Shown("logs_detail") == "You can send again in 2 MINUTES."; }));
  Click("evt_evr_logs_send_clicked", kPopup);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(Requests(), 2u);
  g_now = g_now + 121000;
  OnFrame();
  EXPECT_EQ(Shown("logs_status"), "READY");

  struct Case {
    bool ok;
    long status;
    const char* body;
    const char* says;
  };
  for (const Case& c : {Case{false, 0, "", "NO CONNECTION"}, Case{true, 401, "", "NOT LOGGED IN"}, Case{true, 422, "[]", "NOT ACCEPTED"},
                        Case{true, 503, "<html>", "SERVER IS BUSY"}, Case{true, 507, "{}", "SERVER IS FULL"},
                        Case{true, 200, R"({"ok":"yes"})", "NO CONNECTION"}, Case{true, 404, "", "NO CONNECTION"}}) {
    {
      std::lock_guard<std::mutex> lock(g_httpMutex);
      g_reply.ok = c.ok;
      g_reply.status = c.status;
      g_reply.body = c.body;
    }
    Click("evt_evr_logs_open_clicked", kButton);
    Click("evt_evr_logs_send_clicked", kPopup);
    EXPECT_TRUE(Until([&] { return Shown("logs_status") == c.says; })) << c.status << " " << Shown("logs_status");
  }
  g_token = "";
  const std::size_t before = Requests();
  Click("evt_evr_logs_send_clicked", kPopup);
  EXPECT_TRUE(Until([] { return Shown("logs_status") == "NOT LOGGED IN"; }));
  EXPECT_EQ(Requests(), before);
  for (const std::string& l : g_log) EXPECT_EQ(l.find("the-token"), std::string::npos) << l;
  std::error_code e;
  std::filesystem::remove_all(dir, e);
}

}  // namespace
