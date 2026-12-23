// quest_manifest.h: sets laid over a Quest manifest (each package's end record right after its blocks).
//
// The last tests read the real manifests when EVR_QUEST_MANIFESTS names a folder with base_48037dc70b0ecab2 (stock) and
// addon_48037dc70b0ecab2 (the combined one the Christmas and EchoCombat add-on ships); they are skipped without it.
// Those files are game data: never commit them.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <tuple>

#include "cdn/quest_manifest.h"

namespace {
using namespace evr_cdn;
using evr_combat::merge_detail::Get;
using evr_combat::merge_detail::Put;

struct Row {
  std::int64_t type, name;
  std::uint32_t block;
  std::uint8_t info;
};
struct Block {
  std::uint32_t package, offset, packed, size;
};

// A Quest manifest: `blocks` as they are in the file, end records included.
Bytes Quest(std::uint32_t packages, const std::vector<Row>& rows, const std::vector<Block>& blocks) {
  Bytes m(0xC0 + 72 * rows.size() + 16 * blocks.size(), 0);
  Put<std::uint32_t>(m.data(), packages);
  Put<std::uint32_t>(m.data() + 4, 0x80000);
  for (int s = 0; s < 3; ++s) {
    Put<std::uint64_t>(m.data() + 0x20 + 0x40 * s, 0x100000000ull);
    Put<std::uint64_t>(m.data() + 0x28 + 0x40 * s, 32);
  }
  quest_manifest_detail::PutCounts(&m, rows.size(), blocks.size());
  for (std::size_t i = 0; i < rows.size(); ++i) {
    std::uint8_t* r = m.data() + 0xC0 + 32 * i;
    std::uint8_t* n = m.data() + 0xC0 + 32 * rows.size() + 40 * i;
    for (std::uint8_t* p : {r, n}) Put(p, rows[i].type), Put(p + 8, rows[i].name);
    Put(r + 16, rows[i].block);
    Put<std::uint32_t>(r + 24, 4);
    std::memset(n + 16, rows[i].info, 24);
  }
  std::memcpy(m.data() + 0xC0 + 72 * rows.size(), blocks.data(), 16 * blocks.size());
  return m;
}

// key -> what the game reads for it: the block's place, the row's rest and its info.
using Seen = std::map<std::pair<std::int64_t, std::int64_t>, std::string>;
Seen Read(const Bytes& m) {
  evr_combat::RawManifest r;
  EXPECT_TRUE(evr_combat::ReadRawManifest(m, &r));
  Seen out;
  for (std::size_t i = 0; i < r.resources; ++i) {
    const std::uint8_t *row = r.res + 32 * i, *info = r.info + 40 * i;
    EXPECT_EQ(0, std::memcmp(row, info, 16)) << "row " << i;
    const std::uint32_t b = Get<std::uint32_t>(row + 16);
    if (b >= r.blocks) {
      ADD_FAILURE() << "row " << i << " points past the blocks";
      continue;
    }
    std::string v(reinterpret_cast<const char*>(r.blk + 16 * b), 16);
    v.append(reinterpret_cast<const char*>(row + 20), 12).append(reinterpret_cast<const char*>(info + 16), 24);
    out[{Get<std::int64_t>(row), Get<std::int64_t>(row + 8)}] = v;
  }
  return out;
}

Bytes Stock() {  // one package, two blocks, a nonsense word in its end record, as the stock file has
  return Quest(1, {{1, 1, 0, 0xA1}, {1, 5, 1, 0xA2}, {2, 7, 1, 0xA3}}, {{0, 0, 10, 100}, {0, 10, 11, 101}, {0, 21, 777, 0}});
}

TEST(QuestManifest, TurnsIntoTheRepackedLayoutAndBack) {
  const Bytes m = Quest(2, {{1, 1, 0, 1}, {1, 5, 2, 2}, {2, 7, 3, 3}},
                        {{0, 0, 10, 100}, {0, 10, 777, 0}, {1, 0, 5, 50}, {1, 5, 6, 60}, {1, 11, 0, 0}});
  Bytes r, back;
  std::vector<std::uint32_t> ends;
  ASSERT_TRUE(ToRepacked(m, &r, &ends));
  evr_combat::RawManifest raw;
  ASSERT_TRUE(evr_combat::ReadRawManifest(r, &raw));
  EXPECT_TRUE(evr_combat::HasEndRecords(raw));
  EXPECT_EQ((std::vector<std::uint32_t>{777, 0}), ends);
  EXPECT_EQ(1u, Get<std::uint32_t>(raw.res + 32 + 16));  // was block 2, behind package 0's end record
  ASSERT_TRUE(ToQuest(r, ends, &back));
  EXPECT_EQ(m, back);
}

TEST(QuestManifest, TwoSetsOverOneManifestAndTheSecondWins) {
  Layered base;
  ASSERT_TRUE(StartFrom(Stock(), &base));
  // Built on the stock one: package 1 is its own. It changes (1,5) and adds (3,3).
  const Bytes combat = Quest(2, {{1, 1, 0, 0xA1}, {1, 5, 3, 0xB1}, {2, 7, 1, 0xA3}, {3, 3, 4, 0xB2}},
                             {{0, 0, 10, 100}, {0, 10, 11, 101}, {0, 21, 777, 0}, {1, 0, 20, 200}, {1, 20, 21, 201}, {1, 41, 0, 0}});
  // A set of its own packages only. It changes (3,3) again and adds (9,9).
  const Bytes xmas = Quest(1, {{3, 3, 0, 0xC1}, {9, 9, 0, 0xC2}}, {{0, 0, 30, 300}, {0, 30, 0, 0}});
  std::string why;
  ASSERT_TRUE(LayOver(&base, combat, {{1, "combat_1"}}, &why)) << why;
  ASSERT_TRUE(LayOver(&base, xmas, {{0, "xmas_0"}}, &why)) << why;
  EXPECT_EQ((std::map<std::uint32_t, std::string>{{1, "combat_1"}, {2, "xmas_0"}}), base.files);
  EXPECT_EQ(2u, base.added);
  EXPECT_EQ(2u, base.replaced);
  Bytes m;
  ASSERT_TRUE(ToQuest(base.repacked, base.ends, &m));
  EXPECT_EQ(3u, Get<std::uint32_t>(m.data()));
  const Seen seen = Read(m);
  const auto package = [&](std::int64_t t, std::int64_t n) { return Get<std::uint32_t>(reinterpret_cast<const std::uint8_t*>(seen.at({t, n}).data())); };
  EXPECT_EQ(5u, seen.size());
  EXPECT_EQ(0u, package(1, 1));
  EXPECT_EQ(1u, package(1, 5));
  EXPECT_EQ(2u, package(3, 3));
  EXPECT_EQ(2u, package(9, 9));
  std::uint64_t size = 0;
  ASSERT_TRUE(PackageSize(m, 2, &size));
  EXPECT_EQ(30u, size);
}

TEST(QuestManifest, KeepOnlyNewLeavesTheGamesOwnAlone) {
  Layered base;
  ASSERT_TRUE(StartFrom(Stock(), &base));
  Bytes combat = Quest(2, {{1, 1, 0, 0xA1}, {1, 5, 3, 0xB1}, {2, 7, 1, 0xA3}, {3, 3, 4, 0xB2}},
                       {{0, 0, 10, 100}, {0, 10, 11, 101}, {0, 21, 777, 0}, {1, 0, 20, 200}, {1, 20, 21, 201}, {1, 41, 0, 0}});
  ASSERT_TRUE(KeepOnlyNew(base.repacked, &combat));
  std::string why;
  ASSERT_TRUE(LayOver(&base, combat, {{1, "combat_1"}}, &why)) << why;
  EXPECT_EQ(1u, base.added);
  EXPECT_EQ(0u, base.replaced);
  Bytes m;
  ASSERT_TRUE(ToQuest(base.repacked, base.ends, &m));
  Seen seen = Read(m);
  const Seen stock = Read(Stock());
  for (const auto& [key, v] : stock) EXPECT_EQ(v, seen.at(key));
  EXPECT_EQ(stock.size() + 1, seen.size());
  EXPECT_EQ(1u, Get<std::uint32_t>(reinterpret_cast<const std::uint8_t*>(seen.at({3, 3}).data())));
  Bytes junk(400, 7);
  EXPECT_FALSE(KeepOnlyNew(base.repacked, &junk));
}

TEST(QuestManifest, KeepOnlyNewOfOneName) {
  Layered base;
  ASSERT_TRUE(StartFrom(Stock(), &base));
  Bytes combat = Quest(2, {{1, 1, 0, 0xA1}, {1, 5, 3, 0xB1}, {2, 7, 1, 0xA3}, {3, 3, 4, 0xB2}},
                       {{0, 0, 10, 100}, {0, 10, 11, 101}, {0, 21, 777, 0}, {1, 0, 20, 200}, {1, 20, 21, 201}, {1, 41, 0, 0}});
  const Bytes all = combat;
  Layered whole = base;
  std::string why;
  ASSERT_TRUE(LayOver(&whole, all, {{1, "combat_1"}}, &why)) << why;
  const std::uint64_t five = 5, three = 3;
  ASSERT_TRUE(KeepOnlyNew(base.repacked, &combat, &three));  // new under that name: it stays
  EXPECT_EQ(all, combat);
  ASSERT_TRUE(KeepOnlyNew(base.repacked, &combat, &five));
  ASSERT_TRUE(LayOver(&base, combat, {{1, "combat_1"}}, &why)) << why;
  EXPECT_EQ(whole.added, base.added);
  EXPECT_EQ(whole.replaced - 1, base.replaced);
}

TEST(QuestManifest, RefusesWhatItCannotRead) {
  Layered base;
  std::string why;
  ASSERT_TRUE(StartFrom(Stock(), &base));
  const Layered before = base;
  EXPECT_FALSE(LayOver(&base, Stock(), {}, &why));                                      // no package
  EXPECT_FALSE(LayOver(&base, Stock(), {{1, "x"}}, &why));                              // a package it does not list
  EXPECT_FALSE(LayOver(&base, Bytes(400, 7), {{0, "x"}}, &why));                        // not a manifest
  EXPECT_FALSE(LayOver(&base, Quest(1, {{1, 1, 5, 0}}, {{0, 0, 1, 1}, {0, 1, 0, 0}}), {{0, "x"}}, &why));  // a row past the blocks
  EXPECT_FALSE(LayOver(&base, Quest(2, {{1, 1, 0, 0}}, {{0, 0, 1, 1}, {0, 1, 0, 0}}), {{1, "x"}}, &why));  // package 1 has no end
  EXPECT_EQ(before.repacked, base.repacked);
  EXPECT_FALSE(StartFrom(Bytes(10, 0), &base));
}

TEST(QuestManifest, FileRoundTrip) {
  const std::string file = MakeManifestFile(Stock());
  Bytes m;
  ASSERT_TRUE(OpenManifestFile(file, &m));
  EXPECT_EQ(Stock(), m);
  EXPECT_FALSE(OpenManifestFile(file.substr(0, file.size() - 3), &m));
  EXPECT_FALSE(OpenManifestFile("ZSTD", &m));
  std::string bad = file;
  bad[30] = static_cast<char>(bad[30] ^ 0x55);
  Bytes other;
  EXPECT_TRUE(!OpenManifestFile(bad, &other) || other != Stock());
}

// ---- the real ones ----

bool Real(const char* name, Bytes* out) {
  const char* dir = std::getenv("EVR_QUEST_MANIFESTS");
  if (dir == nullptr) return false;
  std::string bytes;
  if (FILE* f = std::fopen((std::string(dir) + "/" + name).c_str(), "rb")) {
    char buf[65536];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) bytes.append(buf, n);
    std::fclose(f);
  }
  return OpenManifestFile(bytes, out);
}

