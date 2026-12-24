// core/gpu_memory.h: the game's GPU heaps and buffers. Two uses, both for AMD cards (core/gpu_lost_pc.cpp).
//
// Room after upload heaps. A light without a shadow has shadow number 0xFFFF and strength 0, and a shader only reads its
// shadow matrix, 4 MB past the per-view constants, when the strength is above 0. The stock shaders say that branch must
// stay a branch; the Christmas lobby's say nothing (3,735 branches, no hint), so a driver may read first and choose
// after. The constants are in 2 MB blocks in a 128 MB upload heap: the read is harmless until a block is near the
// heap's end (114 MB in use on a desktop, more in VR), and then hits memory nothing owns: a page fault, which hangs a
// Radeon. With kUploadRoom after it, there is always memory there; the value read is not used.
//
// Where a page fault was: DRED only names what was freed at the address, so the heaps and buffers around it are kept.
// Pure logic (tests/core/test_gpu_memory.cpp).
#pragma once

#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>
#include <string>

namespace evr_gpu {

constexpr int kUploadHeap = 2;  // D3D12_HEAP_TYPE_UPLOAD
constexpr std::uint64_t kMegabyte = 1024 * 1024;
/// The furthest a shadow number can point past the per-view constants: matrix 0xFFFF, after row 105, of four rows.
constexpr std::uint64_t kFurthestShadowRead = (105 + 4 * 0xFFFFull + 4) * 16;
constexpr std::uint64_t kUploadRoom = 8 * kMegabyte;
constexpr std::uint64_t kConstantsBlock = 2 * kMegabyte;  // what the game's constants grow by

/// How large to make a heap the game asks for.
inline std::uint64_t HeapSize(int type, std::uint64_t size) {
  return type == kUploadHeap && size != 0 && size <= UINT64_MAX - kUploadRoom ? size + kUploadRoom : size;
}

/// Heaps and buffers by GPU address. Kept when the game frees them, until something else is put there: what the GPU
/// reads after a free is worth naming too. Loading threads.
class GpuMemory {
 public:
  void Heap(const void* heap, int type, std::uint64_t size) {
    const std::lock_guard lock(mutex_);
    heaps_[heap] = {type, size};
  }

  /// A buffer at `address`, `offset` into `heap` (null: a heap of its own). True when it is a block of constants a
  /// shadow read can leave the heap from.
  bool Buffer(std::uint64_t address, std::uint64_t size, const void* heap, std::uint64_t offset) {
    if (address == 0 || size == 0) return false;
    const std::lock_guard lock(mutex_);
    const auto h = heaps_.find(heap);
    if (h == heaps_.end()) {
      Put(address, {size, -1, size});
      return false;
    }
    auto& range = Put(address - offset, {h->second.size, h->second.type, 0});
    if (offset + size > range.used) range.used = offset + size;
    return h->second.type == kUploadHeap && size == kConstantsBlock && offset + size + kFurthestShadowRead > h->second.size;
  }

  /// What is at `address`, or the nearest memory before and after it.
  std::string Around(std::uint64_t address) const {
    const std::lock_guard lock(mutex_);
    const auto after = ranges_.upper_bound(address);
    std::string out;
    if (after != ranges_.begin()) {
      const auto& [from, r] = *std::prev(after);
      out = address - from < r.size ? Line("inside", address - from, r) + " (its start is this far back)"
                                    : Line("after the end of", address - from - r.size, r);
    }
    if (after != ranges_.end()) out += (out.empty() ? "" : "; ") + Line("before", after->first - address, after->second);
    return out.empty() ? "no memory known" : out;
  }

 private:
  struct HeapInfo {
    int type;
    std::uint64_t size;
  };
  struct Range {
    std::uint64_t size;
    int type;  // -1: a buffer in a heap of its own
    std::uint64_t used;
  };

  /// Whatever overlapped the new range is gone.
  Range& Put(std::uint64_t from, const Range& range) {
    const auto same = ranges_.find(from);
    if (same != ranges_.end() && same->second.size == range.size && same->second.type == range.type) return same->second;
    auto it = ranges_.lower_bound(from);
    if (it != ranges_.begin() && from - std::prev(it)->first < std::prev(it)->second.size) --it;
    while (it != ranges_.end() && it->first < from + range.size) it = ranges_.erase(it);
    return ranges_[from] = range;
  }

  static std::string Line(const char* where, std::uint64_t distance, const Range& r) {
    char b[160];
    const char* kind = r.type < 0 ? "buffer" : r.type == kUploadHeap ? "upload heap" : r.type == 1 ? "GPU heap" : "heap";
    std::snprintf(b, sizeof b, "%llu KB %s a %llu KB %s, %llu KB of it used", static_cast<unsigned long long>(distance / 1024),
                  where, static_cast<unsigned long long>(r.size / 1024), kind, static_cast<unsigned long long>(r.used / 1024));
    return b;
  }

  mutable std::mutex mutex_;
  std::map<const void*, HeapInfo> heaps_;
  std::map<std::uint64_t, Range> ranges_;
};

}  // namespace evr_gpu
