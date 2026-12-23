// The lobby matchmaking terminals while the CDN downloads (cdn_progress.h), Quest side: cdn_terminal_pc.cpp's rules
// over libr15's own functions.
//
//   - the scripts' reader of the matchmaking status (BindExpression) is hooked: while a pass runs they read kGreyStatus;
//   - CR15NetGame::FindMatch does nothing while a pass runs and a terminal is known, however it was asked for;
//   - CCanvasUICS::SetText is seen through libr15's import slot (features/wording patches the function itself, so both
//     work): it learns which canvas carries the header, and shows the progress there and in the lock's reasons;
//   - AllowEvent drops the presses sent into a terminal's game space (called by game.cpp's SendComponentEvent hook).
//
// A canvas goes away with its level. Before the header is written again, its canvas system, game space and canvas are
// read (guarded) and must be the ones they were when the header was learned; if not, it is forgotten.
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>

#include "cdn/cdn_progress.h"
#include "crash/guard.h"
#include "evr/events.h"
#include "evr/ui_text.h"
#include "features/cdn/cdn_pins.h"
#include "features/cdn/cdn_quest.h"
#include "hook/hook.h"
#include "hook/import_hook.h"
#include "features/uitext/canvas_place.h"
#include "platform/platform.h"
#include "party/party_download.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;
using evr_cdn::Progress;
using ull = unsigned long long;

using StatusFn = std::uint64_t (*)(std::uint64_t, std::uint8_t*, std::uint64_t, std::uint64_t);
using TextFn = void (*)(std::uint64_t, std::uint64_t, std::uint64_t, const char*);
using SendFn = void (*)(std::uint64_t, const void*, std::uint32_t);

using FindFn = void (*)(std::uint64_t, std::uint64_t);
void* volatile g_find = nullptr;
void* volatile g_status = nullptr;       // written by Install before its patch is live
std::atomic<void*> g_text{nullptr};      // the function itself until the slot is swapped, then what the slot held
SendFn g_send = nullptr;  // SendComponentEvent, set before g_on
std::atomic<bool> g_on{false};

std::atomic<bool> g_holding{false};  // a pass runs

// On PC all of this runs on the game-loop thread. Not measured on Quest, so what is shared is under g_mutex; it is never
// held while the game's own code runs.
std::mutex g_mutex;

using Header = uitext::CanvasPlace;
std::set<Header> g_headers;  // under g_mutex
std::string g_header;        // what the headers show now; empty: stock; under g_mutex
Progress g_shown;            // TerminalFrame only, with g_next
std::chrono::steady_clock::time_point g_next;
std::atomic<int> g_dropped{0};
guard::Site g_site("cdn.terminal");

bool Look(std::uint64_t system, std::uint64_t handle, Header* out) { return uitext::LookAt(system, handle, out); }
bool Same(const Header& h) { return uitext::StillThere(h); }

void Write(const Header& h, const std::string& text) {
    if (void* f = g_text.load()) reinterpret_cast<TextFn>(f)(h.system, h.handle, evr_cdn::kTerminalHeaderItem, text.c_str());
}

void DText(std::uint64_t system, std::uint64_t handle, std::uint64_t item, const char* text) {
    const auto next = reinterpret_cast<TextFn>(g_text.load());
    const bool holding = g_holding.load(std::memory_order_relaxed);
    if (!g_on.load(std::memory_order_relaxed) || text == nullptr || (!holding && item != evr_cdn::kTerminalHeaderItem) ||
        !guard::Str(g_site, text, 4096))
        return next(system, handle, item, text);
    const bool header = item == evr_cdn::kTerminalHeaderItem && std::strcmp(text, evr_cdn::kStockHeader) == 0;
    if (!header && !(holding && evr_cdn::IsLockReason(text))) return next(system, handle, item, text);
    std::string ours;
    if (header) {
        Header h;
        if (Look(system, handle, &h)) {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_headers.size() >= 64)  // levels gone long ago
                for (auto it = g_headers.begin(); it != g_headers.end();) it = Same(*it) ? std::next(it) : g_headers.erase(it);
            const bool known = g_headers.erase(h) != 0;
            g_headers.insert(h);
            if (!known) Log(LogLevel::Info, "[EVR.CDN] terminal found (%zu known)", g_headers.size());
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        ours = g_header;
    }
    next(system, handle, item, ours.empty() ? text : ours.c_str());
}

std::uint64_t DStatus(std::uint64_t node, std::uint8_t* out, std::uint64_t a2, std::uint64_t a3) {
    const std::uint64_t r = reinterpret_cast<StatusFn>(g_status)(node, out, a2, a3);
    if (out != nullptr && g_holding.load(std::memory_order_relaxed)) {
        const evr_cdn::StatusFlags grey = evr_cdn::DecodeStatus(evr_cdn::kGreyStatus);
        std::memcpy(out, grey.b, 8);
    }
    return r;
}

void DFind(std::uint64_t game, std::uint64_t settings) {
    std::uint64_t type = ~0ull;  // SR15NetMatchSettings +8: the match type
    if (evr_cdn::g_partyWait.load(std::memory_order_relaxed) >= 0 && guard::TryRead(settings + 8, &type, 8) &&
        evr_party::WaitsForDownload(type, evr_cdn::g_partyWait.load())) {
        return Log(LogLevel::Info, "[EVR.CDN] a match search waits: a party member downloads assets");
    }
    if (g_holding.load(std::memory_order_relaxed)) {
        bool terminal = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (const Header& h : g_headers) terminal = terminal || Same(h);
        }
        if (terminal) return Log(LogLevel::Info, "[EVR.CDN] a match search waits: content downloads");
    }
    reinterpret_cast<FindFn>(g_find)(game, settings);
}

