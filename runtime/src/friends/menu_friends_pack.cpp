#include "friends/menu_friends_pack.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "evr/symbol.h"
#include "friends/evr_compat.h"
#include "friends/friends_layout.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_profile.h"
#include "friends/menu_friends_recents.h"
#include "logs/logs.h"
#include "social/social.h"

namespace nevr_menu_friends_pack {
namespace {

namespace fl = nevr_friends_layout;
using nevr_friends_platform::Level;
using nevr_friends_platform::Log;

// The panel actor: the main menu's SEASON INFO actor, which draws the panel canvas.
constexpr std::uint64_t kPanelActor = 0x9E0BF5FE92ABA570ULL;
constexpr std::uint32_t kRows = fl::kRows;
constexpr std::uint32_t kRecents = fl::kRecents;
constexpr std::size_t kNameChars = 32;    // the canvas reserves 33 bytes per name
constexpr std::uint64_t kCheckIntervalMs = 1000;

std::uint64_t Item(const char* stem, std::uint32_t i, const char* part) {
  return evr::Symbol64((std::string(stem) + std::to_string(i) + "_" + part).c_str());
}

// The panel's page element id (CR15UIPage2ElementCR, set by the level edit).
constexpr std::uint64_t kPageElementId = evr::Symbol64("friends_panel");
// Every button is its own ui_mnu_button_pointermesh instance in the menu's level with its own click event (the instance's
// event setting, friends_level.h kPanelButtons), so the event names the button.
constexpr std::uint64_t kRecentsClickEvent = evr::Symbol64("evt_friends_invite_btn_clicked");  // SHOW RECENTS
constexpr std::uint64_t kMoreClickEvent = evr::Symbol64("evt_friends_more_btn_clicked");
constexpr std::uint64_t kBackClickEvent = evr::Symbol64("evt_recents_back_btn_clicked");
constexpr std::size_t kEventWords = nevr_invite_choices::kEventBytes / sizeof(std::uint64_t);
constexpr std::size_t kMaxLoggedKinds = 48;

// Everything the panel keeps between frames. What is on screen is written by clicks (any thread: events.h) and by OnFrame,
// under `mutex`; the shown texts and places are the frame's alone. A function-local static: the Quest sentinel may carry
// no dynamic initializer.
struct State {
  std::atomic<bool> added{false};
  std::map<std::uint64_t, std::string> shownTexts;            // element -> what it shows; none: unknown, so it is written
  std::map<std::uint64_t, std::array<float, 2>> shownPlaces;  // likewise
  std::uint64_t canvas = 0;                                   // the canvas instance they belong to
  std::mutex mutex;
  bool recents = false;     // RECENT PLAYERS is on screen, else FRIENDS
  std::uint32_t page = 0;   // of the friends
  std::array<std::uint64_t, kRows> rowFriend{};  // the friend in each row (a click names the row it saw)
  std::vector<PictureSpot> pictures;
  std::atomic<bool> dirty{false};
  std::uint64_t lastCheckMs = 0;
  std::uint32_t loggedCount = ~0U;
  std::mutex eventMutex;
  std::vector<std::pair<std::uint64_t, std::uint64_t>> loggedKinds;
};

State& S() {
  static State state;
  return state;
}

// What the game's font can draw: printable ASCII, at most `limit` characters (the writer refuses anything else).
std::string Printable(const char* text, std::size_t limit) {
  std::string out;
  for (const char* p = text; p != nullptr && *p != '\0' && out.size() < limit; ++p) {
    const auto c = static_cast<unsigned char>(*p);
    out.push_back(c >= 0x20 && c <= 0x7E ? static_cast<char>(c) : '?');
  }
  return out;
}

std::string StatusFor(const evr_social::Friend& f) {
  if (!f.online) return "OFFLINE";
  const char* where = evr_social::WhereText(f.where);
  return *where != '\0' ? where : "ONLINE";
}

// Posts one text when it differs from what the element shows; the shown text changes only once the writer took it.
void Text(std::uint64_t element, const std::string& text) {
  State& s = S();
  const auto it = s.shownTexts.find(element);
  if (it != s.shownTexts.end() && it->second == text) return;
  nevr_ui_text::Request request;
  request.target = {kPanelActor, element};
  request.text = text;
  if (nevr_ui_text::Post(std::move(request)) == nevr_ui_text::Check::Ok) s.shownTexts[element] = text;
}

void Place(std::uint64_t element, float x, float y) {
  State& s = S();
  const std::array<float, 2> at{x, y};
  const auto it = s.shownPlaces.find(element);
  if (it != s.shownPlaces.end() && it->second == at) return;
  if (nevr_ui_text::Move({kPanelActor, element}, x, y) == nevr_ui_text::Check::Ok) s.shownPlaces[element] = at;
}

// ---- clicks ----

// The sending actor's name: the sender's low 16 bits index the game space's actor table (invite_choices.h).
std::uint64_t SenderOf(std::uint64_t space, std::uint64_t sender) {
  using nevr_friends_platform::Read;
  const auto index = static_cast<std::uint16_t>(sender & 0xffff);
  std::uint64_t table = 0, names = 0, capacity = 0, owner = 0;
  if (index == nevr_invite_choices::kNoSender || space == 0) return 0;
  if (!Read(space + nevr_invite_choices::kSpaceActorTableOffset, &table, sizeof(table)) || table == 0) return 0;
  if (!Read(table + nevr_invite_choices::kTableNamesOffset, &names, sizeof(names)) || names == 0) return 0;
  if (!Read(table + nevr_invite_choices::kTableCapacityOffset, &capacity, sizeof(capacity)) || index >= capacity) return 0;
  if (!Read(names + std::uint64_t{index} * sizeof(std::uint64_t), &owner, sizeof(owner))) return 0;
  return owner;
}

void OnRowClicked(std::uint32_t row, std::uint64_t event) {
  State& s = S();
  std::uint64_t id = 0;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.recents) id = s.rowFriend[row];
  }
  if (id == 0 || !nevr_menu_friends_profile::OpenForFriend(id, event))
    Log(Level::Info, "[NEVR.MENU] friends panel click row=%u: no friend in that row", row);
}

