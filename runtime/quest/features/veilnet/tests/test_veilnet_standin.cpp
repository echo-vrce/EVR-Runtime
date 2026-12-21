// VeilNet stage A end to end on stand-ins: the real hook engine on two functions that begin with the game's own first
// 16 bytes (standin_bcast.S), four gate stand-ins in C++, and a fake CR15Game -> CR15NetGame -> CBroadcaster -> imp
// layout at the game's offsets (veilnet_pins.h). Tests run in order and share the installed hooks.
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "crash/guard.h"
#include "features/veilnet/veilnet_core.h"
#include "features/veilnet/veilnet_pins.h"
#include "features/veilnet/veilnet_quest.h"
#include "hook/hook.h"

namespace vn = evr::quest::veilnet;
namespace P = evr::quest::veilnet::pins;

extern "C" void vs_standin_deliver();
extern "C" void vs_standin_send();

namespace {
// What the stand-in bodies received, and what they return (the "result" the pass-through must keep).
struct DeliverArgs {
    uint64_t imp, type, user, sender, data, size;
};
struct SendArgs {
    uint64_t h, type;
    int mode;
    uint64_t data, size, extra, extraLen, dest, channel, key;
    float weight;
};
DeliverArgs g_d{};
SendArgs g_s{};
int g_dBody = 0, g_sBody = 0;
constexpr uint64_t kDeliverResult = 0x0de11e7e5ULL, kSendResult = 0x5e4d5e4dULL;

std::vector<std::string> g_lines;
void Capture(const char* l) { g_lines.push_back(l); }
int Count(const std::string& part) {
    int n = 0;
    for (const auto& l : g_lines) n += l.find(part) != std::string::npos;
    return n;
}
std::string All() {
    std::string s;
    for (const auto& l : g_lines) s += l + "\n";
    return s;
}

// The fake game objects at the game's offsets.
std::vector<uint8_t> g_game(0x8600, 0), g_ng(0x2e00, 0);
uint64_t g_bcast[4] = {0};         // CBroadcaster: its first qword = the imp
uint64_t g_impObj[8] = {0};        // SBroadcasterData (only its address matters)
uint32_t g_lockWord = 0;           // the spin word (never touched by the feature)
uint64_t g_flagsWord = 0;          // [[ng+0x2da0]]
uint64_t g_level = 0xdf5ca7b7dfa383d4ULL;  // mpl_combat_fission
uint64_t g_type = 0x33bbf6842df97a3fULL;   // echo_combat_private
uint64_t g_server = 7;
uint64_t g_typeId = 0;  // SR15NetBotRPC::TypeId()::id at "bias + 0x0376dc90"
struct Lobby {
    void** vt;
};
uint64_t LobbyType(Lobby*) { return g_type; }
uint64_t LobbyLevel(Lobby*) { return g_level; }
void* g_vt[16] = {};
Lobby g_lobby{g_vt};
void Put(std::vector<uint8_t>& b, size_t at, uint64_t v) { std::memcpy(&b[at], &v, 8); }
uint64_t U(const void* p) { return reinterpret_cast<uint64_t>(p); }
uint64_t Bias() { return U(&g_typeId) - P::kBotRpcTypeIdVaddr; }

using DeliverCall = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, const void*, uint64_t);
using SendCall = uint64_t (*)(uint64_t, uint64_t, int, const void*, uint64_t, const void*, uint64_t, uint64_t, uint64_t,
                              uint64_t, float);
DeliverCall volatile g_deliver = reinterpret_cast<DeliverCall>(&vs_standin_deliver);
SendCall volatile g_send = reinterpret_cast<SendCall>(&vs_standin_send);
}  // namespace

// The stand-in bodies, called by the assembly after the game's prologue.
extern "C" uint64_t vs_deliver_body(uint64_t imp, uint64_t type, uint64_t user, uint64_t sender, uint64_t data,
                                    uint64_t size) {
    ++g_dBody;
    g_d = {imp, type, user, sender, data, size};
    return kDeliverResult;
}
extern "C" uint64_t vs_send_body(uint64_t h, uint64_t type, int mode, uint64_t data, uint64_t size, uint64_t extra,
                                 uint64_t extraLen, uint64_t dest, uint64_t channel, uint64_t key, float weight) {
    ++g_sBody;
    g_s = {h, type, mode, data, size, extra, extraLen, dest, channel, key, weight};
    return kSendResult;
}