/// As the game sends its delegate events: no sender, no key.
bool Send(std::uint64_t space, std::uint64_t symbol) {
    std::uint64_t ev[5] = {symbol, 0, evr::SenderWord(evr::event_layout::kNoSender), ~0ull, ~0ull};
    if (g_send == nullptr || !guard::TryRead(space + 0x58, &ev[1], 8)) return false;
    g_send(space, ev, 1);
    return true;
}

/// Someone left our party: a reason that names the party goes, and the scripts write it again if it still holds.
void ClearPartyReasons() {
    const int cleared = evr::BlankFollowedUiText();
    if (cleared == 0) return;
    std::set<std::uint64_t> spaces;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const Header& h : g_headers)
            if (Same(h)) spaces.insert(h.space);
    }
    for (std::uint64_t space : spaces) Send(space, evr_cdn::kRedraw);
    Log(LogLevel::Info, "[EVR.CDN] terminals: %d party reason(s) taken off, someone left the party", cleared);
}

}  // namespace

bool AllowEvent(std::uint64_t space, std::uint64_t event) {
    if (!g_holding.load(std::memory_order_relaxed) || event == 0) return true;
    const std::uint64_t symbol = *reinterpret_cast<const std::uint64_t*>(event);
    const std::uint64_t key = *reinterpret_cast<const std::uint64_t*>(event + evr::event_layout::kComponentOffset);
    if (!evr_cdn::IsButtonPress(symbol) && key != evr_cdn::kModeButtonKey) return true;
    bool terminal = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const Header& h : g_headers) terminal = terminal || h.space == space;
    }
    if (!terminal) return true;
    if (++g_dropped <= 20)
        Log(LogLevel::Info, "[EVR.CDN] terminal press %016llx dropped while content downloads", static_cast<ull>(symbol));
    return false;
}

void TerminalFrame() {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < g_next) return;
    g_next = now + std::chrono::milliseconds(250);
    if (evr_cdn::g_partySmaller.exchange(false)) ClearPartyReasons();
    Progress p = CurrentProgress();
    p.party = evr_cdn::g_partyWait.load();
    if (!evr_cdn::LabelChanged(g_shown, p)) {
        g_shown = p;
        return;
    }
    const bool held = evr_cdn::HoldsMatchmaking(g_shown), hold = evr_cdn::HoldsMatchmaking(p);
    g_shown = p;
    const std::string header = evr_cdn::TerminalHeader(p);
    g_holding.store(hold);
    std::set<Header> live;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_header = header;
        for (auto it = g_headers.begin(); it != g_headers.end();) it = Same(*it) ? std::next(it) : g_headers.erase(it);
        live = g_headers;
    }
    std::set<std::uint64_t> spaces;
    for (const Header& h : live) {
        Write(h, header.empty() ? std::string(evr_cdn::kStockHeader) : header);
        spaces.insert(h.space);
    }
    if (held == hold) return;
    int sent = 0;
    if (!hold)
        for (std::uint64_t space : spaces) sent += Send(space, evr_cdn::kCanceled) && Send(space, evr_cdn::kRedraw) ? 1 : 0;
    Log(LogLevel::Info, "[EVR.CDN] terminals: %s (%zu known, %d told, %d presses dropped)",
        hold ? "held while content downloads" : "back to normal", live.size(), sent, g_dropped.exchange(0));
}

int InstallTerminal(void* libr15, std::uint64_t bias, const std::string& root) {
    void* at[kTerminalPinCount] = {};
    for (int i = 0; i < kTerminalPinCount; ++i) {
        const game::Pin& p = kTerminalPins[i];
        if (::access((root + "/evr-nohook-" + p.label).c_str(), F_OK) == 0) {
            Log(LogLevel::Info, "[EVR.CDN] terminals left alone (evr-nohook-%s present)", p.label);
            return 0;
        }
        at[i] = libr15 != nullptr ? ::dlsym(libr15, p.mangled) : nullptr;
        if (at[i] == nullptr || reinterpret_cast<std::uint64_t>(at[i]) != bias + p.vaddr) {
            Log(LogLevel::Warning, "[EVR.CDN] terminals left alone: %s is not where it should be", p.label);
            return 0;
        }
    }
    return HookTerminal(at);
}

int HookTerminal(void* const* at) {
    g_send = reinterpret_cast<SendFn>(at[kTerminalSend]);
    g_text.store(at[kTerminalText]);
    void* before = nullptr;
    const hook::Result t = hook::HookImport("libr15.so", kTerminalPins[kTerminalText].mangled, reinterpret_cast<void*>(&DText), &before);
    if (!t.ok) {
        Log(LogLevel::Warning, "[EVR.CDN] terminals left alone: SetText's slot: %s", t.reason.c_str());
        return 0;
    }
    g_text.store(before);
    const hook::Result s = hook::Install(at[kTerminalStatus], reinterpret_cast<void*>(&DStatus),
                                         const_cast<void**>(&g_status));
    if (!s.ok) {
        Log(LogLevel::Warning, "[EVR.CDN] terminals left alone: MatchmakingStatus: %s", s.reason.c_str());
        return 1;
    }
    const hook::Result f = hook::Install(at[kTerminalFind], reinterpret_cast<void*>(&DFind), const_cast<void**>(&g_find));
    if (!f.ok) Log(LogLevel::Warning, "[EVR.CDN] match searches are not held: %s", f.reason.c_str());
    evr::FollowUiText(&evr_cdn::IsPartyReason);
    g_on.store(true);
    Log(LogLevel::Info, "[EVR.CDN] terminals show the download progress");
    return 2;
}

}  // namespace evr::quest::cdn