// ---- the two pages ----

void ShowFriends(const evr_social::Roster& roster) {
  State& s = S();
  const std::vector<fl::Page> pages = fl::Plan(roster.friends_);
  fl::Page page;
  std::uint32_t at = 0;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.page = std::min<std::uint32_t>(s.page, static_cast<std::uint32_t>(pages.size()) - 1);
    at = s.page;
    page = pages[at];
    for (std::uint32_t row = 0; row < kRows; ++row)
      s.rowFriend[row] = row < page.rows.size() ? roster.friends_[page.rows[row].index].id : 0;
  }
  for (std::uint32_t b = 0; b < fl::kBands; ++b) {
    const bool used = b < page.bands.size();
    if (used) Text(Item("band", b, "txt"), fl::BandText(page.bands[b].group, roster.friends_));
    Place(Item("band", b, "row"), 16, used ? page.bands[b].y : fl::kHidden);
  }
  for (std::uint32_t row = 0; row < kRows; ++row) {
    const bool used = row < page.rows.size();
    const evr_social::Friend* f = used ? &roster.friends_[page.rows[row].index] : nullptr;
    Text(Item("friend", row, "name"), used ? Printable(f->name.c_str(), kNameChars) : std::string());
    Text(Item("friend", row, "status"), used ? StatusFor(*f) : std::string());
    Place(Item("friend", row, "row"), 16, used ? page.rows[row].y : fl::kHidden);
  }
  if (pages.size() > 1) Text(evr::Symbol64("more_txt"), "PAGE " + std::to_string(at + 1) + "/" + std::to_string(pages.size()));
  Place(evr::Symbol64("more_row"), 564, pages.size() > 1 ? fl::kListTop : fl::kHidden);
}

