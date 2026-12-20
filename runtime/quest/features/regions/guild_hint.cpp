// guild_hint.h. One atomic and a string compare: safe on wording's SetText path at any time, before or without Install.
#include "features/regions/guild_hint.h"

#include <atomic>
#include <cstring>

namespace evr::quest::regions {
namespace {
std::atomic<bool> g_active{false};
}

const char* FilterText(std::uint64_t, const char* text) {
    if (text == nullptr || !g_active.load(std::memory_order_relaxed)) return nullptr;
    return std::strcmp(text, kStockHintText) == 0 ? kGuildHintText : nullptr;
}

void SetHintActive(bool on) { g_active.store(on, std::memory_order_relaxed); }

}  // namespace evr::quest::regions
