// The GUILD row's libr15 side (guild_row_quest.h InstallRow): resolves regions_pins.h kRowPins the way game/game.cpp
// resolves its pins (dlsym, load bias + vaddr, first word), hooks LocLookup with a pass-through detour taking x0-x7,
// and hands the two CALLED functions to guild_row_logic.cpp. Enable is cosmetics' hook (regions::FilterEnable).
#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "menu/guild_row.h"

#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_pins.h"
#include "features/regions/regions_quest.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::regions {
namespace {

using ull = unsigned long long;
using evr::quest::log::Log;

struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

void* volatile g_orig = nullptr;
std::atomic<uint64_t> g_calls{0};

// LocalizedText(this x0, table x1, id x2) -> x0 text: the original first, then the observer; the text is untouched.
Ret DLocLookup(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    void* f;
    while ((f = g_orig) == nullptr) {  // Install publishes the trampoline before the patch goes live
    }
    const Ret r = reinterpret_cast<Fn>(f)(a0, a1, a2, a3, a4, a5, a6, a7);
    const uint64_t n = ++g_calls;
    if (n <= 3 || n % 20000 == 0) Log("regions: LocLookup #%llu table=0x%016llx", (ull)n, (ull)a1);
    OnLookup(a1, a2);
    return r;
}

// Reads `n` bytes of our own memory without faulting (process_vm_readv on this process).
bool SafeRead(const void* at, void* out, size_t n) {
    iovec local{out, n}, remote{const_cast<void*>(at), n};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}

void* Resolve(void* libr15, uint64_t bias, const Pin& p) {
    dlerror();
    void* at = dlsym(libr15, p.mangled);
    if (at == nullptr) {
        const char* e = dlerror();
        Log("regions: symbol %s NOT FOUND (%s)", p.label, e ? e : "?");
        return nullptr;
    }
    if (reinterpret_cast<uint64_t>(at) != bias + p.vaddr) {
        Log("regions: symbol %s at 0x%llx but the table says +0x%llx: not used", p.label,
            (ull)reinterpret_cast<uint64_t>(at), (ull)p.vaddr);
        return nullptr;
    }
    uint32_t w = 0;
    if (p.first != 0 && (!SafeRead(at, &w, sizeof w) || w != p.first)) {
        Log("regions: symbol %s first word 0x%08x, want 0x%08x: not used", p.label, w, p.first);
        return nullptr;
    }
    return at;
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// Lane B13's observer (the unworn proof of CanvasAssetId's offsets): for the first 8 row-id canvases, which 8-byte
// fields of the canvas object (0..0x3f8) and of its +8 resource (0..0xf8) equal the row's or the picker's asset id.
// Offsets and yes/no only; every read is a SafeRead.
std::atomic<int> g_probes{0};
void AppendHits(char* buf, size_t cap, const char* what, uint64_t base, size_t span, uint64_t want) {
    size_t len = strlen(buf);
    int hits = 0;
    for (size_t off = 0; off < span; off += 8) {
        uint64_t v = 0;
        if (!SafeRead(reinterpret_cast<const void*>(base + off), &v, 8) || v != want) continue;
        if (len + 24 < cap) len += snprintf(buf + len, cap - len, "%s%s+0x%zx", hits++ ? "," : " ", what, off);
    }
    if (hits == 0 && len + 16 < cap) snprintf(buf + len, cap - len, " %s:none", what);
}
void ProbeCanvas(void* canvas) {
    const int n = g_probes.fetch_add(1) + 1;
    if (n > 8 || canvas == nullptr) return;
    const uint64_t c = reinterpret_cast<uint64_t>(canvas);
    uint64_t res = 0;
    const bool got = SafeRead(reinterpret_cast<const void*>(c + kCanvasResourceOffset), &res, 8) && res != 0;
    char row[256] = "", pick[256] = "";
    AppendHits(row, sizeof row, "canvas", c, 0x400, evr_guild_row::kRowCanvas);
    AppendHits(pick, sizeof pick, "canvas", c, 0x400, evr_guild_row::kPickerCanvas);
    if (got) {
        AppendHits(row, sizeof row, "res", res, 0x100, evr_guild_row::kRowCanvas);
        AppendHits(pick, sizeof pick, "res", res, 0x100, evr_guild_row::kPickerCanvas);
    }
    uint64_t name = 0;
    const bool gotName = got && SafeRead(reinterpret_cast<const void*>(res + kResourceNameOffset), &name, 8);
    Log("regions: canvas probe #%d: resource %s; row id at%s; picker id at%s; res+0x38 is row %s, picker %s", n,
        got ? "read" : "unreadable", row, pick, gotName && name == evr_guild_row::kRowCanvas ? "yes" : "no",
        gotName && name == evr_guild_row::kPickerCanvas ? "yes" : "no");
}

// The canvas test's name function in the game: the asset id at *(*(canvas+8)+0x38) (CanvasAssetId), plus the probe.
// Guarded (lane CS1, crash/guard.h): the same two reads as CanvasAssetId, each through the guard; unreadable = 0
// (no asset id: the row is not recognised and its texts stay the game's). With evr-off-guard: CanvasAssetId itself.
std::uint64_t GameCanvasAsset(void* canvas) {
    ProbeCanvas(canvas);
    if (!guard::On()) return CanvasAssetId(canvas);
    static guard::Site s_site("GuildRowCanvas");
    std::uint64_t res = 0, name = 0;
    if (canvas == nullptr) return 0;
    if (!guard::Read(s_site, reinterpret_cast<std::uint64_t>(canvas) + kCanvasResourceOffset, &res, 8) || res == 0)
        return 0;
    return guard::Read(s_site, res + kResourceNameOffset, &name, 8) ? name : 0;
}

}  // namespace

int InstallRow(void* libr15, uint64_t bias, const std::string& root) {
    if (StageNow() == 0) return 0;  // regions off (evr-off-regions) or not installed
    void* at[kRowPinCount] = {};
    int found = 0;
    for (int i = 0; i < kRowPinCount; ++i)
        if ((at[i] = Resolve(libr15, bias, kRowPins[i])) != nullptr) ++found;
    // The canvas calls only with both: a row kept shown without its texts would offer AI difficulties for a lobby.
    if (at[kCanvasSetText] != nullptr && at[kCanvasName] != nullptr)
        SetCanvasCalls(&GameCanvasAsset,  // lane B13: not CanvasName() (generic "canvas" for every canvas)
                       reinterpret_cast<CanvasSetTextFn>(at[kCanvasSetText]));
    int hooked = 0;
    const char* label = kRowPins[kLocLookup].label;
    if (at[kLocLookup] == nullptr) {
    } else if (FileExists(root + "/evr-nohook-" + label)) {
        Log("regions: hook %s skipped (evr-nohook-%s present)", label, label);
    } else {
        const hook::Result r = hook::Install(at[kLocLookup], reinterpret_cast<void*>(DLocLookup), const_cast<void**>(&g_orig));
        if (!r.ok) {
            Log("regions: hook %s refused: %s", label, r.reason.c_str());
        } else {
            hook::Info inf;
            hook::GetInfo(at[kLocLookup], &inf);
            Log("regions: hook %s ok at libr15+0x%llx (%s)", label, (ull)kRowPins[kLocLookup].vaddr,
                inf.near ? "near" : "far");
            hooked = 1;
        }
    }
    Log("regions: GUILD row pins %d/%d, hooks %d/1; Enable 0x%llx through cosmetics' detour (FilterEnable)", found,
        static_cast<int>(kRowPinCount), hooked, (ull)kEnableVaddr);
    return hooked;
}

}  // namespace evr::quest::regions
