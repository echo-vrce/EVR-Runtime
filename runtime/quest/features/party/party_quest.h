// PARTIES on the Quest (lane Y1): entry point and the three calls the integrator adds to game/game.cpp's detours.
// PC: runtime/src/party/party_pc.cpp (built with EVR_PARTY). The object itself: party_object.h.
//
// Stage A (by default): observers only, through the detours game.cpp already owns (it hooks CNSProvider::Social and
// STcpBroadcasterData::Raise; a second hook on those entries is not taken). Logged: whether the game's own Social
// accessor returns an object (the PC's returns none), the login connection's LoginSuccess and every SNS party
// message's symbol and size. Nothing of the game changes; nothing is sent.
// Stage B (only with `evr-on-party` in the EVR folder AND an account id from the social folder): our Social object is
// handed to the game when the stock accessor returns none, SNS party replies are taken from the dispatcher, and the
// game's party actions are SENT as SNS party messages on the game's own login connection (SClientData::Send).
// Names and invites to friends additionally need the friends/social address and token (evr_social::CallRpc).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::party {

struct InstallResult {
    bool pins = false;      // the 4 pins resolved and their first words matched
    bool stageB = false;    // evr-on-party present
    bool account = false;   // social::AccountId() != 0
    bool active = false;    // stage B in effect (pins + switch + account)
};

/// After game.cpp identified libr15 and social::Install ran. `root` the EVR folder, `libr15Bias` the load bias,
/// `libr15Text`/`libr15TextEnd` libr15's executable range (callbacks are only called into it).
InstallResult Install(const std::string& root, std::uint64_t libr15Bias, std::uint64_t libr15Text,
                      std::uint64_t libr15TextEnd);

/// game.cpp DSocial, after the original: `r.x0 = evr::quest::party::OnSocialAccessor(r.x0);`
std::uint64_t OnSocialAccessor(std::uint64_t stock);

/// game.cpp DTcpRaise, BEFORE the original: `if (evr::quest::party::OnTcpRaise(a0, a1, a2, a3, a4)) return Ret{0, 0};`
/// True = a party reply taken by stage B (the game has no listener for it).
bool OnTcpRaise(std::uint64_t self, std::uint64_t symbol, std::uint64_t peer, std::uint64_t data, std::uint64_t size);

/// Game-loop thread, once per frame (the frame detour's x1 == 0 pass).
void OnFrame();

}  // namespace evr::quest::party
