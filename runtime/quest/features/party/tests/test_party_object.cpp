// The Quest party object against a STAND-IN of the game (no libr15, no network): a fake CJson, a fake login
// connection that records what SClientData::Send would carry, fake game callbacks, and a stand-in for the friends
// folder's roster (evr_social::Friends). Slots are called through the vtable the way the game calls them (x0 = the
// object), with the Quest signatures (ids returned in x0).
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "features/party/party_object.h"
#include "party/party_download.h"
#include "party/party_invite.h"
#include "party/party_rules.h"
#include "party/party_share.h"
#include "social/social.h"

using namespace evr::quest::party;
using namespace evr_party;

// ---- stand-in for features/friends (social.h's roster) ----
namespace evr_social {
static Roster g_roster;
std::uint32_t Roster::Online() const {
    std::uint32_t n = 0;
    for (const Friend& f : friends_) n += f.online ? 1 : 0;
    return n;
}
bool Roster::IdAt(std::uint32_t row, std::uint64_t* id) const {
    if (row >= Count()) return false;
    *id = friends_[row].id;
    return true;
}
const Friend* Roster::Find(std::uint64_t id) const {
    for (const Friend& f : friends_)
        if (f.id == id) return &f;
    return nullptr;
}
std::shared_ptr<const Roster> Friends() { return std::make_shared<Roster>(g_roster); }
static int g_refreshes = 0;
void RefreshSoon() { ++g_refreshes; }
RpcReply InviteToParty(const std::string&) { return {}; }
}  // namespace evr_social

namespace {
int g_download = -1;              // our own download of assets

constexpr std::uint64_t kMe = 123456789012345678ULL;
constexpr std::uint64_t kParty = 0x1122334455667788ULL;
constexpr std::uint64_t kAliceKey = 0xa11ce;  // the roster's Symbol64 key for a friend
constexpr std::uint64_t kPeer = 7;

// fake CJson: word 0 points to a heap std::string holding the text
std::string* Text(void* json) {
    std::string* s;
    std::memcpy(&s, json, 8);
    return s;
}
std::uint32_t FakeDecode(void* json, const char* text, std::uint64_t n) {
    std::string* s = Text(json);
    if (!s) {
        s = new std::string;
        std::memcpy(json, &s, 8);
    }
    s->assign(text, n);
    return 0;
}
void FakeReset(void* json) {
    if (std::string* s = Text(json)) s->clear();
}
std::uint32_t FakeEncode(const void* json, char* buf, std::uint64_t* size, std::uint32_t, const char*) {
    std::string* s;
    std::memcpy(&s, json, 8);
    const std::string t = s && !s->empty() ? *s : "{}";
    if (t.size() > *size) return 1;
    std::memcpy(buf, t.data(), t.size());
    *size = t.size();
    return 0;
}

struct Sent {
    void* broadcaster;
    std::uint64_t peer, symbol;
    std::vector<std::uint8_t> bytes;
};
std::vector<Sent> g_sent;
int g_broadcasterKnown = 1;
std::uint8_t g_broadcaster[64];
bool FakeSend(void* b, std::uint64_t peer, std::uint64_t symbol, const void* item, std::uint64_t n) {
    if (!g_broadcasterKnown || b != g_broadcaster) return false;
    const auto* p = static_cast<const std::uint8_t*>(item);
    g_sent.push_back({b, peer, symbol, std::vector<std::uint8_t>(p, p + n)});
    return true;
}
std::uint64_t g_linePeer = 0;
bool g_gameCode = true;
bool FakeIsGameCode(const void*) { return g_gameCode; }
std::uint64_t g_self = kMe;
std::uint64_t FakeSelf() { return g_self; }

// fake game callbacks: delegate {instance, method[16], proxy}
std::vector<std::pair<int, std::uint32_t>> g_calls;
void Proxy0(void* inst, void*) { g_calls.push_back({static_cast<int>(reinterpret_cast<std::uintptr_t>(inst)), 0}); }
void ProxyU32(void* inst, void*, std::uint32_t v) {
    g_calls.push_back({static_cast<int>(reinterpret_cast<std::uintptr_t>(inst)), v});
}
std::uint64_t ProxyGate(void*, void*) { return 1; }

alignas(16) std::uint8_t g_callbacks[15 * 0x20];
void MakeCallbacks() {
    std::memset(g_callbacks, 0, sizeof(g_callbacks));
    for (int i = 0; i < 15; ++i) {
        void* inst = reinterpret_cast<void*>(static_cast<std::uintptr_t>(100 + i));
        void* fn = i == 7 ? reinterpret_cast<void*>(&ProxyGate)
                          : (i == 2 || i == 9 || i == 10 || i == 14) ? reinterpret_cast<void*>(&ProxyU32)
                                                                       : reinterpret_cast<void*>(&Proxy0);
        if (i == 11) fn = nullptr;  // MemberLeft takes (id, name): not exercised here
        std::memcpy(g_callbacks + 0x20 * i, &inst, 8);
        std::memcpy(g_callbacks + 0x20 * i + 0x18, &fn, 8);
    }
}

template <typename F>
F Slot(std::size_t i) {
    return reinterpret_cast<F>(Vtable()[i]);
}

int g_gameState = evr_party::PopupPlace::kUnknown;
std::uint64_t g_matchType = 0;
bool g_netGame = true;
std::vector<Account> g_profileAsks;
void Fresh() {
    GameOps ops;
    g_matchType = 0;
    g_netGame = true;
    g_profileAsks.clear();
    ops.matchType = [] { return g_matchType; };
    ops.requestProfile = [](std::uint64_t platform, std::uint64_t account) {
        if (g_netGame) g_profileAsks.push_back({platform, account});
        return g_netGame;
    };
    g_gameState = evr_party::PopupPlace::kUnknown;
    ops.jsonDecode = FakeDecode;
    ops.jsonReset = FakeReset;
    ops.jsonEncode = FakeEncode;
    ops.sendToPeer = FakeSend;
    g_linePeer = 0;
    ops.loginPeer = [] { return g_linePeer; };
    ops.isGameCode = FakeIsGameCode;
    ops.selfId = FakeSelf;
    ops.download = [] { return g_download; };
    ops.gameState = [] { return g_gameState; };
    g_sent.clear();
    g_calls.clear();
    g_broadcasterKnown = 1;
    g_gameCode = true;
    g_self = kMe;
    evr_social::g_roster.friends_.clear();
    evr_social::Friend alice;
    alice.id = kAliceKey;
    alice.userId = "alice-user";
    alice.name = "Test Alpha";
    alice.online = true;
    evr_social::g_roster.friends_.push_back(alice);
    Build(ops);
    MakeCallbacks();
    void* obj = Object();
    Slot<std::uint64_t (*)(void*, std::uint32_t, const void*)>(9)(obj, 8, g_callbacks);  // Initialize
    Slot<void (*)(void*, std::uint32_t)>(15)(obj, 0);                                      // SetLocalUser(0)
}

std::vector<std::uint8_t> Two(std::uint64_t a, std::uint64_t b) {
    std::vector<std::uint8_t> v;
    Append64(v, a);
    Append64(v, b);
    return v;
}

void Login() { Dispatch(g_broadcaster, kLoginSuccess, kPeer, nullptr, 0); }
void Update() { Slot<void (*)(void*, const void*)>(14)(Object(), nullptr); }

}  // namespace

