// cdn/cdn_fetch.h against servers made of maps. The same through real HTTP: runtime/quest/features/cdn/tests.
#include "cdn/cdn_fetch.h"

#include <gtest/gtest.h>

namespace {
using namespace evr_cdn;

std::string Sha(char c) { return std::string(64, c); }

struct File {
  std::string body, tag, says;
};

/// A file's body stands for its hash: "aaaa" has the sha256 aaa...a, a mixed one has none we want.
struct World {
  std::map<std::string, File> at;  // url -> what is there
  std::vector<std::string> gets;
  std::string part;
  int breakOff = 0;  // the next downloads stop after half
  FetchMemory memory;
  Servers servers{"https://a/", "https://b/"};

  Remote Ask(const std::string& url) const {
    const auto f = at.find(url);
    return f == at.end() ? Remote{} : MakeRemote(f->second.body.size(), f->second.tag, f->second.says);
  }
  Got Get(const std::string& wanted) {
    FetchOps ops;
    ops.ask = [&](const std::string& url) { return Ask(url); };
    ops.download = [&](const std::string& url) {
      gets.push_back(url);
      const auto f = at.find(url);
      if (f == at.end()) return Got::Later;
      const std::string rest = part.size() < f->second.body.size() ? f->second.body.substr(part.size()) : "";
      if (breakOff > 0) return --breakOff, part += rest.substr(0, rest.size() / 2), Got::Later;
      part += rest;
      return Got::Yes;
    };
    ops.partSize = [&] { return std::uint64_t{part.size()}; };
    ops.dropPart = [&] { part.clear(); };
    ops.hashPart = [&] { return part == std::string(part.size(), part[0]) ? Sha(part[0]) : Sha('0'); };
    ops.save = [&] { memory = ReadFetchMemory({{"seen", SeenJson(memory)}, {"parts", PartsJson(memory)}}); };
    ops.warn = [](const std::string&) {};
    servers.onBackup = false;
    const Got g = FetchChecked(&servers, &memory, "x", wanted, ops);
    if (g == Got::Yes) part.clear();
    return g;
  }
};

TEST(CdnFetch, AWrongUploadIsDownloadedOnceAtMost) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "1", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Old);
  EXPECT_EQ(w.Get(Sha('b')), Got::Old);
  EXPECT_EQ(w.gets.size(), 1u);
  EXPECT_TRUE(w.part.empty());
  w.at["https://a/x"] = {"bbbb", "2", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Yes);
  EXPECT_EQ(w.gets.size(), 2u);
}

TEST(CdnFetch, TheFileFromBeforeIsKnownAfterItsOwnDownload) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "1", ""};
  EXPECT_EQ(w.Get(Sha('a')), Got::Yes);
  EXPECT_EQ(w.Get(Sha('b')), Got::Old);  // the manifest is ahead: nothing is downloaded
  EXPECT_EQ(w.gets.size(), 1u);
}

TEST(CdnFetch, AServerThatSaysTheHashIsBelievedBeforeTheDownload) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "1", std::string(64, 'A')};
  EXPECT_EQ(w.Get(Sha('b')), Got::Old);
  EXPECT_TRUE(w.gets.empty());
  EXPECT_EQ(w.Get(Sha('a')), Got::Yes);
  EXPECT_TRUE(MakeRemote(1, "t", "not a hash").sha256.empty());
}

TEST(CdnFetch, AnUnfinishedDownloadGoesOnOnlyInTheSameUpload) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "1", ""};
  w.breakOff = 1;
  EXPECT_EQ(w.Get(Sha('b')), Got::Later);
  EXPECT_EQ(w.part, "aa");
  w.at["https://a/x"] = {"bbbb", "2", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Yes);  // not "aabb"
  EXPECT_EQ(w.gets.size(), 2u);
  w.breakOff = 1;
  w.at["https://a/x"] = {"cccc", "3", ""};
  EXPECT_EQ(w.Get(Sha('c')), Got::Later);
  EXPECT_EQ(w.part, "cc");
  EXPECT_EQ(w.Get(Sha('c')), Got::Yes);
}

TEST(CdnFetch, AMixedFileIsMadeAgainFromTheStartAtOnce) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "", ""};  // no tags: the size alone cannot tell
  w.breakOff = 1;
  EXPECT_EQ(w.Get(Sha('b')), Got::Later);
  w.at["https://a/x"] = {"bbbb", "", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Yes);
  EXPECT_EQ(w.gets.size(), 3u);
}

TEST(CdnFetch, WithoutTagsAWrongFileIsLeftForThisRun) {
  World w;
  w.servers.backup.clear();
  w.at["https://a/x"] = {"aaaa", "", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Never);
  EXPECT_EQ(w.gets.size(), 1u);
}

TEST(CdnFetch, TheOtherServerIsAskedWhenOneHasTheWrongFile) {
  World w;
  w.at["https://a/x"] = {"aaaa", "1", ""};
  w.at["https://b/x"] = {"bbbb", "7", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Yes);
  EXPECT_EQ(w.gets, (std::vector<std::string>{"https://a/x", "https://b/x"}));
  EXPECT_FALSE(w.servers.onBackup);  // the main one works: only this file came from the other
  w.at["https://b/x"] = {"aaaa", "8", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Old);  // both are behind
  EXPECT_EQ(w.gets.size(), 3u);
}

TEST(CdnFetch, TheBackupIsForWhenTheMainOneDoesNotAnswer) {
  World w;
  w.at["https://b/x"] = {"bbbb", "7", ""};
  EXPECT_EQ(w.Get(Sha('b')), Got::Yes);
  EXPECT_EQ(w.gets, (std::vector<std::string>{"https://b/x"}));
  EXPECT_TRUE(w.servers.onBackup);
  // Broken off at the main one: goes on at the other one, whose tag is another but whose size is the same.
  World d;
  d.at["https://a/x"] = {"bbbb", "1", ""};
  d.at["https://b/x"] = {"bbbb", "7", ""};
  d.breakOff = 1;
  EXPECT_EQ(d.Get(Sha('b')), Got::Yes);
  EXPECT_EQ(d.gets, (std::vector<std::string>{"https://a/x", "https://b/x"}));
}

TEST(CdnFetch, MemoryFromDiskIsNotTrusted) {
  const auto j = nlohmann::json::parse(
      R"({"seen":{"https://a/x":{"tag":"1","sha256":"zz"},"https://a/y":7},"parts":{"q":{"size":"1"},"r":[]}})");
  EXPECT_TRUE(ReadFetchMemory(j).seen.empty() && ReadFetchMemory(j).parts.empty());
  EXPECT_TRUE(ReadFetchMemory(7).seen.empty());
  FetchMemory m;
  m.seen = {{"https://a/pc/dev/x.zip", {"1", Sha('a')}}, {"https://a/pc/dev/gone.zip", {"1", Sha('a')}}};
  m.parts = {{Sha('a'), {}}, {Sha('b'), {}}};
  Forget(&m, {{"pc/dev/x.zip", Sha('b')}});
  EXPECT_EQ(m.seen.size(), 1u);
  EXPECT_EQ(m.parts.count(Sha('b')), 1u);
  EXPECT_EQ(m.parts.size(), 1u);
}

}  // namespace
