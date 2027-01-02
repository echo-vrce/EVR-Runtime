// Random draws through CGDrawData::Render of a real libr15.so and through features/leandraw: the same calls with the same values, and the
// same memory afterwards. Not part of run_device.sh: the library is the game's. ./real_lean FOLDER, which holds libr15.so and what it needs.
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <vector>

#include "features/arena/in_arena.h"
#include "features/leandraw/leandraw_quest.h"
#include "hook/import_hook.h"

namespace {
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
template <class T>
T& At(void* p, u64 at) { return *reinterpret_cast<T*>(static_cast<u8*>(p) + at); }

constexpr u64 kDraw = 0x800, kContext = 0x1000, kMapped = 0x100;  // input slots below 48 lie inside the context
std::vector<u64> said;
bool listening = true;
u8 mapped[kMapped];
u64 Sum(const void* p, u64 n) {
    u64 h = 0xcbf29ce484222325ull;
    for (u64 i = 0; i < n; ++i) h = (h ^ static_cast<const u8*>(p)[i]) * 0x100000001b3ull;
    return h;
}
void PS(void* draw, void* ctx, u32 a, u32 b) {
    if (listening) said.insert(said.end(), {1, reinterpret_cast<u64>(draw), reinterpret_cast<u64>(ctx), a, b, Sum(ctx, kContext), Sum(mapped, kMapped)});
}
void* Map(void* buffer) {
    if (listening) said.insert(said.end(), {2, reinterpret_cast<u64>(buffer)});
    return mapped;
}
void Blend(void* commands, const float* c) {
    if (listening) said.insert(said.end(), {3, reinterpret_cast<u64>(commands), Sum(c, 16)});
}

struct Scene {  // one draw and all it points to
    std::vector<u8> draw = std::vector<u8>(kDraw);
    std::vector<std::vector<u8>> more;
    u64 Block(std::size_t n) { return more.emplace_back(n), reinterpret_cast<u64>(more.back().data()); }
};
Scene Make(std::mt19937& rnd, bool full) {
    Scene s;
    s.more.reserve(4096);
    for (auto& b : s.draw) b = static_cast<u8>(rnd());
    void* d = s.draw.data();
    const auto some = [&](int one) { return full || rnd() % one != 0; };
    const auto list = [&](u64* at, u64* count) {  // pointers to inputs of 0x50 bytes, some empty
        const u32 n = full ? 8 : rnd() % 4 == 0 ? 0 : rnd() % 129;
        *at = s.Block(8 * n + 8), *count = n;
        for (u32 i = 0; i < n; ++i) {
            const u64 in = rnd() % 3 == 0 ? 0 : s.Block(0x50);
            if (in != 0) for (int k = 0; k < 0x50; ++k) reinterpret_cast<u8*>(in)[k] = static_cast<u8>(rnd());
            reinterpret_cast<u64*>(*at)[i] = in;
        }
    };
    list(&At<u64>(d, 0x320), &At<u64>(d, 0x328));
    list(&At<u64>(d, 0x390), &At<u64>(d, 0x398));
    for (u64 at : {0x3f8, 0x400, 0x408}) {
        const u64 state = some(3) ? s.Block(0x20) : 0;
        if (state != 0) list(reinterpret_cast<u64*>(state + 8), reinterpret_cast<u64*>(state + 16));
        At<u64>(d, at) = state;
    }
    At<u64>(d, 0x3c8) = some(2);
    At<u32>(d, 0x3f0) = some(2) ? rnd() % 9 : ~0u;
    // One buffer with its view, as they lie from `at` on: the pointer to the resource first.
    const auto view = [&](void* p, u64 resource) {
        At<u64>(p, 0) = resource;
        At<u8>(p, 0x76) = rnd() % 3, At<u8>(p, 0x79) = rnd() % 48;
    };
    const auto resource = [&] { const u64 r = s.Block(0x30); return At<u64>(reinterpret_cast<void*>(r), 0x28) = some(4) ? rnd() | 1 : 0, r; };
    const u32 parts = rnd() % 4, shared = rnd() % 6;
    At<u8>(d, 0x303) = parts, At<u8>(d, 0x302) = shared;
    for (u32 i = 0; i < parts; ++i) view(&s.draw[0x28 + i * 0xb0], resource());
    for (u32 i = 0; i < shared; ++i) {
        const u64 b = s.Block(0xb0);
        for (int k = 0; k < 0xb0; ++k) reinterpret_cast<u8*>(b)[k] = static_cast<u8>(rnd());
        view(reinterpret_cast<u8*>(b) + 0x28, resource());
        At<u64>(d, 0x2c0 + i * 8) = b;
    }
    const u32 bytes = some(4) ? rnd() % kMapped + 1 : 0;
    At<u32>(d, 0x4c8) = bytes, At<u32>(d, 0x4cc) = rnd() % 2;
    const u64 constants = s.Block(kMapped);
    for (u64 k = 0; k < kMapped; ++k) reinterpret_cast<u8*>(constants)[k] = static_cast<u8>(rnd());
    At<u64>(d, 0x4c0) = constants;
    view(&s.draw[0x438], resource());
    return s;
}
double Now() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    for (const char* name : {"libc++_shared.so", "libopenxr_loader.so", "libvrapi.so", "libovrplatformloader.so", "libdeviceconfigclient-jni.so"})
        if (dlopen((dir + "/" + name).c_str(), RTLD_NOW | RTLD_GLOBAL) == nullptr) std::printf("%s: %s\n", name, dlerror());
    void* lib = dlopen((dir + "/libr15.so").c_str(), RTLD_NOW);
    if (lib == nullptr) return std::printf("%s\n", dlerror()), 2;
    using Draw = void (*)(void*, void*, u32, u32);
    const auto echo = reinterpret_cast<Draw>(dlsym(lib, "_ZNK10NRadEngine10CGDrawData6RenderERNS_15SGThreadContextEjj"));
    const u64 bias = reinterpret_cast<u64>(echo) - 0x1836d34;
    if (!evr::quest::leandraw::SetForTest(bias)) return std::printf("not the code this was read from\n"), 2;
    void* before = nullptr;
    for (const auto& [name, ours] : {std::pair{"_ZNK10NRadEngine10CGDrawData8RenderPSERNS_15SGThreadContextEjj", reinterpret_cast<void*>(&PS)},
                                     std::pair{"_ZN10NRadEngine8CGBuffer3MapEv", reinterpret_cast<void*>(&Map)}})
        if (const auto r = evr::quest::hook::HookImport("libr15.so", name, ours, &before); !r.ok) return std::printf("%s: %s\n", name, r.reason.c_str()), 2;
    At<u64>(*reinterpret_cast<void**>(bias + 0x370f360), 0x368) = reinterpret_cast<u64>(&Blend);  // Echo's table of Vulkan functions

