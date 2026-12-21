// manifest_merge.h: EchoCombat's own resources laid over a non-stock installed manifest.
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "combat/manifest_merge.h"

namespace {

using evr_combat::Bytes;

struct Res {
  std::int64_t type, name;
  std::uint32_t block;
  std::uint8_t info_tag;  // fills the info record's last 24 bytes, to tell infos apart
};
struct Blk {
  std::uint32_t package, offset, compressed, size;
};

template <typename T>
void Put(Bytes& m, std::size_t at, T v) {
  std::memcpy(m.data() + at, &v, sizeof(v));
}
template <typename T>
T Get(const Bytes& m, std::size_t at) {
  T v{};
  std::memcpy(&v, m.data() + at, sizeof(v));
  return v;
}

// A manifest in the repacked layout: `data` blocks, then an end record per package (sizes) and a zero record.
Bytes Make(std::uint32_t packages, const std::vector<Res>& res, const std::vector<Blk>& data,
           const std::vector<std::uint32_t>& package_sizes) {
  const std::size_t nr = res.size(), nb = data.size() + packages + 1;
  Bytes m(0xC0 + 32 * nr + 40 * nr + 16 * nb, 0);
  Put<std::uint32_t>(m, 0, packages);
  Put<std::uint32_t>(m, 4, 0x80000);
  const std::size_t counts[3] = {nr, nr, nb};
  for (int s = 0; s < 3; ++s) {
    const std::size_t sec = 0x10 + 0x40 * s;
    Put<std::uint64_t>(m, sec, 32 * counts[s]);
    Put<std::uint64_t>(m, sec + 0x10, 0x100000000ULL);
    Put<std::uint64_t>(m, sec + 0x18, 32);
    Put<std::uint64_t>(m, sec + 0x20, counts[s]);
    Put<std::uint64_t>(m, sec + 0x28, counts[s]);
  }
  std::size_t at = 0xC0;
  for (const Res& r : res) {
    Put(m, at, r.type);
    Put(m, at + 8, r.name);
    Put(m, at + 16, r.block);
    Put<std::uint32_t>(m, at + 24, 4);
    Put<std::uint16_t>(m, at + 28, 0x10);
    at += 32;
  }
  for (const Res& r : res) {
    Put(m, at, r.type);
    Put(m, at + 8, r.name);
    std::memset(m.data() + at + 16, r.info_tag, 24);
    at += 40;
  }
  for (const Blk& b : data) {
    Put(m, at, b.package), Put(m, at + 4, b.offset), Put(m, at + 8, b.compressed), Put(m, at + 12, b.size);
    at += 16;
  }
  for (std::uint32_t p = 0; p < packages; ++p) {
    Put(m, at, p), Put(m, at + 4, package_sizes[p]);
    at += 16;
  }
  return m;
}

TEST(ManifestMerge, KeepsTheInstalledAndLaysThePacksOwnOver) {
  // Installed: stock packages 0..2 plus another mod's package 3. Resources (1,1) (1,5) (2,7) (3,3); (3,3) is the
  // other mod's, in package 3.
  const Bytes base = Make(4, {{1, 1, 0, 0xA1}, {1, 5, 1, 0xA2}, {2, 7, 2, 0xA3}, {3, 3, 3, 0xA4}},
                          {{0, 0, 10, 20}, {1, 0, 11, 21}, {2, 0, 12, 22}, {3, 0, 13, 23}}, {100, 101, 102, 103});
  // Pack: stock 0..2 plus its own package 3. It changed (1,5) and added (4,9); (1,1) and (2,7) are stock to it.
  const Bytes pack = Make(4, {{1, 1, 0, 0xB1}, {1, 5, 3, 0xB2}, {2, 7, 1, 0xB3}, {4, 9, 4, 0xB4}},
                          {{0, 0, 10, 20}, {1, 0, 11, 21}, {2, 0, 12, 22}, {3, 0, 30, 40}, {3, 30, 31, 41}},
                          {100, 101, 102, 200});
  evr_combat::MergeResult r;
  std::string why;
  ASSERT_TRUE(evr_combat::MergeOwnResources(base, pack, 3, &r, &why)) << why;
  EXPECT_EQ(r.first_new, 4u);
  EXPECT_EQ(r.added_packages, 1u);
  EXPECT_EQ(r.added, 1u);
  EXPECT_EQ(r.replaced, 1u);

  evr_combat::RawManifest m;
  ASSERT_TRUE(evr_combat::ReadRawManifest(r.manifest, &m));
  EXPECT_EQ(m.packages, 5u);
  ASSERT_EQ(m.resources, 5u);
  ASSERT_EQ(m.blocks, 4u + 2u + 5u + 1u);  // base data, pack's own, end records, zero
  EXPECT_TRUE(evr_combat::HasEndRecords(m));

  auto res = [&](std::size_t i, std::size_t field) { return Get<std::uint32_t>(r.manifest, 0xC0 + 32 * i + field); };
  auto info = [&](std::size_t i) { return r.manifest[0xC0 + 32 * m.resources + 40 * i + 16]; };
  auto blk = [&](std::size_t i, std::size_t field) {
    return Get<std::uint32_t>(r.manifest, 0xC0 + 72 * m.resources + 16 * i + field);
  };
  // (1,1) installed; (1,5) the pack's, in its package now numbered 4; (2,7) installed; (3,3) the other mod's; (4,9)
  // added from the pack.
  EXPECT_EQ(Get<std::int64_t>(r.manifest, 0xC0 + 32 * 1 + 8), 5);
  EXPECT_EQ(res(0, 16), 0u);
  EXPECT_EQ(info(0), 0xA1);
  EXPECT_EQ(res(1, 16), 4u);
  EXPECT_EQ(info(1), 0xB2);
  EXPECT_EQ(res(2, 16), 2u);
  EXPECT_EQ(info(2), 0xA3);
  EXPECT_EQ(res(3, 16), 3u);
  EXPECT_EQ(info(3), 0xA4);
  EXPECT_EQ(res(4, 16), 5u);
  EXPECT_EQ(info(4), 0xB4);
  EXPECT_EQ(blk(3, 0), 3u);                      // the other mod's block stays
  EXPECT_EQ(blk(4, 0), 4u);
  EXPECT_EQ(blk(4, 8), 30u);  // the pack's blocks, package renumbered
  EXPECT_EQ(blk(5, 0), 4u);
  EXPECT_EQ(blk(5, 4), 30u);
  EXPECT_EQ(blk(9, 0), 3u);
  EXPECT_EQ(blk(9, 4), 103u);  // end records: the installed ones, then the pack's
  EXPECT_EQ(blk(10, 0), 4u);
  EXPECT_EQ(blk(10, 4), 200u);
  EXPECT_EQ(Get<std::uint64_t>(r.manifest, 0x10), 32u * 5);
  EXPECT_EQ(Get<std::uint64_t>(r.manifest, 0xB0), 12u);
}

TEST(ManifestMerge, RefusesWhatItCantMerge) {
  const Bytes ok = Make(2, {{1, 1, 0, 1}}, {{0, 0, 1, 1}}, {5, 6});
  Bytes stock_layout = ok;
  stock_layout[stock_layout.size() - 1] = 1;  // the zero record isn't zero
  evr_combat::MergeResult r;
  std::string why;
  EXPECT_FALSE(evr_combat::MergeOwnResources(stock_layout, ok, 1, &r, &why));
  EXPECT_FALSE(evr_combat::MergeOwnResources(ok, ok, 2, &r, &why));  // the pack adds no package
  EXPECT_FALSE(evr_combat::MergeOwnResources(Bytes(10), ok, 1, &r, &why));
}

}  // namespace

