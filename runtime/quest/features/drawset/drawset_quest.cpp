#include "features/drawset/drawset_quest.h"

#include <dlfcn.h>

#include <atomic>
#include <cstdlib>
#include <cstring>

#include "features/arena/in_arena.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::drawset {
namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr const char* kMakeName = "_ZN10NRadEngine18CGDescriptorSetRefC2EPNS_15CGDescriptorSetE";
constexpr const char* kDropName = "_ZN10NRadEngine18CGDescriptorSetRefD2Ev";
constexpr const char* kGetName =
    "_ZN10NRadEngine12CGStateCache16GetDescriptorSetEP23VkDescriptorSetLayout_TNS_10CArrayViewINS_18SGCachedStateInputELy0EEERNS_18CGDescriptorSetRefE";

// CGDrawData::RenderPS: where the three calls on its own reference return to, and code that must stand there.
constexpr u64 kMadeAt = 0x18373e0, kGotAt = 0x18373fc, kDroppedAt = 0x1837a1c;
constexpr struct {
    u64 at;
    u32 code;
} kCode[] = {{0x18373d4, 0x910023e0},   // add x0, sp, #0x8   the reference
             {0x18373d8, 0xaa1f03e1},   // mov x1, xzr        made empty
             {0x18373ec, 0x9100e262},   // add x2, x19, #0x38 the context's inputs
             {0x18373f0, 0x910023e4},   // add x4, sp, #0x8
             {0x18373f4, 0x52800103},   // mov w3, #0x8       eight of them
             {0x1837a14, 0x910023e0}};  // add x0, sp, #0x8
constexpr u64 kGraphicsSlot = 0x370f360, kFrame = 0xb70;  // the frame's number, one up in CGS::EndFrame

// CGDescriptorSetRef: the set, then two tables of offsets (their data first, their count at 0x30), then the key's hash.
constexpr u64 kFirst = 0x8, kSecond = 0x40, kRoom = 0x8, kSize = 0x30, kHash = 0x78, kRefSize = 0x80;
constexpr u64 kSetCount = 0x1c, kSetUsed = 0x28, kSetFree = 0x30;  // CGDescriptorSet; Used: the frame it was last drawn with
constexpr u64 kOurs = 0x7e55e7d0e5e7ca11ull;      // stands where the hash does while a reference is ours
static_assert(kFirst + kRoom + kInputs * 4 <= kFirst + kSize && kSecond + kSize < kHash);

// What a thread asked for in the last frames. A draw's place is its key's hash, two sets to a place.
constexpr u32 kPlaces = 512, kWays = 2;
struct Known {
    u64 hash, frame;
    void *cache, *layout, *set;
    Input in[kInputs];
};
struct Memo {
    Known* known;  // kPlaces * kWays, made at the first draw and kept: the threads that draw live as long as the game
    Known* last;   // the draw before often asks for the same
    u64 frame, draws, reused;
};
thread_local Memo t_memo;

Calls g_call;
u64 g_bias = 0;
std::atomic<bool> g_on{false};
std::atomic<u64> g_draws{0}, g_reused{0}, g_wrong{0}, g_told{0};

template <class T>
T& At(void* base, u64 offset) {
    return *reinterpret_cast<T*>(static_cast<u8*>(base) + offset);
}