    std::mt19937 rnd(11);
    int wrong = 0, calls[4] = {};
    std::vector<u8> ctx(kContext), start(kContext);
    for (int i = 0; i < 20000; ++i) {
        Scene s = Make(rnd, false);
        for (auto& b : start) b = static_cast<u8>(rnd());
        start[0x260] = rnd() % 3;
        const std::vector<u8> draw = s.draw;
        const u32 a = rnd(), b = rnd();
        std::vector<u64> words[2];
        std::vector<u8> after[2], drawAfter[2];
        for (int k = 0; k < 2; ++k) {
            s.draw.assign(draw.begin(), draw.end()), std::memcpy(ctx.data(), start.data(), kContext), std::memset(mapped, 0x5a, sizeof mapped);
            said.clear();
            (k == 0 ? echo : &evr::quest::leandraw::Render)(s.draw.data(), ctx.data(), a, b);
            words[k] = said, after[k] = ctx, drawAfter[k] = s.draw;
        }
        wrong += words[0].empty() || words[0] != words[1] || after[0] != after[1] || drawAfter[0] != drawAfter[1];
        for (std::size_t w = 0; w < words[0].size(); w += words[0][w] == 1 ? 7 : words[0][w] == 2 ? 2 : 3) ++calls[words[0][w]];
    }
    listening = false;
    double ns[2] = {1e9, 1e9};
    std::vector<Scene> many;
    for (int i = 0; i < 300; ++i) many.push_back(Make(rnd, true));
    for (int round = 0; round < 20; ++round)
        for (int k = 0; k < 2; ++k) {
            const Draw draw = k == 0 ? echo : &evr::quest::leandraw::Render;
            const double from = Now();
            for (int f = 0; f < 10; ++f)
                for (Scene& s : many) draw(s.draw.data(), ctx.data(), 0, 1);
            ns[k] = std::min(ns[k], (Now() - from) / 3000);
        }
    // Installed, with another feature's hook in front of it as features/fullview's: it is what the game's calls reach, outside Echo Arena.
    const std::string name = "_ZNK10NRadEngine10CGDrawData6RenderERNS_15SGThreadContextEjj";
    evr::quest::leandraw::Install(lib, bias, "/nonexistent");
    void* behind = nullptr;
    const bool chained = evr::quest::hook::ChainImport("libr15.so", name.c_str(), reinterpret_cast<void*>(&PS), &behind).ok && behind != reinterpret_cast<void*>(echo);
    double place[2] = {1e9, 1e9};  // in the lobby, in Echo Arena
    if (chained)
        for (int round = 0; round < 20; ++round)
            for (int k = 0; k < 2; ++k) {
                evr::quest::arena::g_inArena = k == 1;
                const double from = Now();
                for (Scene& s : many) reinterpret_cast<Draw>(behind)(s.draw.data(), ctx.data(), 0, 1);
                place[k] = std::min(place[k], (Now() - from) / 300);
            }
    const bool installed = chained && place[0] * 10 < ns[0] && place[1] * 2 > ns[0];
    std::printf("installed: %s; through the hook %.0f ns in a lobby, %.0f ns in Echo Arena\n", installed ? "yes" : "NO", place[0], place[1]);
    std::printf("20000 draws, %d differ; %d sent, %d constants mapped, %d blend constants\n", wrong, calls[1], calls[2], calls[3]);
    std::printf("without RenderPS a draw takes %.0f ns in Echo's code, %.0f ns here\n", ns[0], ns[1]);
    std::fflush(stdout);
    _exit(installed && wrong == 0 && calls[1] == 20000 && calls[2] != 0 && calls[3] != 0 ? 0 : 1);
}
