// cdn/cdn_progress.h: what the lobby's matchmaking terminals show while the CDN downloads, pure logic shared by PC
// and Quest.
//
// While the worker downloads or unpacks (cdn_store.h), matchmaking is held: the terminal's PUBLIC MATCH header shows
// the progress (TerminalHeader), presses on the terminal are dropped
// (IsButtonPress). A pass that ends (everything done, refused, or waiting for a retry) lets matchmaking go again, so a broken CDN never locks a player out.
// A disk too full for a download holds nothing either: the header says how much to free (cdn_room.h) and every button works.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>

namespace evr_cdn {

enum class Phase { Idle, Downloading, Installing };

struct Progress {
  Phase phase = Phase::Idle;
  std::uint64_t done = 0;   // bytes on disk of this pass's files (a resumed .part counts from its start)
  std::uint64_t total = 0;  // bytes of this pass's files, as far as known; 0: none known
  int file = 0;             // 1-based: the file being worked on
  int files = 0;            // files in this pass
  std::uint64_t rate = 0;   // bytes per second measured so far in this pass (logged); 0: not yet
  std::uint64_t shortBytes = 0;  // a file does not fit on the disk: so much has to be freed for it
  int party = -1;           // we lead a party and a member downloads: how far the slowest is (party/party_download.h)
};

/// Matchmaking waits while a pass runs, and while a member of the party we lead downloads.
inline constexpr bool HoldsMatchmaking(const Progress& p) { return p.phase != Phase::Idle || p.party >= 0; }

/// Set by the party, read by the terminals (Progress::party). Any thread.
inline std::atomic<int> g_partyWait{-1};
/// Set by the party when someone left it: what the terminals say about a member may be out of date. Any thread.
inline std::atomic<bool> g_partySmaller{false};

/// 0..100: by bytes when the sizes are known, else by files done.
inline int Percent(const Progress& p) {
  if (p.total > 0) {
    const std::uint64_t done = p.done < p.total ? p.done : p.total;
    return static_cast<int>(done * 100 / p.total);
  }
  if (p.files <= 0) return 0;
  const int finished = p.file > 0 ? p.file - 1 : 0;
  return finished * 100 / p.files;
}

/// The terminal's header while a pass runs or the disk is too full (in place of "PUBLIC MATCH"); empty: the stock one. Upper case like the stock
/// headers, printable ASCII.
inline std::string TerminalHeader(const Progress& p) {
  const std::string count = p.files > 1 ? " " + std::to_string(p.file) + "/" + std::to_string(p.files) : "";
  switch (p.phase) {
    case Phase::Idle:
      if (p.party >= 0) return "PARTY DOWNLOADING " + std::to_string(p.party) + "%";
      if (p.shortBytes > 0) return "STORAGE FULL: FREE " + std::to_string((p.shortBytes + (1ull << 30) - 1) >> 30) + " GB";
      return {};
    case Phase::Downloading:
      return "DOWNLOADING " + std::to_string(Percent(p)) + "%" + count;
    case Phase::Installing:
      return "INSTALLING" + count;
  }
  return {};
}


/// The lobby matchmaking terminal's canvas items (seen in game 2026-12-21: header component 21, buttons 39..43).
inline constexpr std::uint64_t kTerminalHeaderItem = 0x41D2CF381B27020CULL;  // "PUBLIC MATCH"
inline constexpr std::uint64_t kTerminalButtonItem = 0xC8C33E482E7606A4ULL;  // "FIND ARENA", "FIND COMBAT", ...
inline constexpr const char* kStockHeader = "PUBLIC MATCH";

/// The presses a terminal button sends into the terminal's space (seen 2026-12-21: ARENA, COMBAT, SIMULATION, VS. AI,
/// FIND ARENA, FIND COMBAT all send left_ or right_button_press there). While a pass runs they are dropped.
inline bool IsButtonPress(std::uint64_t symbol) {
  return symbol == 0x052C36430F4094CDULL       // left_button_press
         || symbol == 0x9E171AFD326DD5B9ULL    // right_button_press
         || symbol == 0x9648B760143DCCD7ULL    // single_button_press
         || symbol == 0x4ECA5FB430C28F17ULL    // button_press
         || symbol == 0xC788EA0E7B10FCC9ULL;   // SIMULATION (name unknown; seen 2026-12-21)
}

/// The key SIMULATION and VS. AI send their presses with (each its own symbol): every event with it is dropped.
inline constexpr std::uint64_t kModeButtonKey = 0x48007E85676EA7E7ULL;

/// The game's matchmaking status as its scripts see it (R15NetMatchmakingStatusExpression, echovr.exe 0x140d9c120,
/// EchoDecomp net_script.rs): 8 flags decoded from a status number. While a pass runs every script reads
/// kGreyStatus, the terminal's "finding a match" state (grey, unclickable), though no find is made.
struct StatusFlags {
  std::uint8_t b[8] = {};
};
inline StatusFlags DecodeStatus(std::int32_t s) {
  StatusFlags f;
  f.b[1] = (s >= 4 && s <= 6) ? 1 : 0;
  f.b[7] = s > 13 ? 1 : 0;
  static constexpr int kAt[] = {0, 2, 3, 4, 5, 6};  // status 3..8
  if (s >= 3 && s <= 8) f.b[kAt[s - 3]] = 1;
  return f;
}
inline constexpr std::int32_t kGreyStatus = 4;

/// Sent to each terminal's space when the pass ends, as the game does when a find is cancelled, so the scripts leave
/// the "finding" page for the stock one (without it they settle on RESERVED FOR PARTY LEADER).
inline constexpr std::uint64_t kCanceled = 0x30D54385BAE922EAULL;  // delegate_onmatchmakingcanceled
inline constexpr std::uint64_t kRedraw = 0x1732991AAE76AD43ULL;    // evt_dbg_update_podium_ui


/// The lock's reason texts on the terminal (the same scripts); while a pass runs they show the progress too.
inline bool IsLockReason(const std::string& text) {
  for (const char* s : {"Matchmaking Lockout", "Party Member In Match", "Party Member Needs Combat"})
    if (text == s) return true;
  return false;
}

/// The reasons that name the party. The scripts write one and never take it off again, not even when that member has left;
/// the buttons do follow. So the text is ours to clear.
inline bool IsPartyReason(const char* text) {
  return text != nullptr && (std::strcmp(text, "Party Member In Match") == 0 || std::strcmp(text, "Party Member Needs Combat") == 0 ||
                             std::strncmp(text, "Party Too Big: ", 15) == 0);
}

/// The spaces of the terminals still there; forgets those whose level is gone. `terminals` holds (space, actor).
template <typename Terminals, typename Alive>
std::set<std::uint64_t> LiveSpaces(Terminals& terminals, Alive alive) {
  std::set<std::uint64_t> spaces;
  for (auto it = terminals.begin(); it != terminals.end();) {
    if (alive(it->first)) spaces.insert((it++)->first);
    else it = terminals.erase(it);
  }
  return spaces;
}

/// Whether the terminals need writing again: the header changed, or the hold started or ended.
inline bool LabelChanged(const Progress& before, const Progress& now) {
  return HoldsMatchmaking(before) != HoldsMatchmaking(now) || TerminalHeader(before) != TerminalHeader(now);
}

}  // namespace evr_cdn