TEST(PartyObject, VtableHasTheQuestSlotsAndGuards) {
    Fresh();
    void* vptr;
    std::memcpy(&vptr, Object(), 8);
    EXPECT_EQ(vptr, static_cast<const void*>(Vtable()));
    for (std::size_t i = 0; i < kQuestSlots + 10; ++i) EXPECT_NE(Vtable()[i], nullptr) << i;
    // A guard slot past the table answers 0 instead of running off the end.
    EXPECT_EQ(Slot<std::uint64_t (*)(void*)>(kQuestSlots)(Object()), 0u);
}

TEST(PartyObject, AccessorKeepsTheStockObject) {
    Fresh();
    int stock = 0;
    EXPECT_EQ(Accessor(&stock), &stock);
    EXPECT_EQ(Accessor(nullptr), Object());
}

// Lane Y2's pick (design (a)), the three accessor branches (lane B10). kStockVptr stands in for libpnsovr base +
// 0x6a1478; a fake stock object is 0xbb0 bytes whose word 0 is its vptr.
constexpr std::uint64_t kStockVptr = 0x7a00000000ULL + 0x6a1478;
TEST(PartyObject, AccessorReplacesTheStockCNSOVRSocial) {
    Fresh();
    SetStockSocialVptr(kStockVptr);
    alignas(16) static std::uint8_t stock[0xbb0] = {};
    std::memcpy(stock, &kStockVptr, 8);
    EXPECT_EQ(Accessor(stock), Object());
    std::uint64_t still = 0;
    std::memcpy(&still, stock, 8);
    EXPECT_EQ(still, kStockVptr);  // nothing written into the stock object
    SetStockSocialVptr(0);
}

