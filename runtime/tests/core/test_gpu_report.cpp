// gpu_report.h: the unfinished GPU work named from DRED's breadcrumbs.
#include <gtest/gtest.h>

#include "core/gpu_report.h"

namespace {
using namespace evr_gpu;

TEST(GpuReport, NamesWhereEachUnfinishedListStopped) {
  Breadcrumbs done{"shadows", "direct", {19, 3, 20}, 3};
  Breadcrumbs stuck{"", "direct", {19, 15, 4, 4, 6, 20}, 3};
  const auto lines = Unfinished({done, stuck}, 1);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_EQ(lines[0], "list (no name) on direct: 3 of 6 done, stopped at DrawIndexedInstanced "
                      "(DrawIndexedInstanced, [DrawIndexedInstanced], Dispatch)");
}

TEST(GpuReport, EmptyDraws) {
  EXPECT_TRUE(EmptyDraw(0, 1));
  EXPECT_TRUE(EmptyDraw(48, 0));
  EXPECT_FALSE(EmptyDraw(3, 1));
}

TEST(GpuReport, OpNames) {
  EXPECT_STREQ(OpName(0), "SetMarker");
  EXPECT_STREQ(OpName(42), "DispatchMesh");
  EXPECT_STREQ(OpName(999), "?");
}

}  // namespace
