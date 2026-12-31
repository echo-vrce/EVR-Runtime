// party/party_pc.cpp: our Social object for the stock Win10 echovr.exe (timestamp 0x6452dff6). Every address is
// checked against its bytes before it is used. Layouts and slot meanings were read from the game's own call sites;
// the evidence is in the git history: HANDOFF.md ("Parties on PC"), up to f0e264b.
//
// How it fits together:
//   - Social accessor (0x1406169C0, called once from CR15NetGame::Initialize): the stock one asks the platform DLL
//     for its Social object (nothing from pnsdemo; pnsovr's own, on Oculus rooms, with OVR). We always return ours; the game then calls Initialize (slot 9)
//     with its 15 party callbacks and drives the object every frame through Update (slot 13).
//   - The TcpBroadcaster's incoming dispatcher (0x140F85480): LoginSuccess tells us which broadcaster and peer is the
//     login service; the SNS party replies are fed to the party model (party_rules.h) and kept from the game, which
//     has no listener for them.
//   - Requests are queued and sent from the frame callback through the broadcaster's SendToPeer (vtable +0xA8).
//   - Party and member data are the game's CJson objects: loaded from Atlas's text, serialised to share ours.
//   - Names and invites to friends go through Atlas RPCs on a worker thread (party/names, party/invite).
#include "party/party.h"
#include "party/friend_requests.h"
#include "party/friend_service.h"
#include "earlyquit/lockout.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "cdn/cdn_store.h"
#include "evr/core.h"
#include "evr/frame.h"
#include "evr/ui_text.h"
#include "login/held_loss.h"
#include "party/full_lobby.h"
#include "party/login_line.h"
#include "party/party_download.h"
#include "party/party_invite.h"
#include "party/party_members.h"
#include "party/party_request.h"
#include "party/party_rules.h"
#include "party/party_share.h"
#include "party/tablet_friend.h"
#include "social/social.h"

namespace evr_party {
namespace {

using evr::Log;
using evr::LogLevel;

// ---- game addresses ----

// Social accessor (rcx = the platform module) -> the Social object or null.
constexpr std::uint64_t kAccessorVA = 0x1406169C0;
constexpr std::uint8_t kAccessorBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24,
                                           0x20, 0x57, 0x48, 0x81, 0xEC, 0x30, 0x02, 0x00, 0x00};
using AccessorFn = void* (*)(void*);
AccessorFn g_accessor = nullptr;

// TcpBroadcaster incoming dispatcher (this, symbol, peer, data, size); "no listeners are registered" when none.
constexpr std::uint64_t kDispatchVA = 0x140F85480;
constexpr std::uint8_t kDispatchBytes[] = {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10,
                                           0x53, 0x56, 0x41, 0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x48};
using DispatchFn = std::uint64_t (*)(void*, std::uint64_t, std::uint64_t, const void*, std::uint64_t);
DispatchFn g_dispatch = nullptr;

// The concrete broadcaster's vtable (RTTI SClientData) and its SendToPeer, slot 21:
// (this, peer, symbol, item, itemSize, buffer, bufferSize).
constexpr std::uint64_t kBroadcasterVtableVA = 0x141CD1130;
constexpr std::size_t kSendToPeerSlot = 0xA8 / 8;
constexpr std::uint64_t kSendToPeerVA = 0x140F8A9C0;
constexpr std::uint8_t kSendToPeerBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x4C, 0x89, 0x4C, 0x24, 0x20,
                                             0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10};
using SendToPeerFn = void (*)(void*, std::uint64_t, std::uint64_t, const void*, std::uint64_t, const void*,
                              std::uint64_t);

// CJson: load (json, text, length) -> 0 ok; clear (json); serialise (json, block[0x40], 0, "") with the text at
// block+0 and its length at block+0x30, then the block's reset (when [+0x1c] & 6) and destroy.
constexpr std::uint64_t kJsonLoadVA = 0x1405F0BD0;
constexpr std::uint8_t kJsonLoadBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x56, 0x57};
constexpr std::uint64_t kJsonClearVA = 0x1405ECE60;
constexpr std::uint8_t kJsonClearBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9};
constexpr std::uint64_t kJsonSerializeVA = 0x1405F1DC0;
constexpr std::uint8_t kJsonSerializeBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                                                0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10};
constexpr std::uint64_t kBlockResetVA = 0x1400D4E50;
constexpr std::uint8_t kBlockResetBytes[] = {0x83, 0x61, 0x1C, 0xFE, 0x33, 0xC0, 0x48, 0x89, 0x01};
constexpr std::uint64_t kBlockDestroyVA = 0x1400D2760;
constexpr std::uint8_t kBlockDestroyBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9,
                                               0x48, 0x83, 0x79, 0x08, 0x00};
struct JsonOps {
  std::uint32_t (*load)(void*, const char*, std::int64_t) = nullptr;
  void (*clear)(void*) = nullptr;
  void (*serialize)(void*, void*, std::uint64_t, const char*) = nullptr;
  void (*blockReset)(void*) = nullptr;
  void (*blockDestroy)(void*) = nullptr;
} g_json;
bool g_jsonReady = false;

// ---- the Social object ----

constexpr std::size_t kObjectBytes = 0xBA0;
constexpr std::size_t kCallbacksAt = 0x08;  // 15 delegates of 0x20: {instance, method[16], proxy}
constexpr std::size_t kCallbackCount = 15;
constexpr std::size_t kCallbackStride = 0x20;
constexpr std::size_t kPartyJson = 0x1F0;   // the party's CJson
constexpr std::size_t kLocalCount = 0x200;
constexpr std::size_t kMemberCount = 0x204;
constexpr std::size_t kMemberJsonPtr = 0x248;  // -> 10 member CJson objects of 16 bytes
constexpr std::size_t kMaxMembersAt = 0x250;
constexpr std::size_t kLobbyUuid = 0x260;
constexpr std::size_t kMatchType = 0x270;
constexpr std::size_t kTeam = 0x278;
constexpr std::size_t kLobbyType = 0x27A;
constexpr std::size_t kFlags = 0x27C;  // bit0 party data dirty, bit1 host wants joinable, bit2 creating,
                                       // bit3 joining, bit4 offline
constexpr std::size_t kRoomId = 0x2A8;
constexpr std::size_t kOwnerIndex = 0x2B0;
constexpr std::size_t kJoinPolicy = 0x2B4;

enum Cb : std::size_t {
  kCbCreated = 0, kCbJoined = 1, kCbJoinFailed = 2, kCbUpdated = 3, kCbHostChanged = 4, kCbLeft = 5,
  kCbKicked = 6, kCbInviteAccepted = 7, kCbMemberJoined = 9, kCbMemberUpdated = 10, kCbMemberLeft = 11,
  kCbInviteReceived = 14,
};

alignas(16) std::uint8_t g_object[kObjectBytes];
alignas(16) std::uint8_t g_memberJson[16 * kMaxMembers];
constexpr std::size_t kSlotCount = 75;
constexpr std::size_t kGuardSlots = 10;
void* g_vtable[kSlotCount + kGuardSlots];

std::uint8_t* Obj(void* self) { return static_cast<std::uint8_t*>(self); }
std::uint32_t Get32(void* self, std::size_t at) {
  std::uint32_t v;
  std::memcpy(&v, Obj(self) + at, 4);
  return v;
}
void Put32(void* self, std::size_t at, std::uint32_t v) { std::memcpy(Obj(self) + at, &v, 4); }
void Put64(void* self, std::size_t at, std::uint64_t v) { std::memcpy(Obj(self) + at, &v, 8); }
void* MemberJson(std::size_t i) { return g_memberJson + 16 * i; }

// ---- shared state (the dispatcher may run off the game-loop thread) ----

std::mutex g_mutex;
Party g_party;
void* g_broadcaster = nullptr;
LoginLine g_line;
int g_otherPeerLogs = 5;
bool g_haveLogin = false;
std::vector<Message> g_outbox;
std::map<std::uint64_t, std::string> g_names;  // account id -> name
std::set<std::string> g_interned;              // names handed to the game: never freed
std::atomic<bool> g_installed{false};

// Worker (names and invites).
std::condition_variable g_wake;
std::vector<std::string> g_inviteQueue;  // Nakama user ids
bool g_wakeSoon = false;

// Invite popups wait for the sender's name (the popup reads it once, when it opens), at most this long.
constexpr std::uint64_t kInviteNameWaitMs = 3000;
std::map<std::uint64_t, std::uint64_t> g_inviteSeen;  // invite's party id -> when we first saw it (ms)
std::set<std::uint64_t> g_invitePopped;               // invites whose popup was raised

const char* Intern(const std::string& s) { return g_interned.insert(s).first->c_str(); }

void Queue(const std::vector<Message>& msgs, const char* what) {
  if (msgs.empty()) return;
  for (const Message& m : msgs) g_outbox.push_back(m);
  Log(LogLevel::Info, "[EVR.PARTY] %s: %zu request(s) queued", what, msgs.size());
}

void EnsureSelf() {
  if (g_party.Self() == 0) g_party.SetSelf(evr_social::AccountId());
}

std::string NameOf(std::uint64_t id) {
  const auto it = g_names.find(id);
  if (it != g_names.end() && !it->second.empty()) return it->second;
  return "PLAYER";
}

// ---- callbacks into the game ----

std::uint8_t* Delegate(std::size_t i) { return g_object + kCallbacksAt + kCallbackStride * i; }
void* DelegateProxy(std::size_t i) {
  void* fn;
  std::memcpy(&fn, Delegate(i) + 0x18, 8);
  return fn;
}
void* DelegateInstance(std::size_t i) {
  void* p;
  std::memcpy(&p, Delegate(i), 8);
  return p;
}