TEST(PartyObject, AccessorKeepsAnUnknownStockObject) {
    Fresh();
    SetStockSocialVptr(kStockVptr);
    alignas(16) static std::uint8_t other[0x40] = {};
    const std::uint64_t vp = kStockVptr + 0x100;
    std::memcpy(other, &vp, 8);
    EXPECT_EQ(Accessor(other), static_cast<void*>(other));
    EXPECT_EQ(Accessor(other), static_cast<void*>(other));  // second call: same answer (logged once)
    SetStockSocialVptr(0);
}

TEST(PartyObject, AccessorNullGivesOursWhateverTheVptr) {
    Fresh();
    SetStockSocialVptr(kStockVptr);
    EXPECT_EQ(Accessor(nullptr), Object());
    SetStockSocialVptr(0);
    EXPECT_EQ(Accessor(nullptr), Object());
    // with no known vptr a stock object whose word 0 is 0 is still kept (0 never matches)
    alignas(16) static std::uint8_t zero[0x40] = {};
    EXPECT_EQ(Accessor(zero), static_cast<void*>(zero));
}

TEST(PartyObject, Slot30IsLocalId) {
    Fresh();
    auto localId = Slot<std::uint64_t (*)(void*, std::uint32_t)>(30);
    EXPECT_EQ(localId(Object(), 0), 0u);
    EXPECT_EQ(localId(Object(), 1), 0xFFFFFFFFu);
    EXPECT_EQ(localId(Object(), 7), 0xFFFFFFFFu);
}

TEST(PartyObject, InviteCreatesThePartyAndSendsOnFrameThroughTheLoginConnection) {
    Fresh();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);  // SendInviteInternal(friend)
    EXPECT_EQ(QueuedCount(), 1u);
    Frame();
    EXPECT_TRUE(g_sent.empty());  // no login connection seen yet: kept
    Login();
    Frame();
    ASSERT_EQ(g_sent.size(), 1u);
    EXPECT_EQ(g_sent[0].symbol, sym::kCreate);
    EXPECT_EQ(g_sent[0].peer, kPeer);
    EXPECT_EQ(QueuedCount(), 0u);

    EXPECT_TRUE(Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16));  // taken
    Update();
    ASSERT_FALSE(g_calls.empty());
    EXPECT_EQ(g_calls[0].first, 100);  // callback 0 = created
    EXPECT_EQ(PartyId(), kParty);
    EXPECT_EQ(Slot<std::uint32_t (*)(void*)>(25)(Object()), 1u);               // IsHost
    EXPECT_EQ(Slot<std::uint64_t (*)(void*)>(24)(Object()), kMe);              // Host, in x0
    EXPECT_EQ(Slot<std::uint64_t (*)(void*, std::uint32_t)>(28)(Object(), 0), kMe);  // MemberId(0), in x0
    EXPECT_EQ(Slot<std::uint32_t (*)(void*)>(27)(Object()), 1u);               // MemberCount
    const Work w = WaitForWork(0);
    ASSERT_EQ(w.invites.size(), 1u);
    EXPECT_EQ(w.invites[0], "alice-user");
}

TEST(PartyObject, OwnMemberIdIsTheLoginNumber) {
    Fresh();
    g_self = 0;  // not signed in with a code yet
    const auto id = [](std::uint32_t i) { return Slot<std::uint64_t (*)(void*, std::uint32_t)>(28)(Object(), i); };
    std::uint8_t msg[32] = {};
    const std::uint64_t number = 4242424242424242ULL;
    std::memcpy(msg + 24, &number, 8);
    EXPECT_FALSE(Dispatch(g_broadcaster, kLoginSuccess, kPeer, msg, sizeof msg));  // the game still sees it
    EXPECT_EQ(id(0), number);
    g_self = kMe;  // the party id arrives later and is used in the party protocol, not here
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    EXPECT_GT(QueuedCount(), 0u);
    EXPECT_EQ(id(0), number);
    EXPECT_NE(id(1), number);
    EXPECT_FALSE(Dispatch(g_broadcaster, kLoginSuccess, kPeer, msg, 24));  // cut short: not read past the end
    EXPECT_EQ(id(0), kMe);
}

TEST(PartyObject, NoAccountIdMeansNothingQueued) {
    Fresh();
    g_self = 0;
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Slot<void (*)(void*, std::uint32_t, std::uint64_t)>(41)(Object(), 0, kAliceKey);  // OpenNewSendInviteUI(target)
    EXPECT_EQ(QueuedCount(), 0u);
}

