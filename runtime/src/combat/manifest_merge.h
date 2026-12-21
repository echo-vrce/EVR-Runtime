#pragma once

// EchoCombat's assets over any installed game data, only the ones it changed or added.
//
// EchoCombat's pack ships manifests built from a stock manifest: the stock packages (0 .. stock_packages-1) and its
// own added packages after them, holding every resource it changed or added. An installed manifest that isn't stock
// (repacked by another mod, e.g. with its own extra packages) can't take the pack's manifest whole: that would drop
// whatever the other mod added. So the merge keeps the installed manifest as it is and lays the pack's own resources
// over it: the pack's added packages get numbers after the installed ones, every resource of the pack that lives in
// one of them is added (or replaces the installed entry of the same type and name), and nothing else changes.
//
// Layout (decompressed manifest, as rad_archive_tool / evrtool repack it): a 0xC0-byte header (u32 package count,
// u32 flags; sections at 0x10, 0x50, 0x90 with a byte length at +0 and the count at +0x20 and +0x28), the resource
// records (32 bytes: type, name, u32 block, u32 offset, u32 size, u16, u16), one 40-byte info record per resource
// (type, name, 24 bytes), the block records (16 bytes: u32 package, u32 offset, u32 compressed, u32 size) whose last
// ones are an end record per package (package, its file size, 0, 0) and a zero record. Resources and infos are in
// signed (type, name) order, except what a repack appended after them. A manifest without that tail (the game's
// stock layout) isn't merged.
//
// Pure logic, header only, no platform headers, no exceptions. Tests: tests/combat/test_manifest_merge.cpp.

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace evr_combat {

using Bytes = std::vector<std::uint8_t>;

struct RawManifest {
  std::uint32_t packages = 0;
  std::size_t resources = 0, blocks = 0;  // record counts (blocks include the tail)
  const std::uint8_t* res = nullptr;      // into the bytes it was read from
  const std::uint8_t* info = nullptr;
  const std::uint8_t* blk = nullptr;
};

namespace merge_detail {
template <typename T>
inline T Get(const std::uint8_t* p) {
  T v{};
  std::memcpy(&v, p, sizeof(v));
  return v;
}
template <typename T>
inline void Put(std::uint8_t* p, T v) {
  std::memcpy(p, &v, sizeof(v));
}
}  // namespace merge_detail

/// Reads a decompressed manifest's sections. False when the sizes don't add up.
inline bool ReadRawManifest(const Bytes& m, RawManifest* out) {
  using merge_detail::Get;
  if (m.size() < 0xC0) return false;
  const std::uint64_t nr = Get<std::uint64_t>(m.data() + 0x30), ni = Get<std::uint64_t>(m.data() + 0x70),
                      nb = Get<std::uint64_t>(m.data() + 0xB0);
  if (nr != ni || nr > (1u << 24) || nb > (1u << 24) || 0xC0 + 32 * nr + 40 * ni + 16 * nb != m.size()) return false;
  out->packages = Get<std::uint32_t>(m.data());
  out->resources = static_cast<std::size_t>(nr);
  out->blocks = static_cast<std::size_t>(nb);
  out->res = m.data() + 0xC0;
  out->info = out->res + 32 * nr;
  out->blk = out->info + 40 * ni;
  return out->packages > 0;
}

/// True when the manifest's blocks end with an end record per package (0, 1, ... with no data) and a zero record.
inline bool HasEndRecords(const RawManifest& m) {
  using merge_detail::Get;
  if (m.blocks < m.packages + 1) return false;
  const std::uint8_t* zero = m.blk + 16 * (m.blocks - 1);
  for (int i = 0; i < 16; ++i)
    if (zero[i] != 0) return false;
  const std::size_t first = m.blocks - 1 - m.packages;
  for (std::uint32_t p = 0; p < m.packages; ++p) {
    const std::uint8_t* e = m.blk + 16 * (first + p);
    if (Get<std::uint32_t>(e) != p || Get<std::uint32_t>(e + 8) != 0 || Get<std::uint32_t>(e + 12) != 0) return false;
  }
  return true;
}

struct MergeResult {
  Bytes manifest;               // the merged manifest, decompressed
  std::uint32_t first_new = 0;  // the merged number of the pack's first added package
  std::uint32_t added_packages = 0;
  std::size_t added = 0, replaced = 0;
};

/// Lays the resources `pack` keeps in its added packages (stock_packages and up) over `base`. Both are decompressed
/// manifests in the layout above. False (with why) when either isn't, or the pack has no added package.
inline bool MergeOwnResources(const Bytes& base, const Bytes& pack, std::uint32_t stock_packages, MergeResult* out,
                              std::string* why) {
  using merge_detail::Get;
  using merge_detail::Put;
  RawManifest b, p;
  if (!ReadRawManifest(base, &b) || !HasEndRecords(b)) return *why = "the installed manifest isn't in the repacked layout", false;
  if (!ReadRawManifest(pack, &p) || !HasEndRecords(p)) return *why = "the pack's manifest isn't in the repacked layout", false;
  if (p.packages <= stock_packages) return *why = "the pack adds no package", false;
  const std::uint32_t added_packages = p.packages - stock_packages;
  const std::size_t base_data = b.blocks - 1 - b.packages, pack_data = p.blocks - 1 - p.packages;

  // The pack's own blocks, in order, and their merged numbers.
  std::vector<std::uint32_t> remap(pack_data, UINT32_MAX);
  std::vector<std::size_t> own_blocks;
  for (std::size_t i = 0; i < pack_data; ++i)
    if (Get<std::uint32_t>(p.blk + 16 * i) >= stock_packages) {
      remap[i] = static_cast<std::uint32_t>(base_data + own_blocks.size());
      own_blocks.push_back(i);
    }

  // The base's resources stay where they are (a repacked manifest appends what it adds after the sorted stock run,
  // and may list a (type, name) twice: the game reads it that way). The pack's own resources replace every installed
  // entry of the same type and name, in place; the rest are appended, in the pack's order.
  struct Entry {
    const std::uint8_t* res;
    const std::uint8_t* info;
    std::uint32_t block;  // merged block number
  };
  struct Key {
    std::int64_t type, name;
    bool operator<(const Key& o) const { return type != o.type ? type < o.type : name < o.name; }
  };
  std::vector<Entry> all;
  all.reserve(b.resources + p.resources);
  std::map<Key, std::vector<std::size_t>> where;
  for (std::size_t i = 0; i < b.resources; ++i) {
    const std::uint8_t* r = b.res + 32 * i;
    all.push_back({r, b.info + 40 * i, Get<std::uint32_t>(r + 16)});
    where[{Get<std::int64_t>(r), Get<std::int64_t>(r + 8)}].push_back(i);
  }
  std::size_t added = 0, replaced = 0;
  for (std::size_t i = 0; i < p.resources; ++i) {
    const std::uint8_t* r = p.res + 32 * i;
    const std::uint32_t blk = Get<std::uint32_t>(r + 16);
    if (blk >= pack_data) return *why = "a pack resource points past its blocks", false;
    if (remap[blk] == UINT32_MAX) continue;  // a stock resource: the installed one stays
    const Entry e{r, p.info + 40 * i, remap[blk]};
    auto it = where.find(Key{Get<std::int64_t>(r), Get<std::int64_t>(r + 8)});
    if (it != where.end()) {
      for (std::size_t at : it->second) all[at] = e;
      ++replaced;
    } else {
      where[Key{Get<std::int64_t>(r), Get<std::int64_t>(r + 8)}].push_back(all.size());
      all.push_back(e);
      ++added;
    }
  }

  // Write it out: the base's header with the new counts, resources, infos, blocks, end records, zero record.
  const std::size_t nr = all.size(), nb = base_data + own_blocks.size() + b.packages + added_packages + 1;
  Bytes m(0xC0 + 32 * nr + 40 * nr + 16 * nb, 0);
  std::memcpy(m.data(), base.data(), 0xC0);
  Put<std::uint32_t>(m.data(), b.packages + added_packages);
  const std::size_t counts[3] = {nr, nr, nb};
  for (int s = 0; s < 3; ++s) {
    std::uint8_t* sec = m.data() + 0x10 + 0x40 * s;
    const std::uint64_t old_count = Get<std::uint64_t>(sec + 0x20), old_len = Get<std::uint64_t>(sec);
    const std::uint64_t per = old_count != 0 ? old_len / old_count : 32;  // 32 in every manifest seen
    Put<std::uint64_t>(sec, per * counts[s]);
    Put<std::uint64_t>(sec + 0x20, counts[s]);
    Put<std::uint64_t>(sec + 0x28, counts[s]);
  }
  std::uint8_t* res = m.data() + 0xC0;
  std::uint8_t* info = res + 32 * nr;
  std::uint8_t* blk = info + 40 * nr;
  for (const Entry& e : all) {
    std::memcpy(res, e.res, 32);
    Put<std::uint32_t>(res + 16, e.block);
    std::memcpy(info, e.info, 40);
    res += 32;
    info += 40;
  }
  std::memcpy(blk, b.blk, 16 * base_data);
  blk += 16 * base_data;
  for (std::size_t i : own_blocks) {
    std::memcpy(blk, p.blk + 16 * i, 16);
    Put<std::uint32_t>(blk, Get<std::uint32_t>(blk) - stock_packages + b.packages);
    blk += 16;
  }
  std::memcpy(blk, b.blk + 16 * base_data, 16 * b.packages);
  blk += 16 * b.packages;
  for (std::uint32_t k = 0; k < added_packages; ++k) {
    const std::uint8_t* e = p.blk + 16 * (pack_data + stock_packages + k);
    std::memcpy(blk, e, 16);
    Put<std::uint32_t>(blk, b.packages + k);
    blk += 16;
  }
  // (the zero record is already zero)
  out->manifest = std::move(m);
  out->first_new = b.packages;
  out->added_packages = added_packages;
  out->added = added;
  out->replaced = replaced;
  return true;
}

}  // namespace evr_combat
