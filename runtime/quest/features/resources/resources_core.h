// The resources mechanism, free of libr15: everything is given as addresses in a Target, so the same code runs in
// the game (resources_quest.cpp fills the Target from libr15) and against a stand-in (tests/).
//
// What it does (lane F2's design, sec. 4 pick (b) and sec. 6): chain through the function-pointer slot Ducky's stub
// calls before the stock AsyncResourceIOCallback body. Install checks everything first and writes nothing on any
// failed check; then it swaps the slot with one compare-and-swap. The handler calls the slot's previous function
// FIRST (Ducky's assetpatch, in-place), then serves a registered replacement (the PC registry of
// runtime/include/evr/resources.h, matched as resources_pc.cpp matches). Remove stores the previous value back.
#pragma once

#include <cstdint>
#include <string>

#include "evr/resources.h"

namespace evr::quest::resources {

enum class Level : int {
    kCheck = 0,    // default: the checks run and are logged; nothing is written to the slot
    kObserve = 1,  // evr-observe-resources: the slot is chained, the handler only logs (first 20 calls)
    kServe = 2,    // evr-on-resources: replacement active (and the same 20 observation lines)
};

struct Target {
    uint64_t libr15_bias = 0;          // for "libr15+0x.." in log lines
    std::string libr15_md5;            // as measured by the caller (game.cpp's identity check)
    const char* want_md5 = nullptr;    // the known build
    const uint32_t* stub = nullptr;    // Ducky's stub in memory
    uint32_t stub_want[4] = {};
    const uint32_t* callback = nullptr;  // AsyncResourceIOCallback in memory
    uint32_t callback_want = 0;
    uint64_t* slot = nullptr;          // the stub's slot (8-aligned, writable)
    void* const* memory_context = nullptr;  // &CMemoryContext::context
    const char* patch_path = nullptr;  // the stub's resolve: dlopen(patch_path), else dlopen(patch_soname),
    const char* patch_soname = nullptr;  //   then dlsym(patch_symbol)
    const char* patch_symbol = nullptr;
};

// Runs every check; when all pass and level >= kObserve, chains the slot. False (logged, *why set, nothing written)
// on any failed check or when already installed.
bool Install(const Target& t, Level level, std::string* why);

// Stores the slot's previous value back with one compare-and-swap (the resolved pointer, or 1 when the library did
// not load, or what the slot held). False (logged) when not installed or the slot no longer holds our handler.
bool Remove(std::string* why);

bool Installed();
Level CurrentLevel();

// The function stored in the slot (exposed for tests and for one log line).
void Handler(void* request);

// The registry beyond the PC API (the PC API itself is declared in evr/resources.h and defined here):
// drop every entry of (type, name); returns how many were removed. The caller keeps its data alive until then.
int UnregisterResource(uint64_t type, uint64_t name);

// Quest keys (lane B7): a transform matched by the resource's NAME and the request's buffer INDEX alone (0 = the
// descriptor, 1 = the payload), whatever the runtime type at res+0x28. `packaging_type` is only carried for the
// `res replaced type=... name=... size=...` line (the Quest descriptor / payload file types). Served every time the
// resource loads (a transform, not a once-only override). The fn's output must stay valid until it returns to the
// handler (Serve copies it at once).
bool RegisterQuestTransform(uint64_t packaging_type, uint64_t name, uint32_t index, evr::ResourceTransform fn, void* user,
                            const char* label);

// Test switch (lane B7, item 4 of its brief): when on, a served replacement of ANY size goes through the larger-buffer
// path (AllocAligned through the request's allocator, under the same allocator guard) instead of the in-place copy.
void SetForceAllocator(bool on);

// Names to watch (up to 8): every request for one of these resources logs one line (the first 6 times per name and
// index): size, and for buffer 0 of 248 bytes or more the 14 u32 descriptor fields at 192..247 (numbers only).
void SetWatch(const uint64_t* names, int n);

// Counters (also for tests).
struct Stats {
    uint64_t calls = 0, served = 0, not_served = 0, observed_lines = 0;
    uint64_t slot_at_install = 0, previous = 0, restore = 0;
    uint64_t stock_freed = 0, stock_kept = 0;  // after a larger-buffer serve: stock freed by FreeAligned / left (lane B8)
};
Stats GetStats();

// Tests only: a sink that receives every formatted line instead of log::Log, and a reset of all state.
using LineSink = void (*)(const char* line);
void SetLineSinkForTest(LineSink sink);
void ResetForTest();

}  // namespace evr::quest::resources
