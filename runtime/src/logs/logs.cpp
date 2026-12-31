#include "logs/logs.h"

#include <sys/stat.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/actors.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/symbol.h"
#include "friends/evr_compat.h"
#include "friends/friends_level.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_profile.h"
#include "logs/log_pick.h"
#include "logs/log_trim.h"
#include "logs/logs_button.h"
#include "logs/logs_page.h"
#include "social/social.h"

namespace evr_logs {
namespace {

constexpr std::uint64_t kPopup = nevr_menu_friends_profile::kPopupActor;
constexpr std::uint64_t kSendClicked = evr::Symbol64("evt_evr_logs_send_clicked");
constexpr std::array<std::uint64_t, 3> kDayClicked = {evr::Symbol64("evt_evr_logs_day1_clicked"), evr::Symbol64("evt_evr_logs_day2_clicked"),
                                                      evr::Symbol64("evt_evr_logs_day3_clicked")};
// What opens the pop-up: the SUPPORT & SOCIAL card's click, as the page of the cards on the right passes it on. The home page
// listens for that page only, and our button is on the home page itself: so our click is dropped and this is sent instead.
constexpr std::uint64_t kCardsPage = 0x08324E714B4A21AAULL;
constexpr std::uint64_t kOpenPopup = evr::Symbol64("evt_discord_btn_clicked");
constexpr std::uint64_t kSocialCardElement = 0x2FD3868C5D7B458EULL;
constexpr std::uint64_t kCloseClicked = evr::Symbol64("evt_middle_btn_clicked");
constexpr std::uint64_t kLeftClicked = evr::Symbol64("evt_left_btn_clicked"), kRightClicked = evr::Symbol64("evt_right_btn_clicked");
// The page of joining a game had the BACK that is our button now, and its script turns the actor off while nobody may leave, and
// when it is done. With the BACK of settings, legal and credits in its place (logs_button.h), that one stayed off: those pages
// had no way back. They are opened from the home page only, by its buttons: with such a click it is turned on again.
constexpr std::uint64_t kHomeButton = evr::Symbol64("evt_btn_clicked"), kHomeCard = evr::Symbol64("evt_card_clicked");
constexpr std::uint64_t kSwallowed = evr::Symbol64("evt_evr_logs_handled");  // no script handles it

constexpr std::size_t kReadMost = 16u << 20;  // of a log's end: more than there is (log_trim.h)
constexpr std::size_t kBodyMost = 5u << 20;   // the server's

struct State {
  std::mutex mutex;  // never held while the game is called
  Settings settings;
  std::string address;
  bool open = false;  // our page is in the pop-up
  bool used = false;   // it was, since this menu was made: it stays after CLOSE, the pop-up fades out with it
  bool leave = false;  // a profile opens: our page goes out of it
  bool busy = false;
  int days = 1;
  Step step = Step::kReady;
  std::uint64_t size = 0;
  std::uint64_t mayAt = 0;  // when the player may send again (NowMs); 0: now
  std::string found;
  std::atomic<bool> offered{false};
  std::atomic<std::uint64_t> space{0};   // the menu's, for the test click
  std::atomic<std::uint64_t> backIn{0};  // the space where a home button was clicked: the next frame turns BACK on
  std::atomic<std::uint64_t> openIn{0};  // the space where the button was clicked: the next frame opens the pop-up
  // The game loop's own:
  std::map<std::uint64_t, std::string> texts;
  std::map<std::uint64_t, std::array<float, 2>> places;
  std::atomic<int> sinceOpen{-1};
  std::uint64_t barFrom = 0;
  int testFrames = -1;
};
State& S() {  // never destroyed: the upload's thread may outlive main
  static State* const s = new State;
  return *s;
}

std::uint64_t Now() { return nevr_friends_platform::NowMs(); }

void Done(Step step, std::uint64_t waitSeconds = 0, const std::string& found = "") {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.step = step;
  s.busy = false;
  s.found = found;
  if (waitSeconds != 0) s.mayAt = Now() + waitSeconds * 1000;
}

/// The request's body, "" when there are no logs of those days.
std::string Body(const Settings& set, int days) {
  const auto utc = static_cast<std::int64_t>(std::time(nullptr));
  std::size_t most = kRuntimeMost;
  for (;; most /= 2) {
    nlohmann::json files = nlohmann::json::array();
    {
      const Tail t = ReadTail(set.runtimeLog, kReadMost);
      std::string text = PickRuntime(t.text, t.cut, WallClock(t.changed), WallClock(utc), days, most);
      if (!text.empty()) files.push_back({{"name", kRuntimeLog}, {"text", std::move(text)}});
    }
    {
      const Tail t = ReadTail(set.loaderLog, kReadMost);
      std::string text = PickLoader(t.text, t.cut, utc, days);
      if (!text.empty()) files.push_back({{"name", kLoaderLog}, {"text", std::move(text)}});
    }
    if (files.empty()) return "";
    std::string body = nlohmann::json{{"v", 1}, {"platform", set.platform}, {"runtime", set.version}, {"days", days}, {"files", std::move(files)}}.dump();
    if (body.size() <= kBodyMost || most < 65536) return body;  // JSON writes a backslash as two
  }
}

void Upload(int days) {
  State& s = S();
  Settings set;
  std::string address;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    set = s.settings;
    address = s.address;
  }
  const std::string body = Body(set, days);
  if (body.empty()) return Done(Step::kNoLogs);
  const std::string token = evr_social::Token();
  if (token.empty()) return Done(Step::kNotSignedIn);
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.step = Step::kSending;
    s.size = body.size();
  }
  evr::Log(evr::LogLevel::Info, "[EVR.LOGS] sending %d day(s), %zu bytes", days, body.size());
  const evr::HttpReply r = evr::Http("POST", address, token, body, 64 * 1024);
  const nlohmann::json j = nlohmann::json::parse(r.body, nullptr, false);
  std::string error, found;
  std::uint64_t wait = 0;
  if (j.is_object()) {
    if (const auto it = j.find("error"); it != j.end() && it->is_string()) error = it->get<std::string>();
    if (const auto it = j.find("found"); it != j.end() && it->is_string()) found = it->get<std::string>();
    if (const auto it = j.find("wait"); it != j.end() && it->is_number_unsigned()) wait = std::min<std::uint64_t>(it->get<std::uint64_t>(), 7 * 86400);
  }
  evr::Log(r.ok && r.status == 200 ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.LOGS] answer: HTTP %ld %s", r.status,
           r.status == 200 ? "saved" : error.empty() ? "no reason given" : evr::log::Redact(error.substr(0, 40)).c_str());
  if (!r.ok) return Done(Step::kNoAnswer);
  if (r.status == 200 && j.is_object() && j.value("ok", false)) return Done(Step::kSent, 0, found);
  if (r.status == 401) return Done(Step::kNotSignedIn);
  if (r.status == 429) return Done(Step::kWait, wait != 0 ? wait : 600);
  if (r.status == 507) return Done(Step::kFull);
  if (r.status == 413 || r.status == 415 || r.status == 422) return Done(Step::kRefused);
  Done(r.status >= 500 ? Step::kBusy : Step::kNoAnswer);
}

