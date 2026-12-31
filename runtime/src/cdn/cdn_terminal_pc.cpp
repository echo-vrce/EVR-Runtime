// cdn/cdn_terminal_pc.cpp: the lobby matchmaking terminals while the CDN downloads (cdn_progress.h), PC side.
//
// The terminal's scripts set the header PUBLIC MATCH (kTerminalHeaderItem) once per page; a watch on the game's text
// setter learns which actor carries it and in which game space. While a CDN pass runs:
//   - every script reads the matchmaking status as "finding" (kGreyStatus, via R15NetMatchmakingStatusExpression), so
//     the terminal draws its own grey state; no find is made and nothing goes to the server;
//   - every button press sent into a terminal's space is dropped before the game sees it (IsButtonPress and
//     kModeButtonKey), so no button on the terminal does anything and no queue can start;
//   - the header and any lock reason text show the progress (evr::PostUiText finds the actor again for every write,
//     and the text filter covers the scripts' own sets).
// A disk too full for a download only changes the header: nothing is held (g_holding).
// When the pass ends the real status shows again, the terminal is sent delegate_onmatchmakingcanceled and a redraw,
// presses pass again and the header is written back.
#include "cdn/cdn_store.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <utility>

#include "cdn/cdn_progress.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/frame.h"
#include "evr/ui_text.h"
#include "party/party_download.h"

namespace evr_cdn {
namespace {

using evr::Log;
using evr::LogLevel;

constexpr ULONGLONG kPollMs = 250;     // how often the frame looks at the worker

using Target = std::pair<std::uint64_t, std::uint64_t>;  // (game space, actor)

// Game-loop thread only.
Progress g_shown;
ULONGLONG g_nextPoll = 0;

// The gate, the text watch and filter and the status run on the game's worker threads too, several at once. g_mutex is
// never held while a text is posted or an event is sent: the event comes back to the gate on the same thread.
std::mutex g_mutex;
std::string g_header;        // what the header shows now; empty: stock; g_mutex
std::set<Target> g_headers;  // header actors seen, with their spaces; g_mutex
std::atomic<bool> g_showing{false};  // g_header is not empty: most calls end here, with no lock
std::atomic<bool> g_holding{false};  // matchmaking waits (HoldsMatchmaking)
std::atomic<int> g_dropped{0};       // presses dropped this pass (the first few are logged)

/// While a pass runs: drop every button press sent into a terminal's space.
bool PressGate(std::uint64_t space, std::uint64_t event) {
  if (!g_holding.load()) return true;
  const std::uint64_t symbol = *reinterpret_cast<const std::uint64_t*>(event);
  const std::uint64_t key = *reinterpret_cast<const std::uint64_t*>(event + evr::event_layout::kComponentOffset);
  if (!IsButtonPress(symbol) && key != kModeButtonKey) return true;
  bool terminal = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Target& t : g_headers) terminal = terminal || t.first == space;
  }
  if (!terminal) return true;
  if (++g_dropped <= 20)
    Log(LogLevel::Info, "[EVR.CDN] terminal press dropped while content downloads (sender %016llx)",
        (unsigned long long)evr::EventSender(space, event));
  return false;
}

/// Sends `symbol` to `space` as the game sends its delegate events: no sender, no key.
bool Send(std::uint64_t space, std::uint64_t symbol) {
  if (!evr::IsReadable(reinterpret_cast<const void*>(space + 0x58), 8)) return false;
  std::uint64_t ev[5];
  ev[0] = symbol;
  ev[1] = *reinterpret_cast<const std::uint64_t*>(space + 0x58);
  ev[2] = evr::SenderWord(evr::event_layout::kNoSender);
  ev[3] = ~0ULL;
  ev[4] = ~0ULL;
  return evr::SendComponentEvent(space, ev);
}

/// Someone left our party, or a member's profile came: a reason that names the party goes, and the scripts write it again if it still holds.
void ClearPartyReasons() {
  const int cleared = evr::BlankFollowedUiText();
  if (cleared == 0) return;
  std::set<std::uint64_t> spaces;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    spaces = LiveSpaces(g_headers, evr::IsGameSpace);
  }
  for (std::uint64_t space : spaces) Send(space, kRedraw);
  Log(LogLevel::Info, "[EVR.CDN] terminals: %d party reason(s) taken off, the party changed", cleared);
}