TEST(PartyObject, TheInvitePopupClosesWithoutAnAccountId) {
    for (const std::size_t slot : {std::size_t{74}, std::size_t{75}}) {  // accept, decline
        Fresh();
        g_self = 0;
        Login();
        const auto count = [] { return Slot<std::uint32_t (*)(void*)>(71)(Object()); };
        Dispatch(g_broadcaster, sym::kInviteNotify, kPeer, Two(kParty, 0x5555).data(), 16);
        EXPECT_EQ(count(), 0u);  // the sender's name is on its way
        NamesFailed();
        ASSERT_EQ(count(), 1u);  // no name will come: shown at once
        Slot<void (*)(void*, std::uint32_t)>(slot)(Object(), count() - 1);  // the popup's own index
        EXPECT_EQ(count(), 0u);
        Frame();
        ASSERT_EQ(g_sent.size(), 1u);
        EXPECT_EQ(g_sent[0].symbol, sym::kInviteResponse);
    }
}

TEST(PartyObject, SomeoneInTheLobbyIsInvitedByAccountNumber) {
    Fresh();
    Login();
    Slot<void (*)(void*, std::uint32_t, std::uint64_t)>(41)(Object(), 0, 0x5555);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    Frame();
    int invites = 0;
    for (const Sent& s : g_sent)
        if (s.symbol == sym::kInviteRequest) {
            ++invites;
            EXPECT_EQ(Read64(s.bytes.data() + 0x20), 0x5555u);
        }
    EXPECT_EQ(invites, 1);
}

TEST(PartyObject, UnknownConnectionSendsNothing) {
    Fresh();
    Login();
    g_broadcasterKnown = 0;
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    EXPECT_TRUE(g_sent.empty());
}

TEST(PartyObject, CallbacksOutsideGameCodeAreNotCalled) {
    Fresh();
    g_gameCode = false;
    Login();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    EXPECT_TRUE(g_calls.empty());
    EXPECT_EQ(PartyId(), kParty);
}

// A player's log, 2026-12-29: the network dropped, the game had a new login connection and said nothing.
TEST(PartyObject, RequestsFollowTheGamesNewLoginConnection) {
    Fresh();
    Login();
    g_linePeer = kPeer;
    Frame();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    ASSERT_EQ(g_sent.size(), 1u);
    EXPECT_EQ(g_sent[0].peer, kPeer);
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    EXPECT_EQ(PartyId(), kParty);
    g_sent.clear();
    g_linePeer = ~0ull;  // down
    Frame();
    EXPECT_EQ(PartyId(), kParty);  // it may come back
    g_linePeer = kPeer + 0x100000000;
    Frame();
    EXPECT_EQ(PartyId(), 0u);  // Atlas took us out of it
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    ASSERT_FALSE(g_sent.empty());
    EXPECT_EQ(g_sent.back().peer, kPeer + 0x100000000);
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer + 0x100000000, Two(kParty, kMe).data(), 16);
    EXPECT_EQ(PartyId(), kParty);
}

TEST(PartyObject, OtherMessagesPassToTheGame) {
    Fresh();
    EXPECT_FALSE(Dispatch(g_broadcaster, kLoginSuccess, kPeer, nullptr, 0));
    EXPECT_FALSE(Dispatch(g_broadcaster, 0x1234, kPeer, nullptr, 0));
}

TEST(PartyObject, HostSharesMemberDataWrittenByTheGame) {
    Fresh();
    Login();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    g_sent.clear();
    void* mine = Slot<void* (*)(void*, std::int32_t)>(31)(Object(), 0);  // MemberDataWritable(0)
    ASSERT_NE(mine, nullptr);
    EXPECT_EQ(Slot<void* (*)(void*, std::int32_t)>(31)(Object(), 1), nullptr);
    FakeDecode(mine, "{\"hmd\":2}", 9);
    Update();
    Frame();
    bool member = false;
    for (const Sent& s : g_sent)
        if (s.symbol == sym::kDataUpdate && s.bytes.size() >= 0x28 && Read64(s.bytes.data() + 0x20) == kScopeMember)
            member = true;
    EXPECT_TRUE(member);
}

