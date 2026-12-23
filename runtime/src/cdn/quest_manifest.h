// cdn/quest_manifest.h: package sets laid over a Quest's installed manifest, pure logic (the CDN's content packs, and
// the names and model sets of posters and cosmetics packs). The merge itself is combat/manifest_merge.h, unchanged.
//
// The Quest keeps a manifest's blocks differently from the repacked PC layout that merge wants:
//   Quest:    package 0's blocks, package 0's end record, package 1's blocks, package 1's end record, ...
//   repacked: every package's blocks, then every end record, then a zero record
// (read from the stock 48037dc70b0ecab2 and from the shipped combined one, 2026-12-21). An end record is (package, its
// file size, x, 0): x is 0 or, in the stock files, a number nothing reads; it is kept. So a set is turned into the
// repacked layout, merged there, and turned back. Row order is free on Quest: CPackageManifest::AddPackage (libr15
// 0x2540904) inserts every row in sorted order itself, and a row of a key it already has replaces that one.
//
// A manifest file is "ZSTD", u32 16, u64 raw size, u64 compressed size, one zstd frame. Header only, no platform code,
// no exceptions but std::bad_alloc. Tests: tests/cdn/test_quest_manifest.cpp.
#pragma once

#include <zstd.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "combat/manifest_merge.h"

