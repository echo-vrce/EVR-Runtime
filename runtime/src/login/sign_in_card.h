// login/sign_in_card.h: the SIGN IN card at run time (what it is: login/sign_in.h), over the evr/ calls that PC and Quest
// both have. Each platform hooks the failed login and brings the browser.
#pragma once

#include <cstddef>
#include <string>

namespace evr_sign_in {

struct Platform {
  bool quest = false;
  /// Opens `address` (PageAddress) in the player's browser. Called on a thread of its own, for one click at a time; it may take seconds.
  bool (*open)(const char* address) = nullptr;
  /// Whether an event can be read; none on Quest, whose listeners get a copy of it.
  bool (*readable)(const void* at, std::size_t length) = nullptr;
};

/// Registers the menu edits and the listeners. After the friends panel and the updates card: their edits of the same
/// resources run first.
void InstallCard(const Platform& platform);

/// Whether the menu has the card (every edit was served). Until then the failure's text must carry the code itself.
bool CardReady();

/// The login failed: with a code the website takes, or "" for a failure that signing in there does not help with. Any thread.
void CardFailed(const std::string& code);

/// A login failed on its way in, for any reason: RETRY will not show the menu's old ERROR page (sign_in.h kErrorEvent).
void LoginFailed();

/// Every frame, on the game loop: shows or hides the card and writes its lines.
void CardFrame();

/// Whether the card shows now.
bool CardShown();

void ResetCardForTests(bool ready);  // `ready`: as if every edit was served

}  // namespace evr_sign_in