void Call(std::size_t i) {
  if (void* fn = DelegateProxy(i)) reinterpret_cast<void (*)(void*, void*)>(fn)(DelegateInstance(i), Delegate(i) + 8);
}
void CallU32(std::size_t i, std::uint32_t v) {
  if (void* fn = DelegateProxy(i))
    reinterpret_cast<void (*)(void*, void*, std::uint32_t)>(fn)(DelegateInstance(i), Delegate(i) + 8, v);
}
void CallIdName(std::size_t i, std::uint64_t id, const char* name) {
  if (void* fn = DelegateProxy(i))
    reinterpret_cast<void (*)(void*, void*, std::uint64_t, const char*)>(fn)(DelegateInstance(i), Delegate(i) + 8, id,
                                                                             name);
}
bool Gate(std::size_t i) {
  void* fn = DelegateProxy(i);
  if (fn == nullptr) return true;
  const std::uint64_t r = reinterpret_cast<std::uint64_t (*)(void*, void*)>(fn)(DelegateInstance(i), Delegate(i) + 8);
  return (r & 0xFFFFFFFFULL) != 0;
}

// ---- party data ----

std::uint64_t g_slotMember[kMaxMembers] = {};
JsonText g_slotData[kMaxMembers];
std::uint64_t g_slotAccount[kMaxMembers] = {};  // each member's game account number (party_share.h), 0 = not said
std::uint64_t g_slotPlace[kMaxMembers] = {};     // the match type each member is in (party_members.h)
std::uint64_t g_sharedAccount = 0;               // ours, as last shared
std::uint64_t g_sharedPlace = 0;
std::atomic<std::uint64_t> g_ownPlatform{0};     // our account's platform code, read with its number
MemberBook g_book;
OwnPlace g_ownPlace;
MemberPlaces g_places;
JoinHold g_joins;
ProfileAsks g_profiles;
DownloadShare g_downloadShare;                   // our download of assets, as the party hears it (party_download.h)
DownloadWait g_downloadWait;                     // theirs
JsonText g_partyLoaded;
bool g_partyJsonOurs = true;                     // the party JSON is what we wrote as the leader, not what a leader sent
bool g_tookOver = false;                         // we became the leader: the members get our data without waiting for a change
std::uint64_t g_sharedParty = 0;
bool g_memberWritten = false;
std::string g_lastShared[2];

bool Load(void* json, const std::string& text, const char* what) {
  const std::uint32_t r = g_json.load(json, text.data(), static_cast<std::int64_t>(text.size()));
  if (r != 0) Log(LogLevel::Warning, "[EVR.PARTY] %s data not loaded (%zu bytes, result %u)", what, text.size(), r);
  return r == 0;
}

bool Serialize(void* json, std::string* out) {
  alignas(16) std::uint8_t block[0x40] = {};
  g_json.serialize(json, block, 0, "");
  const char* text;
  std::uint64_t len;
  std::uint32_t flags;
  std::memcpy(&text, block, 8);
  std::memcpy(&len, block + 0x30, 8);
  std::memcpy(&flags, block + 0x1C, 4);
  out->assign(text != nullptr ? text : "", text != nullptr ? static_cast<std::size_t>(len) : 0);
  if ((flags & 6U) != 0) g_json.blockReset(block);
  g_json.blockDestroy(block);
  while (!out->empty() && out->back() == '\0') out->pop_back();
  if (out->find_first_not_of(" \t\r\n") == std::string::npos) *out = "{}";
  const nlohmann::json j = nlohmann::json::parse(*out, nullptr, false);
  return !j.is_discarded() && j.is_object();
}

void ClearJson(void* self) {
  if (g_jsonReady) {
    g_json.clear(Obj(self) + kPartyJson);
    for (std::size_t i = 0; i < kMaxMembers; ++i) g_json.clear(MemberJson(i));
  }
  std::memset(Obj(self) + kPartyJson, 0, 16);
  std::memset(g_memberJson, 0, sizeof(g_memberJson));
  for (std::size_t i = 0; i < kMaxMembers; ++i) {
    g_slotMember[i] = 0;
    g_slotAccount[i] = 0;
    g_slotPlace[i] = 0;
    g_downloadWait.Gone(i);
    g_slotData[i].reset();
  }
  g_partyLoaded.reset();
  g_sharedParty = 0;
  g_lastShared[0].clear();
  g_lastShared[1].clear();
}

// Loads what Atlas sent for the other members (slots 1..9) and, for a member, the party's data.
void LoadReceived(void* self, const std::vector<Member>& members) {
  if (!g_jsonReady) return;
  for (std::size_t i = 1; i < kMaxMembers; ++i) {
    const std::uint64_t id = i < members.size() ? members[i].id : 0;
    const JsonText data = i < members.size() ? members[i].data : nullptr;
    if (g_slotMember[i] == id && g_slotData[i] == data) continue;
    g_slotAccount[i] = 0;
    g_slotPlace[i] = 0;
    g_downloadWait.Gone(i);
    if (data != nullptr) {
      const Received got = FromParty(*data);
      if (got.download >= 0) g_downloadWait.Said(i, got.download, GetTickCount64());
      const std::uint64_t at = g_places.Said(id, got.server, got.own);
      Load(MemberJson(i), WithPlace(got.json, at), "member");
      g_slotAccount[i] = got.account;
      g_slotPlace[i] = at;
      g_book.Learn(id, {got.platform, got.account});
      g_profiles.Known(id, {got.platform, got.account});
      const char* place = PlaceText(at);
      Log(LogLevel::Info, "[EVR.PARTY] member %zu: game account %s, platform %d, %s", i,
          got.account != 0 ? "known" : "not said (an older version)", static_cast<int>(got.platform),
          place != nullptr ? place : "place not said");
    } else if (g_slotData[i] != nullptr)
      g_json.clear(MemberJson(i));
    g_slotMember[i] = id;
    g_slotData[i] = data;
  }
  if (g_party.IsHost()) {
    if (!g_partyJsonOurs) {  // we were a member: the old leader's data goes on as ours, without their search
      std::string text;
      if (Serialize(Obj(self) + kPartyJson, &text)) Load(Obj(self) + kPartyJson, TakenOver(text), "party");
      g_partyLoaded.reset();
      g_tookOver = g_party.InParty();
    }
    g_partyJsonOurs = true;
    return;
  }
  const JsonText party = g_party.PartyData();
  if (g_partyJsonOurs || party != g_partyLoaded) {  // no longer the leader: nothing of ours stays, the game follows what is here
    if (party != nullptr)
      Load(Obj(self) + kPartyJson, FromParty(*party).json, "party");
    else
      g_json.clear(Obj(self) + kPartyJson);
    g_partyLoaded = party;
    g_partyJsonOurs = false;
  }
}

// Shares the host's party data when the game marked it dirty, and ours when the game wrote it.
std::uint64_t CachedAccountNumber();

void ShareLocal(void* self) {
  if (!g_jsonReady || !g_party.InParty() || g_party.Busy()) return;
  const bool fresh = g_party.PartyId() != g_sharedParty;
  if (fresh) {
    g_sharedParty = g_party.PartyId();
    g_memberWritten = true;
    g_downloadShare = {};
    g_lastShared[0].clear();
    g_lastShared[1].clear();
  }
  std::string text;
  const std::uint32_t flags = Get32(self, kFlags);
  if (g_party.IsHost() && ((flags & 1U) != 0 || fresh || g_tookOver)) {
    if (g_tookOver) {
      g_lastShared[0].clear();
      Log(LogLevel::Info, "[EVR.PARTY] we lead now: the members get our data");
    }
    g_tookOver = false;
    Put32(self, kFlags, flags & ~1U);
    if (Serialize(Obj(self) + kPartyJson, &text) && (text = ForSending(text, 0)) != g_lastShared[0]) {
      g_lastShared[0] = text;
      Queue(g_party.Share(kScopeParty, text), "party data (party)");
    }
  }
  const std::uint64_t account = CachedAccountNumber();
  const int download = DownloadPercent(evr_cdn::CurrentProgress());
  const bool progress = g_downloadShare.Due(download, GetTickCount64());
  const std::uint64_t place = g_ownPlace.Get();
  if (g_memberWritten || progress || account != g_sharedAccount || place != g_sharedPlace) {  // the account is known only some time after the login
    g_memberWritten = false;
    g_sharedAccount = account;
    g_sharedPlace = place;
    if (Serialize(MemberJson(0), &text) && ((text = ForSending(text, account, download, g_ownPlatform.load(), place)) != g_lastShared[1] || progress)) {
      g_lastShared[1] = text;
      Queue(g_party.Share(kScopeMember, text), "party data (member)");
    }
  }
}

void SyncObject(void* self, const std::vector<Member>& members) {
  Put64(self, kRoomId, g_party.RoomId());
  std::uint32_t owner = 0;
  for (std::size_t i = 0; i < members.size(); ++i)
    if (members[i].id == g_party.Owner()) owner = static_cast<std::uint32_t>(i);
  Put32(self, kOwnerIndex, owner);
  if (Get32(self, kLocalCount) != 0) Put32(self, kMemberCount, static_cast<std::uint32_t>(members.size()));
  std::uint32_t flags = Get32(self, kFlags);
  flags = g_party.Creating() ? (flags | 4U) : (flags & ~4U);
  flags = g_party.Joining() ? (flags | 8U) : (flags & ~8U);
  Put32(self, kFlags, flags);
  Put32(self, kMaxMembersAt, static_cast<std::uint32_t>(kMaxMembers));
  const std::uintptr_t json = reinterpret_cast<std::uintptr_t>(g_memberJson);
  std::memcpy(Obj(self) + kMemberJsonPtr, &json, 8);
}

bool HostWantsJoinable(void* self) { return (Get32(self, kFlags) & 2U) != 0; }

void ResetFields(void* self) {
  ClearJson(self);
  Put32(self, kFlags, (Get32(self, kFlags) & ~1U) | 2U);
  Put32(self, kLocalCount, 0);
  Put32(self, kMemberCount, 0);
  Put64(self, kMatchType, ~0ULL);
  const std::uint16_t team = 0xFFFF;
  std::memcpy(Obj(self) + kTeam, &team, 2);
  Obj(self)[kLobbyType] = 2;
}