void OnFrame() {
  const ULONGLONG now = GetTickCount64();
  if (now < g_nextPoll) return;
  g_nextPoll = now + kPollMs;
  if (g_partySmaller.exchange(false)) ClearPartyReasons();
  Progress p = CurrentProgress();
  p.party = g_partyWait.load();
  if (!LabelChanged(g_shown, p)) {
    g_shown = p;
    return;
  }
  const bool holdChanged = HoldsMatchmaking(p) != HoldsMatchmaking(g_shown);
  g_shown = p;
  const std::string header = TerminalHeader(p);
  std::set<Target> headers;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_header = header;
    g_showing.store(!header.empty());
    g_holding.store(HoldsMatchmaking(p));
    LiveSpaces(g_headers, evr::IsGameSpace);
    headers = g_headers;
  }
  for (const Target& t : headers) evr::PostUiText(t.second, kTerminalHeaderItem, header.empty() ? kStockHeader : header);
  if (holdChanged) {
    const int dropped = g_dropped.exchange(0);
    if (!HoldsMatchmaking(p) && dropped > 0) Log(LogLevel::Info, "[EVR.CDN] terminal presses dropped this pass: %d", dropped);
    if (!HoldsMatchmaking(p)) {
      std::set<std::uint64_t> spaces;
      spaces = LiveSpaces(headers, evr::IsGameSpace);
      int sent = 0;
      for (std::uint64_t space : spaces) sent += (Send(space, kCanceled) && Send(space, kRedraw)) ? 1 : 0;
      Log(LogLevel::Info, "[EVR.CDN] terminals told the find is over: %d of %zu", sent, spaces.size());
    }
    Log(LogLevel::Info, "[EVR.CDN] terminals: %s (%zu known)", HoldsMatchmaking(p) ? "held while content downloads" : "back to normal",
        headers.size());
  }
}

/// The game set a terminal header: learn its actor and space. Our own writes do not come here.
void OnTerminalText(std::uint64_t space, std::uint64_t actor, std::uint64_t item, const char* text) {
  if (item != kTerminalHeaderItem || std::strcmp(text, kStockHeader) != 0) return;
  bool added;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    added = g_headers.insert({space, actor}).second;
  }
  if (added) Log(LogLevel::Info, "[EVR.CDN] terminal found: actor %016llx", (unsigned long long)actor);
}

/// The game's own sets of the header show ours; while a pass runs those of a lock reason do too.
const char* TerminalFilter(std::uint64_t item, const char* text) {
  if (!g_showing.load() || text == nullptr) return nullptr;
  if (!(item == kTerminalHeaderItem && std::strcmp(text, kStockHeader) == 0) && !(g_holding.load() && IsLockReason(text)))
    return nullptr;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_header.empty() ? nullptr : evr::KeepText(g_header);
}

}  // namespace

// R15NetMatchmakingStatusExpression's wrapper: (node, out, ctx, binder) -> void.
using StatusFn = void (*)(void*, std::uint8_t*, void*, void*);
StatusFn g_status = nullptr;
constexpr std::uint64_t kStatusVA = 0x140D9C120;
constexpr std::uint8_t kStatusPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
                                            0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x30};

void StatusDetour(void* node, std::uint8_t* out, void* ctx, void* binder) {
  g_status(node, out, ctx, binder);
  if (out == nullptr || !g_holding.load()) return;
  const StatusFlags grey = DecodeStatus(kGreyStatus);
  std::memcpy(out, grey.b, 8);
}

// CR15NetGame::FindMatch(this, SR15NetMatchSettings*): every search of the player's own; +8 of the settings is the match type.
using FindFn = void (*)(void*, const std::uint8_t*);
FindFn g_find = nullptr;
constexpr std::uint64_t kFindVA = 0x14016AFC0;
constexpr std::uint8_t kFindPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x40,
                                          0x48, 0x8B, 0xF9, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0x89, 0xC8, 0x47, 0x06, 0x00};

void FindDetour(void* game, const std::uint8_t* settings) {
  std::uint64_t type = ~0ULL;
  if (settings != nullptr) std::memcpy(&type, settings + 8, 8);
  if (evr_party::WaitsForDownload(type, g_partyWait.load())) {
    Log(LogLevel::Info, "[EVR.CDN] a match search waits: a party member downloads assets");
    return;
  }
  g_find(game, settings);
}

void InstallTerminal() {
  evr::HookVA(kFindVA, kFindPrologue, reinterpret_cast<void*>(&FindDetour), reinterpret_cast<void**>(&g_find), "FindMatch");
  evr::HookVA(kStatusVA, kStatusPrologue, reinterpret_cast<void*>(&StatusDetour), reinterpret_cast<void**>(&g_status),
              "R15NetMatchmakingStatusExpression");
  evr::GateComponentEvents(&PressGate);
  evr::WatchUiText(kTerminalHeaderItem, &OnTerminalText);
  evr::OnUiTextSet(&TerminalFilter);
  evr::FollowUiText(&IsPartyReason);
  evr::OnFrame(&OnFrame);
}

}  // namespace evr_cdn
