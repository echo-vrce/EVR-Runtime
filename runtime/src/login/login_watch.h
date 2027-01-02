// login/login_watch.h: "Logging in" never lasts for ever. Pure logic; used on the Quest. Tests: tests/login/test_login_watch.cpp.
//
// Read from libr15.so and libpnsovr.so. The game stays in state 2 ("logging in") until the login's answer AND the profile are
// there, or one of them fails, and it has no time limit. Its user object (CNSUser) keeps how far the login is in one word:
//   2 begun (LogIn), 4 request sent, 8 logged in, 0x40 offline. LogIn does nothing while any of 2, 4 and 8 is set.
// So it waits for ever when
//   - the connection drops after the request went out: DisconnectCB clears 4 and tells nobody, and with the next connection
//     ServicePeerConnectCB sends the login again only from state 3 on,
//   - the first connection fails and its message reaches the user object after the next one was begun: ConnectFailedCB drops it,
//   - the login is begun while the headset's network is away for a moment: CNSOVRUser::LogInInternal just returns,
//   - the server does not answer the login or the profile request (Atlas only logs a failed profile request).
// This looks at that word and says what to do again, and in the end shows the game's own failure page, which has RETRY.
#pragma once

#include <cstdint>

namespace evr_login {

class LoginWatch {
 public:
  static constexpr int kLoggingIn = 2;
  static constexpr std::uint32_t kBegun = 2, kSent = 4, kLoggedIn = 8, kOffline = 0x40;
  static constexpr int kTries = 4;                    // things done again before the failure page
  static constexpr std::uint64_t kLongestMs = 90000;  // of one "logging in", whatever happens in it
  static constexpr std::uint64_t kFrameGapMs = 2000;  // longer between two looks: the headset slept, or the game stood still

  enum class Do {
    kNothing,
    kLogIn,    // clear kBegun and kSent, and log in again
    kProfile,  // ask for the profile again
    kFail,     // clear kBegun and kSent, and show the failure page
  };
  enum class Missing { kConnection, kLogin, kRequest, kAnswer, kProfile };

  Do Step(int state, std::uint32_t flags, bool connected, std::uint64_t nowMs) {
    if (state != kLoggingIn || (flags & kOffline) != 0) {
      on_ = false;
      return Do::kNothing;
    }
    const Missing missing = !connected             ? Missing::kConnection
                            : (flags & kLoggedIn)  ? Missing::kProfile
                            : (flags & kSent)      ? Missing::kAnswer
                            : (flags & kBegun)     ? Missing::kRequest
                                                   : Missing::kLogin;
    if (!on_) {
      on_ = true;
      tries_ = 0;
      begun_ = since_ = last_ = nowMs;
      missing_ = missing;
    }
    if (nowMs - last_ > kFrameGapMs) {  // time nobody could answer in does not count
      begun_ += nowMs - last_;
      since_ += nowMs - last_;
    }
    last_ = nowMs;
    if (missing != missing_) {
      missing_ = missing;
      since_ = nowMs;
    }
    const bool late = nowMs - since_ >= WaitMs(missing);
    if (nowMs - begun_ >= kLongestMs || (late && (missing == Missing::kConnection || tries_ == kTries))) {
      on_ = false;
      return Do::kFail;
    }
    if (!late) return Do::kNothing;
    ++tries_;
    since_ = nowMs;
    return missing == Missing::kProfile ? Do::kProfile : Do::kLogIn;
  }

  /// What the last Step was waiting for, for the log.
  const char* MissingText() const {
    switch (missing_) {
      case Missing::kConnection: return "a connection to the login service";
      case Missing::kLogin: return "a login on the new connection";
      case Missing::kRequest: return "the login request to go out";
      case Missing::kAnswer: return "the server's answer to the login";
      case Missing::kProfile: return "the player's profile";
    }
    return "";
  }

  static constexpr std::uint64_t WaitMs(Missing missing) {
    switch (missing) {
      case Missing::kConnection: return 30000;
      case Missing::kLogin: return 1000;  // nothing is under way: no reason to wait
      case Missing::kRequest: return 10000;
      case Missing::kAnswer: return 15000;
      case Missing::kProfile: return 10000;
    }
    return 0;
  }

 private:
  bool on_ = false;
  int tries_ = 0;
  std::uint64_t begun_ = 0, since_ = 0, last_ = 0;
  Missing missing_ = Missing::kConnection;
};

}  // namespace evr_login