const char* EventName(EventKind k) {
  switch (k) {
    case EventKind::kCreated: return "created";
    case EventKind::kCreateFailed: return "create failed";
    case EventKind::kJoined: return "joined";
    case EventKind::kJoinFailed: return "join failed";
    case EventKind::kUpdated: return "party data";
    case EventKind::kHostChanged: return "leader changed";
    case EventKind::kLeft: return "left";
    case EventKind::kKicked: return "kicked";
    case EventKind::kMemberJoined: return "member joined";
    case EventKind::kMemberUpdated: return "member data";
    case EventKind::kMemberLeft: return "member left";
    case EventKind::kInviteReceived: return "invite received";
  }
  return "?";
}

// ---- slots ----

void S_Nop(void*) {}
void S_NopU32(void*, std::uint32_t) {}
void S_NopU32U32(void*, std::uint32_t, std::uint32_t) {}
std::uint64_t S_Zero(void*) { return 0; }
std::uint64_t S_ZeroU32(void*, std::uint32_t) { return 0; }
const char* S_EmptyU32(void*, std::uint32_t) { return ""; }
std::uint64_t* S_OutZero(void*, std::uint64_t* out, std::uint32_t) {
  if (out != nullptr) *out = 0;
  return out;
}

void JoinParty(void* self, std::uint64_t partyId);

void S_JoinInternal(void* self, std::uint64_t partyId) { JoinParty(self, partyId); }

// What the game gets as a member's id: the game account (party_members.h). Our own is the one it puts in its own requests
// (the lobby find's evr id): Atlas closed the connection on a find with "mismatched evr id" DMO-<discord id> vs
// DMO-<login number>, 2026-11-17 23:51. Under g_mutex.
std::uint64_t GameId(std::uint64_t member) {
  if (member != 0 && member == g_party.Self())
    if (const std::uint64_t own = CachedAccountNumber()) return own;
  return g_book.GameId(member);
}

void S_Leave(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Queue(g_party.Leave(), "leave");
}

std::uint32_t S_JoinableInternal(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.Locked() ? 0U : 1U;
}

void S_SetJoinableInternal(void*, std::uint32_t joinable) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Queue(g_party.SetLocked(joinable == 0), joinable != 0 ? "unlock" : "lock");
}

// SendInvite and the invite UI's target: a friend's id from the FriendId slot (Roster::GameIdAt), or the
// account number of a player in the lobby who is no friend.
void InviteFriend(std::uint64_t target) {
  const auto friends = evr_social::Friends();
  const evr_social::Friend* f = friends->FindGameId(target);
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  if (g_party.Self() == 0) {
    Log(LogLevel::Warning, "[EVR.PARTY] invite: no account id in the game's login config");
    return;
  }
  if (f == nullptr || f->userId.empty()) {
    Queue(g_party.QueueAccountInvite(target), "invite by account number (creates the party)");
    Log(LogLevel::Info, "[EVR.PARTY] invite to a player who is not in the friends list queued");
    return;
  }
  Queue(g_party.QueueInvite(f->userId), "invite (creates the party)");
  Log(LogLevel::Info, "[EVR.PARTY] invite to %s queued", f->name.c_str());
}

void S_SendInvite(void*, std::uint64_t target) { InviteFriend(target); }

// ---- friend requests (friend_requests.h), under g_mutex ----

FriendRequests g_friendRequests;
PopupPlace g_popupPlace;
int GameState() {
  const void* const game = evr_earlyquit::NetGame();
  return game != nullptr && evr::IsReadable(game, 4) ? *static_cast<const std::int32_t*>(game) : PopupPlace::kUnknown;
}
std::vector<FriendAnswer> g_friendAnswers;  // for the worker
bool g_friendFetch = true;
std::atomic<Ask> g_friendText{Ask::kNone};
AwaitedInvite g_awaited;  // the invite we asked a friend for

/// The tablet's add friend button.
void AskFriend(std::uint64_t account) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  if (account == 0 || g_party.Self() == 0 || account == g_party.Self() || account == CachedAccountNumber()) {
    Log(LogLevel::Info, "[EVR.PARTY] friend request not sent: %s",
        account == 0 ? "the tablet names no player" : g_party.Self() == 0 ? "our own id is not known yet" : "that is us");
    return;
  }
  if (!g_friendRequests.MayAsk(account, GetTickCount64())) {
    Log(LogLevel::Info, "[EVR.PARTY] friend request not sent: asked a moment ago, or too many at once");
    return;
  }
  Queue({Standard(sym::kFriendInvite, g_party.SelfUuid(), account)}, "friend request");
}

// CR15NetGame::OpenFriendRequestUI(SNSUserID): stock gives up when the player's platform is not ours. Atlas has one
// friend list for everyone, so every player can be asked.
constexpr std::uint64_t kOpenFriendVA = 0x1401870F0;
constexpr std::uint8_t kOpenFriendBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48,
                                             0x83, 0xB9, 0xC8, 0x47, 0x06, 0x00, 0x00, 0x48, 0x8B, 0xFA};
void (*g_openFriend)(void*, const std::uint64_t*) = nullptr;
void OpenFriendHook(void*, const std::uint64_t* user) {
  if (user != nullptr) AskFriend(user[1]);
}

// The friends panel's invite outside a party (party_invite.h).
bool MakeParty() {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  if (g_party.Self() == 0) return false;
  Queue(g_party.Create(), "create (friends panel invite)");
  return true;
}
bool HaveParty() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.InParty() && !g_party.Busy();
}
void ExpectInvite(std::uint64_t senderId) { g_awaited.Expect(senderId, GetTickCount64()); }
constexpr PartyMaker kPartyMaker{&MakeParty, &HaveParty, &ExpectInvite};

std::uint64_t S_Initialize(void* self, std::uint32_t maxUsers, const void* callbacks) {
  if (callbacks != nullptr)
    std::memcpy(Obj(self) + kCallbacksAt, callbacks, kCallbackCount * kCallbackStride);
  else
    std::memset(Obj(self) + kCallbacksAt, 0, kCallbackCount * kCallbackStride);
  Log(LogLevel::Info, "[EVR.PARTY] social object initialised (max users %u, callbacks %s)", maxUsers,
      callbacks != nullptr ? "set" : "none");
  return 0;
}

void S_Shutdown(void* self) {
  std::memset(Obj(self) + kCallbacksAt, 0, kCallbackCount * kCallbackStride);
  Log(LogLevel::Info, "[EVR.PARTY] social object shut down");
}

// Reset: the game calls it whenever its social-disabled bits clear (around matchmaking). It clears the object's
// fields only; the party itself stays (Atlas keeps it across matches, and the next Update fills the fields again).
void S_Reset(void* self) {
  ResetFields(self);
  Log(LogLevel::Info, "[EVR.PARTY] social object reset (the party is kept)");
}

void S_SetLocalUser(void* self, std::uint32_t index) {
  if (index != 0) return;
  Put32(self, kLocalCount, 1);
  if (Get32(self, kMemberCount) == 0) Put32(self, kMemberCount, 1);
}

void S_SetJoinPolicy(void* self, std::uint32_t policy) {
  Put32(self, kJoinPolicy, policy);
  std::lock_guard<std::mutex> lock(g_mutex);
  Queue(g_party.SetJoinPolicy(policy), "join policy");
}

void S_Pass(void*, std::uint32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Queue(g_party.Pass(index), "pass leadership");
}

void S_Kick(void*, std::uint32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Queue(g_party.Kick(index), "kick");
}

std::uint32_t S_Ready(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.InParty() && !g_party.Joining() ? 1U : 0U;
}

std::uint32_t S_JoinPolicy(void* self) { return Get32(self, kJoinPolicy); }

std::uint32_t S_Joinable(void* self) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.Joinable(HostWantsJoinable(self)) ? 1U : 0U;
}

std::uint64_t* S_Host(void*, std::uint64_t* out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  if (out != nullptr) *out = GameId(g_party.Owner());
  return out;
}

std::uint32_t S_IsHost(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.HostForGame() ? 1U : 0U;
}

std::uint64_t S_Id(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.RoomId();
}

std::uint32_t S_MemberCount(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return static_cast<std::uint32_t>(g_party.MemberCount());
}

// The game's own login account id: the lobby's [[+0x910]]+0x28D0 user object, read by 0x140618690 (the reader the
// lobby uses for its own id at 0x140180582; it returns {platform, number}).
std::uint64_t GameAccountNumber() {
  auto read = [](const void* base, std::size_t off) -> std::uint64_t {
    if (base == nullptr) return 0;
    const auto* at = static_cast<const std::uint8_t*>(base) + off;
    if (!evr::IsReadable(at, 8)) return 0;
    std::uint64_t v;
    std::memcpy(&v, at, 8);
    return v;
  };
  using ReadId = std::uint64_t* (*)(void* user, std::uint64_t* out);
  constexpr std::uintptr_t kReadIdVA = 0x140618690;
  static const std::uint8_t kProlog[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20};
  static void* const fn = evr::ResolveVA(kReadIdVA);
  static const bool ok = fn != nullptr && evr::IsReadable(fn, sizeof(kProlog)) &&
                         std::memcmp(fn, kProlog, sizeof(kProlog)) == 0;
  if (!ok) {
    static bool said = false;
    if (!said) Log(LogLevel::Warning, "[EVR.PARTY] own account reader 0x140618690 not found");
    said = true;
    return 0;
  }
  const auto lobby = read(evr_earlyquit::NetGame(), 0x40);
  const auto session = read(reinterpret_cast<const void*>(lobby), 0x910);
  const auto owner = read(reinterpret_cast<const void*>(session), 0);
  const auto user = read(reinterpret_cast<const void*>(owner), 0x28D0);
  std::uint64_t out[2] = {0, 0};
  if (user != 0 && read(reinterpret_cast<const void*>(user), 0) != 0)
    reinterpret_cast<ReadId>(fn)(reinterpret_cast<void*>(user), out);
  if (out[1] != 0) g_ownPlatform = PlatformOf(out[0]);
  static std::uint64_t lastLogged = ~0ull;
  if (out[1] != lastLogged) {
    lastLogged = out[1];
    Log(LogLevel::Info, "[EVR.PARTY] own account: netgame=%p lobby=%llx session=%llx owner=%llx user=%llx -> %llu-%llu",
        evr_earlyquit::NetGame(), (unsigned long long)lobby, (unsigned long long)session, (unsigned long long)owner,
        (unsigned long long)user, (unsigned long long)out[0], (unsigned long long)out[1]);
  }
  return out[1];
}