TEST(ManifestMerge, KeepsAnAppendedTailAndRepeatsInPlace) {
  // Installed: sorted stock run, then a repack's appended (unsorted) entries, one name twice.
  const Bytes base = Make(3, {{1, 1, 0, 0xA1}, {5, 5, 0, 0xA2}, {2, 2, 2, 0xA3}, {5, 5, 2, 0xA4}},
                          {{0, 0, 1, 1}, {1, 0, 1, 1}, {2, 0, 1, 1}}, {10, 11, 12});
  // Pack: stock 0..1, its own package 2 with (5,5) changed and (0,9) added.
  const Bytes pack = Make(3, {{0, 9, 2, 0xB1}, {1, 1, 0, 0xB2}, {5, 5, 2, 0xB3}},
                          {{0, 0, 1, 1}, {1, 0, 1, 1}, {2, 0, 7, 8}}, {10, 11, 70});
  evr_combat::MergeResult r;
  std::string why;
  ASSERT_TRUE(evr_combat::MergeOwnResources(base, pack, 2, &r, &why)) << why;
  EXPECT_EQ(r.replaced, 1u);
  EXPECT_EQ(r.added, 1u);
  evr_combat::RawManifest m;
  ASSERT_TRUE(evr_combat::ReadRawManifest(r.manifest, &m));
  ASSERT_EQ(m.resources, 5u);
  auto name = [&](std::size_t i) { return Get<std::int64_t>(r.manifest, 0xC0 + 32 * i + 8); };
  auto info = [&](std::size_t i) { return r.manifest[0xC0 + 32 * m.resources + 40 * i + 16]; };
  EXPECT_EQ(name(0), 1);
  EXPECT_EQ(info(0), 0xA1);
  EXPECT_EQ(info(1), 0xB3);  // both (5,5) entries are the pack's now, where they were
  EXPECT_EQ(name(2), 2);
  EXPECT_EQ(info(2), 0xA3);
  EXPECT_EQ(info(3), 0xB3);
  EXPECT_EQ(name(4), 9);
  EXPECT_EQ(info(4), 0xB1);  // added at the end
}
