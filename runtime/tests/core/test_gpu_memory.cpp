// gpu_memory.h: room after upload heaps, and what is around a GPU address.
#include <gtest/gtest.h>

#include "core/gpu_memory.h"

namespace {
using namespace evr_gpu;
constexpr std::uint64_t MB = kMegabyte;
const void* H(std::uintptr_t n) { return reinterpret_cast<const void*>(n); }

TEST(GpuMemory, UploadHeapsGetRoomForTheFurthestShadowRead) {
  EXPECT_GT(kUploadRoom, kFurthestShadowRead);
  EXPECT_EQ(HeapSize(kUploadHeap, 128 * MB), 136 * MB);
  EXPECT_EQ(HeapSize(1, 128 * MB), 128 * MB);
  EXPECT_EQ(HeapSize(3, 128 * MB), 128 * MB);
  EXPECT_EQ(HeapSize(kUploadHeap, 0), 0u);
  EXPECT_EQ(HeapSize(kUploadHeap, UINT64_MAX), UINT64_MAX);
}

TEST(GpuMemory, SaysWhenConstantsAreNearTheEnd) {
  GpuMemory m;
  m.Heap(H(1), kUploadHeap, 128 * MB);
  EXPECT_FALSE(m.Buffer(0x100000000, 64 * MB, H(1), 0));
  EXPECT_FALSE(m.Buffer(0x100000000 + 112 * MB, 2 * MB, H(1), 112 * MB));
  EXPECT_TRUE(m.Buffer(0x100000000 + 126 * MB, 2 * MB, H(1), 126 * MB));
  EXPECT_FALSE(m.Buffer(0x100000000 + 127 * MB, MB, H(1), 127 * MB));  // not a block of constants
  m.Heap(H(2), 1, 128 * MB);
  EXPECT_FALSE(m.Buffer(0x200000000, 2 * MB, H(2), 126 * MB));  // not an upload heap
}

TEST(GpuMemory, NamesWhatIsAroundAnAddress) {
  GpuMemory m;
  EXPECT_EQ(m.Around(5), "no memory known");
  m.Heap(H(1), kUploadHeap, 128 * MB);
  m.Buffer(0x100000000 + 2 * MB, 2 * MB, H(1), 2 * MB);
  m.Buffer(0x110000000, 64 * 1024, nullptr, 0);
  EXPECT_EQ(m.Around(0x100000000 + 129 * MB),
            "1024 KB after the end of a 131072 KB upload heap, 4096 KB of it used; "
            "130048 KB before a 64 KB buffer, 64 KB of it used");
  EXPECT_EQ(m.Around(0x100000000 + MB).rfind("1024 KB inside a 131072 KB upload heap", 0), 0u);
  EXPECT_EQ(m.Around(0xFFFFFC00).rfind("1 KB before a 131072 KB upload heap", 0), 0u);
}

TEST(GpuMemory, NewMemoryReplacesOldAtTheSamePlace) {
  GpuMemory m;
  m.Heap(H(1), 1, 16 * MB);
  m.Buffer(0x100000000, MB, H(1), 0);
  m.Heap(H(1), kUploadHeap, 4 * MB);  // the same pointer, a new heap, overlapping the old one
  m.Buffer(0x100000000 + 8 * MB, MB, H(1), 0);
  EXPECT_EQ(m.Around(0x100000000 + MB).rfind("7168 KB before a 4096 KB upload heap", 0), 0u);
  EXPECT_FALSE(m.Buffer(0, MB, H(1), 0));
}
}  // namespace