// GameAccountNumber follows five pointers with a VirtualQuery each. MemberId is asked for by the game constantly
// and from every thread: uncached it cost the main thread most of the lobby frame (sampled 2026-12-21). The number
// is the login's and does not change in a session: re-read once a second at most, and while it is still unknown.
std::uint64_t CachedAccountNumber() {
  static std::atomic<std::uint64_t> cached{0};
  static std::atomic<std::uint64_t> readAt{0};
  const std::uint64_t now = GetTickCount64();
  const std::uint64_t at = readAt.load(std::memory_order_relaxed);
  if (now - at < 1000) return cached.load(std::memory_order_relaxed);
  readAt.store(now, std::memory_order_relaxed);
  const std::uint64_t v = GameAccountNumber();
  if (v != 0) cached.store(v, std::memory_order_relaxed);
  return v != 0 ? v : cached.load(std::memory_order_relaxed);
}

std::uint64_t* S_MemberId(void*, std::uint64_t* out, std::uint32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  if (out == nullptr) return out;
  // The local member is always index 0, also while our party id is not known yet: the game then must not get 0.
  const std::uint64_t own = index == 0 ? CachedAccountNumber() : 0;
  *out = own != 0 ? own : GameId(g_party.MemberIdAt(index));
  return out;
}

const char* S_MemberName(void*, std::uint32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  const std::uint64_t id = g_party.MemberIdAt(index);
  return id == 0 ? "" : Intern(NameOf(id));
}

std::uint32_t S_MemberVisible(void*, std::uint32_t) { return 1; }

// Only our own member data (index 0) is writable; the next Update shares it.
void* S_MemberDataWritable(void* self, std::int32_t index) {
  if (index != 0 || Get32(self, kLocalCount) == 0) return nullptr;
  g_memberWritten = true;
  return MemberJson(0);
}

void S_EnterLobby(void* self, const void* uuid, std::uint64_t matchType, std::uint16_t team, std::uint8_t lobbyType,
                  int offline) {
  if (uuid != nullptr) std::memcpy(Obj(self) + kLobbyUuid, uuid, 16);
  Put64(self, kMatchType, matchType);
  std::memcpy(Obj(self) + kTeam, &team, 2);
  Obj(self)[kLobbyType] = lobbyType;
  const std::uint32_t flags = Get32(self, kFlags);
  Put32(self, kFlags, offline != 0 ? (flags | 0x10U) : (flags & ~0x10U));
}
void S_EnterLobbySession(void* self, const void* uuid, std::uint64_t matchType, std::uint16_t team,
                         std::uint8_t lobbyType) {
  S_EnterLobby(self, uuid, matchType, team, lobbyType, 0);
}
void S_EnterLobbyRegistration(void* self, const void* uuid, std::uint64_t matchType, std::uint16_t team) {
  if (uuid != nullptr) std::memcpy(Obj(self) + kLobbyUuid, uuid, 16);
  Put64(self, kMatchType, matchType);
  std::memcpy(Obj(self) + kTeam, &team, 2);
}
void S_ExitLobby(void* self) {
  Put64(self, kMatchType, ~0ULL);
  const std::uint16_t team = 0xFFFF;
  std::memcpy(Obj(self) + kTeam, &team, 2);
  Obj(self)[kLobbyType] = 2;
  Put32(self, kFlags, Get32(self, kFlags) & ~0x10U);
}

void S_OpenFriendRequestUI(void*, std::uint64_t, std::uint64_t account) { AskFriend(account); }
void S_OpenInviteUITarget(void*, std::uint32_t, std::uint64_t target) { InviteFriend(target); }
void S_OpenPartyUITarget(void*, std::uint32_t, std::uint64_t) {}

void S_RefreshFriends(void*) { evr_social::RefreshSoon(); }
std::uint32_t S_FriendCount(void*) { return evr_social::Friends()->Count(); }
std::uint32_t S_FriendOnline(void*) { return evr_social::Friends()->Online(); }
std::uint32_t S_FriendOffline(void*) {
  const auto friends = evr_social::Friends();
  return friends->Count() - friends->Online();
}
std::uint64_t* S_FriendId(void*, std::uint64_t* out, std::uint32_t index) {
  if (out != nullptr) *out = evr_social::Friends()->GameIdAt(index);
  return out;
}
// The game may keep the pointer after the friend is gone.
const char* S_FriendName(void*, std::uint32_t index) {
  const auto friends = evr_social::Friends();
  std::lock_guard<std::mutex> lock(g_mutex);
  return Intern(friends->NameAt(index));
}
std::uint32_t S_FriendStatus(void*, std::uint32_t index) { return evr_social::Friends()->OnlineAt(index) ? 2U : 0U; }
const char* S_FriendStatusText(void*, std::uint32_t index) {
  const auto friends = evr_social::Friends();
  const evr_social::Roster& r = *friends;
  return index < r.Count() ? FriendStatusText(r.OnlineAt(index)) : "";
}

// An online friend who is not in the party, while an invite may go out (none in flight, room left).
std::uint32_t S_FriendIsInvitable(void* self, std::uint32_t index) {
  const auto friends = evr_social::Friends();
  const evr_social::Roster& r = *friends;
  if (!r.OnlineAt(index) || index >= r.Count()) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_party.CanInvite(HostWantsJoinable(self)) ? 1U : 0U;
}

// An invite is hidden from the game until its sender is named (or kInviteNameWaitMs passed): the game
// reads a sender's name as soon as the invite count goes up, and keeps that name. Caller holds g_mutex.
bool g_namesDown = false;  // the last names request failed: waiting for a sender's name would be for nothing
bool InviteShown(const Invite& inv) {
  if (g_namesDown || g_names.find(inv.senderId) != g_names.end()) return true;
  const std::uint64_t now = GetTickCount64();
  const std::uint64_t seen = g_inviteSeen.emplace(inv.partyId, now).first->second;
  return now - seen >= kInviteNameWaitMs;
}
// The game's index-th invite (newest first) among the shown ones, and its index in the model.
const Invite* VisibleInvite(std::int32_t index, std::size_t* modelIndex = nullptr) {
  if (index < 0) return nullptr;
  std::int32_t at = 0;
  for (std::size_t i = 0; g_party.InviteAt(i) != nullptr; ++i) {
    const Invite* inv = g_party.InviteAt(i);
    if (!InviteShown(*inv)) continue;
    if (at++ == index) {
      if (modelIndex != nullptr) *modelIndex = i;
      return inv;
    }
  }
  return nullptr;
}

std::uint32_t PartyInvitesShown() {
  std::uint32_t n = 0;
  for (std::size_t i = 0; g_party.InviteAt(i) != nullptr; ++i) n += InviteShown(*g_party.InviteAt(i)) ? 1U : 0U;
  return n;
}
/// The request that stands in the game's invite list at `index`, or nullptr.
const FriendRequest* FriendAt(std::int32_t index) { return index == 0 ? g_friendRequests.Shown() : nullptr; }
/// A party invite the game may see: none while the list is a friend request's.
const Invite* ListedInvite(std::int32_t index, std::size_t* modelIndex = nullptr) {
  return g_friendRequests.PartyListShown() ? VisibleInvite(index, modelIndex) : nullptr;
}
/// The player's answer to a friend request at `index`; false: it is a party invite's.
bool AnswerFriend(std::int32_t index, bool accept) {
  if (FriendAt(index) == nullptr) return false;
  const FriendAnswer answer = g_friendRequests.Answer(accept, GetTickCount64());
  g_friendAnswers.push_back(answer);
  g_wakeSoon = true;
  g_wake.notify_one();
  Log(LogLevel::Info, "[EVR.PARTY] %s request answered: %s", g_friendAnswers.back().kind == Ask::kParty ? "party" : "friend",
      accept ? "yes" : "no");
  return true;
}

std::uint32_t S_InviteCount(void*) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_friendRequests.Shown() != nullptr) return 1;
  return g_friendRequests.PartyListShown() ? PartyInvitesShown() : 0;
}
const char* S_InviteSender(void*, std::int32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const Invite* inv = ListedInvite(index);
  const FriendRequest* asks = FriendAt(index);
  const char* name = asks != nullptr ? Intern(asks->name) : inv == nullptr ? "" : Intern(NameOf(inv->senderId));
  static std::string last;
  const std::string key = std::to_string(index) + "=" + name;
  if (key != last) {
    last = key;
    Log(LogLevel::Info, "[EVR.PARTY] game read invite %d sender: %s", index, name);
  }
  return name;
}
std::uint64_t S_InviteSentTime(void*, std::int32_t index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (FriendAt(index) != nullptr) return static_cast<std::uint64_t>(std::time(nullptr));
  const Invite* inv = ListedInvite(index);
  return inv == nullptr ? 0 : inv->sentTime;
}

void AcceptParty(std::uint64_t party) {
  if (!Gate(kCbInviteAccepted)) {
    Log(LogLevel::Info, "[EVR.PARTY] accept invite: the game declined");
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  for (std::size_t i = 0; g_party.InviteAt(i) != nullptr; ++i)  // the same invite, wherever it now is
    if (g_party.InviteAt(i)->partyId == party) {
      Queue(g_party.AcceptInvite(i), "accept invite");
      return;
    }
}

void S_AcceptInvite(void*, std::int32_t index) {
  std::uint64_t party = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (AnswerFriend(index, true)) return;
    const Invite* inv = ListedInvite(index);
    if (inv == nullptr) return;
    party = inv->partyId;
  }
  AcceptParty(party);
}

void S_DismissInvite(void*, std::int32_t index) {
  if (index < 0) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (AnswerFriend(index, false)) return;
  EnsureSelf();
  std::size_t at = 0;
  if (ListedInvite(index, &at) == nullptr) return;
  Queue(g_party.DismissInvite(at), "dismiss invite");
}