void ShowRecents(const nevr_menu_friends_recents::View& view) {
  Text(evr::Symbol64("recents_txt"), Printable(view.title.c_str(), kNameChars));
  for (std::uint32_t row = 0; row < kRecents; ++row) {
    const bool used = row < view.players.size();
    const evr_social::Recent* p = used ? &view.players[row] : nullptr;
    Text(Item("recent", row, "name"), used ? Printable(p->name.c_str(), kNameChars) : std::string());
    Text(Item("recent", row, "status"), used ? evr_social::SeenText(*p) : "");
    Text(Item("recent", row, "addtxt"), used ? evr_social::ButtonText(*p) : "");
    Place(Item("recent", row, "row"), 16, used ? fl::kRecentTop + fl::kRecentPitch * static_cast<float>(row) : fl::kHidden);
  }
}

}  // namespace

void MarkPackageAdded() { S().added.store(true); }

bool PackageAdded() { return S().added.load(); }

void ForgetShown() {
  State& s = S();
  s.shownTexts.clear();
  s.shownPlaces.clear();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.recents = false;
    s.page = 0;
  }
  s.dirty.store(true);
}

std::vector<PictureSpot> Pictures() {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.pictures;
}

void OnComponentEvent(std::uint64_t space, std::uint64_t event) noexcept {
  if (event == 0 || !PackageAdded()) return;
  std::array<std::uint64_t, kEventWords> words{};
  if (!nevr_friends_platform::Read(event, words.data(), sizeof(words))) return;
  const std::uint64_t symbol = words[nevr_invite_choices::kEventSymbolOffset / 8];
  const std::uint64_t component = words[nevr_invite_choices::kEventComponentOffset / 8];
  try {
    // Ours when the panel actor sent it, or when it names one of the panel's ids (an event can be sent on the page's
    // behalf, naming the element clicked).
    const std::uint64_t owner = SenderOf(space, words[nevr_invite_choices::kEventSenderOffset / 8]);
    if (evr_logs::OnEvent(space, event, symbol, owner)) return;
    if (owner == nevr_menu_friends_profile::kPopupActor || nevr_menu_friends_profile::IsProfileEvent(symbol)) {
      nevr_menu_friends_profile::OnPopupEvent(event, symbol);
      return;
    }
    std::uint32_t row = 0;
    const auto named = [&](const char* stem, std::uint32_t count, const char* before, const char* after) {
      for (row = 0; row < count; ++row)
        if (symbol == evr::Symbol64((std::string(before) + stem + std::to_string(row) + after).c_str())) return true;
      return false;
    };
    const bool friendRow = named("friend", kRows, "evt_", "_btn_clicked");
    const std::uint32_t friendAt = row;
    const bool add = !friendRow && named("recent", kRecents, "evt_", "_add_clicked");
    const std::uint32_t recentAt = row;
    const bool page = symbol == kRecentsClickEvent || symbol == kMoreClickEvent || symbol == kBackClickEvent;
    if (owner != kPanelActor && component != kPageElementId && !(owner == 0 && (friendRow || add || page))) return;
    State& s = S();
    {
      std::lock_guard<std::mutex> lock(s.eventMutex);
      const std::pair<std::uint64_t, std::uint64_t> kind{symbol, component};
      if (s.loggedKinds.size() < kMaxLoggedKinds &&
          std::find(s.loggedKinds.begin(), s.loggedKinds.end(), kind) == s.loggedKinds.end()) {
        s.loggedKinds.push_back(kind);
        Log(Level::Info,
            "[NEVR.MENU] friends panel event symbol=0x%016llx component=0x%016llx words=%016llx %016llx %016llx %016llx %016llx",
            static_cast<unsigned long long>(symbol), static_cast<unsigned long long>(component),
            static_cast<unsigned long long>(words[0]), static_cast<unsigned long long>(words[1]),
            static_cast<unsigned long long>(words[2]), static_cast<unsigned long long>(words[3]),
            static_cast<unsigned long long>(words[4]));
      }
    }
    if (friendRow) {
      OnRowClicked(friendAt, event);
    } else if (add) {
      nevr_menu_friends_recents::Clicked(recentAt);
      s.dirty.store(true);
    } else if (page) {
      if (symbol == kRecentsClickEvent) nevr_menu_friends_recents::Open();
      std::lock_guard<std::mutex> lock(s.mutex);
      if (symbol == kMoreClickEvent) {
        s.page = s.page + 1 < fl::Plan(evr_social::Friends()->friends_).size() ? s.page + 1 : 0;
      } else {
        s.recents = symbol == kRecentsClickEvent;
      }
      s.dirty.store(true);
      Log(Level::Info, "[NEVR.MENU] friends panel shows %s page=%u", s.recents ? "recent players" : "friends", s.page);
    }
  } catch (const std::exception& error) {
    Log(Level::Warning, "[NEVR.MENU] friends panel event failed reason=%s", error.what());
  }
}

