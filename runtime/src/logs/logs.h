// logs/logs.h: SEND LOGS in the main menu, between LEGAL and QUIT (logs_button.h). A click opens a popup (logs_page.h) where the player picks 1, 2 or 3
// days and sends evr-runtime.log and evr-loader.log (log_pick.h) to the log server. The player's Atlas token
// goes with it: the server asks Atlas for the Discord id. The game's own r14logs never go: they have the login address in them.
// PC and Quest; each only calls Install.
#pragma once

#include <cstdint>
#include <string>

namespace evr_logs {

/// The log server's upload address for everyone, e.g. "https://logs.example.com/upload". Empty: there is none yet, and then the
/// button is not there unless the player's own settings name one.
inline constexpr const char* kAddress = "https://sparkapi-production-e6df.up.railway.app/logs/upload";

struct Settings {
  std::string address;     // the player's own setting, "" for kAddress
  std::string runtimeLog;  // the two files' full paths
  std::string loaderLog;
  const char* platform = "pc";  // or "quest"
  const char* version = "0.0";
  std::string test;  // dev aid: "open" opens the popup by itself in the first menu, "send" uploads too
};
/// At runtime start, before the menu's tables are read and the actor hooks go in.
void Install(const Settings& settings);

/// Whether there is somewhere to send logs to: only then the button shows.
bool Offered();

/// Whether the player's token may go to `address`: https, or this machine itself for a test.
bool SafeAddress(const std::string& address);

/// A component event of the menu, before the game handles it. True: ours, nobody else needs to see it. Any thread.
bool OnEvent(std::uint64_t space, std::uint64_t event, std::uint64_t symbol, std::uint64_t sender);

/// A friend's profile opens in the pop-up: our page leaves it.
void ProfileOpens();

/// Every frame while the menu is there, on the game loop.
void OnFrame();
/// The menu is there with canvases of its own: at the start and after every match.
void MenuShows();

}  // namespace evr_logs