void JoinParty(void*, std::uint64_t partyId) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (partyId == 0 || g_party.Busy() || partyId == g_party.PartyId()) return;
  }
  if (!Gate(kCbInviteAccepted)) {
    Log(LogLevel::Info, "[EVR.PARTY] join: the game declined");
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  EnsureSelf();
  Queue(g_party.Join(partyId), "join");
}

// The leader waits while a member downloads assets (party_download.h). Under g_mutex.
void FollowDownloads() {
  const int percent = g_downloadWait.Percent(g_party.InParty() && g_party.IsHost(), GetTickCount64());
  const int before = evr_cdn::g_partyWait.exchange(percent);
  if ((percent < 0) != (before < 0))
    Log(LogLevel::Info, "[EVR.PARTY] %s", percent < 0 ? "every member has the assets: matches can be searched for again"
                                                      : "a member downloads assets: no match search until it is done");
}

// CR15NetGame::RequestProfile(SNSUserID*): the players' profiles (stats, what they own) are kept by account.
constexpr std::uint64_t kRequestProfileVA = 0x1401A1930;
constexpr std::uint8_t kRequestProfileBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89,
                                                 0x7C, 0x24, 0x20, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24};
bool RequestProfile(std::uint64_t platform, std::uint64_t account) {
  static void* const fn = evr::ResolveVA(kRequestProfileVA);
  static const bool ok = fn != nullptr && evr::CheckBytes(fn, kRequestProfileBytes, sizeof(kRequestProfileBytes));
  void* const net = const_cast<void*>(static_cast<const void*>(evr_earlyquit::NetGame()));
  if (!ok || platform == 0) return true;  // nothing to wait for
  if (net == nullptr || !evr::IsReadable(net, 8)) return false;
  const std::uint64_t id[2] = {platform, account};
  reinterpret_cast<void (*)(void*, const std::uint64_t*)>(fn)(net, id);
  return true;
}

// The match type of the client lobby (net game +0x40): +0x458, or +0x6A0 while that is -1. 0: no lobby.
std::uint64_t OwnMatchType() {
  const auto* net = static_cast<const std::uint8_t*>(static_cast<const void*>(evr_earlyquit::NetGame()));
  if (net == nullptr || !evr::IsReadable(net + 0x40, 8)) return 0;
  const std::uint8_t* lobby;
  std::memcpy(&lobby, net + 0x40, 8);
  if (lobby == nullptr || !evr::IsReadable(lobby + 0x458, 8) || !evr::IsReadable(lobby + 0x6A0, 8)) return 0;
  std::uint64_t type;
  std::memcpy(&type, lobby + 0x458, 8);
  if (type == ~0ULL) std::memcpy(&type, lobby + 0x6A0, 8);
  return type;
}

// The game hears of a new member once their name and data are here (party_members.h JoinHold). Under g_mutex.
void HoldJoins(std::vector<Event>* events) {
  std::vector<Event> out;
  for (const Event& e : *events) {
    if (e.kind == EventKind::kMemberJoined) {
      g_joins.Add(e.id, GetTickCount64());
      continue;
    }
    if (e.kind == EventKind::kMemberUpdated && g_joins.Holds(g_party.MemberIdAt(e.value))) continue;
    if (e.kind == EventKind::kMemberLeft && g_joins.Drop(e.id)) {
      evr_cdn::g_partySmaller.store(true);  // the terminals may name the party already
      continue;
    }
    if (e.kind == EventKind::kLeft || e.kind == EventKind::kKicked) g_joins.Clear();
    out.push_back(e);
  }
  const std::vector<Member> members = g_party.Members();
  const auto index = [&members](std::uint64_t id) {
    std::size_t i = 0;
    while (i < members.size() && members[i].id != id) ++i;
    return i;
  };
  const auto ready = [&](std::uint64_t id) {
    const std::size_t i = index(id);
    return i < members.size() && members[i].data != nullptr && (g_namesDown || g_names.find(id) != g_names.end());
  };
  for (const std::uint64_t id : g_joins.Due(GetTickCount64(), ready))
    if (const std::size_t i = index(id); i < members.size())
      out.push_back({EventKind::kMemberJoined, static_cast<std::uint32_t>(i), id});
  events->swap(out);
}

// Update (slot 13), every frame: the object's fields from the party, received data loaded, ours shared, then the
// game's callbacks for what happened (data first, so MemberJoined finds the member's headset type).
void S_Update(void* self, const void*) {
  std::vector<Event> events;
  std::vector<std::pair<std::uint64_t, std::string>> leftNames;
  std::uint64_t asked = 0;  // the party of an invite we asked for
  std::vector<Account> profiles;
  bool reasons = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    Queue(g_party.Tick(GetTickCount64()), "accept invite (it waited)");
    if (g_party.TakeUnanswered()) Log(LogLevel::Warning, "[EVR.PARTY] a request got no answer; %s", g_line.About(GetTickCount64()).c_str());
    const std::vector<Member> members = g_party.Members();
    SyncObject(self, members);
    LoadReceived(self, members);
    const auto still = [&members](std::uint64_t id) {
      for (const Member& m : members)
        if (m.id == id) return true;
      return false;
    };
    g_profiles.Keep(still);
    g_places.Keep(still);
    profiles = g_profiles.Take();
    reasons = g_profiles.ReasonsDue(GetTickCount64());
    if (g_places.TakeBack()) reasons = true;  // "Party Member In Match" may stand there
    static std::uint64_t placeAt = 0;
    if (const std::uint64_t now = GetTickCount64(); now - placeAt >= 500) {  // the reads check their memory: not every frame
      placeAt = now;
      g_ownPlace.Tick(GameState(), OwnMatchType());
    }
    ShareLocal(self);
    if (g_party.InParty() && g_party.IsHost() && !g_party.Busy())
      Queue(g_party.SetLocked(!HostWantsJoinable(self)), "host joinable");
    Queue(g_party.ReadyAccountInvites(), "invite by account number");
    const std::vector<std::string> invites = g_party.ReadyInvites();
    if (!invites.empty()) {
      g_inviteQueue.insert(g_inviteQueue.end(), invites.begin(), invites.end());
      g_wakeSoon = true;
      g_wake.notify_one();
    }
    events = g_party.DrainEvents();
    if (!events.empty()) {
      g_wakeSoon = true;  // new members or senders to name
      g_wake.notify_one();
    }
    HoldJoins(&events);
    FollowDownloads();
    const bool popups = g_popupPlace.Tick(GameState(), GetTickCount64());
    if (g_popupPlace.Left()) {
      g_friendRequests.PopupLost(GetTickCount64());
      g_invitePopped.clear();
    }
    const bool askFriend = popups && g_friendRequests.Tick(PartyInvitesShown() != 0, GetTickCount64());
    g_friendText.store(g_friendRequests.TextFor(), std::memory_order_release);
    if (askFriend) events.push_back(Event{EventKind::kInviteReceived, 1, 0});
    // An invite's popup is raised once, when the game first gets to see it.
    std::set<std::uint64_t> present;
    for (std::size_t i = 0; g_party.InviteAt(i) != nullptr; ++i) {
      const Invite* inv = g_party.InviteAt(i);
      present.insert(inv->partyId);
      if (g_awaited.Takes(inv->senderId, GetTickCount64())) {
        asked = inv->partyId;
        g_invitePopped.insert(asked);  // no popup: we asked for it
      }
      if (popups && g_friendRequests.PartyListShown() && InviteShown(*inv) && g_invitePopped.insert(inv->partyId).second)
        events.push_back(Event{EventKind::kInviteReceived, 1, 0});
    }
    for (auto it = g_invitePopped.begin(); it != g_invitePopped.end();)
      it = present.count(*it) != 0 ? std::next(it) : g_invitePopped.erase(it);
    for (auto it = g_inviteSeen.begin(); it != g_inviteSeen.end();)
      it = present.count(it->first) != 0 ? std::next(it) : g_inviteSeen.erase(it);
    for (const Event& e : events)
      if (e.kind == EventKind::kMemberLeft) leftNames.emplace_back(e.id, NameOf(e.id));
    if (!events.empty()) {
      g_wakeSoon = true;  // new members or senders to name
      g_wake.notify_one();
    }
  }
  if (asked != 0) {
    Log(LogLevel::Info, "[EVR.PARTY] the friend said yes: joining their party");
    AcceptParty(asked);
  }
  for (const Account& a : profiles) {  // stats page, "needs Combat": the game looks both up by account
    const bool sent = RequestProfile(a.platform != 0 ? a.platform : g_ownPlatform.load(), a.number);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (sent) g_profiles.Asked(GetTickCount64());
    else g_profiles.Again(a);
    if (sent) Log(LogLevel::Info, "[EVR.PARTY] a member's profile asked for");
  }
  if (reasons) evr_cdn::g_partySmaller.store(true);
  std::size_t left = 0;
  for (const Event& e : events) {
    if (e.kind != EventKind::kInviteReceived || e.value != 0)
      Log(LogLevel::Info, "[EVR.PARTY] %s%s (value %u)", EventName(e.kind),
          e.kind == EventKind::kInviteReceived ? ", popup shown" : "", e.value);
    if (e.kind == EventKind::kLeft || e.kind == EventKind::kKicked || e.kind == EventKind::kMemberLeft ||
        e.kind == EventKind::kHostChanged)
      evr_cdn::g_partySmaller.store(true);
    switch (e.kind) {
      case EventKind::kCreated: Call(kCbCreated); break;
      case EventKind::kCreateFailed: break;  // the game has no callback for it
      case EventKind::kJoined: Call(kCbJoined); break;
      case EventKind::kJoinFailed: CallU32(kCbJoinFailed, e.value); break;
      case EventKind::kUpdated: Call(kCbUpdated); break;
      case EventKind::kHostChanged: Call(kCbHostChanged); break;
      case EventKind::kLeft: Call(kCbLeft); break;
      case EventKind::kKicked: Call(kCbKicked); break;
      case EventKind::kMemberJoined: CallU32(kCbMemberJoined, e.value); break;
      case EventKind::kMemberUpdated: CallU32(kCbMemberUpdated, e.value); break;
      case EventKind::kMemberLeft: {
        const char* name;
        std::uint64_t gameId;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          gameId = GameId(e.id);
          name = Intern(left < leftNames.size() ? leftNames[left].second : "PLAYER");
        }
        ++left;
        CallIdName(kCbMemberLeft, gameId, name);
        break;
      }
      case EventKind::kInviteReceived:
        if (e.value != 0) CallU32(kCbInviteReceived, 0);  // value 1: held until the sender is named
        break;
    }
  }
}

