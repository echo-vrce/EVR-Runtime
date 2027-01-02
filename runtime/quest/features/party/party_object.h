// The game's Social object for parties on the Quest (port of runtime/src/party/party_pc.cpp's object, slots,
// dispatcher and frame sender). Platform-free apart from the GameOps it is handed, so it is tested against a stand-in
// of the game (tests/test_party_object.cpp). The wire protocol and party model are the PC's own
// runtime/src/party/party_rules.h, used unchanged.
//
// Quest differences from the PC object (party_pins.h has the evidence):
//   - 76 slots, not 75: Itanium's two destructor slots (11, 12) where MSVC has one; every PC slot >= 11 is one higher
//     (Initialize 9, Reset 13, Update 14 as lane F1 found). Overloads follow the Quest symbol order (MSVC reverses
//     overloaded virtuals): OpenNewSendInviteUI(local) 40, (local, target) 41; OpenPartyUI(local) 43, (local, target) 44.
//   - id getters (Host, MemberId, FriendId, RecentlyMetUserId) return the id in x0 instead of through an out pointer.
//   - the object layout (callbacks at +0x8, 15 x 0x20; +0x1f0 .. +0x2b4) is the PC's, MEASURED in CNSISocial's own
//     Initialize/Reset/EnterLobby/ExitLobby. The delegate's inner layout {instance, method[16], proxy} is INFERRED the
//     same; a callback is only called when GameOps::isGameCode says its proxy lies in libr15's code.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "party/friend_requests.h"

namespace evr::quest::party {

struct GameOps {
    // CJson::DecodeFrom(json, text, n) -> 0 ok.
    std::uint32_t (*jsonDecode)(void* json, const char* text, std::uint64_t n) = nullptr;
    // CJson::Reset(json).
    void (*jsonReset)(void* json) = nullptr;
    // CJson::EncodeToCompact(json, buf, &size, 0, "") -> 0 ok, size = length.
    std::uint32_t (*jsonEncode)(const void* json, char* buf, std::uint64_t* size, std::uint32_t flags,
                                const char* path) = nullptr;
    // SClientData::Send(broadcaster, peer, symbol, item, n, nullptr, 0) after checking the broadcaster's vtable; false =
    // not the known broadcaster, nothing sent.
    bool (*sendToPeer)(void* broadcaster, std::uint64_t peer, std::uint64_t symbol, const void* item,
                       std::uint64_t n) = nullptr;
    // The game's login connection now: evr_party::LoginLine's numbers. Game-loop thread.
    std::uint64_t (*loginPeer)() = nullptr;
    // Whether a callback's proxy is game code (libr15's executable range).
    bool (*isGameCode)(const void* fn) = nullptr;
    // The player's party id (social::AccountId), 0 = none: then no party request is made.
    std::uint64_t (*selfId)() = nullptr;
    // How far our own download of assets is (evr_party::DownloadPercent).
    int (*download)() = nullptr;
    // CR15NetGame's state, evr_party::PopupPlace::kUnknown when it cannot be read.
    int (*gameState)() = nullptr;
    // The match type of the lobby the net game is in, ~0 or 0 when there is none.
    std::uint64_t (*matchType)() = nullptr;
    // CR15NetGame::RequestProfile; false: no net game to ask yet.
    bool (*requestProfile)(std::uint64_t platform, std::uint64_t account) = nullptr;
};

constexpr std::size_t kQuestSlots = 76;

/// Builds the object and its vtable (once per call; tests call it again to start over).
void Build(const GameOps& ops);
void* Object();
void* const* Vtable();

/// Stage B's accessor rule (lane Y2's pick, design (a)): ours when the stock object is null OR its vptr equals
/// `SetStockSocialVptr`'s value (the stock CNSOVRSocial, libpnsovr base + 0x6a1478); any other non-null object is
/// returned untouched and logged once. With no known vptr (0) every non-null stock object is kept.
void* Accessor(void* stock);
void SetStockSocialVptr(std::uint64_t vptr);

/// The TcpBroadcaster dispatcher's arguments: LoginSuccess remembers the login connection (returns false: the game
/// still sees it); a party reply feeds the party model and returns true (the game never sees it; it has no listener).
bool Dispatch(void* self, std::uint64_t symbol, std::uint64_t peer, const void* data, std::uint64_t size);

/// Game-loop thread, once per frame: sends what the slots queued through the login connection.
void Frame();

/// The names/invites worker's side (party_quest.cpp runs it with evr_social::CallRpc / InviteToParty).
struct Work {
    std::vector<std::string> invites;   // Nakama user ids to invite
    std::vector<std::uint64_t> unnamed; // party ids without a name yet
    std::vector<evr_party::FriendAnswer> friendAnswers;
    bool fetchFriends = false;          // a friend message arrived: read the waiting requests now
};
Work WaitForWork(int timeoutMs);
void FriendsFetched(const std::vector<evr_party::FriendRequest>& waiting, evr_party::Ask kind);
void FriendAnswerLost(const std::string& key);
/// Invites a Nakama user; outside a party this makes one first.
void InviteUser(const std::string& userId);
/// The tablet's add friend button, with the player's game account number.
void AddFriend(std::uint64_t account);
/// What the invite popup asks now (friend_requests.h FriendReword); kNone: a party invite. Any thread.
evr_party::Ask FriendTextWanted();
/// The names request failed: invites are shown at once, without waiting for a name.
void NamesFailed();
void ApplyNames(const std::string& rpcBody);
void MarkAsked(const std::vector<std::uint64_t>& ids);

/// The member (the game's index) whose game account number is `account`, from what their runtime shared; -1: none. The
/// game compares platforms too and so misses a member who plays on another one.
int MemberByAccount(std::uint64_t account);
/// The platform code of a member's account; 0: ours, or their runtime does not say.
std::uint64_t MemberPlatform(std::uint32_t index);
/// Where a member is, for the line under their name; nullptr: not known.
const char* MemberPlace(std::uint32_t index);

/// Tests and the check list.
std::size_t QueuedCount();
std::uint64_t PartyId();

}  // namespace evr::quest::party