// `m` without some of its own rows (package 1), as a pack that ships only a part of them would have.
Bytes Part(const Bytes& m, bool odd) {
  evr_combat::RawManifest r;
  EXPECT_TRUE(evr_combat::ReadRawManifest(m, &r));
  std::vector<std::size_t> keep;
  for (std::size_t i = 0, own = 0; i < r.resources; ++i) {
    const std::uint32_t b = Get<std::uint32_t>(r.res + 32 * i + 16);
    if (Get<std::uint32_t>(r.blk + 16 * b) == 0 || (own++ % 2 == 1) == odd) keep.push_back(i);
  }
  Bytes out(m.begin(), m.begin() + 0xC0);
  for (std::size_t i : keep) out.insert(out.end(), r.res + 32 * i, r.res + 32 * i + 32);
  for (std::size_t i : keep) out.insert(out.end(), r.info + 40 * i, r.info + 40 * i + 40);
  out.insert(out.end(), r.blk, r.blk + 16 * r.blocks);
  quest_manifest_detail::PutCounts(&out, keep.size(), r.blocks);
  return out;
}

TEST(QuestManifestReal, TheAddOnOverTheStockOneIsTheShippedCombinedManifest) {
  Bytes stock, combined;
  if (!Real("base_48037dc70b0ecab2", &stock) || !Real("addon_48037dc70b0ecab2", &combined)) GTEST_SKIP() << "no EVR_QUEST_MANIFESTS";
  Bytes again;
  {
    Layered l;
    ASSERT_TRUE(StartFrom(stock, &l));
    ASSERT_TRUE(ToQuest(l.repacked, l.ends, &again));
    EXPECT_EQ(stock, again) << "the stock manifest does not survive the round trip";
  }
  Layered base;
  std::string why;
  ASSERT_TRUE(StartFrom(stock, &base));
  ASSERT_TRUE(LayOver(&base, combined, {{1, "own"}}, &why)) << why;
  ASSERT_TRUE(ToQuest(base.repacked, base.ends, &again));
  std::printf("merged: %zu added, %zu replaced, %zu bytes (shipped %zu)\n", base.added, base.replaced, again.size(), combined.size());
  EXPECT_EQ(Read(combined), Read(again));
  EXPECT_TRUE(combined == again) << "same content, another order";
}

