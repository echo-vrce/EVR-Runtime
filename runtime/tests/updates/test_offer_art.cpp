#include "updates/offer_art.h"

#include <gtest/gtest.h>

#include <string>

using namespace evr_offer_art;

namespace {
std::string Hex(const std::string& b) {
  std::string out;
  for (const char c : b) {
    char t[3];
    std::snprintf(t, sizeof t, "%02x", static_cast<unsigned char>(c));
    out += t;
  }
  return out;
}
const std::string kTitle = "EVR-Runtime v0.11.16-beta";
const std::string kPoster(evr_news::kQuestBytes, 'x');
}  // namespace

TEST(OfferArt, TheTagComesFromTheTitle) {
  EXPECT_EQ(Tag(kTitle, "0.11.16"), "v0.11.16-beta");
  EXPECT_EQ(Tag("EVR-Runtime v0.11.16", "0.11.16"), "v0.11.16");
  EXPECT_EQ(Tag("EVR-Runtime v0.11.16", "0.11.1"), "");
  EXPECT_EQ(Tag("EVR-Runtime v0.11.16-rc", "0.11.16"), "");
  EXPECT_EQ(Tag("t", "0.11.16"), "");
  EXPECT_EQ(Tag("EVR-Runtime v../x", "../x"), "");
  EXPECT_EQ(Tag("EVR-Runtime v", ""), "");
}

TEST(OfferArt, OnlySafeBasesReplaceTheReleases) {
  EXPECT_EQ(Base(""), kReleases);
  EXPECT_EQ(Base("http://example.com"), kReleases);
  EXPECT_EQ(Base("http://127.0.0.1.example.com"), kReleases);
  EXPECT_EQ(Base("http://127.0.0.1:8791/art/\n"), "http://127.0.0.1:8791/art");
  EXPECT_EQ(Base("https://example.com/x"), "https://example.com/x");
}

TEST(OfferArt, DescriptorsAreTheStockPicturesOwn) {  // read from the games' data, both 0xFF for 192 bytes first
  const std::string ff(384, 'f');
  EXPECT_EQ(Hex(Descriptor(false)), ff + "0100000000080000000400000c00000001000000000000004800000001000000000000000000000000080000000400000c000000"
                                         "fc5515000010000000000000");
  EXPECT_EQ(Hex(Descriptor(true)), ff + "0100000000080000000400000c00000001000000000000005800000001000000000000000000000000080000000400000c000000"
                                        "e0aa0a00");
}

TEST(OfferArt, OneDownloadPerRun) {
  OfferArt a(true);
  EXPECT_EQ(a.Claim("", "", kReleases, 5), "");  // no offer yet
  EXPECT_FALSE(a.Waiting(5));
  EXPECT_EQ(a.Claim(kTitle, "0.11.16", kReleases, 1000),
            "https://github.com/echo-vrce/EVR-Runtime/releases/download/v0.11.16-beta/quest__news__ui_mnu_news_latest.astc");
  EXPECT_EQ(a.Claim(kTitle, "0.11.16", kReleases, 1001), "");
  EXPECT_TRUE(a.Waiting(1000 + kLongestWaitMs - 1));
  EXPECT_FALSE(a.Waiting(1000 + kLongestWaitMs));
  EXPECT_TRUE(a.Finish(kPoster));
  EXPECT_FALSE(a.Waiting(1001));
  EXPECT_FALSE(a.Finish("again"));
  EXPECT_TRUE(a.Ready());
  EXPECT_EQ(OfferArt(false).Claim(kTitle, "0.11.16", "https://x", 0), "https://x/v0.11.16-beta/pc__news__ui_mnu_news_latest.dds");
}

TEST(OfferArt, WithoutAPosterTheStockPictureShowsAtOnce) {
  for (const std::string& got : {std::string(), std::string("Not Found"), kPoster + "x"}) {
    OfferArt a(true);
    a.Claim(kTitle, "0.11.16", kReleases, 0);
    EXPECT_FALSE(a.Finish(got));
    EXPECT_FALSE(a.Waiting(1));
    EXPECT_EQ(a.TextureFor(kPopupPicture, 7, true, true), kStockTexture);
    const void* out = nullptr;
    std::uint64_t n = 0;
    EXPECT_FALSE(a.Serve(true, &out, &n));
  }
  OfferArt untagged(true);
  EXPECT_EQ(untagged.Claim("t", "9.9.9", kReleases, 0), "");
  EXPECT_FALSE(untagged.Waiting(1));
}

TEST(OfferArt, OnlyTheUpdatesPicturesChange) {
  OfferArt a(true);
  a.Claim(kTitle, "0.11.16", kReleases, 0);
  ASSERT_TRUE(a.Finish(kPoster));
  EXPECT_EQ(a.TextureFor(kPopupPicture, 7, true, true), kOfferTexture);  // whatever the server named
  EXPECT_EQ(a.TextureFor(kPopupPicture, 7, true, false), 7u);            // another pop-up
  EXPECT_EQ(a.TextureFor(kPopupPicture, 7, false, true), 7u);            // no update
  EXPECT_EQ(a.TextureFor(kCardPicture, 7, true, false), 7u);
  EXPECT_EQ(a.TextureFor(kCardPicture, evr_news::kNewsTexture, true, false), kOfferTexture);
  EXPECT_EQ(a.TextureFor(kCardPicture, evr_news::kNewsTexture, false, false), evr_news::kNewsTexture);
  EXPECT_EQ(a.TextureFor(123, evr_news::kNewsTexture, true, true), evr_news::kNewsTexture);  // the lobby's board
  const void* out = nullptr;
  std::uint64_t n = 0;
  ASSERT_TRUE(a.Serve(true, &out, &n));
  EXPECT_EQ(n, evr_news::kQuestBytes);
  ASSERT_TRUE(a.Serve(false, &out, &n));
  EXPECT_EQ(n, 248u);
}
