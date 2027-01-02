// The functions the login feature hooks or calls, in the Pin format of game/pins.h. Read from libr15.so (md5 2b58d424...)
// and libpnsovr.so: names, addresses and sizes from .dynsym, first words and layouts by disassembly. The community
// build's libpnsovr (575ff794...) and the store-derived one (884be3e5...) have the same words at these entries.
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::login::pins {

using evr::quest::game::Pin;

enum R15Pin : int { kSendHandshake, kLogInFailed, kSetError, kUpdateParty, kLogIn, kRefreshProfile, kLoginConnected, kR15Count };
constexpr Pin kR15[kR15Count] = {
    // CWebSocketCodec::SendHandshakeRequest(): formats "GET <path> HTTP/1.1\r\nHost: ..." and hands it, as a
    // CArrayView {ptr, length} in x2, to its output delegate: proxy = [this+0x228], called (x0 = [this+0x210],
    // x1 = this+0x218, x2 = &view) (0x2ad8b10..0x2ad8b20).
    {"WsHandshake", "_ZN10NRadEngine15CWebSocketCodec20SendHandshakeRequestEv", 0x02ad8928, 596, 0xf81c0ffc},
    // CR15NetGame::LogInFailedCB(CNSUser&, ENSResponseCode, char const* text, CJson const&): x3 = text; shows it with
    // SetDelimitedErrorMessage and switches to state -0x5e, stored in the first word of the net game.
    {"LogInFailed",
     "_ZN10NRadEngine8NRadGame11CR15NetGame13LogInFailedCBERNS_7CNSUserENS_15ENSResponseCodeEPKcRKNS_5CJsonE", 0x0125f298,
     924, 0xa9ba6ffc},
    // CR15NetGame::SetDelimitedErrorMessage(char const*): up to four lines split on '\n' (called, not hooked).
    {"SetErrorLines", "_ZN10NRadEngine8NRadGame11CR15NetGame24SetDelimitedErrorMessageEPKc", 0x0125f768, 416, 0xd10283ff},
    // CR15NetGame::UpdateParty(): once per frame from UpdateBroadcaster (0x1294324), where the login connection's events
    // are handled too. It does nothing below state 3. Hooked for the login watch.
    {"UpdateParty", "_ZN10NRadEngine8NRadGame11CR15NetGame11UpdatePartyEv", 0x0125975c, 648, 0xd10103ff},
    // CR15NetGame::LogIn(): what ServicePeerConnectCB calls for a new connection from state 3 on (called, not hooked).
    {"LogIn", "_ZN10NRadEngine8NRadGame11CR15NetGame5LogInEv", 0x0125ea7c, 344, 0xd10103ff},
    // CR15NetGame::RefreshProfile(): what LoginSettingsChangedCB calls in state 2 (called, not hooked).
    {"RefreshProfile", "_ZN10NRadEngine8NRadGame11CR15NetGame14RefreshProfileEv", 0x01267728, 904, 0xf81d0ffc},
    // CNSProvider::LoginConnected(): static; whether the login connection is up (called, not hooked).
    {"LoginConnected", "_ZN10NRadEngine11CNSProvider14LoginConnectedEv", 0x0192f6f8, 44, 0xf81f0ffe},
};
constexpr std::uint64_t kUserInNetGame = 0x28d0;  // CNSUser*, read by LogIn (0x125ebac)
constexpr std::uint64_t kUserFlags = 0x9c;        // 32 bits, login/login_watch.h
// CSysJava, for the SIGN IN button (called, not hooked). JNI(): this thread's JNIEnv*, attaching the thread when it is not.
constexpr Pin kJniEnv{"JniEnv", "_ZN10NRadEngine8CSysJava3JNIEv", 0x00f7a2fc, 176, 0xd10083ff};
// OpenHyperlink(char const*): static; nonzero when an activity took the address, 0 for one without http(s)://.
constexpr Pin kOpenHyperlink{"OpenHyperlink", "_ZN10NRadEngine8CSysJava13OpenHyperlinkEPKc", 0x00f801c0, 440, 0xd10143ff};
constexpr std::uint64_t kCodecProxy = 0x228;
constexpr std::int32_t kLoginFailedState = -0x5e;
constexpr std::int32_t kLoggingInState = 2;

enum OvrPin : int { kSendLogIn, kSetString, kSetInt, kOvrCount };
constexpr const char* kOvrModule = "libpnsovr.so";
constexpr Pin kOvr[kOvrCount] = {
    // CNSOVRUser::SendLogInRequest(CJson&): the finished login object, on its way out (called at the end of
    // GotUserProofCB, 0x1ed9c4).
    {"OvrSendLogIn", "_ZN10NRadEngine10CNSOVRUser16SendLogInRequestERNS_5CJsonE", 0x001ec584, 76, 0xf81e0ff4},
    // CJson::SetString(path, value) / SetInt(path, value): "a|b" is a nested path (called, not hooked).
    {"OvrJsonSetString", "_ZN10NRadEngine5CJson9SetStringEPKcS2_", 0x0035917c, 504, 0},
    {"OvrJsonSetInt", "_ZN10NRadEngine5CJson6SetIntEPKcx", 0x0035bc14, 496, 0},
};

}  // namespace evr::quest::login::pins
