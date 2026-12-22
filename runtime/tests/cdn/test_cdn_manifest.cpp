#include "cdn/cdn_manifest.h"

#include <gtest/gtest.h>

#include <cstdio>

#include "cdn/cdn_pack.h"
#include "cdn/zip_read.h"

namespace {

using namespace evr_cdn;

const std::string kSha(64, 'a');

std::string Manifest(const std::string& files) { return "{\"version\":1,\"files\":{" + files + "}}"; }
std::string File(const std::string& path, const std::string& sha = kSha) {
  return "\"" + path + "\":{\"sha256\":\"" + sha + "\",\"notes\":\"x\"}";
}

TEST(CdnManifest, TakesOnlyTheChannelsFolder) {
  EXPECT_EQ(ChannelFolder("pc", "stable"), "pc/prod/");
  EXPECT_EQ(ChannelFolder("quest", "beta"), "quest/dev/");
  std::vector<WantedFile> f;
  std::vector<std::string> ignored;
  ASSERT_TRUE(ParseManifest(Manifest(File("pc/dev/xmas.kfclvl", std::string(64, 'A')) + "," + File("pc/prod/xmas.kfclvl") + "," +
                                     File("pc/base/_data.zip") + "," + File("quest/dev/xmas.kfclvl") + "," +
                                     File("randomDownloadTestFile") + "," + File("pc/dev/posters-winter.zip")),
                            "pc/dev/", &f, &ignored));
  ASSERT_EQ(f.size(), 2u);
  EXPECT_EQ(f[0].path, "pc/dev/posters-winter.zip");
  EXPECT_EQ(f[0].kind, FileKind::Pack);
  EXPECT_EQ(f[1].kind, FileKind::Map);
  EXPECT_EQ(f[1].sha256, kSha);
  EXPECT_TRUE(ignored.empty());
}

TEST(CdnManifest, TheNameSaysWhatItIs) {
  EXPECT_EQ(KindOf("maps/Xmas.KFCLVL"), FileKind::Map);
  EXPECT_EQ(KindOf("posters.zip"), FileKind::Pack);
  EXPECT_EQ(KindOf("cosmetics/chassis.zip"), FileKind::Pack);
  EXPECT_EQ(KindOf("music.zip"), FileKind::Unknown);
  EXPECT_EQ(KindOf(".kfclvl"), FileKind::Unknown);
}

TEST(CdnManifest, RefusesWhatItCannotTrust) {
  std::vector<WantedFile> f;
  std::vector<std::string> ignored;
  EXPECT_FALSE(ParseManifest("404: Not Found", "pc/dev/", &f, &ignored));
  EXPECT_FALSE(ParseManifest("{\"version\":2,\"files\":{}}", "pc/dev/", &f, &ignored));
  ASSERT_TRUE(ParseManifest(Manifest(File("pc/dev/../../a.kfclvl") + "," + File("pc/dev/a b.kfclvl") + "," +
                                     File("pc/dev/b.kfclvl", "123") + "," + File("pc/dev/readme.txt") + ",\"pc/dev/c.kfclvl\":7"),
                            "pc/dev/", &f, &ignored));
  EXPECT_TRUE(f.empty());
  EXPECT_EQ(ignored.size(), 5u);
}

TEST(CdnPack, OnlyItsOwnMembers) {
  EXPECT_TRUE(IsPackMember("evr_cdn.json"));
  EXPECT_TRUE(IsPackMember("files/" + kSha));
  EXPECT_TRUE(IsPackMember("data/rad15/win10/manifests/c96127ee5f10ed19"));
  EXPECT_TRUE(IsPackMember("data/rad15/win10/packages/c96127ee5f10ed19_0"));
  for (const char* bad : {"../evil.dll", "files/../../a", "data/rad15/win10/packages/c96127ee5f10ed19", "evil.dll",
                          "data/rad15/win10/packages/c96127ee5f10ed19_x", "data/rad15/win10/manifests/..\\..\\aaaaaaaaaa"})
    EXPECT_FALSE(IsPackMember(bad)) << bad;
}

// One stored and one deflated member, written here so the test needs no file of its own.
std::string Zip(const std::vector<std::pair<std::string, std::string>>& files) {
  std::string out, dir;
  const auto u = [](std::string* s, std::uint32_t v, int n) {
    for (int i = 0; i < n; ++i) *s += static_cast<char>(v >> (8 * i));
  };
  int k = 0;
  for (const auto& [name, data] : files) {
    const bool deflated = k++ % 2 == 1;
    std::string packed = data;
    if (deflated) {
      z_stream z{};
      deflateInit2(&z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
      packed.assign(deflateBound(&z, static_cast<uLong>(data.size())), '\0');
      z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
      z.avail_in = static_cast<uInt>(data.size());
      z.next_out = reinterpret_cast<Bytef*>(&packed[0]);
      z.avail_out = static_cast<uInt>(packed.size());
      deflate(&z, Z_FINISH);
      packed.resize(z.total_out);
      deflateEnd(&z);
    }
    const auto crc = static_cast<std::uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size())));
    const auto at = static_cast<std::uint32_t>(out.size());
    std::string common;
    u(&common, 20, 2), u(&common, 0, 2), u(&common, deflated ? 8 : 0, 2), u(&common, 0, 4), u(&common, crc, 4);
    u(&common, static_cast<std::uint32_t>(packed.size()), 4), u(&common, static_cast<std::uint32_t>(data.size()), 4);
    u(&common, static_cast<std::uint32_t>(name.size()), 2), u(&common, 0, 2);
    u(&out, 0x04034b50, 4);
    out += common + name + packed;
    u(&dir, 0x02014b50, 4), u(&dir, 20, 2);
    dir += common;
    u(&dir, 0, 2), u(&dir, 0, 2), u(&dir, 0, 2), u(&dir, 0, 4), u(&dir, at, 4);
    dir += name;
  }
  const auto at = static_cast<std::uint32_t>(out.size()), n = static_cast<std::uint32_t>(files.size());
  out += dir;
  u(&out, 0x06054b50, 4), u(&out, 0, 4), u(&out, n, 2), u(&out, n, 2);
  u(&out, static_cast<std::uint32_t>(dir.size()), 4), u(&out, at, 4), u(&out, 0, 2);
  return out;
}

