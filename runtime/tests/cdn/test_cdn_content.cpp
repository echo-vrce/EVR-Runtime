// cdn_content.h: the Quest's content packs.
#include <gtest/gtest.h>

#include "cdn/cdn_content.h"

namespace {
using namespace evr_cdn;

const std::string kSha(64, 'a');
const std::string kSet = "data/rad15/android/";

nlohmann::json Pack() {
  const nlohmann::json f{{"sha256", kSha}, {"size", 5}};
  return {{"format", 1}, {"id", "xmas"}, {"version", "3"}, {"base_manifest_sha256", {{"48037dc70b0ecab2", kSha}}},
          {"season", {{"from", "12-01"}, {"to", "01-07"}}},
          {"files", {{kSet + "manifests/48037dc70b0ecab2", f}, {kSet + "packages/48037dc70b0ecab2_1", f},
                     {kSet + "manifests/f1125a8b2192945f", f}, {kSet + "packages/f1125a8b2192945f_0", f},
                     {"lib/arm64-v8a/lib0123456789abcdef.so", f}, {"afk/season.xmas", {{"sha256", kSha}, {"size", 0}}}}}};
}
bool Parse(const nlohmann::json& j, Content* c) {
  std::string error;
  const bool ok = ParseContent(j.dump(), c, &error);
  EXPECT_NE(ok, !error.empty()) << error;
  return ok;
}

TEST(CdnContent, Names) {
  EXPECT_EQ("xmas", ContentId("content-xmas.zip"));
  EXPECT_EQ("combat", ContentId("Content-Combat.ZIP"));
  for (const char* n : {"content-.zip", "content.zip", "content-a/b.zip", "posters.zip", "content-xmas.kfclvl", "x/content-a.zip"})
    EXPECT_EQ("", ContentId(n)) << n;
  EXPECT_EQ(FileKind::Unknown, KindOf("content-xmas.zip")) << "PC must go on ignoring it";
}

TEST(CdnContent, Members) {
  for (const char* n : {"pack.json", "data/rad15/android/manifests/f1125a8b2192945f", "data/rad15/android/packages/48037dc70b0ecab2_12",
                        "lib/arm64-v8a/lib0123456789abcdef.so", "afk/decals.bin", "afk/season.xmas"})
    EXPECT_TRUE(IsContentMember(n)) << n;
  for (const char* n : {"afk/../x", "afk/", "/afk/x", "lib/arm64-v8a/libr15.so", "lib/arm64-v8a/lib0123456789ABCDEF.so", "lib/x86/lib0123456789abcdef.so",
                        "data/rad15/android/manifests/../x", "evr_cdn.json", "files/" , "classes.dex"})
    EXPECT_FALSE(IsContentMember(n)) << n;
  EXPECT_EQ("", SetMember("data/rad15/win10/manifests/f1125a8b2192945f"));
}

TEST(CdnContent, Parses) {
  Content c;
  ASSERT_TRUE(Parse(Pack(), &c));
  EXPECT_EQ("xmas", c.id);
  EXPECT_EQ(1u, c.base.size());
  EXPECT_EQ(6u, c.files.size());
  EXPECT_EQ(1201, c.season.from);
  nlohmann::json j = Pack();
  j["season"] = nullptr;
  ASSERT_TRUE(Parse(j, &c));
  EXPECT_TRUE(InSeason(c.season, 6, 1));
  EXPECT_EQ(0, c.order);
  // A second manifest for when another pack is in use: its package may start above 0.
  j["order"] = 20;
  j["with"] = {{"combat", {"f1125a8b2192945f"}}};
  j["files"][kSet + "packages/f1125a8b2192945f_1"] = j["files"][kSet + "packages/f1125a8b2192945f_0"];
  j["files"].erase(kSet + "packages/f1125a8b2192945f_0");
  ASSERT_TRUE(Parse(j, &c));
  EXPECT_EQ(20, c.order);
  EXPECT_TRUE(c.Conditional("f1125a8b2192945f"));
  EXPECT_FALSE(c.Conditional("48037dc70b0ecab2"));
}

TEST(CdnContent, RefusesABadPack) {
  Content c;
  const auto bad = [&](const char* what, const std::function<void(nlohmann::json&)>& change) {
    nlohmann::json j = Pack();
    change(j);
    EXPECT_FALSE(Parse(j, &c)) << what;
  };
  const nlohmann::json f{{"sha256", kSha}, {"size", 5}};
  bad("format", [](auto& j) { j["format"] = 2; });
  bad("id", [](auto& j) { j["id"] = "../x"; });
  bad("no id", [](auto& j) { j.erase("id"); });
  bad("season", [](auto& j) { j["season"] = {{"from", "13-01"}, {"to", "01-07"}}; });
  bad("no files", [](auto& j) { j["files"] = nlohmann::json::object(); });
  bad("a name that leaves the folder", [&](auto& j) { j["files"]["afk/../../x"] = f; });
  bad("a file without a hash", [](auto& j) { j["files"]["afk/x"] = {{"size", 1}}; });
  bad("a manifest with no package", [&](auto& j) { j["files"].erase(kSet + "packages/f1125a8b2192945f_0"); });
  bad("a package with no manifest", [&](auto& j) { j["files"].erase(kSet + "manifests/f1125a8b2192945f"); });
  bad("a base without its manifest", [&](auto& j) {
    j["files"].erase(kSet + "manifests/48037dc70b0ecab2");
    j["files"].erase(kSet + "packages/48037dc70b0ecab2_1");
  });
  bad("own packages above 0 without a base", [](auto& j) { j.erase("base_manifest_sha256"); });
  bad("order", [](auto& j) { j["order"] = -1; });
  bad("with a manifest it lacks", [](auto& j) { j["with"] = {{"combat", {"0000000000000001"}}}; });
  bad("with its own base", [](auto& j) { j["with"] = {{"combat", {"48037dc70b0ecab2"}}}; });
  bad("with a bad id", [](auto& j) { j["with"] = {{"../x", {"f1125a8b2192945f"}}}; });
  bad("package 01", [&](auto& j) { j["files"][kSet + "packages/48037dc70b0ecab2_01"] = f; });
  std::string error;
  EXPECT_FALSE(ParseContent("not json", &c, &error));
}

TEST(CdnContent, Season) {
  const Season xmas{1201, 107}, summer{601, 831};
  EXPECT_TRUE(InSeason(xmas, 12, 1));
  EXPECT_TRUE(InSeason(xmas, 12, 31));
  EXPECT_TRUE(InSeason(xmas, 1, 7));
  EXPECT_FALSE(InSeason(xmas, 1, 8));
  EXPECT_FALSE(InSeason(xmas, 11, 30));
  EXPECT_TRUE(InSeason(summer, 7, 15));
  EXPECT_FALSE(InSeason(summer, 9, 1));
  EXPECT_FALSE(InSeason(summer, 1, 1));
}

TEST(CdnContent, QuestManifest) {
  const auto e = [](char c) { return nlohmann::json{{"sha256", std::string(64, c)}}; };
  const nlohmann::json j{{"version", 1},
                         {"files", {{"quest/dev/content-xmas.zip", e('1')}, {"quest/dev/posters.zip", e('2')}, {"quest/dev/cosmetics.zip", e('3')},
                                    {"quest/dev/xmas.kfclvl", e('4')}, {"quest/dev/content-bad.zip", {{"sha256", "zz"}}}, {"quest/prod/content-combat.zip", e('5')},
                                    {"quest/base/_data.zip", e('6')}, {"pc/dev/posters.zip", e('7')}}}};
  std::vector<QuestFile> files;
  std::vector<std::string> ignored;
  ASSERT_TRUE(ParseQuestManifest(j.dump(), "quest/dev/", &files, &ignored));
  ASSERT_EQ(3u, files.size());
  EXPECT_EQ("quest/dev/content-xmas.zip", files[0].path);
  EXPECT_EQ("xmas", files[0].content);
  EXPECT_EQ("quest/dev/cosmetics.zip", files[1].path);
  EXPECT_EQ("", files[1].content);
  EXPECT_EQ(2u, ignored.size());
  EXPECT_FALSE(ParseQuestManifest("{}", "quest/dev/", &files, &ignored));
}

}  // namespace
