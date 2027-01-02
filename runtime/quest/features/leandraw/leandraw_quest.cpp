#include "features/leandraw/leandraw_quest.h"

#include "features/arena/in_arena.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::leandraw {
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr const char* kName = "_ZNK10NRadEngine10CGDrawData6RenderERNS_15SGThreadContextEjj";
constexpr u64 kAt = 0x1836d34, kSize = 0x458, kCode = 0x9af65e8b8bfda026ull;  // the function and the FNV-1a of its code
// What it calls, through the same jump table as Echo's own code, so a hook on one of them still sees each call.
constexpr u64 kBase = 0xee06b0, kMap = 0xefc130, kCopy = 0xf0cc90, kRenderPS = 0xf3fea0;
constexpr u64 kVkTable = 0x370f360, kBlendConstants = 0x368;
constexpr u64 kCommands = 0x18, kWhich = 0x260, kChanged = 0x262, kInputs = 0x38, kInputSize = 0x38;  // SGThreadContext

u64 g_bias = 0;
void* g_echo = nullptr;

template <class T>
T& At(void* base, u64 offset) {
    return *reinterpret_cast<T*>(static_cast<u8*>(base) + offset);
}
template <class F>
F* Fn(u64 rva) {
    return reinterpret_cast<F*>(g_bias + rva);
}

bool SameCode(u64 bias) {
    u64 h = 0xcbf29ce484222325ull;
    for (u64 i = 0; i < kSize; ++i) h = (h ^ *reinterpret_cast<const u8*>(bias + kAt + i)) * 0x100000001b3ull;
    return h == kCode;
}

void DRender(void* draw, void* context, u32 view, u32 uniforms) {
    if (arena::Here()) return reinterpret_cast<void (*)(void*, void*, u32, u32)>(g_echo)(draw, context, view, uniforms);
    Render(draw, context, view, uniforms);
}

}  // namespace

void Render(void* draw, void* context, u32 view, u32 uniforms) {
    Fn<void(void*, void*)>(kBase)(draw, context);
    if (At<u32>(draw, 0x3f0) != ~0u) {  // it has a blend mode
        const float ones[4] = {1, 1, 1, 1};
        void* const table = *Fn<void*>(kVkTable);
        At<void (*)(void*, const float*)>(table, kBlendConstants)(At<void*>(context, kCommands + At<u8>(context, kWhich) * 8), ones);
    }
    if (const u32 bytes = At<u32>(draw, 0x4c8); bytes != 0) {  // constants of its own
        if (At<u32>(draw, 0x4cc) != 0) {
            void* const from = At<void*>(draw, 0x4c0);
            Fn<void(void*, const void*, u64)>(kCopy)(Fn<void*(void*)>(kMap)(static_cast<u8*>(draw) + 0x410), from, bytes);
        }
        if (const u64 buffer = At<u64>(At<void*>(draw, 0x438), 0x28); buffer != 0) {
            const u64 offset = (At<u8>(draw, 0x4af) & 0x40) != 0 ? At<u64>(draw, 0x488 + At<u8>(draw, 0x4ae) * 8) : At<u32>(draw, 0x4b4);
            const u32 slot = At<u8>(draw, 0x4b1), range = At<u32>(draw, 0x4a8) * At<u16>(draw, 0x4ac);
            u8* const input = static_cast<u8*>(context) + kInputs + slot * kInputSize;
            At<u64>(input, 0x28) = buffer;
            At<u64>(input, 0) = range, At<u64>(input, 8) = offset, At<u64>(input, 0x10) = offset;
            At<u32>(input, 0x18) = 8, At<u32>(input, 0x1c) = slot;
            At<u16>(context, kChanged) = 0;
        }
    }
    Fn<void(void*, void*, u32, u32)>(kRenderPS)(draw, context, view, uniforms);
}

bool SetForTest(u64 bias) {
    g_bias = bias;
    return SameCode(bias);
}

void Install(void*, u64 bias, const std::string& root) {
    if (!switches::Decide(root, "leandraw").stageB) return log::Log("leandraw: off (evr-off-leandraw or evr-look-leandraw)");
    if (!SameCode(bias)) return log::Log("leandraw: off: the game's code differs");
    g_bias = bias;
    g_echo = reinterpret_cast<void*>(bias + kAt);  // before the hook: another thread may draw at once
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", kName, reinterpret_cast<void*>(&DRender), &before);
    if (!r.ok) return log::Log("leandraw: off: %s", r.reason.c_str());
    if (before != g_echo) {  // somebody else's hook would no longer run
        hook::UnhookImport("libr15.so", kName);
        return log::Log("leandraw: off: another hook is on this function");
    }
    log::Log("leandraw: on");
}

}  // namespace evr::quest::leandraw