template <std::size_t N>
std::uint64_t S_Guard(void*) {
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) Log(LogLevel::Warning, "[EVR.PARTY] unexpected social slot %zu called", N);
  return 0;
}

template <std::size_t... I>
void FillGuards(std::index_sequence<I...>) {
  ((g_vtable[kSlotCount + I] = reinterpret_cast<void*>(&S_Guard<kSlotCount + I>)), ...);
}

template <typename F>
void* V(F f) {
  return reinterpret_cast<void*>(f);
}

void BuildObject() {
  void* slots[kSlotCount] = {
      V(&S_NopU32U32),            // 0 SwapMembers
      V(&S_NopU32),               // 1 RemoveMember
      V(&S_JoinInternal),         // 2 JoinInternal(party id)
      V(&S_Leave),                // 3 LeaveInternal
      V(&S_JoinableInternal),     // 4 JoinableInternal
      V(&S_SetJoinableInternal),  // 5 SetJoinableInternal(joinable)
      V(&S_Nop),                  // 6 PushMemberData (shared from Update)
      V(&S_Nop),                  // 7 ShareData (shared from Update)
      V(&S_SendInvite),           // 8 SendInvite(friend id)
      V(&S_Initialize),           // 9 Initialize(max users, callbacks)
      V(&S_Shutdown),             // 10 Shutdown
      V(&S_Nop),                  // 11 release: the object lives as long as the process
      V(&S_Reset),                // 12 Reset
      V(&S_Update),               // 13 Update(flags)
      V(&S_SetLocalUser),         // 14 SetLocalUser(index)
      V(&S_NopU32),               // 15 RemoveLocalMember
      V(&S_SetJoinPolicy),        // 16 SetJoinPolicy(policy)
      V(&S_Leave),                // 17 Leave
      V(&S_Pass),                 // 18 PassOwnership(member index)
      V(&S_Kick),                 // 19 Kick(member index)
      V(&S_Ready),                // 20 Ready
      V(&S_JoinPolicy),           // 21 JoinPolicy
      V(&S_Joinable),             // 22 Joinable
      V(&S_Host),                 // 23 Host(out)
      V(&S_IsHost),               // 24 IsHost
      V(&S_Id),                   // 25 Id
      V(&S_MemberCount),          // 26 MemberCount
      V(&S_MemberId),             // 27 MemberId(out, index)
      V(&S_MemberName),           // 28 MemberName(index)
      V(&S_MemberVisible),        // 29 MemberVisible(index)
      V(&S_MemberDataWritable),   // 30 MemberDataWritable(index)
      V(&S_EnterLobby),           // 31 EnterLobby
      V(&S_EnterLobbySession),    // 32 EnterLobby forwarder
      V(&S_EnterLobbyRegistration),  // 33 EnterLobby forwarder
      V(&S_ExitLobby),            // 34 ExitLobby
      V(&S_Nop),                  // 35 EnterGame
      V(&S_Nop),                  // 36 ExitGame
      V(&S_OpenFriendRequestUI),  // 37 OpenFriendRequestUI
      V(&S_NopU32),               // 38 OpenSendInviteUI
      V(&S_OpenInviteUITarget),   // 39 OpenNewSendInviteUI(target)
      V(&S_NopU32),               // 40 OpenNewSendInviteUI
      V(&S_NopU32),               // 41 OpenRecvInviteUI
      V(&S_OpenPartyUITarget),    // 42 OpenPartyUI(target)
      V(&S_NopU32),               // 43 OpenPartyUI
      V(&S_Zero),                 // 44 RefreshingFriends
      V(&S_RefreshFriends),       // 45 RefreshFriends
      V(&S_FriendCount),          // 46 FriendCount
      V(&S_FriendOnline),         // 47 OnlineFriendCount
      V(&S_FriendOffline),        // 48 OfflineFriendCount
      V(&S_FriendId),             // 49 FriendId(out, index)
      V(&S_FriendName),           // 50 FriendName(index)
      V(&S_FriendStatus),         // 51 FriendStatus(index): 2 online, 0 offline
      V(&S_FriendStatusText),     // 52 FriendStatusString
      V(&S_FriendIsInvitable),    // 53 FriendIsInvitable
      V(&S_ZeroU32),              // 54 FriendIsJoinable
      V(&S_ZeroU32),              // 55 FriendPartyId
      V(&S_Zero),                 // 56 RecentlyMetRefreshing
      V(&S_Nop),                  // 57 RefreshRecentlyMet
      V(&S_Zero),                 // 58 RecentlyMetCount
      V(&S_Zero),                 // 59 RecentlyMetOnline
      V(&S_Zero),                 // 60 RecentlyMetOffline
      V(&S_OutZero),              // 61 RecentlyMetUserId(out, index)
      V(&S_EmptyU32),             // 62 RecentlyMetUserName
      V(&S_ZeroU32),              // 63 RecentlyMetUserStatus
      V(&S_EmptyU32),             // 64 RecentlyMetUserStatusString
      V(&S_ZeroU32),              // 65 RecentlyMetUserIsInvitable
      V(&S_ZeroU32),              // 66 RecentlyMetUserIsJoinable
      V(&S_ZeroU32),              // 67 RecentlyMetUserPartyId
      V(&S_Zero),                 // 68 RefreshingInvites
      V(&S_Nop),                  // 69 RefreshInvites
      V(&S_InviteCount),          // 70 InviteCount
      V(&S_InviteSender),         // 71 InviteSender(index)
      V(&S_InviteSentTime),       // 72 InviteSentTime(index)
      V(&S_AcceptInvite),         // 73 AcceptInvite(index)
      V(&S_DismissInvite),        // 74 DismissInvite(index)
  };
  std::memcpy(g_vtable, slots, sizeof(slots));
  FillGuards(std::make_index_sequence<kGuardSlots>{});
  std::memset(g_object, 0, sizeof(g_object));
  void** vt = g_vtable;
  std::memcpy(g_object, &vt, 8);
  ResetFields(g_object);
  Put32(g_object, kJoinPolicy, 3);
  SyncObject(g_object, g_party.Members());
}

// ---- hooks ----

// Always ours: parties go through Atlas. With OVR active, pnsovr offers its own Social object, but that one runs on
// Oculus rooms (the OVR stand-in answers "unavailable", and Meta's rooms do not serve the delisted app), so handing
// it to the game silently loses tablet parties. The platform's object is still created; the game just never uses it.
void* AccessorHook(void* module) {
  void* stock = g_accessor(module);
  Log(LogLevel::Info, "[EVR.PARTY] social object handed to the game (parties through Atlas)%s",
      stock != nullptr ? "; the platform's own Social object is not used" : "");
  return g_object;
}

// Short drops of the login and matchmaker connection (login/held_loss.h). ServiceConnectionLostCB, 0x1401AC9D0, compares the
// message with these two names.
constexpr std::uint64_t kServiceLostVA = 0x1401AC9D0, kLoginServiceVA = 0x1420A0CF8, kMatchServiceVA = 0x1420A0AD8;
constexpr std::uint8_t kServiceLostBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x42, 0x08, 0x48, 0x8B,
                                              0xD9, 0x48, 0x8B, 0x08, 0x48, 0x3B, 0x0D, 0x11, 0x43, 0xEF, 0x01};
evr_login::HeldLosses g_losses;  // under g_mutex

bool HoldsLoss(void* self, std::uint64_t symbol, std::uint64_t peer, const void* data, std::uint64_t size) {
  using namespace evr_login;
  if ((symbol != tcp_event::kLost && symbol != tcp_event::kFailed && symbol != tcp_event::kRestored) || data == nullptr || size < 8)
    return false;
  static const bool known = [] {
    const void* at = evr::ResolveVA(kServiceLostVA);
    return at != nullptr && evr::CheckBytes(at, kServiceLostBytes, sizeof kServiceLostBytes);
  }();
  if (!known) return false;
  std::uint64_t name = 0;
  std::memcpy(&name, data, 8);
  const auto is = [name](std::uint64_t va) { return *static_cast<const std::uint64_t*>(evr::ResolveVA(va)) == name; };
  const HeldLosses::Which which = is(kLoginServiceVA) ? HeldLosses::kLogin : is(kMatchServiceVA) ? HeldLosses::kMatchmaker : HeldLosses::kNeither;
  const int state = GameState();
  HeldLosses::Do what;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    what = g_losses.On(symbol, which, state, {self, peer, name}, GetTickCount64());
  }
  const char* const service = which == HeldLosses::kLogin ? "login" : "matchmaker";
  if (what == HeldLosses::Do::kHold) Log(LogLevel::Warning, "[EVR.LOGIN] %s connection lost (game state %d): waiting for the next one", service, state);
  if (what == HeldLosses::Do::kBack) Log(LogLevel::Info, "[EVR.LOGIN] %s connection is back; the game goes on", service);
  return what == HeldLosses::Do::kHold || what == HeldLosses::Do::kSwallow;
}

// The leader's match is full (full_lobby.h). CR15NetClientLobby::JoinLobby (this, game type, lobby ID, team), and the lobby's state.
constexpr std::uint64_t kJoinLobbyVA = 0x140178700;
constexpr std::uint8_t kJoinLobbyBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x66, 0x44, 0x89, 0x4C,
                                            0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xEC, 0xB0, 0x00, 0x00, 0x00};
constexpr std::size_t kLobbyInNetGame = 0x40, kStateInLobby = 0x448;
using JoinLobbyFn = void* (*)(void*, std::uint64_t, const void*, std::uint16_t);
JoinLobbyFn g_joinLobby = nullptr;
FullLobby g_fullLobby;

void* JoinLobbyHook(void* lobby, std::uint64_t type, const void* id, std::uint16_t team) {
  if (id != nullptr) g_fullLobby.Asked(id);
  return g_joinLobby(lobby, type, id, team);
}