namespace evr_cdn {

using Bytes = evr_combat::Bytes;

inline constexpr std::uint64_t kMaxManifestBytes = 64ull << 20;

/// The manifest in a manifest file; false when it is not one.
inline bool OpenManifestFile(const std::string& file, Bytes* out) {
  if (file.size() < 24 || std::memcmp(file.data(), "ZSTD", 4) != 0) return false;
  std::uint64_t raw = 0, packed = 0;
  std::memcpy(&raw, file.data() + 8, 8);
  std::memcpy(&packed, file.data() + 16, 8);
  if (raw < 0xC0 || raw > kMaxManifestBytes || packed > file.size() - 24) return false;
  out->assign(static_cast<std::size_t>(raw), 0);
  const std::size_t n = ZSTD_decompress(out->data(), out->size(), file.data() + 24, static_cast<std::size_t>(packed));
  return !ZSTD_isError(n) && n == raw;
}

inline std::string MakeManifestFile(const Bytes& raw) {
  std::string file(24 + ZSTD_compressBound(raw.size()), '\0');
  const std::size_t n = ZSTD_compress(&file[24], file.size() - 24, raw.data(), raw.size(), 1);
  if (ZSTD_isError(n)) return {};
  file.resize(24 + n);
  const std::uint32_t head = 16;
  const std::uint64_t sizes[2] = {raw.size(), n};
  std::memcpy(&file[0], "ZSTD", 4);
  std::memcpy(&file[4], &head, 4);
  std::memcpy(&file[8], sizes, 16);
  return file;
}

namespace quest_manifest_detail {
using evr_combat::merge_detail::Get;
using evr_combat::merge_detail::Put;

inline void PutCounts(Bytes* m, std::size_t resources, std::size_t blocks) {
  const std::size_t count[3] = {resources, resources, blocks}, size[3] = {32, 40, 16};
  for (int s = 0; s < 3; ++s) {
    std::uint8_t* sec = m->data() + 0x10 + 0x40 * s;
    Put<std::uint64_t>(sec, count[s] * size[s]);
    Put<std::uint64_t>(sec + 0x20, count[s]);
    Put<std::uint64_t>(sec + 0x28, count[s]);
  }
}

/// `m` with its blocks replaced by `blocks` and each resource's block number put through `renumber`.
inline bool Rebuild(const Bytes& m, const evr_combat::RawManifest& r, const std::vector<std::uint32_t>& renumber,
                    const Bytes& blocks, Bytes* out) {
  const std::size_t rows = 0xC0 + 72 * r.resources;
  out->assign(m.begin(), m.begin() + static_cast<std::ptrdiff_t>(rows));
  out->insert(out->end(), blocks.begin(), blocks.end());
  PutCounts(out, r.resources, blocks.size() / 16);
  for (std::size_t i = 0; i < r.resources; ++i) {
    std::uint8_t* at = out->data() + 0xC0 + 32 * i + 16;
    const std::uint32_t b = Get<std::uint32_t>(at);
    if (b >= renumber.size() || renumber[b] == UINT32_MAX) return false;
    Put<std::uint32_t>(at, renumber[b]);
  }
  return true;
}
}  // namespace quest_manifest_detail

/// The repacked form of `m` (Quest or already repacked layout). `ends` gets each package's end word (x above).
inline bool ToRepacked(const Bytes& m, Bytes* out, std::vector<std::uint32_t>* ends) {
  using namespace quest_manifest_detail;
  evr_combat::RawManifest r;
  if (!evr_combat::ReadRawManifest(m, &r) || r.packages > 4096) return false;
  ends->assign(r.packages, 0);
  if (evr_combat::HasEndRecords(r)) return *out = m, true;
  std::vector<std::uint32_t> renumber(r.blocks, UINT32_MAX);
  Bytes data, tail;
  std::uint32_t package = 0;
  for (std::size_t i = 0; i < r.blocks; ++i) {
    const std::uint8_t* b = r.blk + 16 * i;
    if (package >= r.packages || Get<std::uint32_t>(b) != package) return false;
    if (Get<std::uint32_t>(b + 12) != 0) {
      renumber[i] = static_cast<std::uint32_t>(data.size() / 16);
      data.insert(data.end(), b, b + 16);
      continue;
    }
    (*ends)[package] = Get<std::uint32_t>(b + 8);
    tail.insert(tail.end(), b, b + 16);
    Put<std::uint32_t>(tail.data() + tail.size() - 8, 0);
    ++package;
  }
  if (package != r.packages) return false;
  tail.insert(tail.end(), 16, 0);
  data.insert(data.end(), tail.begin(), tail.end());
  return Rebuild(m, r, renumber, data, out);
}

/// The Quest form of a repacked manifest whose packages end with `ends`.
inline bool ToQuest(const Bytes& m, const std::vector<std::uint32_t>& ends, Bytes* out) {
  using namespace quest_manifest_detail;
  evr_combat::RawManifest r;
  if (!evr_combat::ReadRawManifest(m, &r) || !evr_combat::HasEndRecords(r) || ends.size() != r.packages) return false;
  const std::size_t data = r.blocks - 1 - r.packages;
  std::vector<std::uint32_t> renumber(data, UINT32_MAX);
  Bytes blocks;
  std::size_t i = 0;
  for (std::uint32_t p = 0; p < r.packages; ++p) {
    for (; i < data && Get<std::uint32_t>(r.blk + 16 * i) == p; ++i) {
      renumber[i] = static_cast<std::uint32_t>(blocks.size() / 16);
      blocks.insert(blocks.end(), r.blk + 16 * i, r.blk + 16 * i + 16);
    }
    const std::uint8_t* e = r.blk + 16 * (data + p);
    blocks.insert(blocks.end(), e, e + 16);
    Put<std::uint32_t>(blocks.data() + blocks.size() - 8, ends[p]);
  }
  return i == data && Rebuild(m, r, renumber, blocks, out);
}

/// A manifest as the game will be given it, and which file each package it added is read from.
struct Layered {
  Bytes repacked;
  std::vector<std::uint32_t> ends;            // per package
  std::map<std::uint32_t, std::string> files;  // package number -> file; the installed packages are not in it
  std::size_t added = 0, replaced = 0;         // resources, over all sets
};

inline bool StartFrom(const Bytes& installed, Layered* out) {
  *out = Layered{};
  return ToRepacked(installed, &out->repacked, &out->ends);
}

/// Lays a set over `base`: its manifest and the files of the packages it brings. Those must be the manifest's last
/// packages; any before them are the installed ones it was built on. `base` is unchanged when it returns false.
inline bool LayOver(Layered* base, const Bytes& manifest, const std::map<std::uint32_t, std::string>& files,
                    std::string* why) {
  Bytes pack;
  std::vector<std::uint32_t> pack_ends;
  if (!ToRepacked(manifest, &pack, &pack_ends)) return *why = "its manifest has an unknown layout", false;
  if (files.empty()) return *why = "it brings no package", false;
  const std::uint32_t first = files.begin()->first;
  if (files.rbegin()->first + 1 != pack_ends.size() || files.rbegin()->first + 1 - first != files.size())
    return *why = "its package files are not the last ones of its manifest", false;
  evr_combat::MergeResult r;
  if (!evr_combat::MergeOwnResources(base->repacked, pack, first, &r, why)) return false;
  base->repacked = std::move(r.manifest);
  for (std::uint32_t k = 0; k < r.added_packages; ++k) {
    base->files[r.first_new + k] = files.at(first + k);
    base->ends.push_back(pack_ends[first + k]);
  }
  base->added += r.added;
  base->replaced += r.replaced;
  return true;
}

/// Takes out of `pack` the resources that `base` (repacked) has already, all of them or only those called `name`: laid over
/// it, the pack then leaves the base's own in place. False: not a manifest.
inline bool KeepOnlyNew(const Bytes& base, Bytes* pack, const std::uint64_t* name = nullptr) {
  using namespace quest_manifest_detail;
  evr_combat::RawManifest b, p;
  if (!evr_combat::ReadRawManifest(base, &b) || !evr_combat::ReadRawManifest(*pack, &p)) return false;
  std::set<std::pair<std::uint64_t, std::uint64_t>> has;
  const auto key = [](const std::uint8_t* r) { return std::make_pair(Get<std::uint64_t>(r), Get<std::uint64_t>(r + 8)); };
  for (std::size_t i = 0; i < b.resources; ++i) has.insert(key(b.res + 32 * i));
  Bytes res, info;
  for (std::size_t i = 0; i < p.resources; ++i) {
    const auto k = key(p.res + 32 * i);
    if ((name == nullptr || k.second == *name) && has.count(k) != 0) continue;
    res.insert(res.end(), p.res + 32 * i, p.res + 32 * i + 32);
    info.insert(info.end(), p.info + 40 * i, p.info + 40 * i + 40);
  }
  Bytes out(pack->begin(), pack->begin() + 0xC0);
  out.insert(out.end(), res.begin(), res.end());
  out.insert(out.end(), info.begin(), info.end());
  out.insert(out.end(), p.blk, p.blk + 16 * p.blocks);
  PutCounts(&out, res.size() / 32, p.blocks);
  *pack = std::move(out);
  return true;
}

/// The size package `n` of a manifest must have on disk (its end record).
inline bool PackageSize(const Bytes& manifest, std::uint32_t n, std::uint64_t* out) {
  using namespace quest_manifest_detail;
  Bytes m;
  std::vector<std::uint32_t> ends;
  evr_combat::RawManifest r;
  if (!ToRepacked(manifest, &m, &ends) || !evr_combat::ReadRawManifest(m, &r) || n >= r.packages) return false;
  *out = Get<std::uint32_t>(r.blk + 16 * (r.blocks - 1 - r.packages + n) + 4);
  return true;
}

}  // namespace evr_cdn
