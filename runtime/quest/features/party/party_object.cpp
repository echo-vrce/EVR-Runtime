// The Social object for parties on the Quest (party_object.h). Ported from runtime/src/party/party_pc.cpp: names,
// state and logic kept; addresses replaced by GameOps; slot table in the Quest order; ids returned in x0.
#include "features/party/party_object.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#include <nlohmann/json.hpp>

#include "features/party/party_invites.h"
#include "log/log.h"
#include "party/friend_requests.h"
#include "party/login_line.h"
#include "party/party_download.h"
#include "party/party_invite.h"
#include "party/party_members.h"
#include "party/party_request.h"
#include "party/party_rules.h"
#include "party/party_share.h"
#include "social/social.h"

namespace evr::quest::party {
namespace {

using namespace evr_party;
using evr::quest::log::Log;
using ull = unsigned long long;

GameOps g_ops;

// ---- the Social object (party_pc.cpp:99-122; same offsets on the Quest, party_pins.h) ----

constexpr std::size_t kObjectBytes = 0xBA0;
constexpr std::size_t kCallbacksAt = 0x08;
constexpr std::size_t kCallbackCount = 15;
constexpr std::size_t kCallbackStride = 0x20;
constexpr std::size_t kPartyJson = 0x1F0;
constexpr std::size_t kLocalCount = 0x200;
constexpr std::size_t kMemberCount = 0x204;
constexpr std::size_t kMemberJsonPtr = 0x248;
constexpr std::size_t kMaxMembersAt = 0x250;
constexpr std::size_t kLobbyUuid = 0x260;
constexpr std::size_t kMatchType = 0x270;
constexpr std::size_t kTeam = 0x278;
constexpr std::size_t kLobbyType = 0x27A;
constexpr std::size_t kFlags = 0x27C;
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
constexpr std::size_t kGuardSlots = 10;
void* g_vtable[kQuestSlots + kGuardSlots];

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
Party* g_partyPtr = new Party;  // never destroyed (detached worker)
#define g_party (*g_partyPtr)
void* g_broadcaster = nullptr;
evr_party::LoginLine g_line;
int g_otherPeerLogs = 5;
bool g_haveLogin = false;
std::uint64_t g_loginNumber = 0;  // the account number of the game's own login (LoginSuccess), 0 = not seen
std::uint64_t g_loginPlatform = 0;  // and its platform code
std::vector<Message> g_outbox;
std::map<std::uint64_t, std::string> g_names;
std::set<std::string> g_interned;
std::condition_variable g_wake;
std::vector<std::string> g_inviteQueue;
bool g_wakeSoon = false;

const char* Intern(const std::string& s) { return g_interned.insert(s).first->c_str(); }

void Queue(const std::vector<Message>& msgs, const char* what) {
    if (msgs.empty()) return;
    for (const Message& m : msgs) g_outbox.push_back(m);
    Log("party %s: %zu request(s) queued", what, msgs.size());
}

void EnsureSelf() {
    if (g_party.Self() == 0 && g_ops.selfId) g_party.SetSelf(g_ops.selfId());
}

std::string NameOf(std::uint64_t id) {
    const auto it = g_names.find(id);
    if (it != g_names.end() && !it->second.empty()) return it->second;
    return "PLAYER";
}

// ---- callbacks into the game (party_pc.cpp:177-206) ----

std::uint8_t* Delegate(std::size_t i) { return g_object + kCallbacksAt + kCallbackStride * i; }
void* DelegateProxy(std::size_t i) {
    void* fn;
    std::memcpy(&fn, Delegate(i) + 0x18, 8);
    if (fn != nullptr && (g_ops.isGameCode == nullptr || !g_ops.isGameCode(fn))) {
        static std::atomic<std::uint32_t> said{0};
        if ((said.fetch_or(1u << i) & (1u << i)) == 0)
            Log("party callback %zu: proxy is not game code; not called", i);
        return nullptr;
    }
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

// ---- party data (party_pc.cpp:210-337) ----

std::uint64_t g_slotMember[kMaxMembers] = {};
JsonText g_slotData[kMaxMembers];
std::uint64_t g_slotAccount[kMaxMembers] = {};  // each member's game account number (party_share.h), 0 = not said
std::uint64_t g_slotPlace[kMaxMembers] = {};     // the match type each member is in (party_members.h)
std::uint64_t g_sharedAccount = 0;               // ours, as last shared
std::uint64_t g_sharedPlace = 0;
MemberBook g_book;
OwnPlace g_ownPlace;
MemberPlaces g_places;
JoinHold g_joins;
ProfileAsks g_profiles;
std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

DownloadShare g_downloadShare;                   // our download of assets, as the party hears it (party_download.h)
DownloadWait g_downloadWait;                     // theirs
JsonText g_partyLoaded;
bool g_partyJsonOurs = true;                     // the party JSON is what we wrote as the leader, not what a leader sent
bool g_tookOver = false;                         // we became the leader: the members get our data without waiting for a change
std::uint64_t g_sharedParty = 0;
bool g_memberWritten = false;
std::string g_lastShared[2];

bool Load(void* json, const std::string& text, const char* what) {
    const std::uint32_t r = g_ops.jsonDecode(json, text.data(), static_cast<std::uint64_t>(text.size()));
    if (r != 0) Log("party %s data not loaded (%zu bytes, result %u)", what, text.size(), r);
    return r == 0;
}

// Quest: the caller-buffer encoder (party_pins.h kJsonEncodeCompact) instead of the PC's CString block.
bool Serialize(void* json, std::string* out) {
    static char* buf = new char[64 * 1024];
    std::uint64_t size = 64 * 1024 - 1;
    const std::uint32_t r = g_ops.jsonEncode(json, buf, &size, 0, "");
    if (r != 0 || size > 64 * 1024 - 1) {
        out->clear();
        return false;
    }
    out->assign(buf, static_cast<std::size_t>(size));
    while (!out->empty() && out->back() == '\0') out->pop_back();
    if (out->find_first_not_of(" \t\r\n") == std::string::npos) *out = "{}";
    const nlohmann::json j = nlohmann::json::parse(*out, nullptr, false);
    return !j.is_discarded() && j.is_object();
}

void ClearJson(void* self) {
    g_ops.jsonReset(Obj(self) + kPartyJson);
    for (std::size_t i = 0; i < kMaxMembers; ++i) g_ops.jsonReset(MemberJson(i));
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

void LoadReceived(void* self, const std::vector<Member>& members) {
    for (std::size_t i = 1; i < kMaxMembers; ++i) {
        const std::uint64_t id = i < members.size() ? members[i].id : 0;
        const JsonText data = i < members.size() ? members[i].data : nullptr;
        if (g_slotMember[i] == id && g_slotData[i] == data) continue;
        g_slotAccount[i] = 0;
        g_slotPlace[i] = 0;
        g_downloadWait.Gone(i);
        if (data != nullptr) {
            const Received got = FromParty(*data);
            if (got.download >= 0) g_downloadWait.Said(i, got.download, NowMs());
            const std::uint64_t at = g_places.Said(id, got.server, got.own);
            Load(MemberJson(i), WithPlace(got.json, at), "member");
            g_slotAccount[i] = got.account;
            g_slotPlace[i] = at;
            g_book.Learn(id, {got.platform, got.account});
            g_profiles.Known(id, {got.platform, got.account});
            const char* place = PlaceText(at);
            Log("party: member %zu: game account %s, platform %d, %s", i, got.account != 0 ? "known" : "not said (an older version)",
                static_cast<int>(got.platform), place != nullptr ? place : "place not said");
        } else if (g_slotData[i] != nullptr)
            g_ops.jsonReset(MemberJson(i));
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
            g_ops.jsonReset(Obj(self) + kPartyJson);
        g_partyLoaded = party;
        g_partyJsonOurs = false;
    }
}

void ShareLocal(void* self) {
    if (!g_party.InParty() || g_party.Busy()) return;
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
            Log("party: we lead now: the members get our data");
        }
        g_tookOver = false;
        Put32(self, kFlags, flags & ~1U);
        if (Serialize(Obj(self) + kPartyJson, &text) && (text = ForSending(text, 0)) != g_lastShared[0]) {
            g_lastShared[0] = text;
            Queue(g_party.Share(kScopeParty, text), "party data (party)");
        }
    }
    const std::uint64_t account = g_loginNumber;
    const int download = g_ops.download != nullptr ? g_ops.download() : kNoDownload;
    const bool progress = g_downloadShare.Due(download, NowMs());
    const std::uint64_t place = g_ownPlace.Get();
    if (g_memberWritten || progress || account != g_sharedAccount || place != g_sharedPlace) {  // the account is known only some time after the login
        g_memberWritten = false;
        g_sharedAccount = account;
        g_sharedPlace = place;
        if (Serialize(MemberJson(0), &text) && ((text = ForSending(text, account, download, g_loginPlatform, place)) != g_lastShared[1] || progress)) {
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

// ---- slots (party_pc.cpp:359-715; Quest signatures) ----

void S_Nop(void*) {}
void S_NopU32(void*, std::uint32_t) {}
void S_NopU32U32(void*, std::uint32_t, std::uint32_t) {}
void S_NopU32U64(void*, std::uint32_t, std::uint64_t) {}
std::uint64_t S_Zero(void*) { return 0; }
std::uint64_t S_ZeroU32(void*, std::uint32_t) { return 0; }
const char* S_EmptyU32(void*, std::uint32_t) { return ""; }

void JoinParty(void* self, std::uint64_t partyId);
void S_JoinInternal(void* self, std::uint64_t partyId) { JoinParty(self, partyId); }

// What the game gets as a member's id: the game account (party_members.h). Under g_mutex.
std::uint64_t GameId(std::uint64_t member) {
    if (member != 0 && member == g_party.Self() && g_loginNumber != 0) return g_loginNumber;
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

// `target`: a friend's id from the FriendId slot, or the account number of a player in the lobby who is no friend.
void InviteFriend(std::uint64_t target) {
    const auto friends = evr_social::Friends();
    const evr_social::Friend* f = friends->FindGameId(target);
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    if (g_party.Self() == 0) {
        Log("party invite: no account id (social: evr-social-account or evr-social-login): not sent");
        return;
    }
    if (f == nullptr || f->userId.empty()) {
        Queue(g_party.QueueAccountInvite(target), "invite by account number (creates the party)");
        Log("party invite to a player who is not in the friends list queued");
        return;
    }
    Queue(g_party.QueueInvite(f->userId), "invite (creates the party)");
}
void S_SendInvite(void*, std::uint64_t target) { InviteFriend(target); }
void AskFriend(std::uint64_t account);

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
std::uint64_t NowMs();
AwaitedInvite g_awaited;  // the invite we asked a friend for
void ExpectInvite(std::uint64_t senderId) { g_awaited.Expect(senderId, NowMs()); }
constexpr PartyMaker kPartyMaker{&MakeParty, &HaveParty, &ExpectInvite};

std::uint64_t S_Initialize(void* self, std::uint32_t maxUsers, const void* callbacks) {
    if (callbacks != nullptr)
        std::memcpy(Obj(self) + kCallbacksAt, callbacks, kCallbackCount * kCallbackStride);
    else
        std::memset(Obj(self) + kCallbacksAt, 0, kCallbackCount * kCallbackStride);
    int game = 0, set = 0;
    for (std::size_t i = 0; i < kCallbackCount; ++i) {
        void* fn;
        std::memcpy(&fn, Delegate(i) + 0x18, 8);
        if (fn != nullptr) ++set;
        if (fn != nullptr && g_ops.isGameCode && g_ops.isGameCode(fn)) ++game;
    }
    Log("party social object initialised (max users %u, callbacks %d set, %d in game code)", maxUsers, set, game);
    return 0;
}
void S_Shutdown(void* self) {
    std::memset(Obj(self) + kCallbacksAt, 0, kCallbackCount * kCallbackStride);
    Log("party social object shut down");
}
void S_Reset(void* self) {
    ResetFields(self);
    Log("party social object reset (the party is kept)");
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
std::uint64_t S_Host(void*) {  // Quest: in x0
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    return GameId(g_party.Owner());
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
// The local member's id goes into the game's own requests (the lobby find's evr id), so it must be the number the game
// logged in with, not the Discord id of the party protocol: Atlas closes the connection on a mismatch (seen on the PC,
// party_pc.cpp S_MemberId). The local member is always index 0, also before the party id is known.
std::uint64_t S_MemberId(void*, std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    if (index == 0 && g_loginNumber != 0) return g_loginNumber;
    return GameId(g_party.MemberIdAt(index));
}
const char* S_MemberName(void*, std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    const std::uint64_t id = g_party.MemberIdAt(index);
    return id == 0 ? "" : Intern(NameOf(id));
}
// Quest slot 30 is CNSOVRSocial::LocalId(index) (libpnsovr 0x20527c: `cmp w1,#0; mov w8,#-1; csel x0,xzr,x8,eq`):
// 0 for the local member at index 0, 0xFFFFFFFF for every other index (not the PC MemberVisible; lane Y2 1.4).
std::uint64_t S_LocalId(void*, std::uint32_t index) { return index == 0 ? 0u : 0xFFFFFFFFu; }
void* S_MemberDataWritable(void* self, std::int32_t index) {
    if (index != 0 || Get32(self, kLocalCount) == 0) return nullptr;
    g_memberWritten = true;
    return MemberJson(0);
}
// EnterLobby(uuid&, CSymbol64, u16 team, ENSLobbyType, u32 offline): the CNSISocial base does exactly this (dis2.sh).
void S_EnterLobby(void* self, const void* uuid, std::uint64_t matchType, std::uint16_t team, std::uint8_t lobbyType,
                  std::uint32_t offline) {
    if (uuid != nullptr) std::memcpy(Obj(self) + kLobbyUuid, uuid, 16);
    Put64(self, kMatchType, matchType);
    std::memcpy(Obj(self) + kTeam, &team, 2);
    Obj(self)[kLobbyType] = lobbyType;
    const std::uint32_t flags = Get32(self, kFlags);
    Put32(self, kFlags, offline != 0 ? (flags | 0x10U) : (flags & ~0x10U));
}
// EnterOnlineLobby: the base calls vtable+0x100 (EnterLobby) with offline 0 (dis2.sh 0x1935aa0).
void S_EnterOnlineLobby(void* self, const void* uuid, std::uint64_t matchType, std::uint16_t team, std::uint8_t lobbyType) {
    S_EnterLobby(self, uuid, matchType, team, lobbyType, 0);
}
// EnterOfflineLobby(uuid&, CSymbol64, ENSLobbyType): no team argument on the Quest. The base (0x1935ab0) calls
// vtable+0x100 with w3 = 0xFFFF, w4 = the lobby type, w5 = 1 (MEASURED, verify_pins.sh): the same here.
void S_EnterOfflineLobby(void* self, const void* uuid, std::uint64_t matchType, std::uint8_t lobbyType) {
    S_EnterLobby(self, uuid, matchType, 0xFFFF, lobbyType, 1);
}
void S_ExitLobby(void* self) {
    Put64(self, kMatchType, ~0ULL);
    const std::uint16_t team = 0xFFFF;
    std::memcpy(Obj(self) + kTeam, &team, 2);
    Obj(self)[kLobbyType] = 2;
    Put32(self, kFlags, Get32(self, kFlags) & ~0x10U);
}
void S_OpenFriendRequestUI(void*, std::uint32_t, std::uint64_t account) { AskFriend(account); }
void S_OpenInviteUITarget(void*, std::uint32_t, std::uint64_t target) { InviteFriend(target); }

void S_RefreshFriends(void*) { evr_social::RefreshSoon(); }
std::uint32_t S_FriendCount(void*) { return evr_social::Friends()->Count(); }
std::uint32_t S_FriendOnline(void*) { return evr_social::Friends()->Online(); }
std::uint32_t S_FriendOffline(void*) {
    const auto friends = evr_social::Friends();
    return friends->Count() - friends->Online();
}
std::uint64_t S_FriendId(void*, std::uint32_t index) {  // Quest: in x0 (CNSISocial::FriendId is `mov x0, xzr`)
    return evr_social::Friends()->GameIdAt(index);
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
std::uint32_t S_FriendIsInvitable(void* self, std::uint32_t index) {
    const auto friends = evr_social::Friends();
    const evr_social::Roster& r = *friends;
    if (!r.OnlineAt(index) || index >= r.Count()) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_party.CanInvite(HostWantsJoinable(self)) ? 1U : 0U;
}
// 0.10.4 invite fixes (party_invites.h): the game sees an invite only once its sender is named (3 s at most), and
// its indexes count the shown invites. All under g_mutex.
InviteGate g_inviteGate;
bool g_namesDown = false;  // the last names request failed: waiting for a sender's name would be for nothing
bool Named(std::uint64_t id) { return g_namesDown || g_names.find(id) != g_names.end(); }

// Friend requests (friend_requests.h) share the game's invite list: it holds the party invites or one friend request.
FriendRequests g_friendRequests;
evr_party::PopupPlace g_popupPlace;
std::vector<FriendAnswer> g_friendAnswers;  // for the worker
bool g_friendFetch = true;
std::atomic<Ask> g_friendText{Ask::kNone};

const FriendRequest* FriendAt(std::int32_t index) { return index == 0 ? g_friendRequests.Shown() : nullptr; }
const Invite* ListedInvite(std::int32_t index, std::size_t* modelIndex = nullptr) {
    return g_friendRequests.PartyListShown() ? g_inviteGate.Visible(g_party, index, &Named, NowMs(), modelIndex) : nullptr;
}
/// The player's answer to a friend request at `index`; false: it is a party invite's.
bool AnswerFriend(std::int32_t index, bool accept) {
    if (FriendAt(index) == nullptr) return false;
    const FriendAnswer answer = g_friendRequests.Answer(accept, NowMs());
    g_friendAnswers.push_back(answer);
    g_wakeSoon = true;
    g_wake.notify_one();
    Log("party %s request answered: %s", g_friendAnswers.back().kind == Ask::kParty ? "party" : "friend", accept ? "yes" : "no");
    return true;
}

std::uint32_t S_InviteCount(void*) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_friendRequests.Shown() != nullptr) return 1;
    return g_friendRequests.PartyListShown() ? g_inviteGate.Count(g_party, &Named, NowMs()) : 0;
}
const char* S_InviteSender(void*, std::int32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (const FriendRequest* asks = FriendAt(index)) return Intern(asks->name);
    const Invite* inv = ListedInvite(index);
    return inv == nullptr ? "" : Intern(NameOf(inv->senderId));
}
std::uint64_t S_InviteSentTime(void*, std::int32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (FriendAt(index) != nullptr) return static_cast<std::uint64_t>(std::time(nullptr));
    const Invite* inv = ListedInvite(index);
    return inv == nullptr ? 0 : inv->sentTime;
}
void AcceptParty(std::uint64_t party) {
    if (!Gate(kCbInviteAccepted)) {
        Log("party accept invite: the game declined");
        return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    const long at = InviteGate::IndexOfParty(g_party, party);  // the same invite, wherever it now is
    if (at >= 0) Queue(g_party.AcceptInvite(static_cast<std::size_t>(at)), "accept invite");
}
void S_AcceptInvite(void*, std::int32_t index) {
    std::uint64_t party = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (AnswerFriend(index, true)) return;
        const Invite* inv = ListedInvite(index);
        if (inv == nullptr) return;
        party = inv->partyId;  // accept takes the invite the popup showed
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
        Log("party join: the game declined");
        return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    Queue(g_party.Join(partyId), "join");
}

// The leader waits while a member downloads assets (party_download.h). Under g_mutex.
void FollowDownloads() {
    const int percent = g_downloadWait.Percent(g_party.InParty() && g_party.IsHost(), NowMs());
    const int before = evr_cdn::g_partyWait.exchange(percent);
    if ((percent < 0) != (before < 0))
        Log("party: %s", percent < 0 ? "every member has the assets: matches can be searched for again"
                                     : "a member downloads assets: no match search until it is done");
}

// The game hears of a new member once their name and data are here (party_members.h JoinHold). Under g_mutex.
void HoldJoins(std::vector<Event>* events) {
    std::vector<Event> out;
    for (const Event& e : *events) {
        if (e.kind == EventKind::kMemberJoined) {
            g_joins.Add(e.id, NowMs());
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
        return i < members.size() && members[i].data != nullptr && Named(id);
    };
    for (const std::uint64_t id : g_joins.Due(NowMs(), ready))
        if (const std::size_t i = index(id); i < members.size()) out.push_back({EventKind::kMemberJoined, static_cast<std::uint32_t>(i), id});
    events->swap(out);
}

void S_Update(void* self, const void*) {
    std::vector<Event> events;
    std::vector<std::pair<std::uint64_t, std::string>> leftNames;
    std::uint64_t asked = 0;  // the party of an invite we asked for
    std::vector<Account> profiles;
    bool reasons = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        EnsureSelf();
        Queue(g_party.Tick(NowMs()), "accept invite (it waited)");
        if (g_party.TakeUnanswered()) Log("party: a request got no answer; %s", g_line.About(NowMs()).c_str());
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
        reasons = g_profiles.ReasonsDue(NowMs());
        if (g_places.TakeBack()) reasons = true;  // "Party Member In Match" may stand there
        g_ownPlace.Tick(g_ops.gameState ? g_ops.gameState() : PopupPlace::kUnknown, g_ops.matchType ? g_ops.matchType() : 0);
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
        // 0.10.4: an invite's popup is raised once, when the game first gets to see it (value 1); the model's own
        // invite event (value 0) is held, as on PC.
        for (std::size_t i = 0; asked == 0 && g_party.InviteAt(i) != nullptr; ++i)
            if (g_awaited.Takes(g_party.InviteAt(i)->senderId, NowMs())) asked = g_party.InviteAt(i)->partyId;
        if (asked != 0) g_inviteGate.Popped(asked);  // no popup: we asked for it
        FollowDownloads();
        const bool popups = g_popupPlace.Tick(g_ops.gameState ? g_ops.gameState() : evr_party::PopupPlace::kUnknown, NowMs());
        if (g_popupPlace.Left()) {
            g_friendRequests.PopupLost(NowMs());
            g_inviteGate.PopupsLost();
        }
        const bool askFriend = popups && g_friendRequests.Tick(g_inviteGate.Count(g_party, &Named, NowMs()) != 0, NowMs());
        g_friendText.store(g_friendRequests.TextFor(), std::memory_order_release);
        int due = !popups ? 0 : g_friendRequests.PartyListShown() ? g_inviteGate.DuePopups(g_party, &Named, NowMs()) : askFriend ? 1 : 0;
        for (; due > 0; --due)
            events.push_back(Event{EventKind::kInviteReceived, 1, 0});
        for (const Event& e : events)
            if (e.kind == EventKind::kMemberLeft) leftNames.emplace_back(e.id, NameOf(e.id));
        if (!events.empty()) {
            g_wakeSoon = true;
            g_wake.notify_one();
        }
    }
    if (asked != 0) {
        Log("party: the friend said yes: joining their party");
        AcceptParty(asked);
    }
    for (const Account& a : profiles) {  // stats page, "needs Combat": the game looks both up by account
        const bool sent = g_ops.requestProfile != nullptr && g_ops.requestProfile(a.platform != 0 ? a.platform : g_loginPlatform, a.number);
        std::lock_guard<std::mutex> lock(g_mutex);
        if (sent) g_profiles.Asked(NowMs());
        else if (g_ops.requestProfile != nullptr) g_profiles.Again(a);
        if (sent) Log("party: a member's profile asked for");
    }
    if (reasons) evr_cdn::g_partySmaller.store(true);
    std::size_t left = 0;
    for (const Event& e : events) {
        if (e.kind != EventKind::kInviteReceived || e.value != 0)
            Log("party %s%s (value %u)", EventName(e.kind), e.kind == EventKind::kInviteReceived ? ", popup shown" : "",
                e.value);
        if (e.kind == EventKind::kLeft || e.kind == EventKind::kKicked || e.kind == EventKind::kMemberLeft ||
            e.kind == EventKind::kHostChanged)
            evr_cdn::g_partySmaller.store(true);
        switch (e.kind) {
            case EventKind::kCreated: Call(kCbCreated); break;
            case EventKind::kCreateFailed: break;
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

/// The tablet's add friend button.
void AskFriend(std::uint64_t account) {
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    if (account == 0 || g_party.Self() == 0 || account == g_party.Self() || account == g_loginNumber) {
        Log("party friend request not sent: %s", account == 0 ? "the tablet names no player" : g_party.Self() == 0 ? "our own id is not known yet" : "that is us");
        return;
    }
    if (!g_friendRequests.MayAsk(account, NowMs())) {
        Log("party friend request not sent: asked a moment ago, or too many at once");
        return;
    }
    Queue({Standard(sym::kFriendInvite, g_party.SelfUuid(), account)}, "friend request");
}

template <std::size_t N>
std::uint64_t S_Guard(void*) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) Log("party unexpected social slot %zu called", N);
    return 0;
}
template <std::size_t... I>
void FillGuards(std::index_sequence<I...>) {
    ((g_vtable[kQuestSlots + I] = reinterpret_cast<void*>(&S_Guard<kQuestSlots + I>)), ...);
}
template <typename F>
void* V(F f) {
    return reinterpret_cast<void*>(f);
}

}  // namespace

void Build(const GameOps& ops) {
    g_ops = ops;
    g_partyMaker = &kPartyMaker;
    void* slots[kQuestSlots] = {
        V(&S_NopU32U32),           // 0 SwapMembers
        V(&S_NopU32),              // 1 RemoveRemoteMember
        V(&S_JoinInternal),        // 2 JoinInternal(party id)
        V(&S_Leave),               // 3 LeaveInternal
        V(&S_JoinableInternal),    // 4 JoinableInternal
        V(&S_SetJoinableInternal), // 5 SetJoinableInternal
        V(&S_Nop),                 // 6 PushMemberData (shared from Update)
        V(&S_Nop),                 // 7 ShareData (shared from Update)
        V(&S_SendInvite),          // 8 SendInviteInternal(UserAccountID)
        V(&S_Initialize),          // 9 Initialize(max users, SCallbacks&)
        V(&S_Shutdown),            // 10 Shutdown
        V(&S_Nop),                 // 11 ~CNSISocial (complete): the object lives as long as the process
        V(&S_Nop),                 // 12 ~CNSISocial (deleting): never freed
        V(&S_Reset),               // 13 Reset
        V(&S_Update),              // 14 Update(SUpdateParameters&)
        V(&S_SetLocalUser),        // 15 SetLocalUser(index)
        V(&S_NopU32),              // 16 RemoveLocalMember
        V(&S_SetJoinPolicy),       // 17 SetJoinPolicy
        V(&S_Leave),               // 18 Leave
        V(&S_Pass),                // 19 PassOwnership
        V(&S_Kick),                // 20 Kick
        V(&S_Ready),               // 21 Ready
        V(&S_JoinPolicy),          // 22 JoinPolicy
        V(&S_Joinable),            // 23 Joinable
        V(&S_Host),                // 24 Host -> x0
        V(&S_IsHost),              // 25 IsHost
        V(&S_Id),                  // 26 Id
        V(&S_MemberCount),         // 27 MemberCount
        V(&S_MemberId),            // 28 MemberId(index) -> x0
        V(&S_MemberName),          // 29 MemberName(index)
        V(&S_LocalId),             // 30 LocalId(index) on Quest (PC: MemberVisible)
        V(&S_MemberDataWritable),  // 31 MemberDataWritable(index)
        V(&S_EnterLobby),          // 32 EnterLobby
        V(&S_EnterOnlineLobby),    // 33 EnterOnlineLobby
        V(&S_EnterOfflineLobby),   // 34 EnterOfflineLobby
        V(&S_ExitLobby),           // 35 ExitLobby
        V(&S_Nop),                 // 36 EnterGame
        V(&S_Nop),                 // 37 ExitGame
        V(&S_OpenFriendRequestUI), // 38 OpenFriendRequestUI(local, id)
        V(&S_NopU32),              // 39 OpenSendInviteUI(local)
        V(&S_NopU32),              // 40 OpenNewSendInviteUI(local)
        V(&S_OpenInviteUITarget),  // 41 OpenNewSendInviteUI(local, target)
        V(&S_NopU32),              // 42 OpenRecvInviteUI(local)
        V(&S_NopU32),              // 43 OpenPartyUI(local)
        V(&S_NopU32U64),           // 44 OpenPartyUI(local, target)
        V(&S_Zero),                // 45 RefreshingFriends
        V(&S_RefreshFriends),      // 46 RefreshFriends
        V(&S_FriendCount),         // 47 FriendCount
        V(&S_FriendOnline),        // 48 OnlineFriendCount
        V(&S_FriendOffline),       // 49 OfflineFriendCount
        V(&S_FriendId),            // 50 FriendId(index) -> x0
        V(&S_FriendName),          // 51 FriendName
        V(&S_FriendStatus),        // 52 FriendStatus: 2 online, 0 offline
        V(&S_FriendStatusText),    // 53 FriendStatusString
        V(&S_FriendIsInvitable),   // 54 FriendIsInvitable
        V(&S_ZeroU32),             // 55 FriendIsJoinable
        V(&S_ZeroU32),             // 56 FriendPartyId
        V(&S_Zero),                // 57 RefreshingRecentlyMetUsers
        V(&S_Nop),                 // 58 RefreshRecentlyMetUsers
        V(&S_Zero),                // 59 RecentlyMetUserCount
        V(&S_Zero),                // 60 OnlineRecentlyMetUserCount
        V(&S_Zero),                // 61 OfflineRecentlyMetUserCount
        V(&S_ZeroU32),             // 62 RecentlyMetUserId -> x0
        V(&S_EmptyU32),            // 63 RecentlyMetUserName
        V(&S_ZeroU32),             // 64 RecentlyMetUserStatus
        V(&S_EmptyU32),            // 65 RecentlyMetUserStatusString
        V(&S_ZeroU32),             // 66 RecentlyMetUserIsInvitable
        V(&S_ZeroU32),             // 67 RecentlyMetUserIsJoinable
        V(&S_ZeroU32),             // 68 RecentlyMetUserPartyId
        V(&S_Zero),                // 69 RefreshingInvites
        V(&S_Nop),                 // 70 RefreshInvites
        V(&S_InviteCount),         // 71 InviteCount
        V(&S_InviteSender),        // 72 InviteSender
        V(&S_InviteSentTime),      // 73 InviteSentTime
        V(&S_AcceptInvite),        // 74 AcceptInvite
        V(&S_DismissInvite),       // 75 DismissInvite
    };
    std::lock_guard<std::mutex> lock(g_mutex);
    std::memcpy(g_vtable, slots, sizeof(slots));
    FillGuards(std::make_index_sequence<kGuardSlots>{});
    std::memset(g_object, 0, sizeof(g_object));
    std::memset(g_memberJson, 0, sizeof(g_memberJson));
    void** vt = g_vtable;
    std::memcpy(g_object, &vt, 8);
    g_party = Party();
    g_outbox.clear();
    g_names.clear();
    g_namesDown = false;
    g_inviteQueue.clear();
    g_friendRequests = FriendRequests();
    g_popupPlace = evr_party::PopupPlace();
    g_friendAnswers.clear();
    g_friendFetch = true;
    g_friendText = Ask::kNone;
    g_broadcaster = nullptr;
    g_line = {};
    g_otherPeerLogs = 5;
    g_haveLogin = false;
    g_loginNumber = 0;
    g_loginPlatform = 0;
    g_sharedPlace = 0;
    g_book = {};
    g_ownPlace = {};
    g_joins = {};
    g_profiles = {};
    g_memberWritten = false;
    ResetFields(g_object);
    Put32(g_object, kJoinPolicy, 3);
    SyncObject(g_object, g_party.Members());
}

int MemberByAccount(std::uint64_t account) {
    if (account == 0) return -1;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (std::size_t i = 1; i < kMaxMembers; ++i)
        if (g_slotAccount[i] == account && g_slotMember[i] != 0 && g_slotMember[i] == g_party.MemberIdAt(i))
            return static_cast<int>(i);
    return -1;
}

std::uint64_t MemberPlatform(std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return index == 0 ? 0 : g_book.Find(g_party.MemberIdAt(index)).platform;
}
const char* MemberPlace(std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index == 0) return PlaceText(g_ownPlace.Get());
    return index < kMaxMembers && g_slotMember[index] != 0 && g_slotMember[index] == g_party.MemberIdAt(index) ? PlaceText(g_slotPlace[index]) : nullptr;
}

void* Object() { return g_object; }
void* const* Vtable() { return g_vtable; }

static std::atomic<std::uint64_t> g_stockVptr{0};
void SetStockSocialVptr(std::uint64_t vptr) { g_stockVptr = vptr; }

void* Accessor(void* stock) {
    if (stock != nullptr) {
        std::uint64_t vptr = 0;
        std::memcpy(&vptr, stock, 8);
        const std::uint64_t want = g_stockVptr.load();
        if (want == 0 || vptr != want) {
            static std::atomic<bool> logged{false};
            if (!logged.exchange(true))
                Log("party: the Social object is not the stock CNSOVRSocial (%s); it is kept, ours is not used",
                    want == 0 ? "its vptr is unknown" : "vptr differs");
            return stock;
        }
        Log("party: social object handed to the game in place of the stock CNSOVRSocial (left built, inert)");
        return g_object;
    }
    Log("party: social object handed to the game (parties through the login connection)");
    return g_object;
}

bool Dispatch(void* self, std::uint64_t symbol, std::uint64_t peer, const void* data, std::uint64_t size) {
    if (symbol == kLoginSuccess) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_haveLogin && (g_broadcaster != self || g_line.Peer() != peer)) {
            g_party.Lost();
            g_outbox.clear();
            Log("party: new login connection: the old party is gone");
        }
        g_broadcaster = self;
        g_line.LoggedIn(peer);
        g_haveLogin = true;
        // SNSLogInSuccess: session GUID (16 bytes), platform (8), account number (8)
        g_loginNumber = 0;
        g_loginPlatform = 0;
        if (data != nullptr && size >= 32) {
            std::memcpy(&g_loginNumber, static_cast<const std::uint8_t*>(data) + 24, 8);
            std::memcpy(&g_loginPlatform, static_cast<const std::uint8_t*>(data) + 16, 8);
            g_loginPlatform = PlatformOf(g_loginPlatform);
        }
        Log("party: login connection known, account number %s", g_loginNumber != 0 ? "read" : "NOT in the message");
        EnsureSelf();
        return false;
    }
    if (IsPartyReply(symbol)) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_line.Heard(NowMs());
        if (g_haveLogin && peer != g_line.Peer() && g_otherPeerLogs > 0) {
            --g_otherPeerLogs;
            Log("party: a message came through another connection than the one our requests go to");
        }
        if (!g_party.Feed(symbol, static_cast<const std::uint8_t*>(data), static_cast<std::size_t>(size),
                          static_cast<std::uint64_t>(std::time(nullptr))))
            Log("party reply 0x%016llx unreadable (%llu bytes)", static_cast<ull>(symbol), static_cast<ull>(size));
        else if (symbol == sym::kInviteNotify)
            Log("party invite arrived; own id %s", g_party.Self() != 0 ? "known" : "not known");
        return true;
    }
    if (symbol == sym::kPartyRequestNotify) {  // Atlas's own message for us; the game has no listener for it
        Log("party: a friend asks to join our party");
        std::lock_guard<std::mutex> lock(g_mutex);
        g_friendFetch = g_wakeSoon = true;
        g_wake.notify_one();
        return true;
    }
    const FriendNews news = FriendNewsOf(symbol);
    if (news != FriendNews::kNone) {
        Log("party friend request: %s", news == FriendNews::kSent         ? "sent"
                                        : news == FriendNews::kReceived   ? "one arrived"
                                        : news == FriendNews::kNowFriends ? "now friends"
                                                                          : FriendRefusal(data, static_cast<std::size_t>(size)));
        if (news == FriendNews::kNowFriends) evr_social::RefreshSoon();
        if (news == FriendNews::kReceived || news == FriendNews::kNowFriends) {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (news == FriendNews::kReceived) g_friendRequests.AskedAgain(NowMs());
            g_friendFetch = g_wakeSoon = true;
            g_wake.notify_one();
        }
    }
    return false;
}

void Frame() {
    std::vector<Message> out;
    void* broadcaster;
    std::uint64_t peer;
    const std::uint64_t now = g_ops.loginPeer ? g_ops.loginPeer() : evr_party::LoginLine::kUnknown;  // not under our lock: it takes the game's
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_haveLogin) return;
        const evr_party::LoginLine::News news = g_line.Now(now);
        if (news == evr_party::LoginLine::News::kFound) Log("party: login connection found");
        if (news == evr_party::LoginLine::News::kDown) Log("party: the login connection is down: nothing is sent until there is one");
        if (news == evr_party::LoginLine::News::kNew) {
            g_party.Lost();
            g_outbox.clear();
            Log("party: the game has a new login connection: requests go there now, the old party is gone");
        }
        if (g_outbox.empty() || g_line.Down()) return;
        out.swap(g_outbox);
        broadcaster = g_broadcaster;
        peer = g_line.Peer();
    }
    for (const Message& m : out) {
        if (!g_ops.sendToPeer || !g_ops.sendToPeer(broadcaster, peer, m.symbol, m.bytes.data(), m.bytes.size())) {
            static std::atomic<bool> logged{false};
            if (!logged.exchange(true)) Log("party: the login connection is not the known broadcaster; requests dropped");
            return;
        }
        Log("party sent 0x%016llx (%zu bytes)", static_cast<ull>(m.symbol), m.bytes.size());
    }
}

Work WaitForWork(int timeoutMs) {
    Work w;
    std::unique_lock<std::mutex> lock(g_mutex);
    g_wake.wait_for(lock, std::chrono::milliseconds(timeoutMs), [] { return g_wakeSoon; });
    g_wakeSoon = false;
    w.invites.swap(g_inviteQueue);
    w.friendAnswers.swap(g_friendAnswers);
    w.fetchFriends = std::exchange(g_friendFetch, false);
    std::vector<std::uint64_t> ids = g_party.NamedIds();
    if (g_party.Self() != 0) ids.push_back(g_party.Self());
    for (const std::uint64_t id : ids)
        if (g_names.find(id) == g_names.end()) w.unnamed.push_back(id);
    return w;
}

void AddFriend(std::uint64_t account) { AskFriend(account); }
Ask FriendTextWanted() { return g_friendText.load(std::memory_order_acquire); }
void InviteUser(const std::string& userId) {
    std::lock_guard<std::mutex> lock(g_mutex);
    EnsureSelf();
    Queue(g_party.QueueInvite(userId), "invite who asked (creates the party)");
}
void FriendsFetched(const std::vector<FriendRequest>& waiting, Ask kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_friendRequests.Fetched(waiting, kind);
}
void FriendAnswerLost(const std::string& key) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_friendRequests.AnswerLost(key);
}

void NamesFailed() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_namesDown = true;
}

void ApplyNames(const std::string& body) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_namesDown = false;
    }
    const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
    if (!j.is_object() || !j.contains("names") || !j["names"].is_object()) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto it = j["names"].begin(); it != j["names"].end(); ++it) {
        if (!it.value().is_string()) continue;
        const std::uint64_t id = std::strtoull(it.key().c_str(), nullptr, 10);
        if (id != 0) g_names[id] = it.value().get<std::string>();
    }
}

void MarkAsked(const std::vector<std::uint64_t>& ids) {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const std::uint64_t id : ids) g_names.emplace(id, "");
}

std::size_t QueuedCount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_outbox.size();
}

std::uint64_t PartyId() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_party.PartyId();
}

}  // namespace evr::quest::party
