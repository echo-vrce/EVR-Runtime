#include "friends/menu_friends_recents.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

#include "friends/friends_layout.h"
#include "friends/friends_panel_platform.h"
#include "party/ask_limit.h"
#include "social/social.h"

namespace nevr_menu_friends_recents {
namespace {

using evr_social::Recent;
using nevr_friends_platform::Level;
using nevr_friends_platform::Log;

struct State {
  std::mutex mutex;
  std::vector<Recent> players;
  bool loading = false;
  bool loaded = false;
  std::string failed;  // the line that says why, "" = not failed
  evr_party::AskLimit limit;
  std::atomic<bool> changed{false};
};
State& S() {  // never destroyed: detached workers write to it
  static State* s = new State;
  return *s;
}

void Fetch() {
  const evr_social::RpcReply r = evr_social::CallRpc("friends/recent", "{}");
  std::vector<Recent> players;
  const bool ok = r.ok && evr_social::ParseRecents(r.body, nevr_friends_layout::kRecents, &players);
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.loading = false;
  s.failed = ok ? "" : evr_social::WhyNoRecents(r);
  if (ok) {
    s.loaded = true;
    for (Recent& p : players)  // a request that is on its way is not in Atlas's answer yet
      for (const Recent& old : s.players)
        if (old.id == p.id && old.state == Recent::State::kSending && p.state == Recent::State::kNone) p.state = old.state;
    s.players = std::move(players);
    Log(Level::Info, "[NEVR.MENU] recent players: %zu", s.players.size());
  } else {
    Log(Level::Warning, "[NEVR.MENU] recent players not read status=%ld error=%s", r.status, r.error.c_str());
  }
  s.changed.store(true);
}

void Send(std::uint64_t id, const std::string& userId) {
  const evr_social::RpcReply r = evr_social::CallRpc("friends/request", nlohmann::json{{"user_id", userId}}.dump());
  const Recent::State after = evr_social::AfterRequest(r);
  Log(Level::Info, "[NEVR.MENU] friend request to a recent player: %s", r.ok ? "sent" : r.error.c_str());
  if (after == Recent::State::kFriend) evr_social::RefreshSoon();
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (after == Recent::State::kFailed) s.limit.Forget(id);
  for (Recent& p : s.players)
    if (p.id == id) p.state = after;
  s.changed.store(true);
}

}  // namespace

void Open() {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.changed.store(true);
  if (s.loading) return;
  s.loading = true;
  std::thread(Fetch).detach();
}

View Current() {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  View v;
  v.players = s.players;
  v.title = !s.players.empty() ? "LAST 10 PLAYERS SEEN (" + std::to_string(s.players.size()) + ")"
            : s.loading        ? "LOADING..."
            : !s.failed.empty() ? s.failed
                               : "NO PLAYERS SEEN YET";
  return v;
}

bool Clicked(std::uint32_t row) {
  State& s = S();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (row >= s.players.size() || !evr_social::CanAsk(s.players[row])) return false;
  Recent& p = s.players[row];
  s.changed.store(true);
  if (!s.limit.MayAsk(p.id, nevr_friends_platform::NowMs())) {
    p.state = Recent::State::kWait;
    return false;
  }
  p.state = Recent::State::kSending;
  std::thread(Send, p.id, p.userId).detach();
  return true;
}

bool TakeChanged() { return S().changed.exchange(false); }

}  // namespace nevr_menu_friends_recents