// The gates, as VN1 sec. 5 reads them: Server() = a peer; the Match* go through the lobby at ng+0x40.
extern "C" __attribute__((noinline)) uint64_t vs_gate_server(const uint8_t* ng) {
    uint64_t p;
    std::memcpy(&p, ng + P::kFlagsPtrInNetGame, 8);
    return (*reinterpret_cast<uint64_t*>(p) & 2) ? vn::kPeerSelf : g_server;
}
extern "C" __attribute__((noinline)) uint64_t vs_gate_type(const uint8_t* ng) {
    Lobby* l;
    std::memcpy(&l, ng + P::kLobbyInNetGame, 8);
    return l ? reinterpret_cast<uint64_t (*)(Lobby*)>(l->vt[P::kLobbyTypeSlot / 8])(l) : ~0ull;
}
extern "C" __attribute__((noinline)) uint64_t vs_gate_level(const uint8_t* ng) {
    Lobby* l;
    std::memcpy(&l, ng + P::kLobbyInNetGame, 8);
    return l ? reinterpret_cast<uint64_t (*)(Lobby*)>(l->vt[P::kLobbyLevelSlot / 8])(l) : ~0ull;
}
extern "C" __attribute__((noinline)) uint64_t vs_gate_combat(const uint8_t* ng) {
    const uint64_t t = vs_gate_type(ng);
    return t == 0x33bbf6842df97a3fULL || t == 0x3d5c3976578a321aULL;
}