namespace {
std::vector<std::uint8_t> DataMsg(std::uint64_t member, std::uint32_t seq, const std::string& json) {
    std::vector<std::uint8_t> m = Two(kParty, member);
    const std::uint32_t n = static_cast<std::uint32_t>(json.size());
    m.resize(24);
    std::memcpy(m.data() + 16, &seq, 4);
    std::memcpy(m.data() + 20, &n, 4);
    m.insert(m.end(), json.begin(), json.end());
    return m;
}
std::string LastShared(std::uint64_t scope) {
    std::string out;
    for (const Sent& s : g_sent)
        if (s.symbol == sym::kDataUpdate && s.bytes.size() >= 0x30 && Read64(s.bytes.data() + 0x20) == scope)
            out.assign(s.bytes.begin() + 0x30, s.bytes.end());
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}
}  // namespace

TEST(PartyObject, MembersAreFoundByTheirGameAccount) {
    Fresh();
    std::uint8_t login[32] = {};
    const std::uint64_t number = 4242424242424242ULL, alice = 801234567890123457ULL, aliceAccount = 3999888777666555ULL;
    std::memcpy(login + 24, &number, 8);
    Dispatch(g_broadcaster, kLoginSuccess, kPeer, login, sizeof login);
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    Frame();
    EXPECT_EQ(FromParty(LastShared(kScopeMember)).account, number);  // ours goes out with our member data
    EXPECT_EQ(MemberByAccount(aliceAccount), -1);

    const auto data = DataMsg(alice, 1, ForSending("{\"headsettype\":3}", aliceAccount));
    Dispatch(g_broadcaster, sym::kDataNotify, kPeer, data.data(), data.size());
    Update();
    EXPECT_EQ(MemberByAccount(aliceAccount), 1);
    EXPECT_EQ(MemberByAccount(alice), -1);
    EXPECT_EQ(MemberByAccount(0), -1);

    const auto older = DataMsg(alice, 2, "{\"headsettype\":3}");  // a runtime that does not say
    Dispatch(g_broadcaster, sym::kDataNotify, kPeer, older.data(), older.size());
    Update();
    EXPECT_EQ(MemberByAccount(aliceAccount), -1);
}

// What the tablet's stats page, "is in another lobby", "needs Combat" and the place line start from.
TEST(PartyObject, AMemberIsTheirGameAccountToTheGame) {
    Fresh();
    std::uint8_t login[32] = {};
    const std::uint64_t number = 4242424242424242ULL, platform = 4, alice = 801234567890123457ULL, aliceAccount = 3999888777666555ULL;
    std::memcpy(login + 16, &platform, 8);
    std::memcpy(login + 24, &number, 8);
    Dispatch(g_broadcaster, kLoginSuccess, kPeer, login, sizeof login);
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    g_gameState = PopupPlace::kInGame;
    g_matchType = evr::Symbol64("social_2.0");
    Update();
    Frame();
    EXPECT_EQ(FromParty(LastShared(kScopeMember)).platform, 4u);
    EXPECT_EQ(FromParty(LastShared(kScopeMember)).place, g_matchType);
    EXPECT_STREQ(MemberPlace(0), "Social Lobby");
    EXPECT_EQ(Slot<std::uint64_t (*)(void*)>(24)(Object()), number);  // Host is us: the same id as MemberId(0)

    const auto id = Slot<std::uint64_t (*)(void*, std::uint32_t)>(28);
    const auto joined = [] {
        int n = 0;
        for (const auto& c : g_calls) n += c.first == 109 ? 1 : 0;
        return n;
    };
    Dispatch(g_broadcaster, sym::kJoinNotify, kPeer, Two(kParty, alice).data(), 16);
    Update();
    EXPECT_EQ(id(Object(), 1), alice);  // nothing said yet
    EXPECT_EQ(MemberPlace(1), nullptr);
    EXPECT_EQ(joined(), 0);             // the game reads name and account once: it is told when they are here
    g_netGame = false;
    const auto data = DataMsg(alice, 1, ForSending("{\"status\":\"Echo VR\"}", aliceAccount, -1, 7, evr::Symbol64("echo_combat")));
    Dispatch(g_broadcaster, sym::kDataNotify, kPeer, data.data(), data.size());
    MarkAsked({alice});
    Update();
    EXPECT_EQ(joined(), 1);
    EXPECT_EQ(id(Object(), 1), aliceAccount);
    EXPECT_EQ(MemberPlatform(1), 7u);
    EXPECT_EQ(MemberPlatform(0), 0u);
    EXPECT_STREQ(MemberPlace(1), "Public Combat Match");
    EXPECT_TRUE(g_profileAsks.empty());
    g_netGame = true;
    Update();
    Update();
    ASSERT_EQ(g_profileAsks.size(), 1u);  // once, when the game can take it
    EXPECT_EQ(g_profileAsks[0].platform, 7u);
    EXPECT_EQ(g_profileAsks[0].number, aliceAccount);
}

