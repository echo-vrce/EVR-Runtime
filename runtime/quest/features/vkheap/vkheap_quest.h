// The graphics driver's small blocks of memory come from a pool without a lock, not from Echo's heap. README.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::vkheap {

/// After game/'s identity check and before the game starts Vulkan. evr-off-vkheap leaves Echo's heap to the driver.
void Install(std::uint64_t bias, const std::string& root);

// Echo's three functions, as Vulkan calls them (VkAllocationCallbacks).
struct Calls {
    void* (*alloc)(void* user, std::size_t size, std::size_t align, int scope) = nullptr;
    void* (*realloc)(void* user, void* was, std::size_t size, std::size_t align, int scope) = nullptr;
    void (*free)(void* user, void* memory) = nullptr;
};
bool SetForTest(const Calls& calls);
void* Alloc(void* user, std::size_t size, std::size_t align, int scope);
void* Realloc(void* user, void* was, std::size_t size, std::size_t align, int scope);
void Free(void* user, void* memory);
bool OursForTest(const void* memory);

}  // namespace evr::quest::vkheap
