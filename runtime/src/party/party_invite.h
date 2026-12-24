// party/party_invite.h: the friends panel's invite. Atlas's party/invite needs a party, and a player outside one got
// "not_in_party" on every click (seen live, 2026-12-22). Now the party is made first, as the tablet's own invite does.
// Platform-free; the platform's party code sets the maker once at install.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include "social/social.h"

namespace evr_party {

struct PartyMaker {
  bool (*create)();   // asks for a party unless there is one or one is on its way; false when it cannot be asked for
  bool (*inParty)();  // whether the party exists
  void (*expect)(std::uint64_t senderId) = nullptr;  // take this player's next invite (party_request.h)
};
inline std::atomic<const PartyMaker*> g_partyMaker{nullptr};

constexpr int kPartyWaitMs = 5000;
constexpr int kPartyPollMs = 50;

/// `invite()` sends the invite and returns an evr_social::RpcReply; `sleep(ms)` waits. One retry, only after the
/// party exists; otherwise the first answer stands.
template <class Invite, class Sleep>
evr_social::RpcReply InviteMakingParty(const PartyMaker* maker, const Invite& invite, const Sleep& sleep) {
  evr_social::RpcReply first = invite();
  if (first.ok || first.error != "not_in_party" || maker == nullptr || !maker->create()) return first;
  for (int waited = 0; !maker->inParty(); waited += kPartyPollMs) {
    if (waited >= kPartyWaitMs) return first;
    sleep(kPartyPollMs);
  }
  return invite();
}

/// Worker threads only: it blocks for the requests and at most kPartyWaitMs for the party.
inline evr_social::RpcReply InviteFriendToParty(const std::string& userId) {
  return InviteMakingParty(
      g_partyMaker.load(), [&] { return evr_social::InviteToParty(userId); },
      [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); });
}

}  // namespace evr_party