// As the game's own (CGDescriptorSetRef's constructor, CGDescriptorSet::Release): the last one out marks the set free.
void Hold(void* set) {
    __atomic_fetch_add(&At<u32>(set, kSetCount), 1, __ATOMIC_ACQ_REL);
    u64 free = 1;
    __atomic_compare_exchange_n(&At<u64>(set, kSetFree), &free, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
void Release(void* set) {
    if (__atomic_sub_fetch(&At<u32>(set, kSetCount), 1, __ATOMIC_ACQ_REL) == 0) __atomic_store_n(&At<u64>(set, kSetFree), 1, __ATOMIC_RELEASE);
}

void Tell(u64 frame) {
    u64 told = g_told.load(std::memory_order_relaxed);
    if (told == 0) return void(g_told.compare_exchange_strong(told, frame));
    static std::atomic<u64> every{900};  // soon once, then about every two minutes
    if (frame - told < every.load(std::memory_order_relaxed) || !g_told.compare_exchange_strong(told, frame)) return;
    every.store(9000);
    const u64 draws = g_draws.exchange(0), reused = g_reused.exchange(0), frames = frame - told;
    if (draws != 0)
        log::Log("drawset: %llu draws a frame, %llu of them with a set known here (%llu frames)", static_cast<unsigned long long>(draws / frames),
                 static_cast<unsigned long long>(reused / frames), static_cast<unsigned long long>(frames));
}

void Differs() {
    g_wrong.fetch_add(1);
    if (g_on.exchange(false)) log::Log("drawset: off: the game's offsets are not the ones worked out here");
}

u64 Hash(const void* layout, const Input* in) {
    u64 h = reinterpret_cast<u64>(layout);
    const auto mix = [&h](u64 v) { h = (h ^ v) * 0x9e3779b97f4a7c15ull, h ^= h >> 32; };
    for (std::size_t i = 0; i < kInputs; ++i) {
        mix(in[i].handle), mix(in[i].resource), mix(in[i].type ^ in[i].more << 32);
        if (static_cast<u32>(in[i].type) != 8) mix(in[i].offset), mix(in[i].offset2);
    }
    return h;
}

// InvalidateDescriptorSets (once a frame) drops a set nobody holds after six frames without a draw. One drawn with here at most three
// frames ago is there still, and carries that frame or a later one.
bool Lives(const Known& k, u64 frame) {
    if (k.frame == frame) return true;
    const u64 used = __atomic_load_n(&At<u64>(k.set, kSetUsed), __ATOMIC_ACQUIRE);
    return frame - k.frame <= kKeep && used >= k.frame && used <= frame;
}

const u64* Frame() { return reinterpret_cast<const u64*>(*reinterpret_cast<const u64*>(g_bias + kGraphicsSlot) + kFrame); }
u64 From(void* back) { return reinterpret_cast<u64>(back) - g_bias; }

void DMake(void* ref, void* set) {
    if (From(__builtin_return_address(0)) == kMadeAt && g_on.load(std::memory_order_relaxed)) return Make(ref);
    g_call.make(ref, set);
}
void DDrop(void* ref) {
    if (From(__builtin_return_address(0)) == kDroppedAt) return Drop(ref);
    g_call.drop(ref);
}
void DGet(void* cache, void* layout, const Input* in, std::size_t n, void* ref) {
    if (From(__builtin_return_address(0)) == kGotAt) return Get(cache, layout, in, n, ref);
    g_call.get(cache, layout, in, n, ref);
}

}  // namespace

bool SameKey(const Input* a, const Input* b) {
    u64 differs = 0;
    for (std::size_t i = 0; i < kInputs && differs == 0; ++i) {
        differs = (a[i].handle ^ b[i].handle) | (a[i].type ^ b[i].type) | (a[i].more ^ b[i].more) | (a[i].resource ^ b[i].resource) | (a[i].last ^ b[i].last);
        if (static_cast<u32>(a[i].type) != 8) differs |= (a[i].offset ^ b[i].offset) | (a[i].offset2 ^ b[i].offset2);
    }
    return differs == 0;
}

u32 Offsets(const Input* in, std::size_t n, u32* first, u32* second) {
    u32 count = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (static_cast<u32>(in[i].type) != 8) continue;
        first[count] = in[i].resource != 0 ? static_cast<u32>(in[i].offset) : 0;
        second[count] = in[i].resource != 0 ? static_cast<u32>(in[i].offset2) : 0;
        ++count;
    }
    return count;
}

void Make(void* ref) {
    if (arena::Here()) return g_call.make(ref, nullptr);  // not marked as ours, so the other two calls are the game's as well
    At<void*>(ref, 0) = nullptr;
    At<void*>(ref, kFirst) = &At<u32>(ref, kFirst + kRoom), At<u64>(ref, kFirst + kSize) = 0;
    At<void*>(ref, kSecond) = &At<u32>(ref, kSecond + kRoom), At<u64>(ref, kSecond + kSize) = 0;
    At<u64>(ref, kHash) = kOurs;
}

void Drop(void* ref) {
    if (At<u64>(ref, kHash) != kOurs) return g_call.drop(ref);
    if (void* set = At<void*>(ref, 0)) Release(set);
}

