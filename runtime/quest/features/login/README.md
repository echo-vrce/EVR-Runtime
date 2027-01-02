# features/login: sign-in with a code

On by default. `evr-off-login`: nothing of this happens. `evr-look-login`: hooks only log.

1. A new install has no `config.json`: one is written with EchoVRCE's public addresses (`g.echovrce.com`, the same text as on PC) and no
   account. An existing one is never touched, also when it is empty, broken or an earlier version's default; the log says which.
2. The game's login-failed page shows a code. The player enters it at echovrce.com/device. The server's own code (Discord `/link`) is
   on the page too. A SIGN IN button under the text opens that page in the headset's browser with the code filled in
   (`?code=`), so the player only presses Authorize Device there; the code stands under the button too. RETRY logs in again. The button is only there for a failure that is about linking.
3. The session (a refresh token) is kept in the app's private folder. From then on the login connection carries it, and friends,
   parties, invites and regions use the same one.
4. A config with a password signs in by itself, as on PC; then nothing here is used.
5. The server refuses a session: the next connection goes without it and the session is renewed.
6. "Logging in" never lasts for ever: a login or profile request that got lost is sent again, and after four tries or 90 seconds the game
   shows its failure page with RETRY (`runtime/src/login/login_watch.h`). The log says what was missing: `login: still waiting for ...`.

To see the button with a linked account: a file `evr-test-login-failure` beside the switches holds a text that takes the place of the
server's in any login that fails (`Your Code is: >>> HSHD <<<`). On PC `test_login_failure` in `plugins\config.json` also makes the first
login fail. RETRY then logs in.

No code, token, key, address or id is logged. The code needs the server's HTTP key (`config.json` `nevr_http_key`, else the build's).

| File | What |
|---|---|
| `game_config.h` | the default `config.json` for a new install |
| `login_core` | the whole sign-in without the game (tested on its own) |
| `login_quest`, `login_pins.h` | hooks: the login connection's first request, the login-failed page, the login message |
| `sign_in_quest` | the button's browser call; the button itself is shared with PC: `runtime/src/login/sign_in.h`, `sign_in_card` |
| `tests/test_sign_in_quest.cpp` | the button on the game's events, the browser call, with stand-ins |
| `tests/test_login_core.cpp` | the rules, with stand-in replies |
| `tests/live_atlas.cpp` | the same code against a running Atlas, by hand |

**Checked against a real Atlas** (a throwaway one on the PC, 2026-12-21): code, approval, stored session, renewal; then a login message
with that session links a new headset id. Atlas still asks for approval of a new location on Discord then, because it does not count the
session as signed in (`server/session_ws.go`); with that changed the login succeeds. **Not tested on a headset.**
