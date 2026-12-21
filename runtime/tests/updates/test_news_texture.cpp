#include "updates/news_texture.h"

#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "evr/symbol.h"

using namespace evr_news;

namespace {
std::string Header(std::uint32_t w, std::uint32_t h, std::uint32_t mips, std::uint32_t fmt) {
  std::string b(148, '\0');
  std::memcpy(&b[0], "DDS ", 4);
  std::memcpy(&b[12], &h, 4);
  std::memcpy(&b[16], &w, 4);
  std::memcpy(&b[28], &mips, 4);
  std::memcpy(&b[84], "DX10", 4);
  std::memcpy(&b[128], &fmt, 4);
  return b;
}
}  // namespace

TEST(NewsTexture, IsTheUpdateCardsTexture) { EXPECT_EQ(kNewsTexture, evr::Symbol64("ui_mnu_news_latest")); }

TEST(NewsTexture, TakesOnlyWhatStandsInForTheStockOne) {
  std::string why;
  const std::string good = Header(2048, 1024, 12, 72) + std::string(Bc1Bytes(2048, 1024, 12), '\0');
  EXPECT_EQ(good.size(), 1398268u);  // the stock texture's size
  EXPECT_TRUE(Fits(good, &why)) << why;
  EXPECT_FALSE(Fits(good.substr(0, good.size() - 8), &why));
  EXPECT_FALSE(Fits(Header(4096, 2048, 13, 72) + std::string(Bc1Bytes(4096, 2048, 13), '\0'), &why));
  EXPECT_FALSE(Fits(Header(2048, 1024, 12, 98) + std::string(Bc1Bytes(2048, 1024, 12), '\0'), &why));
  EXPECT_FALSE(Fits("not a dds", &why));
}
