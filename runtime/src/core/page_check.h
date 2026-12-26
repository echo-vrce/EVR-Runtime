// core/page_check.h: may this memory be read (or written), asked page by page (PC).
//
// VirtualQuery answers for the whole region: it walks every page of it that is in use, under the process's address-space
// lock. In a game heap of 64 MB that is 0.2 ms, in one of 1 GB 13 ms (measured 2026-12-26), for one pointer; a player's
// game thread stood still for 10 to 25 ms twice a second. QueryWorkingSetEx looks at the pages asked about and nothing
// else: 0.4 us. It only knows pages that are in memory, and never says yes to a guard, no-access or freed page, so its
// yes counts and anything else is VirtualQuery's to answer.
#pragma once

#include <windows.h>
#include <psapi.h>

#include <cstddef>
#include <cstdint>

namespace evr {

constexpr std::uintptr_t kPage = 4096;

/// The end of the pages from `p` on, up to the one that holds `end - 1`, that are in memory with a protection in `mask`.
/// `p` itself: its page is not one of them. At most 64 pages a call. `protect` gets what they all allow.
inline std::uintptr_t ResidentUntil(std::uintptr_t p, std::uintptr_t end, DWORD mask, DWORD* protect) {
  struct Page {  // PSAPI_WORKING_SET_EX_INFORMATION
    void* at;
    ULONG_PTR flags;  // bit 0: in memory; bits 4 to 14: its protection
  };
  constexpr std::size_t kMost = 64;
  Page pages[kMost];
  const std::uintptr_t first = p & ~(kPage - 1);
  std::size_t n = 0;
  for (std::uintptr_t at = first; n < kMost && at < end && at >= first; at += kPage) pages[n++] = {reinterpret_cast<void*>(at), 0};
  if (n == 0 || !K32QueryWorkingSetEx(GetCurrentProcess(), pages, static_cast<DWORD>(n * sizeof(Page)))) return p;
  DWORD all = ~0u;
  std::size_t good = 0;
  for (; good < n; ++good) {
    const DWORD protection = static_cast<DWORD>(pages[good].flags >> 4) & 0x7FF;
    if ((pages[good].flags & 1) == 0 || (protection & (PAGE_GUARD | PAGE_NOACCESS)) || !(protection & mask)) break;
    if (all != ~0u && protection != all) break;  // the next call's
    all = protection;
  }
  if (good == 0) return p;
  *protect = all;
  return first + good * kPage;
}

}  // namespace evr