void OnFrame() {
  if (!PackageAdded() || !nevr_ui_text::Ready()) return;
  nevr_menu_friends_profile::OnFrame();
  evr_logs::OnFrame();
  State& s = S();
  const std::uint64_t now = nevr_friends_platform::NowMs();
  const bool changed = nevr_menu_friends_recents::TakeChanged();
  const bool dirty = s.dirty.exchange(false);
  if (!dirty && !changed && now - s.lastCheckMs < kCheckIntervalMs) return;
  s.lastCheckMs = now;
  // A new canvas (the menu after a match) has its own texts and places once more.
  const std::uint64_t canvas = nevr_friends_platform::FindPicture(kPanelActor, evr::Symbol64("friend0_avatar")).menu;
  if (canvas != 0 && canvas != s.canvas) {
    if (s.canvas != 0) ForgetShown();
    evr_logs::MenuShows();
    s.canvas = canvas;
  }
  const auto friends = evr_social::Friends();
  const evr_social::Roster& roster = *friends;
  bool recents = false;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    recents = s.recents;
  }
  Text(evr::Symbol64("header_txt"), recents ? "RECENT PLAYERS" : "FRIENDS");
  nevr_menu_friends_recents::View view;
  if (recents) {
    view = nevr_menu_friends_recents::Current();
    ShowRecents(view);
  } else {
    ShowFriends(roster);
  }
  Place(evr::Symbol64("page_friends"), 0, recents ? fl::kHidden : 0);
  Place(evr::Symbol64("page_recents"), 0, recents ? 0 : fl::kHidden);
  // The pictures on screen, for menu_friends_avatars.cpp.
  std::vector<PictureSpot> pictures;
  for (std::uint32_t row = 0; row < kRows; ++row) pictures.push_back({Item("friend", row, "avatar"), 0, ""});
  for (std::uint32_t row = 0; row < kRecents; ++row) {
    pictures.push_back({Item("recent", row, "avatar"), 0, ""});
    if (row < view.players.size()) {
      pictures.back().player = view.players[row].id;
      pictures.back().url = view.players[row].avatarUrl;
    }
  }
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    for (std::uint32_t row = 0; row < kRows && !recents; ++row) {
      if (const evr_social::Friend* f = roster.Find(s.rowFriend[row])) {
        pictures[row].player = f->id;
        pictures[row].url = f->avatarUrl;
      }
    }
    s.pictures = std::move(pictures);
  }
  // One line whenever the number of friends changes (the first check included); names are never logged.
  if (roster.Count() != s.loggedCount) {
    Log(Level::Info, "[NEVR.MENU] friends panel rows friends=%u online=%u", roster.Count(), roster.Online());
    s.loggedCount = roster.Count();
  }
}

}  // namespace nevr_menu_friends_pack
