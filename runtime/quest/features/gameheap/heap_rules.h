// The rules of features/gameheap, without the game: which size, and how a pool of 512 becomes one of 1024.
#pragma once

#include <cstdint>
#include <cstring>

namespace evr::quest::gameheap {

inline constexpr std::uint64_t kStockSize = 400ull << 20;
inline constexpr std::uint32_t kStockLayouts = 512, kLayouts = 1024;

/// What the "System" pool gets. Quest 2 has 6 GB, the others 8 GB. Untouched pages of the pool cost no memory.
inline std::uint64_t SystemSize(const char* device) {
    return (device != nullptr && std::strcmp(device, "hollywood") == 0 ? 512ull : 640ull) << 20;
}

/// CSimplePool<SGRenderTargetLayout>: free numbers (+0x28 list, +0x30 count, +0x38 room) and the capacity (+0x84).
/// Right after Alloc(1024) the list is empty and InitCommon adds 511 to 0 behind what is there. This puts 1023 to 512
/// there first. False: the pool is not what is expected and stays empty, so the game gets its 512.
inline bool AddUpperLayouts(void* pool) {
    auto* p = static_cast<std::uint8_t*>(pool);
    std::uint32_t *list = nullptr, capacity = 0;
    std::uint64_t count = 0, room = 0;
    std::memcpy(&list, p + 0x28, 8);
    std::memcpy(&count, p + 0x30, 8);
    std::memcpy(&room, p + 0x38, 8);
    std::memcpy(&capacity, p + 0x84, 4);
    if (list == nullptr || count != 0 || room < kLayouts || capacity != kLayouts) return false;
    for (std::uint32_t i = 0; i < kLayouts - kStockLayouts; ++i) list[i] = kLayouts - 1 - i;
    count = kLayouts - kStockLayouts;
    std::memcpy(p + 0x30, &count, 8);
    return true;
}

}  // namespace evr::quest::gameheap