TEST(ZipRead, ReadsStoredAndDeflatedAndNoticesDamage) {
  const std::string map = "{\"format\":2,\"name\":\"mpl_lobby_b2\",\"level_hash\":\"d09afd15b1c75c04\"}", big(700000, 'z');
  std::string bytes = Zip({{"manifest.json", map}, {"big", big}});
  const std::string path = ::testing::TempDir() + "evr_zip_test.zip";
  const auto save = [&] {
    FILE* f = std::fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
  };
  save();
  {
    ZipFile z(path);
    ASSERT_TRUE(z.ok());
    std::string got;
    ASSERT_TRUE(z.ReadAll(*z.Find("manifest.json"), &got));
    EXPECT_EQ(MapNameFromManifest(got), "mpl_lobby_b2");
    ASSERT_TRUE(z.ReadAll(*z.Find("big"), &got));
    EXPECT_EQ(got, big);
    EXPECT_EQ(z.Find("absent"), nullptr);
  }
  bytes[30 + 13 + 5] ^= 1;  // inside manifest.json
  save();
  {
    ZipFile z(path);
    ASSERT_TRUE(z.ok());
    std::string got;
    EXPECT_FALSE(z.ReadAll(*z.Find("manifest.json"), &got));
  }
  bytes.resize(bytes.size() / 2);
  save();
  EXPECT_FALSE(ZipFile(path).ok());
  std::remove(path.c_str());
}

TEST(ZipRead, AMapsNameIsAPlainFileName) {
  EXPECT_EQ(MapNameFromManifest("{\"name\":\"..\\\\x\",\"level_hash\":\"0\"}"), "");
  EXPECT_EQ(MapNameFromManifest("{\"name\":\"a\"}"), "");
  EXPECT_EQ(MapNameFromManifest("not json"), "");
}

TEST(CdnServers, TheBackupIsForWhenTheMainOneDoesNotAnswer) {
  std::vector<std::string> asked;
  const auto size = [&](const std::string& url) {
    asked.push_back(url);
    return std::uint64_t{url.rfind("https://b/", 0) == 0 ? 7u : 0u};
  };
  Servers s{"https://a/", "https://b/"};
  EXPECT_EQ(s.Url("x"), "https://a/x");
  EXPECT_EQ(s.SizeOf("x", size), 7u);
  EXPECT_EQ(s.SizeOf("y", size), 7u);
  EXPECT_EQ(asked, (std::vector<std::string>{"https://a/x", "https://b/x", "https://b/y"}));  // the dead one is asked once
  EXPECT_EQ(s.Url("x"), "https://b/x");
  EXPECT_FALSE(s.Failed());  // no third one

  Servers works{"https://b/", "https://c/"};
  EXPECT_EQ(works.SizeOf("x", size), 7u);
  EXPECT_FALSE(works.onBackup);
  EXPECT_TRUE(works.Failed());
  EXPECT_EQ(works.Url("x"), "https://c/x");

  Servers alone{"https://a/", ""};
  EXPECT_EQ(alone.SizeOf("x", size), 0u);
  EXPECT_FALSE(alone.Failed());
  EXPECT_EQ(alone.Url("x"), "https://a/x");
}

}  // namespace