void Get(void* cache, void* layout, const Input* in, std::size_t n, void* ref) {
    if (n != kInputs || At<u64>(ref, kHash) != kOurs) return g_call.get(cache, layout, in, n, ref);  // n: checked at install
    Memo& m = t_memo;
    const u64 frame = *g_call.frame();
    if (m.frame != frame) {
        g_draws.fetch_add(m.draws, std::memory_order_relaxed), g_reused.fetch_add(m.reused, std::memory_order_relaxed);
        m.draws = m.reused = 0, m.frame = frame;
        Tell(frame);
    }
    ++m.draws;
    u32 *first = &At<u32>(ref, kFirst + kRoom), *second = &At<u32>(ref, kSecond + kRoom);
    const u32 count = Offsets(in, n, first, second);
    At<u64>(ref, kFirst + kSize) = At<u64>(ref, kSecond + kSize) = count;
    if (m.known == nullptr) m.known = static_cast<Known*>(std::calloc(kPlaces * kWays, sizeof(Known)));
    const auto use = [&](Known& k) {
        k.frame = frame, m.last = &k, ++m.reused;
        Hold(k.set);
        At<void*>(ref, 0) = k.set;
    };
    if (Known* k = m.last; k != nullptr && k->frame == frame && k->cache == cache && k->layout == layout && SameKey(k->in, in)) return use(*k);
    const u64 hash = Hash(layout, in);
    Known* const place = m.known != nullptr ? m.known + (hash >> 20) % kPlaces * kWays : nullptr;
    for (u32 i = 0; place != nullptr && i < kWays; ++i) {
        Known& k = place[i];
        if (k.set == nullptr || k.hash != hash || k.cache != cache || k.layout != layout || !Lives(k, frame) || !SameKey(k.in, in)) continue;
        return use(k);
    }
    alignas(16) u8 whole[kRefSize];
    g_call.make(whole, nullptr);
    g_call.get(cache, layout, in, n, whole);
    void* set = At<void*>(whole, 0);
    if (set != nullptr) {
        const u64 a = At<u64>(whole, kFirst + kSize), b = At<u64>(whole, kSecond + kSize);
        if (a != count || b != count || std::memcmp(At<void*>(whole, kFirst), first, count * 4) != 0 || std::memcmp(At<void*>(whole, kSecond), second, count * 4) != 0) {
            Differs();
            if (a <= kInputs && b <= kInputs) {  // never more than one for each input
                std::memcpy(first, At<void*>(whole, kFirst), a * 4), std::memcpy(second, At<void*>(whole, kSecond), b * 4);
                At<u64>(ref, kFirst + kSize) = a, At<u64>(ref, kSecond + kSize) = b;
            }
        } else if (place != nullptr) {
            Known& k = place[place[1].frame < place[0].frame];  // the one unused for longer
            m.last = &k;
            k.hash = hash, k.frame = frame, k.cache = cache, k.layout = layout, k.set = set;
            std::memcpy(k.in, in, sizeof k.in);
        }
        Hold(set);
        At<void*>(ref, 0) = set;
    }
    g_call.drop(whole);
}

void SetForTest(const Calls& calls) {
    g_call = calls;
    std::free(t_memo.known);
    t_memo = {};
    g_draws = g_reused = g_wrong = g_told = 0;
}
Counts CountsForTest() { return {g_draws + t_memo.draws, g_reused + t_memo.reused, g_wrong}; }

void Install(void* lib, u64 bias, const std::string& root) {
    if (!switches::Decide(root, "drawset").stageB) return log::Log("drawset: off (evr-off-drawset or evr-look-drawset)");
    for (const auto& c : kCode)
        if (*reinterpret_cast<const u32*>(bias + c.at) != c.code) return log::Log("drawset: off: the game's code differs");
    g_bias = bias;
    g_call.make = reinterpret_cast<decltype(g_call.make)>(dlsym(lib, kMakeName));
    g_call.drop = reinterpret_cast<decltype(g_call.drop)>(dlsym(lib, kDropName));
    g_call.get = reinterpret_cast<decltype(g_call.get)>(dlsym(lib, kGetName));
    g_call.frame = &Frame;
    if (g_call.make == nullptr || g_call.drop == nullptr || g_call.get == nullptr) return log::Log("drawset: off: a function is missing");
    // Until g_on the detours pass every call on, so a part of them changes nothing. A reference is ours by its mark, not by g_on.
    const struct {
        const char* name;
        void* ours;
        void** next;
    } hooks[] = {{kDropName, reinterpret_cast<void*>(&DDrop), reinterpret_cast<void**>(&g_call.drop)},
                 {kGetName, reinterpret_cast<void*>(&DGet), reinterpret_cast<void**>(&g_call.get)},
                 {kMakeName, reinterpret_cast<void*>(&DMake), reinterpret_cast<void**>(&g_call.make)}};
    for (const auto& h : hooks) {
        void* before = nullptr;
        const hook::Result r = hook::HookImport("libr15.so", h.name, h.ours, &before);
        if (!r.ok) return log::Log("drawset: off: %s", r.reason.c_str());
        *h.next = before;
    }
    g_on.store(true, std::memory_order_release);
    log::Log("drawset: on: a set asked for in the last frames is not looked up again");
}

}  // namespace evr::quest::drawset