void Send() {
  State& s = S();
  int days = 1;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.open || s.busy || s.step == Step::kSent || Now() < s.mayAt) {
      evr::Log(evr::LogLevel::Info, "[EVR.LOGS] upload click not used: %s",
               !s.open ? "our page is not open" : s.busy ? "already sending" : s.step == Step::kSent ? "sent" : "too soon");
      return;
    }
    s.busy = true;
    s.step = Step::kReading;
    days = s.days;
  }
  std::thread([days] {
    try {
      Upload(days);
    } catch (const std::exception& e) {
      evr::Log(evr::LogLevel::Warning, "[EVR.LOGS] not sent: %s", e.what());
      Done(Step::kNoAnswer);
    }
  }).detach();
}

void Text(std::uint64_t item, const std::string& text, std::size_t most) {
  State& s = S();
  std::string t;
  for (const char c : text)
    if (t.size() < most) t += c >= 0x20 && c <= 0x7E ? c : '?';
  const auto it = s.texts.find(item);
  if (it != s.texts.end() && it->second == t) return;
  if (nevr_ui_text::Post({{kPopup, item}, t}) == nevr_ui_text::Check::Ok) s.texts[item] = t;
}
void Place(std::uint64_t item, float x, float y) {
  State& s = S();
  const std::array<float, 2> at{x, y};
  const auto it = s.places.find(item);
  if (it != s.places.end() && it->second == at) return;
  if (nevr_ui_text::Move({kPopup, item}, x, y) == nevr_ui_text::Check::Ok) s.places[item] = at;
}

