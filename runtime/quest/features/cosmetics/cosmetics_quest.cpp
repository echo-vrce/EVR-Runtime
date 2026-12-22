// The cosmetics feature on Quest: a port of runtime/src/cosmetics/cosmetics_pc.cpp onto libr15's own functions
// (cosmetics_pins.h), written the way game/game.cpp writes its hooks (dlsym + vaddr cross-check, pass-through
// detours taking x0-x7, rate-limited logs, switch files). The decisions are in cosmetics_logic.h (tested).
//
// Not ported (README "Remainder"): the release chassis records (PC: a resource transform on the item list; no Quest
// resource transform exists yet) and the item card's pink text (the Quest card script has no function shaped like
// the PC one and no 0.855 grey literal: observer-only candidates here).
#include "features/cosmetics/cosmetics_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "features/cosmetics/cosmetics_logic.h"
#include "features/cosmetics/cosmetics_pins.h"
#include "features/regions/guild_row_quest.h"
#include "features/scripts/script_patches.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "log/log.h"
#include "game/switches.h"
#include "module/module.h"

namespace evr::quest::cosmetics {
namespace {

using ull = unsigned long long;

// Integer-register functions (cosmetics_pins.h: none takes a float/vector argument; SetColor takes a pointer).
struct Ret {
    uint64_t x0, x1;
};
using Fn = Ret (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
// RarityStr / AssignmentStr return a 64-byte fixed string: AAPCS64 passes its address in x8. Declaring the detour and
// the original as returning Text64 makes the compiler keep x8 for us (C++17 guaranteed elision on `return Orig(..)`).
using TextFn = Text64 (*)(uint64_t self, uint64_t item);
#define EVR_ARGS uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7
#define EVR_PASS a0, a1, a2, a3, a4, a5, a6, a7

void* volatile g_orig[kPinCount] = {};   // trampolines of hooked pins
void* g_addr[kPinCount] = {};            // resolved addresses (0 = not resolved)
std::atomic<uint64_t> g_calls[kPinCount];
void* volatile g_cardOrig[kCardPinCount] = {};
std::atomic<uint64_t> g_cardCalls[kCardPinCount];
std::atomic<bool> g_stageB{false};

constexpr uint64_t kFirst = 10, kEvery = 5000;
inline bool RateOk(uint64_t n) { return n <= kFirst || n % kEvery == 0; }

template <typename F>
F OrigOf(void* volatile* slot) {
    void* f;
    while ((f = *slot) == nullptr) {  // Install publishes the trampoline before the patch goes live
    }
    return reinterpret_cast<F>(f);
}
// A game function to CALL from stage B: its trampoline when we hooked it (so our own observer does not count it),
// else its address.
inline Fn Callable(int id) {
    void* f = g_orig[id];
    return reinterpret_cast<Fn>(f ? f : g_addr[id]);
}

// Memory reads that cannot fault: process_vm_readv on our own process.
bool SafeRead(uint64_t addr, void* out, size_t n) {
    if (addr == 0 || n == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(addr), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

std::string SafeText(const Text64& t) {
    std::string s;
    for (size_t i = 0; i < sizeof(t.s) && t.s[i]; ++i) {
        const unsigned char c = static_cast<unsigned char>(t.s[i]);
        s += (c >= 0x20 && c < 0x7f && c != '"') ? static_cast<char>(c) : '.';
    }
    return s;
}

std::mutex g_sourceMutex;
std::map<uint64_t, std::string> g_sources;
std::mutex g_tintMutex;
TintTable g_tinted;

void LogOnce(std::atomic<bool>* flag, const char* what) {
    if (!flag->exchange(true)) log::Log("cosmetics: %s", what);
}

// SUIPrimitiveID from an element id, and its unsigned index, through the game's own two functions.
uint32_t MakeId(uint32_t id) {
    uint64_t pid = 0;  // 4 bytes used (SetItemRarity reads `ldr w1, [sp, #..]` after the constructor)
    reinterpret_cast<void (*)(void*, uint32_t)>(g_addr[kPrimitiveIdCtor])(&pid, id);
    return static_cast<uint32_t>(pid);
}
uint32_t IndexOf(uint32_t pid) {
    uint64_t v = pid;
    return reinterpret_cast<uint32_t (*)(const void*)>(g_addr[kPrimitiveIdToUnsigned])(&v);
}

void Tint(uint64_t canvas, uint32_t pid) {
    {
        std::lock_guard<std::mutex> lock(g_tintMutex);
        float rgb[3];
        if (!g_tinted.Known(canvas, pid) && ElementRgb(&SafeRead, canvas, IndexOf(pid), rgb))
            g_tinted.Save(canvas, pid, rgb);
    }
    Callable(kCanvasSetColor)(canvas, pid, reinterpret_cast<uint64_t>(kStoryFrameColour), 0, 0, 0, 0, 0);
}
void Untint(uint64_t canvas, uint32_t pid) {
    float rgb[3];
    bool found;
    {
        std::lock_guard<std::mutex> lock(g_tintMutex);
        found = g_tinted.Take(canvas, pid, rgb);
    }
    if (found) Callable(kCanvasSetColor)(canvas, pid, reinterpret_cast<uint64_t>(rgb), 0, 0, 0, 0, 0);
}

// ---- detours ----

Ret DSetItemRarity(EVR_ARGS) {  // (this, CSymbol64 rarity)
    const uint64_t n = ++g_calls[kSetItemRarity];
    if (RateOk(n))
        log::Log("cosmetics: SetItemRarity #%llu this=0x%llx rarity=0x%016llx%s", (ull)n, (ull)a0, (ull)a1,
                 a1 == kStoryRarity ? " (story)" : "");
    FrameRef f;
    if (g_stageB.load(std::memory_order_relaxed)) {
        if (a1 == kStoryRarity && Frame(&SafeRead, a0, kItemCommonSprite, &f)) {
            std::memcpy(reinterpret_cast<void*>(a0 + kFrameRarity), &a1, 8);  // as the original's first store does
            const uint32_t pid = MakeId(f.id);
            Callable(kCanvasEnable)(f.canvas, pid, 1, 0, 0, 0, 0, 0);
            Callable(kCanvasSetSpriteUV)(f.canvas, pid, f.sprite, 0, 0, 0, 0, 0);
            Tint(f.canvas, pid);
            static std::atomic<bool> once{false};
            LogOnce(&once, "item frame: Story");
            return Ret{0, 0};
        }
        const Ret r = OrigOf<Fn>(&g_orig[kSetItemRarity])(EVR_PASS);
        if (Frame(&SafeRead, a0, kItemCommonSprite, &f)) Untint(f.canvas, MakeId(f.id));
        return r;
    }
    return OrigOf<Fn>(&g_orig[kSetItemRarity])(EVR_PASS);
}

Ret DSetSelectedRarity(EVR_ARGS) {  // (this, CSymbol64 item)
    const uint64_t n = ++g_calls[kSetSelectedRarity];
    if (RateOk(n)) log::Log("cosmetics: SetSelectedRarity #%llu this=0x%llx item=0x%016llx", (ull)n, (ull)a0, (ull)a1);
    if (!g_stageB.load(std::memory_order_relaxed)) return OrigOf<Fn>(&g_orig[kSetSelectedRarity])(EVR_PASS);
    const Ret ref = Callable(kFindItem)(a1, 0, 0, 0, 0, 0, 0, 0);  // x0 obj, x1 index (Quest SetRarity's own use)
    bool valid = false;
    uint64_t vtable = 0, validFn = 0;
    if (ref.x0 != 0 && ReadAt(&SafeRead, ref.x0, &vtable) && ReadAt(&SafeRead, vtable + kValidVtableSlot, &validFn) &&
        validFn != 0)
        valid = reinterpret_cast<int (*)(uint64_t, uint32_t)>(validFn)(ref.x0, static_cast<uint32_t>(ref.x1)) != 0;
    const uint64_t rarity = SelectedRarity(&SafeRead, ref.x0, static_cast<uint32_t>(ref.x1), valid);
    FrameRef f;
    if (rarity == kStoryRarity && Frame(&SafeRead, a0, kSelectedCommonSprite, &f)) {
        const uint32_t pid = MakeId(f.id);
        Callable(kCanvasSetSpriteUV)(f.canvas, pid, f.sprite, 0, 0, 0, 0, 0);
        Tint(f.canvas, pid);
        static std::atomic<bool> once{false};
        LogOnce(&once, "selected frame: Story");
        return Ret{0, 0};
    }
    const Ret r = OrigOf<Fn>(&g_orig[kSetSelectedRarity])(EVR_PASS);
    if (Frame(&SafeRead, a0, kSelectedCommonSprite, &f)) Untint(f.canvas, MakeId(f.id));
    return r;
}

Text64 DRarityStr(uint64_t self, uint64_t item) {  // x8 = result, x0 this, w1 item
    const uint64_t n = ++g_calls[kRarityStr];
    const uint16_t it = static_cast<uint16_t>(item);
    if (g_stageB.load(std::memory_order_relaxed)) {
        if (const char* label = StoryLabelFor(&SafeRead, self, it)) {
            Text64 t;
            WriteText(&t, label, std::strlen(label));
            if (RateOk(n)) log::Log("cosmetics: RarityStr #%llu item=%u -> \"%s\" (ours)", (ull)n, it, t.s);
            return t;
        }
    }
    Text64 t = OrigOf<TextFn>(&g_orig[kRarityStr])(self, item);
    if (RateOk(n)) {
        uint64_t rarity = 0;
        const bool have = BoothField(&SafeRead, self, it, kFieldRarity, &rarity);
        log::Log("cosmetics: RarityStr #%llu this=0x%llx item=%u -> \"%s\" record-rarity=%s0x%016llx", (ull)n,
                 (ull)self, it, SafeText(t).c_str(), have ? "" : "(unreadable)", (ull)rarity);
    }
    return t;
}

Text64 DAssignmentStr(uint64_t self, uint64_t item) {
    const uint64_t n = ++g_calls[kAssignmentStr];
    const uint16_t it = static_cast<uint16_t>(item);
    Text64 t = OrigOf<TextFn>(&g_orig[kAssignmentStr])(self, item);
    bool ours = false;
    if (g_stageB.load(std::memory_order_relaxed)) {
        std::string line;
        bool have;
        {
            std::lock_guard<std::mutex> lock(g_sourceMutex);
            have = SourceLineFor(&SafeRead, self, it, g_sources, &line);
        }
        if (have) WriteText(&t, line.data(), line.size()), ours = true;
    }
    if (RateOk(n)) {
        uint64_t sym = 0;
        BoothField(&SafeRead, self, it, kFieldSymbol, &sym);
        log::Log("cosmetics: AssignmentStr #%llu this=0x%llx item=%u symbol=0x%016llx -> \"%s\"%s", (ull)n, (ull)self,
                 it, (ull)sym, SafeText(t).c_str(), ours ? " (ours)" : "");
    }
    return t;
}

Ret DSetColor(EVR_ARGS) {  // (canvas, SUIPrimitiveID, const float rgb[3])
    const uint64_t n = ++g_calls[kCanvasSetColor];
    if (RateOk(n)) {
        float rgb[3] = {-1, -1, -1};
        SafeRead(a2, rgb, sizeof(rgb));
        log::Log("cosmetics: SetColor #%llu canvas=0x%llx id=%u rgb=%.3f,%.3f,%.3f", (ull)n, (ull)a0, (unsigned)a1,
                 rgb[0], rgb[1], rgb[2]);
    }
    return OrigOf<Fn>(&g_orig[kCanvasSetColor])(EVR_PASS);
}
Ret DEnable(EVR_ARGS) {  // (canvas, SUIPrimitiveID, u32 on)
    const uint64_t n = ++g_calls[kCanvasEnable];
    if (RateOk(n)) log::Log("cosmetics: Enable #%llu canvas=0x%llx id=%u on=%u", (ull)n, (ull)a0, (unsigned)a1, (unsigned)a2);
    a2 = evr::quest::regions::FilterEnable(a0, a1, a2);
    return OrigOf<Fn>(&g_orig[kCanvasEnable])(EVR_PASS);
}
Ret DSetSpriteUV(EVR_ARGS) {  // (canvas, SUIPrimitiveID, CSymbol64 sprite)
    const uint64_t n = ++g_calls[kCanvasSetSpriteUV];
    if (RateOk(n))
        log::Log("cosmetics: SetSpriteUV #%llu canvas=0x%llx id=%u sprite=0x%016llx", (ull)n, (ull)a0, (unsigned)a1,
                 (ull)a2);
    return OrigOf<Fn>(&g_orig[kCanvasSetSpriteUV])(EVR_PASS);
}
Ret DFindItem(EVR_ARGS) {  // (CSymbol64 item) -> x0 obj, x1 index
    const uint64_t n = ++g_calls[kFindItem];
    const Ret r = OrigOf<Fn>(&g_orig[kFindItem])(EVR_PASS);
    if (RateOk(n))
        log::Log("cosmetics: FindItem #%llu item=0x%016llx -> obj=0x%llx index=%u", (ull)n, (ull)a0, (ull)r.x0,
                 (unsigned)r.x1);
    return r;
}

Ret DCardGet(EVR_ARGS) {  // (node, output symbol, kind, out*)
    const uint64_t n = ++g_cardCalls[kCardRewardItemGet];
    const Ret r = OrigOf<Fn>(&g_cardOrig[kCardRewardItemGet])(EVR_PASS);
    if (RateOk(n)) {
        uint64_t v = 0;
        SafeRead(a3, &v, 8);
        log::Log("cosmetics: card RewardItemGet #%llu node=0x%llx output=0x%016llx kind=%d out=0x%016llx", (ull)n,
                 (ull)a0, (ull)a1, (int)a2, (ull)v);
    }
    return r;
}
// The rarity the card's text colour is picked by; Story has no colour of its own and gets the grey default (PC CardGetHook).
void* volatile g_cardRarity = nullptr;
thread_local uint64_t t_cardRarity = 0;
uint64_t DCardRarity(void* thread, int64_t otherwise, float dt) {
    return t_cardRarity = reinterpret_cast<uint64_t (*)(void*, int64_t, float)>(g_cardRarity)(thread, otherwise, dt);
}

Ret DCardSetColor(EVR_ARGS) {  // (node, EXECUTION_THREAD&)
    const uint64_t n = ++g_cardCalls[kCardSetColorNode];
    if (t_cardRarity == kStoryRarity) {
        static guard::Site site("CardSetColor");
        uint32_t rgb[3] = {};
        if (guard::Read(site, a0 + kCardNodeColour, rgb, sizeof rgb) && IsCardGrey(rgb)) {
            std::memcpy(reinterpret_cast<void*>(a0 + kCardNodeColour), kStoryFrameColour, sizeof kStoryFrameColour);
            t_cardRarity = 0;
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) log::Log("cosmetics: item card: Story text coloured");
        }
    }
    if (RateOk(n)) log::Log("cosmetics: card SetColorNode #%llu node=0x%llx thread=0x%llx", (ull)n, (ull)a0, (ull)a1);
    return OrigOf<Fn>(&g_cardOrig[kCardSetColorNode])(EVR_PASS);
}

void* const kDetours[kPinCount] = {reinterpret_cast<void*>(DSetItemRarity), reinterpret_cast<void*>(DSetSelectedRarity),
                                   reinterpret_cast<void*>(DRarityStr),     reinterpret_cast<void*>(DAssignmentStr),
                                   reinterpret_cast<void*>(DSetColor),      reinterpret_cast<void*>(DEnable),
                                   reinterpret_cast<void*>(DSetSpriteUV),   reinterpret_cast<void*>(DFindItem),
                                   nullptr,                                 nullptr};
void* const kCardDetours[kCardPinCount] = {reinterpret_cast<void*>(DCardGet), reinterpret_cast<void*>(DCardSetColor)};

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// dlsym(name) must equal bias + vaddr (game.cpp's rule).
void* Resolve(void* h, uint64_t bias, const Pin& p) {
    dlerror();
    void* a = dlsym(h, p.mangled);
    if (!a) {
        const char* e = dlerror();
        log::Log("cosmetics: symbol %s NOT FOUND (%s)", p.label, e ? e : "?");
        return nullptr;
    }
    if (reinterpret_cast<uint64_t>(a) != bias + p.vaddr) {
        log::Log("cosmetics: symbol %s at 0x%llx but the table says +0x%llx: pin not used", p.label,
                 (ull)reinterpret_cast<uint64_t>(a), (ull)p.vaddr);
        return nullptr;
    }
    return a;
}

bool HookOne(void* at, void* detour, void* volatile* slot, const Pin& p, const std::string& root, const char* where) {
    if (FileExists(root + "/evr-nohook-" + p.label)) {
        log::Log("cosmetics: hook %s skipped (evr-nohook-%s present)", p.label, p.label);
        return false;
    }
    const hook::Result r = hook::Install(at, detour, const_cast<void**>(slot));
    if (!r.ok) {
        log::Log("cosmetics: hook %s refused: %s", p.label, r.reason.c_str());
        return false;
    }
    hook::Info inf;
    hook::GetInfo(at, &inf);
    log::Log("cosmetics: hook %s ok at %s+0x%llx (%s)", p.label, where, (ull)p.vaddr, inf.near ? "near" : "far");
    return true;
}

// The card script loads later (PC: CardWorker). Wait for it (30 min at most), check its md5, pin it with a
// NOLOAD dlopen that is never closed (so the hooks never outlive it), and install the two observers.
void CardWorker(std::string root) {
    module::Module m;
    bool have = false;
    for (int k = 0; k < 2 * 60 * 30 && !(have = module::Find(kCardScript, &m)); ++k) usleep(500000);
    if (!have) return log::Log("cosmetics: card script %s not loaded within 30 min: no card observers", kCardScript);
    module::Identity id;
    std::string why;
    if (!module::Identify(m, &id, &why) || id.md5 != kCardScriptMd5)
        return log::Log("cosmetics: card script md5=%s (want %s)%s: no card observers", id.md5.c_str(), kCardScriptMd5,
                        why.empty() ? "" : why.c_str());
    void* h = dlopen(m.path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (!h) h = dlopen(kCardScript, RTLD_NOW | RTLD_NOLOAD);
    if (!h) return log::Log("cosmetics: card script: no handle; no card observers");
    int n = 0;
    for (int i = 0; i < kCardPinCount; ++i)
        if (void* a = Resolve(h, m.bias, kCardPins[i].pin))
            n += HookOne(a, kCardDetours[i], &g_cardOrig[i], kCardPins[i].pin, root, "card");
    log::Log("cosmetics: card hooks %d/%d", n, static_cast<int>(kCardPinCount));
    if (!g_stageB || g_cardOrig[kCardSetColorNode] == nullptr || !scriptpatches::On()) return;
    // Not exported, so by address: the md5 above is the check.
    const hook::Result r = hook::Install(reinterpret_cast<void*>(m.bias + kCardRarityVaddr),
                                         reinterpret_cast<void*>(DCardRarity), const_cast<void**>(&g_cardRarity));
    log::Log("cosmetics: card text colour %s%s", r.ok ? "on" : "refused: ", r.reason.c_str());
}

}  // namespace

void SetSourceLines(std::map<uint64_t, std::string> lines) {
    std::lock_guard<std::mutex> lock(g_sourceMutex);
    g_sources = std::move(lines);
}

int Install(void* libr15, uint64_t bias, const std::string& root) {
    if (FileExists(root + "/evr-off-cosmetics")) {
        log::Log("cosmetics: off by file (evr-off-cosmetics)");
        return 0;
    }
    int found = 0;
    for (int i = 0; i < kPinCount; ++i) found += (g_addr[i] = Resolve(libr15, bias, kPins[i].pin)) != nullptr;
    log::Log("cosmetics: symbols %d/%d", found, static_cast<int>(kPinCount));

    // Stage B: by default since 2026-12-21 (game/switches.h), and only when every pin it acts through resolved with confidence name + signature.
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "cosmetics");
    const std::string swText = evr::quest::switches::StageText("cosmetics", sw);
    bool wantB = sw.stageB, canB = true;
    for (int i = 0; i < kPinCount; ++i) {
        if (kPins[i].confidence != Confidence::kNameSignature) {
            if (wantB) log::Log("cosmetics: %s is below name+signature: observer only, stage B does not act through it",
                                kPins[i].pin.label);
            if (!kPins[i].hook) canB = false;
        } else if (!g_addr[i]) {
            canB = false;
        }
    }
    int installed = 0, wanted = 0;
    for (int i = 0; i < kPinCount; ++i) {
        if (!kPins[i].hook || !g_addr[i]) continue;
        ++wanted;
        if (HookOne(g_addr[i], kDetours[i], &g_orig[i], kPins[i].pin, root, "libr15")) ++installed;
        else if (i <= kAssignmentStr) canB = false;  // a frame/label function not hooked: no stage B
    }
    log::Log("cosmetics: stage A hooks %d/%d installed", installed, wanted);
    if (wantB && canB) {
        g_stageB = true;
        log::Log("cosmetics: stage %s: Story frames, label, source lines", swText.c_str());
    } else if (wantB) {
        log::Log("cosmetics: stage A (switch says %s, but a pin it needs did not resolve or hook)", swText.c_str());
    } else {
        log::Log("cosmetics: stage %s", swText.c_str());
    }
    std::thread(CardWorker, root).detach();
    return installed;
}

}  // namespace evr::quest::cosmetics