TEST(QuestManifestReal, TwoPacksGiveTheSameAsOne) {
  Bytes stock, combined;
  if (!Real("base_48037dc70b0ecab2", &stock) || !Real("addon_48037dc70b0ecab2", &combined)) GTEST_SKIP() << "no EVR_QUEST_MANIFESTS";
  const Seen want = Read(combined), had = Read(stock);
  for (bool odd_first : {false, true}) {
    Layered base;
    std::string why;
    ASSERT_TRUE(StartFrom(stock, &base));
    ASSERT_TRUE(LayOver(&base, Part(combined, odd_first), {{1, "first"}}, &why)) << why;
    Bytes one;
    ASSERT_TRUE(ToQuest(base.repacked, base.ends, &one));
    std::size_t from_pack = 0, wrong = 0;  // one pack alone: its rows, and the stock ones for the rest
    for (const auto& [key, v] : Read(one)) {
      if (v == want.at(key) && (had.count(key) == 0 || v != had.at(key))) ++from_pack;
      else if (had.count(key) == 0 || v != had.at(key)) ++wrong;
    }
    EXPECT_GT(from_pack, 10000u);
    EXPECT_EQ(0u, wrong);
    ASSERT_TRUE(LayOver(&base, Part(combined, !odd_first), {{1, "second"}}, &why)) << why;
    ASSERT_TRUE(ToQuest(base.repacked, base.ends, &one));
    Seen got = Read(one);
    for (auto& [key, v] : got)  // the second pack's copy of the package has number 2 here
      if (Get<std::uint32_t>(reinterpret_cast<const std::uint8_t*>(v.data())) == 2) Put<std::uint32_t>(reinterpret_cast<std::uint8_t*>(&v[0]), 1);
    EXPECT_EQ(want, got);
    EXPECT_EQ((std::map<std::uint32_t, std::string>{{1, "first"}, {2, "second"}}), base.files);
  }
}

TEST(QuestManifestReal, ThePackOverAnInstallThatAlreadyHasTheAddOn) {
  Bytes combined;
  if (!Real("addon_48037dc70b0ecab2", &combined)) GTEST_SKIP() << "no EVR_QUEST_MANIFESTS";
  Layered base;
  std::string why;
  ASSERT_TRUE(StartFrom(combined, &base));
  ASSERT_TRUE(LayOver(&base, combined, {{1, "own"}}, &why)) << why;
  EXPECT_EQ(0u, base.added);
  EXPECT_EQ((std::map<std::uint32_t, std::string>{{2, "own"}}), base.files);
  Bytes m;
  ASSERT_TRUE(ToQuest(base.repacked, base.ends, &m));
  EXPECT_EQ(Read(combined).size(), Read(m).size());
}

}  // namespace