TEST(PartyObject, FriendSlotsReadTheRoster) {
    Fresh();
    EXPECT_EQ(Slot<std::uint32_t (*)(void*)>(47)(Object()), 1u);                       // FriendCount
    EXPECT_EQ(Slot<std::uint64_t (*)(void*, std::uint32_t)>(50)(Object(), 0), kAliceKey);  // FriendId in x0
    EXPECT_STREQ(Slot<const char* (*)(void*, std::uint32_t)>(51)(Object(), 0), "Test Alpha");
    EXPECT_EQ(Slot<std::uint32_t (*)(void*, std::uint32_t)>(52)(Object(), 0), 2u);     // online
    const auto status = Slot<const char* (*)(void*, std::uint32_t)>(53);               // the line under the name
    EXPECT_STREQ(status(Object(), 0), "Online");
    evr_social::g_roster.friends_[0].account = 223456789012345678ULL;
    EXPECT_EQ(Slot<std::uint64_t (*)(void*, std::uint32_t)>(50)(Object(), 0), 223456789012345678ULL) << "the number Atlas knows";
    evr_social::g_roster.friends_[0].account = 0;
    evr_social::g_roster.friends_[0].online = false;
    EXPECT_STREQ(status(Object(), 0), "Offline");
    evr_social::g_roster.friends_[0].online = true;
    EXPECT_STREQ(status(Object(), 1), "");  // past the end
    Slot<void (*)(void*)>(46)(Object());
    EXPECT_GE(evr_social::g_refreshes, 1);
}

TEST(PartyObject, FriendsPanelInviteMakesOneParty) {
    Fresh();
    Login();
    const PartyMaker* maker = g_partyMaker.load();
    ASSERT_NE(maker, nullptr);
    EXPECT_FALSE(maker->inParty());
    EXPECT_TRUE(maker->create());
    EXPECT_TRUE(maker->create());  // a second friend invited at once: still one party
    EXPECT_EQ(QueuedCount(), 1u);
    Fresh();
    g_self = 0;
    EXPECT_FALSE(maker->create());  // no account id: nothing can be asked for
    EXPECT_EQ(QueuedCount(), 0u);
}

TEST(PartyObject, NamesFromTheServiceReplaceThePlaceholder) {
    Fresh();
    Login();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    EXPECT_STREQ(Slot<const char* (*)(void*, std::uint32_t)>(29)(Object(), 0), "PLAYER");
    ApplyNames("{\"names\":{\"123456789012345678\":\"Test Me\"}}");
    EXPECT_STREQ(Slot<const char* (*)(void*, std::uint32_t)>(29)(Object(), 0), "Test Me");
}

// ---- friend requests: the tablet's button, and the popup they borrow from party invites ----

TEST(PartyObject, AddFriendAsksAtlasOnceForAPlayer) {
    Fresh();
    Login();
    Slot<void (*)(void*, std::uint32_t, std::uint64_t)>(38)(Object(), 0, 0x5555);
    Slot<void (*)(void*, std::uint32_t, std::uint64_t)>(38)(Object(), 0, 0x5555);  // pressed twice
    Slot<void (*)(void*, std::uint32_t, std::uint64_t)>(38)(Object(), 0, 0);
    Frame();
    ASSERT_EQ(g_sent.size(), 1u);
    EXPECT_EQ(g_sent[0].symbol, sym::kFriendInvite);
    ASSERT_EQ(g_sent[0].bytes.size(), 0x28u);
    EXPECT_EQ(Read64(g_sent[0].bytes.data() + 0x20), 0x5555u);
}

TEST(PartyObject, AFriendRequestTakesTheInvitePopup) {
    for (const std::size_t slot : {std::size_t{74}, std::size_t{75}}) {
        Fresh();
        Login();
        const auto count = [] { return Slot<std::uint32_t (*)(void*)>(71)(Object()); };
        const auto popups = [] {
            int n = 0;
            for (const auto& c : g_calls) n += c.first == 114 ? 1 : 0;
            return n;
        };
        EXPECT_FALSE(Dispatch(g_broadcaster, sym::kFriendInviteNotify, kPeer, Two(0, 9).data(), 16));  // the game's too
        EXPECT_TRUE(WaitForWork(0).fetchFriends);
        FriendsFetched({{"bob-user", "Test Bravo", Ask::kFriend, ""}}, Ask::kFriend);
        Update();
        EXPECT_EQ(count(), 0u);
        EXPECT_EQ(FriendTextWanted(), Ask::kNone);
        for (int i = 0; i < 400 && popups() == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            Update();
            if (count() == 0 && FriendTextWanted() != Ask::kNone) EXPECT_EQ(popups(), 0);  // the text is ready first
        }
        ASSERT_EQ(popups(), 1);
        EXPECT_EQ(FriendTextWanted(), Ask::kFriend);
        ASSERT_EQ(count(), 1u);
        EXPECT_STREQ(Slot<const char* (*)(void*, std::int32_t)>(72)(Object(), 0), "Test Bravo");
        Slot<void (*)(void*, std::int32_t)>(slot)(Object(), 0);
        EXPECT_EQ(count(), 0u);
        const Work w = WaitForWork(0);
        ASSERT_EQ(w.friendAnswers.size(), 1u);
        EXPECT_EQ(w.friendAnswers[0].userId, "bob-user");
        EXPECT_EQ(w.friendAnswers[0].accept, slot == 74);
        Frame();
        EXPECT_TRUE(g_sent.empty());  // no party answer went out
    }
}