int LobbyState() {
  const char* const game = static_cast<const char*>(evr_earlyquit::NetGame());
  if (game == nullptr || !evr::IsReadable(game + kLobbyInNetGame, 8)) return -1;
  const char* const lobby = *reinterpret_cast<const char* const*>(game + kLobbyInNetGame);
  return lobby != nullptr && evr::IsReadable(lobby + kStateInLobby, 4) ? *reinterpret_cast<const std::int32_t*>(lobby + kStateInLobby) : -1;
}

std::uint64_t DispatchHook(void* self, std::uint64_t symbol, std::uint64_t peer, const void* data,
                           std::uint64_t size) {
  if (symbol == kLoginSuccess) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_haveLogin && (g_broadcaster != self || g_line.Peer() != peer)) {
      g_party.Lost();
      g_outbox.clear();
      Log(LogLevel::Info, "[EVR.PARTY] new login connection: the old party is gone");
    }
    g_broadcaster = self;
    g_line.LoggedIn(peer);
    g_haveLogin = true;
    EnsureSelf();
  } else if (IsPartyReply(symbol)) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_line.Heard(GetTickCount64());
    if (g_haveLogin && peer != g_line.Peer() && g_otherPeerLogs > 0) {
      --g_otherPeerLogs;
      Log(LogLevel::Warning, "[EVR.PARTY] a message came through another connection than the one our requests go to");
    }
    if (!g_party.Feed(symbol, static_cast<const std::uint8_t*>(data), static_cast<std::size_t>(size),
                      static_cast<std::uint64_t>(std::time(nullptr))))
      Log(LogLevel::Warning, "[EVR.PARTY] reply 0x%016llx unreadable (%llu bytes)", (unsigned long long)symbol,
          (unsigned long long)size);
    return 0;
  }
  if (symbol == sym::kPartyRequestNotify) {  // Atlas's own message for us; the game has no listener for it
    Log(LogLevel::Info, "[EVR.PARTY] a friend asks to join our party");
    std::lock_guard<std::mutex> lock(g_mutex);
    g_friendFetch = g_wakeSoon = true;
    g_wake.notify_one();
    return 0;
  }
  const FriendNews news = FriendNewsOf(symbol);
  if (news != FriendNews::kNone) {
    Log(LogLevel::Info, "[EVR.PARTY] friend request: %s",
        news == FriendNews::kSent       ? "sent"
        : news == FriendNews::kReceived ? "one arrived"
        : news == FriendNews::kNowFriends ? "now friends"
                                          : FriendRefusal(data, static_cast<std::size_t>(size)));
    if (news == FriendNews::kNowFriends) evr_social::RefreshSoon();
    if (news == FriendNews::kReceived || news == FriendNews::kNowFriends) {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (news == FriendNews::kReceived) g_friendRequests.AskedAgain(GetTickCount64());
      g_friendFetch = g_wakeSoon = true;
      g_wake.notify_one();
    }
  }
  if (HoldsLoss(self, symbol, peer, data, size)) return 0;
  if (symbol == FullLobby::kFailure) {
    FullLobby::Message told;
    if (g_fullLobby.Refused(symbol, data, size, LobbyState(), &told)) {
      Log(LogLevel::Info, "[EVR.PARTY] the lobby we asked for is %s: not asked again while the leader stays there",
          told[FullLobby::kReasonAt] == FullLobby::kFull ? "full" : "closed");
      return g_dispatch(self, symbol, peer, told.data(), size);
    }
  }
  return g_dispatch(self, symbol, peer, data, size);
}

void TellHeldLoss() {
  std::optional<evr_login::HeldLosses::Loss> loss;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    loss = g_losses.Due(GetTickCount64());
  }
  if (!loss) return;
  Log(LogLevel::Warning, "[EVR.LOGIN] no new connection in time: the game is told");
  g_dispatch(loss->self, evr_login::tcp_event::kLost, loss->peer, &loss->name, sizeof loss->name);
}

// The game's login connection now (login_line.h). What CNSProvider::LoginConnected (0x14060C3D0) does: the broadcaster and the
// connection's name it keeps, then CTcpBroadcaster::ConnectionAlive (this, name) and ConnectionPeer (this, out, name). Both only
// read, under the game's own lock.
constexpr std::uint64_t kLoginConnectedVA = 0x14060C3D0, kConnectionPeerVA = 0x140F77FA0;
constexpr std::uint8_t kLoginConnectedBytes[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x0D, 0x4D, 0x6A, 0xAA, 0x01, 0x48, 0x85, 0xC9,
                                                 0x74, 0x1A, 0x48, 0x8B, 0x15, 0x31, 0x6A, 0xAA, 0x01, 0xE8, 0x04, 0xBB, 0x96, 0x00};
constexpr std::uint8_t kConnectionPeerBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B,
                                                 0xF2, 0x4C, 0x8B, 0x11, 0x49, 0x8B, 0xC8, 0x81, 0xE1, 0xFF, 0x0F, 0x00, 0x00, 0x49};
constexpr std::uint64_t kLoginBroadcasterVA = 0x1420B2E28, kLoginNameVA = 0x1420B2E18;
int (*g_loginConnected)() = nullptr;
std::uint64_t* (*g_connectionPeer)(const void* broadcaster, std::uint64_t* out, std::uint64_t name) = nullptr;

void FindLoginLine() {
  void* alive = evr::ResolveVA(kLoginConnectedVA);
  void* peer = evr::ResolveVA(kConnectionPeerVA);
  const bool ok = alive != nullptr && peer != nullptr && evr::CheckBytes(alive, kLoginConnectedBytes, sizeof kLoginConnectedBytes) &&
                  evr::CheckBytes(peer, kConnectionPeerBytes, sizeof kConnectionPeerBytes);
  if (ok) {
    g_loginConnected = reinterpret_cast<decltype(g_loginConnected)>(alive);
    g_connectionPeer = reinterpret_cast<decltype(g_connectionPeer)>(peer);
  }
  Log(ok ? LogLevel::Info : LogLevel::Warning, "[EVR.PARTY] a new login connection is %s", ok ? "followed" : "NOT followed");
}

std::uint64_t LoginPeer() {
  if (g_connectionPeer == nullptr) return LoginLine::kUnknown;
  const void* broadcaster = *static_cast<void* const*>(evr::ResolveVA(kLoginBroadcasterVA));
  if (broadcaster == nullptr) return LoginLine::kUnknown;
  if (g_loginConnected() == 0) return LoginLine::kNone;
  std::uint64_t peer = LoginLine::kNone;
  g_connectionPeer(broadcaster, &peer, *static_cast<const std::uint64_t*>(evr::ResolveVA(kLoginNameVA)));
  return peer;
}

// Frame: sends what the slots queued, through the login connection.
void Frame() {
  std::vector<Message> out;
  void* broadcaster;
  std::uint64_t peer;
  TellHeldLoss();
  const std::uint64_t now = LoginPeer();  // not under our lock: it takes the game's
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_haveLogin) return;
    const LoginLine::News news = g_line.Now(now);
    if (news == LoginLine::News::kFound) Log(LogLevel::Info, "[EVR.PARTY] login connection found");
    if (news == LoginLine::News::kDown) Log(LogLevel::Warning, "[EVR.PARTY] the login connection is down: nothing is sent until there is one");
    if (news == LoginLine::News::kNew) {
      g_party.Lost();
      g_outbox.clear();
      Log(LogLevel::Info, "[EVR.PARTY] the game has a new login connection: requests go there now, the old party is gone");
    }
    if (g_outbox.empty() || g_line.Down()) return;
    out.swap(g_outbox);
    broadcaster = g_broadcaster;
    peer = g_line.Peer();
  }
  void** vt = *static_cast<void***>(broadcaster);
  if (vt != evr::ResolveVA(kBroadcasterVtableVA)) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true))
      Log(LogLevel::Warning, "[EVR.PARTY] the login connection is not the known broadcaster; party requests dropped");
    return;
  }
  auto send = reinterpret_cast<SendToPeerFn>(vt[kSendToPeerSlot]);
  for (const Message& m : out) {
    send(broadcaster, peer, m.symbol, m.bytes.data(), m.bytes.size(), nullptr, 0);
    Log(LogLevel::Info, "[EVR.PARTY] sent 0x%016llx (%zu bytes)", (unsigned long long)m.symbol, m.bytes.size());
  }
}

// ---- worker: names and invites ----

void ApplyNames(const std::string& body) {
  const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
  if (!j.is_object() || !j.contains("names") || !j["names"].is_object()) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  for (auto it = j["names"].begin(); it != j["names"].end(); ++it) {
    if (!it.value().is_string()) continue;
    const std::uint64_t id = std::strtoull(it.key().c_str(), nullptr, 10);
    if (id != 0) g_names[id] = it.value().get<std::string>();
  }
}

