// Solid models are drawn once a frame instead of twice. README.md, part 7.
#pragma once

#include <cstdint>

namespace evr::quest::fullview {

/// `all`: every solid model whose depth draw only writes depth, else a few very heavy ones.
/// After game/'s identity check and before a level loads. False: every model keeps its depth draw.
bool InstallDrawOnce(void* libr15, std::uint64_t bias, bool all);
/// Now and then, on the game loop's thread: how many draws it changed, when that is news.
void LogDrawOnce();

struct DepthState {  // SGDepthStencilStateDesc
    std::uint32_t test, write, compare, stencil, ops[8], masks;
};
static_assert(sizeof(DepthState) == 0x34);
/// The state that gives the same picture without a depth draw before it. False: `is` does not rely on one.
bool WithoutDepthDraw(const DepthState& is, DepthState* out);

/// The game's functions the hooks call, for tests on stand-in objects.
struct DrawOnceCalls {
    const DepthState* (*state)(std::uint32_t) = nullptr;
    std::uint32_t (*add)(const DepthState&) = nullptr;
    const void* const* pool = nullptr;  // CGRawInterface's depth states
    int (*initMesh)(void* mesh, const void* init) = nullptr;
    int (*initSet)(void* set, const void* init, const void* settings) = nullptr;
    int (*initDraw)(void* draw, const void* init) = nullptr;
};
void SetDrawOnceForTest(const DrawOnceCalls& calls, bool all = false);
int OnInitMesh(void* mesh, const void* init);
int OnInitSet(void* set, const void* init, const void* settings);
int OnInitDraw(void* draw, const void* init);

}  // namespace evr::quest::fullview