TEST(PartyObject, WeSayHowFarOurDownloadIs) {
    Fresh();
    Login();
    g_download = 40;
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    Frame();
    EXPECT_EQ(FromParty(LastShared(kScopeMember)).download, 40);
    g_download = -1;
    Update();
    Frame();
    EXPECT_EQ(FromParty(LastShared(kScopeMember)).download, -1);
}

TEST(PartyObject, TheLeaderWaitsForAMembersDownload) {
    Fresh();
    Login();
    constexpr std::uint64_t alice = 0xA11CE;
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Dispatch(g_broadcaster, sym::kJoinNotify, kPeer, Two(0, alice).data(), 16);
    Update();
    EXPECT_EQ(evr_cdn::g_partyWait.load(), -1);
    const auto busy = DataMsg(alice, 1, ForSending("{}", 7, 30));
    Dispatch(g_broadcaster, sym::kDataNotify, kPeer, busy.data(), busy.size());
    Update();
    EXPECT_EQ(evr_cdn::g_partyWait.load(), 30);
    const auto count = [] { return Slot<std::uint32_t (*)(void*)>(71)(Object()); };
    for (int i = 0; i < 400; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        Update();
        ASSERT_EQ(count(), 0u);  // the terminals say it; the invite popup stays shut
    }
    const auto done = DataMsg(alice, 2, ForSending("{}", 7));
    Dispatch(g_broadcaster, sym::kDataNotify, kPeer, done.data(), done.size());
    Update();
    EXPECT_EQ(evr_cdn::g_partyWait.load(), -1);
}

