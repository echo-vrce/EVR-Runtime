// core/page_check.h against real pages: a yes only for memory that is there and allowed.
#include <gtest/gtest.h>

#include "core/page_check.h"

namespace {

constexpr DWORD kRead = PAGE_READONLY | PAGE_READWRITE, kWrite = PAGE_READWRITE;

struct Pages {
  explicit Pages(std::size_t n)
      : at(static_cast<char*>(VirtualAlloc(nullptr, n * evr::kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) {
    for (std::size_t i = 0; i < n; ++i) at[i * evr::kPage] = 1;
  }
  ~Pages() { VirtualFree(at, 0, MEM_RELEASE); }
  void Protect(std::size_t page, DWORD to) const {
    DWORD old;
    ASSERT_TRUE(VirtualProtect(at + page * evr::kPage, evr::kPage, to, &old));
  }
  /// How many bytes from `offset` on are said to be fine, of `length`.
  std::size_t Good(std::size_t offset, std::size_t length, DWORD mask) const {
    const auto p = reinterpret_cast<std::uintptr_t>(at) + offset;
    DWORD protect = 0;
    return evr::ResidentUntil(p, p + length, mask, &protect) - p;
  }
  char* at;
};

TEST(PageCheck, ReadsToTheEndOfThePageAsked) {
  const Pages m(3);
  EXPECT_EQ(m.Good(0, 8, kRead), evr::kPage);
  EXPECT_EQ(m.Good(100, 8, kRead), evr::kPage - 100);
  EXPECT_EQ(m.Good(evr::kPage - 4, 8, kRead), evr::kPage + 4);  // over a page's edge: both
}

TEST(PageCheck, StopsAtAPageThatMayNotBeUsed) {
  for (const DWORD bad : {DWORD{PAGE_NOACCESS}, DWORD{PAGE_READWRITE | PAGE_GUARD}}) {
    const Pages m(3);
    m.Protect(1, bad);
    EXPECT_EQ(m.Good(0, 3 * evr::kPage, kRead), evr::kPage);
    EXPECT_EQ(m.Good(evr::kPage, 8, kRead), 0u);
    MEMORY_BASIC_INFORMATION mbi;
    VirtualQuery(m.at + evr::kPage, &mbi, sizeof mbi);
    EXPECT_EQ(mbi.Protect, bad);  // looking does not use a guard page up
  }
}

TEST(PageCheck, AReadOnlyPageIsNotWritable) {
  const Pages m(2);
  m.Protect(0, PAGE_READONLY);
  EXPECT_EQ(m.Good(0, 8, kRead), evr::kPage);
  EXPECT_EQ(m.Good(0, 8, kWrite), 0u);
  EXPECT_EQ(m.Good(0, 2 * evr::kPage, kRead), evr::kPage);  // one protection a range, as it is cached with one
}

TEST(PageCheck, NothingThereIsNeverFine) {
  char* gone;
  {
    const Pages m(1);
    gone = m.at;
  }
  DWORD protect = 0;
  for (const std::uintptr_t p : {std::uintptr_t{8}, reinterpret_cast<std::uintptr_t>(gone), std::uintptr_t{0x123456789abcdef0},
                                 std::uintptr_t{0xffff800000000000}})
    EXPECT_EQ(evr::ResidentUntil(p, p + 8, kRead, &protect), p);
}

TEST(PageCheck, AHugeBlockIsAnsweredAtOnce) {
  const std::size_t pages = 32768;  // 128 MB in use: VirtualQuery takes about half a millisecond
  const Pages m(pages);
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  for (std::size_t i = 0; i < 1000; ++i) ASSERT_GT(m.Good(i * 31 * evr::kPage, 8, kRead), 0u);
  QueryPerformanceCounter(&b);
  EXPECT_LT(static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart), 0.1);  // 0.1 ms each: 0.5 us measured
}

}  // namespace
