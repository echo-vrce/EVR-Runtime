// Looks up the resources many draws share once, not once per draw and frame. README.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::drawset {

/// After game/'s identity check and before the game draws. evr-off-drawset leaves every draw as Echo makes it.
void Install(void* libr15, std::uint64_t bias, const std::string& root);

// READ in libr15 (CGStateCache::GetDescriptorSet, CGDrawData::RenderPS). Seven words an input.
constexpr std::size_t kInputs = 8, kInputWords = 7;
constexpr std::uint64_t kKeep = 3;  // frames a set is known without a draw; Echo keeps it for six
struct Input {
    std::uint64_t handle, offset, offset2, type, more, resource, last;  // of `type` the low half; 8 = a buffer with an offset per draw
};
static_assert(sizeof(Input) == kInputWords * 8);

/// Would Echo look both up under the same key? It leaves the two offsets of a type 8 input out of it.
bool SameKey(const Input* a, const Input* b);
/// The offsets Echo passes beside the set, one of each kind for every type 8 input. Returns how many.
std::uint32_t Offsets(const Input* in, std::size_t n, std::uint32_t* first, std::uint32_t* second);

/// The game's functions, and where it counts frames. For tests: stand-ins.
struct Calls {
    void (*make)(void* ref, void* set) = nullptr;
    void (*drop)(void* ref) = nullptr;
    void (*get)(void* cache, void* layout, const Input* in, std::size_t n, void* ref) = nullptr;
    const std::uint64_t* (*frame)() = nullptr;
};
void SetForTest(const Calls& calls);
struct Counts {
    std::uint64_t draws, reused, wrong;
};
Counts CountsForTest();
/// The three calls of one draw, on its CGDescriptorSetRef (0x80 bytes).
void Make(void* ref);
void Get(void* cache, void* layout, const Input* in, std::size_t n, void* ref);
void Drop(void* ref);

}  // namespace evr::quest::drawset