/// Sends an event in the menu as the actor `from`. Game-loop thread, no lock held.
bool SendAs(std::uint64_t space, std::uint64_t from, std::uint64_t symbol, std::uint64_t key) {
  const int sender = space == 0 ? -1 : evr::ActorIndex(space, from);
  std::uint64_t id = 0;
  if (sender < 0 || !nevr_friends_platform::Read(space + 0x58, &id, sizeof id)) return false;
  const std::uint64_t event[5] = {symbol, id, evr::SenderWord(static_cast<std::uint16_t>(sender)), key, ~0ULL};
  return evr::SendComponentEvent(space, event);
}

}  // namespace

bool SafeAddress(const std::string& a) {
  if (a.find_first_of(" \t\r\n@\\") != std::string::npos) return false;
  if (a.rfind("https://", 0) == 0) return a.size() > 8;
  for (const char* host : {"http://127.0.0.1", "http://localhost"}) {
    const std::size_t n = std::strlen(host);
    if (a.compare(0, n, host) == 0 && (a.size() == n || a[n] == ':' || a[n] == '/')) return true;
  }
  return false;
}

void Install(const Settings& settings) {
  State& s = S();
  const auto utc = static_cast<std::int64_t>(std::time(nullptr));
  const auto t = static_cast<std::time_t>(utc);
  std::tm l{};
#ifdef _WIN32
  localtime_s(&l, &t);
#else
  localtime_r(&t, &l);
#endif
  evr::Log(evr::LogLevel::Info, "%s", DateLine(l.tm_year + 1900, l.tm_mon + 1, l.tm_mday).c_str());
  std::lock_guard<std::mutex> lock(s.mutex);
  s.settings = settings;
  s.address = settings.address.empty() ? kAddress : settings.address;
  if (!s.address.empty() && !SafeAddress(s.address)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.LOGS] off: the log server's address does not begin with https://");
    s.address.clear();
  }
  s.offered = !s.address.empty();
  if (s.offered) evr::Log(evr::LogLevel::Info, "[EVR.LOGS] on");
}

bool Offered() { return S().offered.load(); }

bool OnEvent(std::uint64_t space, std::uint64_t event, std::uint64_t symbol, std::uint64_t sender) {
  State& s = S();
  if (!s.offered.load()) return false;
  const bool popup = sender == kPopup;
  if (sender == kButton) s.space = space;
  const auto rewrite = [event](std::uint64_t to) { nevr_friends_platform::RewriteWord(event + nevr_invite_choices::kEventSymbolOffset, to); };
  if (symbol == kHomeButton || symbol == kHomeCard) s.backIn = space;
  if (symbol == kOpenClicked) {
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.open = s.used = true;
      s.leave = false;
      if (!s.busy) s.step = Now() < s.mayAt ? Step::kWait : Step::kReady;
    }
    rewrite(kSwallowed);
    s.openIn = space;
    return true;
  }
  if (symbol == kSendClicked) return Send(), true;
  for (std::size_t i = 0; i < kDayClicked.size(); ++i) {
    if (symbol != kDayClicked[i]) continue;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.busy) return true;
    s.days = static_cast<int>(i) + 1;
    if (s.step == Step::kNoLogs) s.step = Step::kReady;
    return true;
  }
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.open || (!popup && !nevr_menu_friends_profile::IsProfileEvent(symbol))) return false;
  // The profile's buttons under our page: only the one CLOSE is drawn over does anything.
  if (symbol == kCloseClicked) s.open = false;
  else if (symbol == kLeftClicked || symbol == kRightClicked || nevr_menu_friends_profile::IsProfileEvent(symbol)) rewrite(kSwallowed);
  return true;
}

