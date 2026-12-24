// The wording feature on Quest (wording_quest.h says what each stage does). Written the way game/game.cpp writes its
// hooks: dlsym + vaddr cross-check, a pass-through detour taking x0-x7, rate-limited logs, switch files.
#include "features/wording/wording_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include "features/invite/invite_quest.h"
#include "features/party/party_object.h"
#include "features/profiler/stopwatch.h"
#include "features/regions/guild_hint.h"
#include "features/uitext/uitext_quest.h"
#include "features/updates/updates_quest.h"
#include "features/wording/wording_logic.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "log/log.h"
#include "cdn/cdn_progress.h"
#include "evr/ui_text.h"
#include "game/switches.h"
#include "menu/build_line.h"

#ifndef EVR_QUEST_VERSION
#define EVR_QUEST_VERSION "unknown"
#endif

namespace evr::quest::cdn {
std::string LoaderChannel();  // features/cdn/cdn_quest.h, whose own includes this library does not have
}

namespace evr::quest::wording {
namespace {

using ull = unsigned long long;

// CCanvasUICS::SetText(SCompactPoolHandle, CSymbol64, const char*): first words `cbz x3,...; ... and x1,x1,#0xffffffff`
// -> x0 this, x1 32-bit pool handle, x2 CSymbol64 item, x3 const char* text (the pin game/pins.h carried until lane
// B6 moved it here; port map 2.3). The original returns early on a null text, so a non-null text is read anyway.
constexpr const char* kLabel = "SetText";
constexpr const char* kMangled = "_ZN10NRadEngine11CCanvasUICS7SetTextENS_18SCompactPoolHandleENS_9CSymbol64EPKc";
constexpr uint64_t kVaddr = 0x0139111c;

struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

void* volatile g_orig = nullptr;
std::atomic<uint64_t> g_calls{0}, g_matches{0};
std::atomic<bool> g_stageB{false};

Ret DSetText(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    profiler::Scope timed(profiler::kTexts);
    const uint64_t n = ++g_calls;
    const char* text = reinterpret_cast<const char*>(a3);
    // Guard (lane CS1, crash/guard.h): every reader below (updates, regions, TextToPass, strlen) walks the game's text;
    // an unreadable or unterminated one (4096 bytes) passes the call through with the game's own pointer.
    static guard::Site s_site("SetText");
    if (text != nullptr && !guard::Str(s_site, text, 4096)) {
        void* f;
        while ((f = g_orig) == nullptr) {
        }
        timed.Stop();
        return reinterpret_cast<Fn>(f)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    if (const char* u = evr::quest::updates::FilterText(a2, text)) text = u;  // lane U1 (stage B only rewrites)
    if (const char* g = evr::quest::regions::FilterText(a2, text)) text = g;  // lane U3: the GUILD row's hint (stage B)
    if (const char* c = evr::quest::invite::FilterText(a2, text)) text = c;  // the created invite code
    if (const char* f2 = evr_party::FriendReword(text, evr::quest::party::FriendTextWanted())) text = f2;  // the invite popup
    if (g_stageB.load(std::memory_order_relaxed))  // the main menu's build line
        if (const char* b = evr_build_line::Text(a2, text, EVR_QUEST_VERSION, &evr::quest::cdn::LoaderChannel)) text = b;
    uitext::SawText(a0, a1, a2, text);
    const char* ours = nullptr;
    const bool on = g_stageB.load(std::memory_order_relaxed);
    const char* pass = TextToPass(text, on, &ours);
    if (ours != nullptr) {
        const uint64_t m = ++g_matches;
        if (m <= 20) {
            if (on)
                log::Log("wording: \"%s\" -> \"%s\" (item=0x%016llx, call %llu)", text, ours, static_cast<ull>(a2),
                         static_cast<ull>(n));
            else
                log::Log("wording: match \"%s\" (stage A: stays; stage B would show \"%s\") item=0x%016llx call %llu",
                         text, ours, static_cast<ull>(a2), static_cast<ull>(n));
        }
    }
    if (n <= 10 || n % 5000 == 0)
        log::Log("wording: SetText #%llu item=0x%016llx len=%zu matches=%llu", static_cast<ull>(n),
                 static_cast<ull>(a2), text ? std::strlen(text) : 0, static_cast<ull>(g_matches.load()));
    void* f;
    while ((f = g_orig) == nullptr) {  // Install publishes the trampoline before the patch goes live
    }
    timed.Stop();
    return reinterpret_cast<Fn>(f)(a0, a1, a2, reinterpret_cast<uint64_t>(pass), a4, a5, a6, a7);
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

}  // namespace

int Install(void* libr15, uint64_t bias, const std::string& root) {
    if (FileExists(root + "/evr-off-wording")) {
        log::Log("wording: off by file (evr-off-wording)");
        return 0;
    }
    dlerror();
    void* at = dlsym(libr15, kMangled);
    if (!at) {
        const char* e = dlerror();
        log::Log("wording: symbol %s NOT FOUND (%s)", kLabel, e ? e : "?");
        return 0;
    }
    if (reinterpret_cast<uint64_t>(at) != bias + kVaddr) {
        log::Log("wording: symbol %s at 0x%llx but the table says +0x%llx: not hooked", kLabel,
                 static_cast<ull>(reinterpret_cast<uint64_t>(at)), static_cast<ull>(kVaddr));
        return 0;
    }
    if (FileExists(root + "/evr-nohook-" + kLabel)) {
        log::Log("wording: hook %s skipped (evr-nohook-%s present)", kLabel, kLabel);
        return 0;
    }
    // Set before the hook goes live, so the first call already sees the right stage.
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "wording");
    g_stageB = sw.stageB;  // default B since 2026-12-21 (game/switches.h)
    const hook::Result r = hook::Install(at, reinterpret_cast<void*>(DSetText), const_cast<void**>(&g_orig));
    if (!r.ok) {
        log::Log("wording: hook %s refused: %s", kLabel, r.reason.c_str());
        return 0;
    }
    hook::Info inf;
    hook::GetInfo(at, &inf);
    log::Log("wording: hook %s ok at libr15+0x%llx (%s); %zu table entries; stage %s", kLabel,
             static_cast<ull>(kVaddr), inf.near ? "near" : "far",
             sizeof evr_wording::kRewrites / sizeof evr_wording::kRewrites[0],
             evr::quest::switches::StageText("wording", sw).c_str());
    return 1;
}

}  // namespace evr::quest::wording