// The game reads "matchtype" of every member (echovr.exe 0xd9dd00): one match and the leader cannot search.
TEST(PartyObject, FourComeBackFromArenaAndTheLeaderChanges) {
    Fresh();
    Login();
    const std::uint64_t lobby = evr::Symbol64("social_2.0"), arena = evr::Symbol64("echo_arena");
    const std::uint64_t others[3] = {0xA11CE, 0xB0B, 0xCA7};
    constexpr std::size_t kPartyJson = 0x1F0, kMemberJsonPtr = 0x248;  // the game's fields (party_object.cpp)
    std::uint8_t* const obj = static_cast<std::uint8_t*>(Object());
    const auto partyJson = [obj] { std::string* s = Text(obj + kPartyJson); return s == nullptr ? std::string() : *s; };
    const auto type = [obj](std::size_t i) {
        std::uint8_t* members;
        std::memcpy(&members, obj + kMemberJsonPtr, 8);
        return static_cast<std::uint64_t>(nlohmann::json::parse(*Text(members + 16 * i))["matchtype"].get<std::int64_t>());
    };
    std::uint32_t seq = 0;
    const auto say = [&](std::uint64_t who, std::uint64_t server, std::uint64_t own) {
        nlohmann::json j = nlohmann::json::parse(ForSending("{}", who, -1, 4, own));
        j["matchtype"] = static_cast<std::int64_t>(server);
        const auto m = DataMsg(who, ++seq, j.dump());
        Dispatch(g_broadcaster, sym::kDataNotify, kPeer, m.data(), m.size());
        Update();
    };
    const auto party = [&](const char* json) {
        const auto m = DataMsg(0, ++seq, json);
        Dispatch(g_broadcaster, sym::kDataNotify, kPeer, m.data(), m.size());
        Update();
    };
    Slot<void (*)(void*, std::uint64_t)>(8)(obj, kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    for (const std::uint64_t who : others) {
        Dispatch(g_broadcaster, sym::kJoinNotify, kPeer, Two(kParty, who).data(), 16);
        say(who, arena, arena);
    }
    for (int i = 0; i < 3; ++i) {  // back in the lobby one after the other; the server is behind with the last
        evr_cdn::g_partySmaller = false;
        say(others[i], i == 2 ? arena : lobby, lobby);
        EXPECT_TRUE(evr_cdn::g_partySmaller.load()) << i;  // the terminals look again
        EXPECT_EQ(type(static_cast<std::size_t>(i) + 1), lobby) << i;
    }

    if (std::string* own = Text(obj + kPartyJson)) *own = R"({"lobby|locked":true})";
    evr_cdn::g_partySmaller = false;
    Dispatch(g_broadcaster, sym::kPassNotify, kPeer, Two(kParty, others[0]).data(), 16);
    Update();
    EXPECT_EQ(partyJson(), "");  // nothing of ours holds us back
    EXPECT_TRUE(evr_cdn::g_partySmaller.load());
    party(R"({"lobbyid":"ARENA-1","mm|status":5})");
    EXPECT_NE(partyJson().find("ARENA-1"), std::string::npos);

    g_sent.clear();
    Dispatch(g_broadcaster, sym::kPassNotify, kPeer, Two(kParty, kMe).data(), 16);
    Update();
    Frame();
    const std::string shared = LastShared(kScopeParty);  // at once, with no change by the game
    ASSERT_FALSE(shared.empty());
    EXPECT_EQ(nlohmann::json::parse(shared)["mm|status"], 11);
    g_sent.clear();
    Update();
    Frame();
    EXPECT_TRUE(LastShared(kScopeParty).empty());  // once

    Dispatch(g_broadcaster, sym::kPassNotify, kPeer, Two(kParty, others[1]).data(), 16);
    Update();
    EXPECT_EQ(partyJson(), "");  // not ARENA-1 again: the game would go there
}

// As CR15NetGame::EndMultiplayer and FollowParty: Leave (18), the lobby is gone, then IsHost (25) decides about following.
TEST(PartyObject, AMemberWhoLeavesHasNobodyToFollow) {
    Fresh();
    Login();
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Dispatch(g_broadcaster, sym::kJoinNotify, kPeer, Two(kParty, 0xA11CE).data(), 16);
    Dispatch(g_broadcaster, sym::kPassNotify, kPeer, Two(kParty, 0xA11CE).data(), 16);
    Update();
    const auto host = Slot<std::uint32_t (*)(void*)>(25);
    EXPECT_EQ(host(Object()), 0u);
    Slot<void (*)(void*)>(18)(Object());
    EXPECT_EQ(host(Object()), 1u);
}

TEST(PartyObject, TheTerminalsHearThatSomeoneLeft) {
    Fresh();
    Login();
    constexpr std::uint64_t alice = 0xA11CE;
    Slot<void (*)(void*, std::uint64_t)>(8)(Object(), kAliceKey);
    Frame();
    Dispatch(g_broadcaster, sym::kCreateSuccess, kPeer, Two(kParty, kMe).data(), 16);
    Dispatch(g_broadcaster, sym::kJoinNotify, kPeer, Two(kParty, alice).data(), 16);
    evr_cdn::g_partySmaller = false;
    Update();
    EXPECT_FALSE(evr_cdn::g_partySmaller.load());  // someone came
    Dispatch(g_broadcaster, sym::kKickNotify, kPeer, Two(kParty, alice).data(), 16);
    Update();
    EXPECT_TRUE(evr_cdn::g_partySmaller.load());
}

TEST(PartyObject, ARequestDuringLoadingWaitsForTheLobby) {
    Fresh();
    Login();
    const auto popups = [] {
        int n = 0;
        for (const auto& c : g_calls) n += c.first == 114 ? 1 : 0;
        return n;
    };
    const auto run = [&popups](int ms, int until) {
        for (int i = 0; i < ms / 10 && popups() < until; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            Update();
        }
    };
    g_gameState = 7;  // loading a level
    Update();
    FriendsFetched({{"bob-user", "Test Bravo", Ask::kParty, "1"}}, Ask::kParty);
    run(4500, 1);
    EXPECT_EQ(popups(), 0);
    g_gameState = evr_party::PopupPlace::kInGame;
    run(9000, 1);
    EXPECT_EQ(popups(), 1);
    g_gameState = 7;  // the next level, without an answer
    run(200, 2);
    EXPECT_EQ(popups(), 1);
    g_gameState = evr_party::PopupPlace::kInGame;
    run(9000, 2);
    EXPECT_EQ(popups(), 2);
}