namespace {
vn::Targets StandIns() {
    vn::Targets t;
    t.fn[P::kBcastDeliver] = reinterpret_cast<void*>(&vs_standin_deliver);
    t.fn[P::kBcastSend] = reinterpret_cast<void*>(&vs_standin_send);
    t.fn[P::kNetGameServer] = reinterpret_cast<void*>(&vs_gate_server);
    t.fn[P::kMatchGameType] = reinterpret_cast<void*>(&vs_gate_type);
    t.fn[P::kMatchLevelName] = reinterpret_cast<void*>(&vs_gate_level);
    t.fn[P::kMatchIsCombat] = reinterpret_cast<void*>(&vs_gate_combat);
    return t;
}
// The production words for every pin (VN1's).
void ProductionWords(uint32_t want[6][4]) {
    for (int i = 0; i < 6; ++i) std::memcpy(want[i], P::kPins[i].code, 16);
}
// Production words for the two hooked pins; the gate stand-ins' own first words for the four called ones (C++ bodies
// cannot carry the game's words; the hooked two do, and those are the ones the engine relocates).
void StandInWords(const vn::Targets& t, uint32_t want[6][4]) {
    ProductionWords(want);
    for (int i = P::kNetGameServer; i < 6; ++i) std::memcpy(want[i], t.fn[i], 16);
}
std::string TempDir() {
    char d[] = "/tmp/vnXXXXXX";
    return mkdtemp(d) ? d : "";
}
void Touch(const std::string& p) {
    if (std::FILE* f = std::fopen(p.c_str(), "w")) std::fclose(f);
}
void BuildLayout() {
    g_bcast[0] = U(g_impObj);
    Put(g_game, P::kNetGameInGame, U(g_ng.data()));
    Put(g_ng, P::kHandleInNetGame, U(g_bcast));
    Put(g_ng, P::kLockInNetGame, U(&g_lockWord));
    Put(g_ng, P::kFlagsPtrInNetGame, U(&g_flagsWord));
    g_vt[P::kLobbyTypeSlot / 8] = reinterpret_cast<void*>(&LobbyType);
    g_vt[P::kLobbyLevelSlot / 8] = reinterpret_cast<void*>(&LobbyLevel);
    Put(g_ng, P::kLobbyInNetGame, U(&g_lobby));
}
uint64_t UnmappedPage() {
    // 64 KiB: every offset the feature adds to a netgame pointer (up to +0x2da0) stays inside the hole.
    void* p = mmap(nullptr, 1 << 16, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    munmap(p, 1 << 16);
    return U(p);
}
}  // namespace

TEST(VeilNetStandIn, PositiveControlTheStandInsCarryTheGameWords) {
    EXPECT_EQ(std::memcmp(reinterpret_cast<void*>(&vs_standin_deliver), P::kPins[P::kBcastDeliver].code, 16), 0);
    EXPECT_EQ(std::memcmp(reinterpret_cast<void*>(&vs_standin_send), P::kPins[P::kBcastSend].code, 16), 0);
    EXPECT_EQ(g_deliver(1, 2, 3, 4, nullptr, 6), kDeliverResult);  // unhooked: the body runs, result as written
    EXPECT_EQ(g_s.h, 0u);
}

TEST(VeilNetStandIn, OffWithoutTheSwitchFileOneLineNoPinReadNoHook) {
    vn::SetLineSinkForTest(&Capture);
    evr::quest::guard::SetLogSinkForTest(&Capture);
    g_lines.clear();
    const std::string dir = TempDir();
    // A bogus handle and a bias into nowhere: any dlsym or pin read would show (a fault line, or a crash).
    const vn::InstallResult r = vn::Install(reinterpret_cast<void*>(0x10), 0x10, dir);
    EXPECT_FALSE(r.on);
    EXPECT_EQ(r.hooks, 0);
    ASSERT_EQ(g_lines.size(), 1u) << All();
    EXPECT_EQ(g_lines[0], "veilnet off (no evr-observe-veilnet in the EVR folder): no pin read, no hook");
    evr::quest::hook::Info inf;
    EXPECT_FALSE(evr::quest::hook::GetInfo(reinterpret_cast<void*>(&vs_standin_deliver), &inf));
    EXPECT_FALSE(evr::quest::hook::GetInfo(reinterpret_cast<void*>(&vs_standin_send), &inf));
    vn::OnFrame(g_game.data());  // not installed: nothing at all
    EXPECT_EQ(g_lines.size(), 1u);
}

TEST(VeilNetStandIn, PinMismatchInstallsNothing) {
    g_lines.clear();
    const vn::Targets t = StandIns();
    uint32_t want[6][4];
    ProductionWords(want);  // the gate stand-ins are not the game's code: NetGameServer must mismatch
    vn::InstallResult r = vn::InstallAt(t, want, Bias(), TempDir());
    EXPECT_TRUE(r.on);
    EXPECT_FALSE(r.pinsOk);
    EXPECT_EQ(r.hooks, 0);
    EXPECT_EQ(Count("veilnet pin NetGameServer at libr15+0x"), 1) << All();
    StandInWords(t, want);
    want[P::kBcastDeliver][3] ^= 1;  // one bit of the delivery's fourth word
    r = vn::InstallAt(t, want, Bias(), TempDir());
    EXPECT_FALSE(r.pinsOk);
    EXPECT_EQ(Count("veilnet pin BcastDeliver at libr15+0x"), 1) << All();
    EXPECT_EQ(Count("installing nothing"), 2);
    evr::quest::hook::Info inf;
    EXPECT_FALSE(evr::quest::hook::GetInfo(reinterpret_cast<void*>(&vs_standin_deliver), &inf));
    EXPECT_FALSE(evr::quest::hook::GetInfo(reinterpret_cast<void*>(&vs_standin_send), &inf));
    vn::OnFrame(g_game.data());  // still not installed
    EXPECT_EQ(Count("netgame"), 0);
}

TEST(VeilNetStandIn, NohookFileSkipsThatHookOnly) {
    g_lines.clear();
    const vn::Targets t = StandIns();
    uint32_t want[6][4];
    StandInWords(t, want);
    const std::string dir = TempDir();
    Touch(dir + "/evr-nohook-BcastSend");
    const vn::InstallResult r = vn::InstallAt(t, want, Bias(), dir);
    EXPECT_TRUE(r.pinsOk);
    EXPECT_EQ(r.hooks, 1);
    EXPECT_EQ(Count("veilnet pins 6/6 ok"), 1) << All();
    EXPECT_EQ(Count("veilnet hook BcastDeliver ok at libr15+0x"), 1) << All();
    EXPECT_EQ(Count("veilnet hook BcastSend skipped (evr-nohook-BcastSend present)"), 1) << All();
    EXPECT_EQ(Count("veilnet installed stage=A hooks=1/2"), 1) << All();
    // Any patch already on an entry (ours here; Ducky's or anyone's in the game) changes its first 16 bytes: the pin
    // check then refuses the whole feature instead of hooking on top of it.
    g_lines.clear();
    vn::InstallResult r2 = vn::InstallAt(t, want, Bias(), TempDir());
    EXPECT_FALSE(r2.pinsOk);
    EXPECT_EQ(Count("veilnet pin BcastDeliver at libr15+0x"), 1) << All();
    // Off the entry again, then without the file: both hooks go in.
    ASSERT_TRUE(evr::quest::hook::Remove(reinterpret_cast<void*>(&vs_standin_deliver)).ok);
    g_lines.clear();
    r2 = vn::InstallAt(t, want, Bias(), TempDir());
    EXPECT_EQ(r2.hooks, 2);
    EXPECT_EQ(Count("veilnet hook BcastSend ok at libr15+0x"), 1) << All();
    EXPECT_EQ(Count("veilnet installed stage=A hooks=2/2"), 1) << All();
}

TEST(VeilNetStandIn, NetGameLineOncePerChangeAndTheHashCheck) {
    BuildLayout();
    vn::ResetForTest();
    vn::SetEveryCallForTest(true);
    g_lines.clear();
    vn::OnFrame(g_game.data());
    EXPECT_EQ(Count("veilnet netgame #1 ng=yes handle=yes imp=yes lock=yes server=0x0000000000000007 "
                    "type=0x33bbf6842df97a3f level=0xdf5ca7b7dfa383d4 combat=yes (MatchIsCombat=1 pc_type=yes "
                    "pc_level=yes)"),
              1)
        << All();
    EXPECT_EQ(Count("hashcheck"), 0);  // the game has not set the id yet
    vn::OnFrame(g_game.data());
    EXPECT_EQ(Count("veilnet netgame #"), 1);  // nothing changed: no line
    g_level = 0x576ed3f8428ebc4bULL;           // an arena map
    g_typeId = 0xd29e69cbb5e9f53aULL;
    vn::OnFrame(g_game.data());
    EXPECT_EQ(Count("veilnet netgame #2 "), 1) << All();
    EXPECT_EQ(Count("combat=no (MatchIsCombat=1 pc_type=yes pc_level=no)"), 1) << All();
    EXPECT_EQ(Count("veilnet hashcheck SR15NetBotRPC::TypeId=0xd29e69cbb5e9f53a want 0xd29e69cbb5e9f53a: MATCH"), 1);
    vn::OnFrame(g_game.data());
    EXPECT_EQ(Count("hashcheck"), 1);  // once
    g_level = 0xdf5ca7b7dfa383d4ULL;
    vn::OnFrame(g_game.data());
    EXPECT_EQ(g_lockWord, 0u);  // the lock is read as a pointer only, never taken
}

TEST(VeilNetStandIn, DeliveryFirst24DistinctTypesAndPassThroughIntact) {
    g_lines.clear();
    for (uint64_t k = 0; k < 30; ++k) {
        const uint64_t type = 0x1000 + k, sender = (k == 1) ? vn::kPeerSelf : g_server;
        uint8_t data[8] = {static_cast<uint8_t>(k)};
        for (int rep = 0; rep < 3; ++rep) {
            const uint64_t r = g_deliver(U(g_impObj), type, 0xabc0 + k, sender, data, 8 + k);
            ASSERT_EQ(r, kDeliverResult);  // the result is the original's
            ASSERT_EQ(g_d.imp, U(g_impObj));
            ASSERT_EQ(g_d.type, type);
            ASSERT_EQ(g_d.user, 0xabc0 + k);
            ASSERT_EQ(g_d.sender, sender);
            ASSERT_EQ(g_d.data, U(data));
            ASSERT_EQ(g_d.size, 8 + k);
        }
    }
    EXPECT_EQ(g_dBody, 1 + 90);
    EXPECT_EQ(Count("veilnet deliver type #"), 24) << All();
    EXPECT_EQ(Count("veilnet deliver type #1 type=0x0000000000001000 size=8 from_server=yes from_self=no"), 1);
    EXPECT_EQ(Count("veilnet deliver type #2 type=0x0000000000001001 size=9 from_server=no from_self=yes"), 1);
    g_deliver(U(g_impObj) + 8, 0x7777, 0, g_server, nullptr, 0);  // another SBroadcasterData: counted, no line
    EXPECT_EQ(Count("0x0000000000007777"), 0);
}

TEST(VeilNetStandIn, SendFirst24CallsFieldsAndPassThroughIntact) {
    g_lines.clear();
    uint8_t msg[24] = {1};
    uint8_t extra[4] = {2};
    for (int i = 0; i < 30; ++i) {
        const uint64_t r = g_send(U(g_bcast), 0xd29e69cbb5e9f53aULL, 0, msg, 24, extra, 4, g_server,
                                  0xffffffffffffffffULL, 0x1122334455667788ULL + i, 1.0f);
        ASSERT_EQ(r, kSendResult);
        ASSERT_EQ(g_s.h, U(g_bcast));
        ASSERT_EQ(g_s.type, 0xd29e69cbb5e9f53aULL);
        ASSERT_EQ(g_s.mode, 0);
        ASSERT_EQ(g_s.data, U(msg));
        ASSERT_EQ(g_s.size, 24u);
        ASSERT_EQ(g_s.extra, U(extra));
        ASSERT_EQ(g_s.extraLen, 4u);
        ASSERT_EQ(g_s.dest, g_server);
        ASSERT_EQ(g_s.channel, 0xffffffffffffffffULL);
        ASSERT_EQ(g_s.key, 0x1122334455667788ULL + i);
        ASSERT_EQ(g_s.weight, 1.0f);
    }
    const uint64_t r = g_send(U(g_bcast), 0x42, 3, msg, 2, nullptr, 0, vn::kPeerAllPeers, 5, 6, 0.25f);
    EXPECT_EQ(r, kSendResult);
    EXPECT_EQ(g_s.weight, 0.25f);
    EXPECT_EQ(g_s.mode, 3);
    EXPECT_EQ(Count("veilnet send #"), 24) << All();
    EXPECT_EQ(Count("veilnet send #1 type=0xd29e69cbb5e9f53a mode=0 size=24 dest=server channel=0xffffffffffffffff "
                    "key=0x1122334455667788 weight=1.000"),
              1)
        << All();
    EXPECT_EQ(Count("veilnet send #24 "), 1);
}

TEST(VeilNetStandIn, OurTypeBothDirectionsFirst16BytesAtMost40Lines) {
    g_lines.clear();
    uint8_t pkt[16];
    for (int i = 0; i < 16; ++i) pkt[i] = static_cast<uint8_t>(0xa0 + i);
    g_deliver(U(g_impObj), vn::kVeilNetType, 0, g_server, pkt, 16);
    g_send(U(g_bcast), vn::kVeilNetType, 0, pkt, 16, nullptr, 0, vn::kPeerAllPeers, ~0ull, ~0ull, 1.0f);
    EXPECT_EQ(Count("veilnet OURS deliver #1 size=16 head=a0a1a2a3a4a5a6a7a8a9aaabacadaeaf"), 1) << All();
    EXPECT_EQ(Count("veilnet OURS send #2 size=16 head=a0a1a2a3a4a5a6a7a8a9aaabacadaeaf"), 1) << All();
    EXPECT_EQ(Count("(VEILNET)"), 0);  // both line budgets are spent (24 types / 24 sends): only the OURS lines
    for (int i = 0; i < 60; ++i) g_deliver(U(g_impObj), vn::kVeilNetType, 0, g_server, pkt, 16);
    EXPECT_EQ(Count("veilnet OURS "), 40);
}

TEST(VeilNetStandIn, SummariesCountCallsTypesAndOurs) {
    g_lines.clear();
    vn::OnFrame(g_game.data());
    EXPECT_EQ(Count("veilnet deliver summary calls=152 distinct=31 ours=61 other_instance=1"), 1) << All();
    EXPECT_EQ(Count("veilnet send summary calls=32 distinct=3 ours=1 other_instance=0"), 1) << All();
}

TEST(VeilNetStandIn, BadPointersInHookBodiesAreSurvivedThroughTheGuard) {
    g_lines.clear();
    const uint64_t bad = UnmappedPage();
    const int before = g_dBody;
    const uint64_t r = g_deliver(U(g_impObj), vn::kVeilNetType, 1, g_server, reinterpret_cast<void*>(bad), 16);
    EXPECT_EQ(r, kDeliverResult);
    EXPECT_EQ(g_dBody, before + 1);
    EXPECT_EQ(g_d.data, bad);  // passed through unchanged
    EXPECT_EQ(Count("guard:"), 0) << All();  // the OURS budget is spent: the body did not even try to read
    // With fresh budgets the body reads the 16 bytes through the guard: a failed read, a line, the call goes on.
    vn::ResetForTest();
    vn::SetEveryCallForTest(true);
    g_lines.clear();
    g_deliver(U(g_impObj), vn::kVeilNetType, 1, g_server, reinterpret_cast<void*>(bad), 16);
    EXPECT_EQ(Count("guard: veilnet.deliver.data bad read at 0x"), 1) << All();
    EXPECT_EQ(Count("veilnet OURS deliver #1 size=16 head=(unread)"), 1) << All();
    // A netgame pointer into nowhere: OnFrame reads nothing more and calls no gate.
    std::vector<uint8_t> game(0x8600, 0);
    Put(game, P::kNetGameInGame, bad);
    vn::OnFrame(game.data());
    EXPECT_EQ(Count("guard: veilnet.netgame bad read at 0x"), 1) << All();  // ng+0x28c8, then the look stops
    EXPECT_EQ(Count("stops reading"), 0) << All();
    EXPECT_EQ(Count("veilnet netgame #1 ng=yes handle=no imp=no lock=no gates=not-called"), 1) << All();
}