void ProfileOpens() {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.leave = s.leave || s.open || s.used;
  s.open = false;
  s.sinceOpen = 0;
}

void MenuShows() {
  State& s = S();
  s.texts.clear();
  s.places.clear();
  if (s.testFrames < 0) s.testFrames = 0;
  std::lock_guard<std::mutex> lock(s.mutex);
  s.open = s.leave = s.used = false;
}

void OnFrame() {
  State& s = S();
  if (!s.offered.load()) return;
  if (const std::uint64_t space = s.backIn.exchange(0); space != 0) evr::SetActorEnabled(space, kOtherBack, true);
  if (const std::uint64_t space = s.openIn.exchange(0); space != 0) {
    const bool sent = SendAs(space, kCardsPage, kOpenPopup, kSocialCardElement);
    evr::Log(sent ? evr::LogLevel::Info : evr::LogLevel::Warning, "[EVR.LOGS] popup %s", sent ? "opens" : "NOT opened");
    s.sinceOpen = 0;
  }
  if (s.testFrames >= 0 && !s.settings.test.empty()) {
    if (++s.testFrames == 300) SendAs(s.space, kButton, kOpenClicked, ~0ULL);
    if (s.testFrames == 600 && s.settings.test == "send") SendAs(s.space, kButton, kSendClicked, ~0ULL);
  }
  // The first texts may come before the game has set the pop-up up: they are written again.
  int since = s.sinceOpen.load();
  if (since >= 0) {
    s.sinceOpen = since >= 60 ? -1 : since + 1;
    if (since == 5 || since == 30 || since == 60) s.texts.clear(), s.places.clear();
  }
  const std::uint64_t now = Now();
  bool open, moving, leave;
  int days;
  Texts t;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    open = s.open;
    leave = s.leave;
    days = s.days;
    if (s.step == Step::kWait && now >= s.mayAt) s.step = Step::kReady;
    t = Say(s.step, days, s.size, now < s.mayAt ? (s.mayAt - now + 999) / 1000 : 0, s.found);
    moving = s.busy;
  }
  using namespace page;
  static constexpr std::uint64_t kPage = evr::Symbol64("logs_page"), kPick = evr::Symbol64("logs_pick"), kBar = evr::Symbol64("logs_bar"),
                                 kStatus = evr::Symbol64("logs_status"), kDetail = evr::Symbol64("logs_detail"),
                                 kButton = evr::Symbol64("logs_send_txt");
  if (leave) {
    Place(kPage, 0, kHidden);
    for (const Under& u : UnderButtons()) Place(u.item, u.x, u.y);
  }
  if (open) {
    Place(kPage, 0, 0);
    for (const Under& u : UnderButtons()) Place(u.item, u.x, u.y + kHidden);
    Place(kPick, TileLeft(days), kTileTop);
    // The pop-up's own lines: the game writes long ones that would stick out beside our page. A profile writes them all again.
    for (const std::uint64_t line : {evr::Symbol64("bodytext"), evr::Symbol64("linktext"), evr::Symbol64("bodytext2")}) Text(line, "", 1);
    Text(kStatus, t.status, kStatusBytes - 1);
    Text(kDetail, t.detail, kDetailBytes - 1);
    Text(kButton, t.button, kButtonBytes - 1);
    if (!moving) {
      s.barFrom = 0;
      Place(kBar, kLeft, kHidden);
    } else {
      if (s.barFrom == 0) s.barFrom = now;
      const float way = kRight - kLeft - kBarWidth, at = static_cast<float>((now - s.barFrom) % 2400) / 1200.0f;
      Place(kBar, kLeft + way * (at < 1 ? at : 2 - at), kBarTop);
    }
  }
}

}  // namespace evr_logs
