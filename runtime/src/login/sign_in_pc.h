// login/sign_in_pc.h: the SIGN IN button on the login-failed page, PC (what it is: login/sign_in.h).
#pragma once

#include <string>

namespace evr_sign_in {

/// Registers the menu edits, the listeners and the login hook. After the friends panel and the updates card (their edits of
/// the same resources run first); before the event hook. `testText`: dev aid, shown in place of
/// the server's text of any failed login; "" in play.
void Install(const std::string& testText);

}  // namespace evr_sign_in
