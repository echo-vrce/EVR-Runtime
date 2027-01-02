// The libr15 functions and layouts the PARTY feature needs on the Quest, in the Pin format of runtime/quest/game/pins.h.
//
// All MEASURED by lane Y1 from libr15.so (md5 2b58d424...): names, vaddrs and sizes from .dynsym (`nm -D -S`, syms.sh);
// first words and argument use from `/usr/bin/objdump -d` of each entry (dis1.sh, dis2.sh, dis4.sh); vtables from
// .rela.dyn with lane F1's lib.py `vt` (dis1.sh, dis3.sh). The Social accessor (CNSProvider::Social) and the
// TcpBroadcaster dispatcher (STcpBroadcasterData::Raise) are HOOKED BY game/game.cpp already (pins kSocial, kTcpRaise):
// this feature takes callbacks from those detours and never hooks them again (README, integrator lines).
#pragma once

#include <cstddef>
#include <cstdint>

#include "game/pins.h"

namespace evr::quest::party::pins {

using evr::quest::game::Pin;

enum PartyPinId : int {
    // PC CJson load (json, text, length) -> 0 ok (party_pc.cpp:74-77). Quest: x0 this, x1 text, x2 length; trims
    // trailing NUL/space, json_loadb, Reset+store on success, returns w0 = 0 ok / error id (dis4.sh). name + signature.
    kJsonDecode,
    // PC CJson clear (json) (party_pc.cpp:78). Quest CJson::Reset(): ResetCache then Clear("",1) (dis1.sh). name +
    // signature (one argument, like the PC's).
    kJsonReset,
    // PC serialise (json, block, 0, "") into a CString block (party_pc.cpp:80). Quest: we use the caller-buffer form
    // EncodeToCompact(char*, u64& size, u32, const char*) const = EncodeTo(buf, &size, flags, 0 (compact), path): it
    // json_dumps, compares length <= *size, CSysString::Copy(buf, text, *size), stores *size = length, returns w0 = 0
    // ok, else an error id (dis1.sh, dis4.sh). name + signature. No CString layout needed.
    kJsonEncodeCompact,
    // PC SendToPeer, broadcaster vtable +0xA8: (this, peer, symbol, item, itemSize, buffer, bufferSize)
    // (party_pc.cpp:64-72). Quest SClientData::Send(STcpPeer, CSymbol64, const void*, u64, const void*, u64): x0..x6,
    // the same seven arguments (dis1.sh: x4..x6 saved first). Vtable slot 22 = +0xB0 from the address point (Itanium
    // has two destructor slots where MSVC has one: every PC slot >= 11 is one higher). name + signature.
    kClientSend,
    kPartyPinCount
};

constexpr Pin kPins[kPartyPinCount] = {
    {"JsonDecode", "_ZN10NRadEngine5CJson10DecodeFromEPKcy", 0x00fa7e8c, 356, 0xd10543ff},
    {"JsonReset", "_ZN10NRadEngine5CJson5ResetEv", 0x00fa227c, 36, 0xa9bf7bf3},
    {"JsonEncodeCompact", "_ZNK10NRadEngine5CJson15EncodeToCompactEPcRyjPKc", 0x00fa7e64, 12, 0xaa0403e5},
    {"ClientSend", "_ZN10NRadEngine11SClientData4SendENS_8STcpPeerENS_9CSymbol64EPKvyS4_y", 0x024ff920, 784, 0xd10243ff},
};

// Which member an account in the lobby is: SNSUserID {platform, number} -> bool / index or -1. The staging area shows
// only party members through the first (UpdatePersonalSpace -> IsPartyMember(u16) -> this, through the PLT). Hooked;
// without them parties work and members stay hidden there. PC: one function, 0x14016BDB0.
constexpr Pin kIsPartyMember = {"IsPartyMember", "_ZNK10NRadEngine8NRadGame11CR15NetGame13IsPartyMemberERKNS_9SNSUserIDE",
                                0x01251778, 0x278, 0xd101c3ff};
constexpr Pin kPartyMemberIndex = {"PartyMemberIndex", "_ZNK10NRadEngine8NRadGame11CR15NetGame16PartyMemberIndexERKNS_9SNSUserIDE",
                                   0x0126de70, 0x268, 0xd101c3ff};

// CR15NetGame::OpenFriendRequestUI(SNSUserID): x1 platform, x2 account number.
// PartyMemberId(index) -> SNSUserID in x0 (platform), x1: always OUR platform beside MemberId's number. The tablet's stats
// page, "is in another lobby" and "needs Combat" all start from it.
constexpr Pin kPartyMemberId = {"PartyMemberId", "_ZNK10NRadEngine8NRadGame11CR15NetGame13PartyMemberIdEj", 0x01241fe4, 0x2b8,
                                0xa9be53f5};
// PartyMemberStatus(index) -> the member data's "status", which SyncRichPresence fills with the product name.
constexpr Pin kPartyMemberStatus = {"PartyMemberStatus", "_ZNK10NRadEngine8NRadGame11CR15NetGame17PartyMemberStatusEj",
                                    0x0129b0f4, 0x74, 0xf81e0ff4};
// Called: RequestProfile(SNSUserID in x1, x2); does nothing without the users object.
constexpr Pin kRequestProfile = {"RequestProfile", "_ZN10NRadEngine8NRadGame11CR15NetGame14RequestProfileENS_9SNSUserIDE",
                                 0x01257fa4, 0x2e8, 0xf81c0ffc};
// CR15NetClientLobby::GameType() (0x0124786c): +0x458, or +0x6a0 while that is -1. The lobby is net game +0x40.
constexpr std::uint64_t kLobbyInNetGame = 0x40, kGameTypeInLobby = 0x458, kGameTypeInLobby2 = 0x6a0;
// CR15NetClientLobby::Join(game type, lobby ID, team), and that lobby's state (party/full_lobby.h).
constexpr Pin kJoinLobby = {"JoinLobby", "_ZN10NRadEngine8NRadGame18CR15NetClientLobby4JoinENS_9CSymbol64ERKNS_5SUuidEt", 0x012462a8,
                            0x308, 0xd102c3ff};
constexpr std::uint64_t kStateInLobby = 0x448;

// CNSProvider::LoginConnected asks the broadcaster it keeps whether the login connection, under the name it keeps, is alive;
// CTcpBroadcaster::ConnectionPeer gives its number. Both only read, under the game's own lock.
constexpr Pin kLoginConnected = {"LoginConnected", "_ZN10NRadEngine11CNSProvider14LoginConnectedEv", 0x0192f6f8, 0x2c, 0xf81f0ffe};
constexpr Pin kConnectionPeer = {"ConnectionPeer", "_ZNK10NRadEngine15CTcpBroadcaster14ConnectionPeerENS_9CSymbol64E", 0x025072b0, 0x134,
                                 0xd100c3ff};
// CR15NetGame::ServiceConnectionLostCB compares the message with these two names (login/held_loss.h).
constexpr Pin kServiceLost = {"ServiceConnectionLostCB",
                              "_ZN10NRadEngine8NRadGame11CR15NetGame23ServiceConnectionLostCBERKNS_7STcpMsgINS_23STcpConnectionLostEventEEE",
                              0x0125ef64, 0x10c, 0xa9bf7bf3};
constexpr std::uint64_t kLoginServiceVaddr = 0x0376d208, kMatchServiceVaddr = 0x0376d210;
constexpr std::uint64_t kLoginBroadcasterVaddr = 0x0379d3e8, kLoginNameVaddr = 0x0379d3c0;

constexpr Pin kOpenFriend = {"OpenFriendRequestUI", "_ZN10NRadEngine8NRadGame11CR15NetGame19OpenFriendRequestUIENS_9SNSUserIDE",
                             0x0129bd50, 388, 0xa9be53f5};
// CR15ArmComputerOpenDialogNode::Enter(data): the title at +0x28, the question at +0x68, 64 bytes each.
constexpr Pin kOpenDialog = {"ArmDialog", "_ZN10NRadEngine8NRadGame29CR15ArmComputerOpenDialogNode5EnterERKNS0_33SR15ArmComputerOpenDialogNodeDataE",
                             0x01fa0a38, 984, 0xf81b0ffc};
constexpr std::size_t kDialogQuestion = 0x68;
constexpr std::size_t kDialogText = 64;

// SClientData's vtable symbol and the address point (+0x10). The broadcaster handed to Raise must carry this vptr and
// vptr[kSendSlot] must be ClientSend, else nothing is sent (the PC's party_pc.cpp:870-876 check).
constexpr const char* kClientDataVtable = "_ZTVN10NRadEngine11SClientDataE";
constexpr std::uint64_t kClientDataVtableVaddr = 0x036a3118;
constexpr std::size_t kSendSlot = 22;

// CNSISocial (the game's Social interface), vtable 0x0365e638 (0x270 bytes = 2 header words + 76 slots). The base
// class's own methods show the same object layout as the PC object (party_pc.cpp:99-116): Initialize memcpy's 0x1e0 =
// 15 x 0x20 callbacks to +0x8; Reset writes +0x1f0 (CJson), +0x200/+0x204 counts, +0x248 member CJson array (16 B
// each), +0x260 lobby uuid, +0x270 match type, +0x278 team, +0x27a lobby type, +0x27c flags (dis2.sh). FriendId
// returns its UserAccountID in x0 (`mov x0, xzr`), so on the Quest every id getter returns in x0, not through an out
// pointer as on PC.
constexpr std::uint64_t kSocialVtableVaddr = 0x0365e638;
constexpr std::size_t kQuestSlotCount = 76;

// ---- libpnsovr.so (Meta's Oculus Platform provider module the game loads with CNSProvider::Create) ----
// File read: md5 575ff7949e92900f8f5324436a5c33f9 (lane Y2's party-quest-design.md + pins-y2.tsv; lane B10 checked
// that the libpnsovr.so INSIDE the installed app has this md5 before using the pin). Module-relative: add the base the
// loader's own list reports (module::Find = dl_iterate_phdr). Nothing is loaded for it.
constexpr const char* kPnsovrModule = "libpnsovr.so";
constexpr const char* kPnsovrMd5 = "575ff7949e92900f8f5324436a5c33f9";
// `_ZTVN10NRadEngine12CNSOVRSocialE` at 0x006a1468 (624 B = 2 header words + 76 slots); an object's vptr is the
// address point +0x10. MEASURED by Y2 (`s4.py`).
constexpr std::uint64_t kOvrSocialVtableVaddr = 0x006a1468;
constexpr std::uint64_t kOvrSocialVptrOffset = kOvrSocialVtableVaddr + 0x10;
// The stock object's size and the offsets the stage-A observers read, each confirmed in the file (lane B10,
// objdump of libpnsovr 575ff794): InitGlobals allocates 0xbb0 bytes (`mov w1, #0xbb0` at 0x2074fc) and runs the
// CNSOVRSocial ctor on them (0x207514); the ctor writes +0x200 (8 B), +0x288, +0x2b0 (8 B). Getters: Id (slot 26,
// 0x205258) `ldr x0, [x0, #0x2a8]`; Host (slot 24, 0x2051fc) reads index u32 +0x2b0 against count u32 +0x204.
// Callbacks: 15 x 0x20 at +0x8 (CNSISocial::Initialize's memcpy of 0x1e0, Y1 dis2.sh), proxy at +0x18 of each.
constexpr std::uint64_t kOvrSocialSize = 0xbb0;
constexpr std::uint64_t kOffCallbacks = 0x8;
constexpr std::uint64_t kCallbackStride = 0x20;
constexpr std::uint64_t kCallbackProxy = 0x18;
constexpr int kCallbackCount = 15;
constexpr std::uint64_t kOffMemberCount = 0x204;  // u32
constexpr std::uint64_t kOffRoomId = 0x2a8;       // u64: logged as nonzero yes|no only
constexpr std::uint64_t kOffHostIndex = 0x2b0;    // u32
// libovrplatformloader.so (Meta) exports `ovr_IsPlatformInitialized` (Y2, dynsym). Called only when the symbol
// resolves in the already loaded library (dlopen RTLD_NOLOAD); nothing else in that library is called.
constexpr const char* kOvrPlatformModule = "libovrplatformloader.so";
constexpr const char* kOvrIsPlatformInitialized = "ovr_IsPlatformInitialized";

}  // namespace evr::quest::party::pins