void Worker() {
  std::uint64_t namesRetryAt = 0, friendsAt = 0;
  for (;;) {
    std::vector<std::string> invites;
    std::vector<FriendAnswer> answers;
    bool fetch = false;
    std::vector<std::uint64_t> unnamed;
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      g_wake.wait_for(lock, std::chrono::seconds(5), [] { return g_wakeSoon; });
      g_wakeSoon = false;
      invites.swap(g_inviteQueue);
      answers.swap(g_friendAnswers);
      fetch = std::exchange(g_friendFetch, false);
      std::vector<std::uint64_t> ids = g_party.NamedIds();
      if (g_party.Self() != 0) ids.push_back(g_party.Self());
      for (const std::uint64_t id : ids)
        if (g_names.find(id) == g_names.end()) unnamed.push_back(id);
    }
    for (const std::string& userId : invites) {
      const evr_social::RpcReply r = evr_social::InviteToParty(userId);
      Log(r.ok ? LogLevel::Info : LogLevel::Warning, "[EVR.PARTY] invite %s%s%s", r.ok ? "sent" : "not sent",
          r.ok ? "" : ": ", r.error.c_str());
    }
    for (const FriendAnswer& a : answers) {
      const bool party = a.kind == Ask::kParty;
      const bool sent = party ? SendPartyAnswer(a) : SendFriendAnswer(a);
      Log(sent ? LogLevel::Info : LogLevel::Warning, "[EVR.PARTY] %s answer %s", party ? "party request" : "friend",
          sent ? "sent" : "not sent");
      if (sent && !party) evr_social::RefreshSoon();
      std::lock_guard<std::mutex> lock(g_mutex);
      if (!sent) {
        g_friendRequests.AnswerLost(a.key);
      } else if (party && a.accept) {
        EnsureSelf();
        Queue(g_party.QueueInvite(a.userId), "invite who asked (creates the party)");
      }
    }
    const std::uint64_t now = GetTickCount64();
    if (fetch || !answers.empty() || now >= friendsAt) {
      std::vector<FriendRequest> waiting;
      const bool ok = FetchFriendRequests(&waiting);
      std::vector<FriendRequest> asking;
      const bool ok2 = FetchPartyRequests(&asking);
      friendsAt = now + (ok && ok2 ? 60000 : 15000);
      std::lock_guard<std::mutex> lock(g_mutex);
      if (ok) g_friendRequests.Fetched(waiting);
      if (ok2) g_friendRequests.Fetched(asking, Ask::kParty);
    }
    if (!unnamed.empty() && now >= namesRetryAt) {
      nlohmann::json ids = nlohmann::json::array();
      for (const std::uint64_t id : unnamed) ids.push_back(std::to_string(id));
      const evr_social::RpcReply r = evr_social::CallRpc("party/names", nlohmann::json{{"ids", ids}}.dump());
      if (r.ok) {
        ApplyNames(r.body);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_namesDown = false;
        for (const std::uint64_t id : unnamed) {
          const auto it = g_names.find(id);
          Log(LogLevel::Info, "[EVR.PARTY] name for %llu: %s", (unsigned long long)id,
              it != g_names.end() && !it->second.empty() ? it->second.c_str() : "(none from Atlas)");
        }
        for (const std::uint64_t id : unnamed) g_names.emplace(id, "");  // asked once; unknown stays PLAYER
      } else {
        namesRetryAt = now + 15000;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_namesDown = true;
        }
        Log(LogLevel::Info, "[EVR.PARTY] names not fetched status=%ld error=%s", r.status, r.error.c_str());
      }
    }
  }
}

bool ResolveJson() {
  auto at = [](std::uint64_t va, const std::uint8_t* bytes, std::size_t n) -> void* {
    void* p = evr::ResolveVA(va);
    return p != nullptr && evr::CheckBytes(p, bytes, n) ? p : nullptr;
  };
  void* load = at(kJsonLoadVA, kJsonLoadBytes, sizeof(kJsonLoadBytes));
  void* clear = at(kJsonClearVA, kJsonClearBytes, sizeof(kJsonClearBytes));
  void* ser = at(kJsonSerializeVA, kJsonSerializeBytes, sizeof(kJsonSerializeBytes));
  void* reset = at(kBlockResetVA, kBlockResetBytes, sizeof(kBlockResetBytes));
  void* destroy = at(kBlockDestroyVA, kBlockDestroyBytes, sizeof(kBlockDestroyBytes));
  if (!load || !clear || !ser || !reset || !destroy) return false;
  g_json.load = reinterpret_cast<std::uint32_t (*)(void*, const char*, std::int64_t)>(load);
  g_json.clear = reinterpret_cast<void (*)(void*)>(clear);
  g_json.serialize = reinterpret_cast<void (*)(void*, void*, std::uint64_t, const char*)>(ser);
  g_json.blockReset = reinterpret_cast<void (*)(void*)>(reset);
  g_json.blockDestroy = reinterpret_cast<void (*)(void*)>(destroy);
  return true;
}

// Which member an account in the lobby is (0x14016BDB0: social object, account number -> index or -1). The game asks for
// whom the staging area shows and the tablet marks; it compares with MemberId, the account a
// member's runtime last shared (GameId).
std::int32_t MemberByAccount(std::uint64_t account) {
  if (account == 0) return -1;
  std::lock_guard<std::mutex> lock(g_mutex);
  for (std::size_t i = 1; i < kMaxMembers; ++i)
    if (g_slotAccount[i] == account && g_slotMember[i] != 0 && g_slotMember[i] == g_party.MemberIdAt(i))
      return static_cast<std::int32_t>(i);
  return -1;
}

constexpr std::uint64_t kAccountIndexVA = 0x14016BDB0;
constexpr std::uint8_t kAccountIndexBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
                                               0x89, 0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20};
std::int32_t (*g_accountIndex)(void*, std::uint64_t) = nullptr;

std::int32_t AccountIndexHook(void* social, std::uint64_t account) {
  const std::int32_t at = g_accountIndex(social, account);
  return at == -1 && social == g_object ? MemberByAccount(account) : at;
}

// CR15NetGame::PartyMemberId(SNSUserID* out, index): always OUR platform beside MemberId's number. The tablet's stats page,
// "is in another lobby" and "needs Combat" all start from it.
constexpr std::uint64_t kPartyMemberIdVA = 0x14018A110;
constexpr std::uint8_t kPartyMemberIdBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48,
                                                0x83, 0xEC, 0x40, 0x48, 0x8B, 0xF1, 0x41, 0x8B, 0xD8, 0x48, 0x8B, 0x89};
std::uint64_t* (*g_partyMemberId)(void*, std::uint64_t*, std::uint32_t) = nullptr;
std::uint64_t* PartyMemberIdHook(void* net, std::uint64_t* out, std::uint32_t index) {
  std::uint64_t* const id = g_partyMemberId(net, out, index);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (const std::uint64_t platform = index == 0 ? 0 : g_book.Find(g_party.MemberIdAt(index)).platform; id != nullptr && platform != 0)
    id[0] = platform;
  return id;
}

// CR15NetGame::PartyMemberStatus(index): the member data's "status", which the game fills with its product name.
constexpr std::uint64_t kPartyMemberStatusVA = 0x14018A8B0;
constexpr std::uint8_t kPartyMemberStatusBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
                                                    0xD9, 0x8B, 0xFA, 0x48, 0x8B, 0x89, 0xC8, 0x47, 0x06, 0x00, 0x48, 0x85};
const char* (*g_partyMemberStatus)(void*, std::uint32_t) = nullptr;
const char* PartyMemberStatusHook(void* net, std::uint32_t index) {
  const char* place = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index == 0) place = PlaceText(g_ownPlace.Get());
    else if (index < kMaxMembers && g_slotMember[index] != 0 && g_slotMember[index] == g_party.MemberIdAt(index))
      place = PlaceText(g_slotPlace[index]);
  }
  return place != nullptr ? place : g_partyMemberStatus(net, index);
}

}  // namespace

bool Installed() { return g_installed.load(); }
Ask FriendTextWanted() { return g_friendText.load(std::memory_order_acquire); }

void Install() {
  void* send = evr::ResolveVA(kSendToPeerVA);
  void** vt = static_cast<void**>(evr::ResolveVA(kBroadcasterVtableVA));
  if (send == nullptr || !evr::CheckBytes(send, kSendToPeerBytes, sizeof(kSendToPeerBytes)) || vt == nullptr ||
      vt[kSendToPeerSlot] != send) {
    Log(LogLevel::Warning, "[EVR.PARTY] skipped: the broadcaster's SendToPeer is not where expected");
    return;
  }
  g_jsonReady = ResolveJson();
  if (!g_jsonReady) {
    Log(LogLevel::Warning, "[EVR.PARTY] skipped: the game's JSON functions are not where expected");
    return;
  }
  BuildObject();
  if (!evr::HookVA(kDispatchVA, kDispatchBytes, reinterpret_cast<void*>(&DispatchHook),
                   reinterpret_cast<void**>(&g_dispatch), "party dispatcher"))
    return;
  if (!evr::HookVA(kAccessorVA, kAccessorBytes, reinterpret_cast<void*>(&AccessorHook),
                   reinterpret_cast<void**>(&g_accessor), "social accessor"))
    return;  // the dispatcher hook only passes through without the object
  if (!evr::HookVA(kAccountIndexVA, kAccountIndexBytes, reinterpret_cast<void*>(&AccountIndexHook),
                   reinterpret_cast<void**>(&g_accountIndex), "party member by account"))
    Log(LogLevel::Warning, "[EVR.PARTY] members in a lobby are not recognised: they stay hidden in the staging area");
  if (evr::HookVA(kOpenFriendVA, kOpenFriendBytes, reinterpret_cast<void*>(&OpenFriendHook),
                  reinterpret_cast<void**>(&g_openFriend), "add friend button"))
    evr::OnFrame(&TabletFriendFrame);  // the button itself, which the stock PC tablet hides
  else
    Log(LogLevel::Warning, "[EVR.PARTY] no ADD FRIEND on the tablet: its press cannot be answered");
  if (!evr::HookVA(kPartyMemberIdVA, kPartyMemberIdBytes, reinterpret_cast<void*>(&PartyMemberIdHook),
                   reinterpret_cast<void**>(&g_partyMemberId), "party member id"))
    Log(LogLevel::Warning, "[EVR.PARTY] members on another platform are not recognised");
  if (!evr::HookVA(kPartyMemberStatusVA, kPartyMemberStatusBytes, reinterpret_cast<void*>(&PartyMemberStatusHook),
                   reinterpret_cast<void**>(&g_partyMemberStatus), "party member status"))
    Log(LogLevel::Warning, "[EVR.PARTY] the party tab does not say where members are");
  if (!evr::HookVA(kJoinLobbyVA, kJoinLobbyBytes, reinterpret_cast<void*>(&JoinLobbyHook),
                   reinterpret_cast<void**>(&g_joinLobby), "join lobby"))
    Log(LogLevel::Warning, "[EVR.PARTY] a full match of the leader is asked for again and again");
  FindLoginLine();
  evr::OnFrame(&Frame);
  std::thread(Worker).detach();
  g_installed = true;
  g_partyMaker = &kPartyMaker;
  Log(LogLevel::Info, "[EVR.PARTY] installed: social object, party replies, up to %zu members", kMaxMembers);
}

}  // namespace evr_party
