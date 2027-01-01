// maps/combat_terminal.h: one more lobby terminal, in the Combat section between its two equipment stations. Pure byte
// logic on two levels' tables as the game reads them, for PC and Quest: no map pack is changed.
//
// The lobby has one live terminal screen. The script transform_jumper moves it to the nearest of ten places around the
// center, so each player sees it where they stand. We add an eleventh place to that list (the lobby's level), and under it
// a copy of an equipment station's stand (the Combat section's level). A stand is two fixed pieces of the level. Their model
// has no shader for a loose piece: as one, the level fails to load and the game crashes (0x14151f046 on PC).
// A center terminal's screen sits on its stand exactly as a station's does: same height, same tilt.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "evr/symbol.h"

namespace evr_combat_terminal {

using Bytes = std::vector<std::uint8_t>;
using u64 = std::uint64_t;
using Pose = std::array<float, 10>;  // rotation x y z w, place x y z, scale x y z

inline constexpr u64 kLobbyPc = 0xd09afd15b1c75c04ull;      // mpl_lobby_b2
inline constexpr u64 kLobbyQuest = 0x05361c73bb73db19ull;   // mpl_lobby_b2_lowspec
inline constexpr u64 kCombatPc = 0xcb9977f7fc2b4526ull;     // mpl_lobby_b_combat
inline constexpr u64 kCombatQuest = 0xc4e45d08acbbf6e1ull;  // mpl_lobby_b_combat_lowspec

inline constexpr u64 kOldPlace = 0xa0bda24363f15ce3ull;    // the first of the ten: the new one is a copy
inline constexpr u64 kJumper = 0x904d91721de16a9eull;      // owns the script that moves the screen
inline constexpr u64 kScreen = 0x9bcee002b470481bull;      // the lobby's one live screen
inline constexpr u64 kPlaceList = 0x435b11691ea4fc11ull;   // its list of places: 16 entries, ten in use
inline constexpr u64 kListCount = 0x6fba91117ba68063ull;   // its variable list_count: 10
inline constexpr u64 kOldBody = 0x287df36d6459f48eull;     // a station's stand
inline constexpr u64 kOldPanel = 0x505aed9a6daef266ull;    // its small piece at the screen's lower edge

inline constexpr u64 kPlace = evr::Symbol64("evr_combat_terminal_place");
inline constexpr u64 kBody = evr::Symbol64("evr_combat_terminal_stand");
inline constexpr u64 kPanel = evr::Symbol64("evr_combat_terminal_panel");

inline constexpr u64 kPanelShape = evr::Symbol64("~instance_phys", 0xabcd0843e9348a7dull);
inline constexpr u64 kBodyShape = evr::Symbol64("~instance_phys", 0x138126d7bfa488ebull);  // the stand's model
inline constexpr float kAwake = 64.0f;  // metres from the lobby's centre; the place is 54 away

// The stations' stands are at (38.911, -35.694) and (41.183, -37.006), turned -15 and -105 degrees. They stand on a
// circle of 1.855 m and face its middle: ours is on it too, halfway between them.
inline constexpr Pose kBodyPose{0.0f, -0.5f, 0.0f, 0.8660254f, 39.77533f, -0.329f, -36.82042f, 1.0f, 1.0f, 1.0f};
inline constexpr Pose kPlacePose{-0.3696438f, 0.2391176f, 0.0990458f, 0.8923991f, 39.87083f, 0.1616f, -36.655006f, 1.0f, 1.0f, 1.0f};
inline constexpr Pose kPanelPose{-0.3696438f, 0.2391176f, 0.0990458f, 0.8923991f, 39.93543f, 0.0624f, -36.543115f, 1.0f, 1.0f, 1.0f};

struct Copy {
  u64 from, id;
  Pose pose;
};
inline const std::vector<Copy>& Places() {
  static const std::vector<Copy> v{{kOldPlace, kPlace, kPlacePose}};
  return v;
}
inline const std::vector<Copy>& Stand() {
  static const std::vector<Copy> v{{kOldBody, kBody, kBodyPose}, {kOldPanel, kPanel, kPanelPose}};
  return v;
}

namespace detail {

template <class T>
T Get(const Bytes& b, std::size_t at) {
  T v{};
  if (at <= b.size() && sizeof v <= b.size() - at) std::memcpy(&v, b.data() + at, sizeof v);
  return v;
}
template <class T>
void Put(Bytes* b, std::size_t at, T v) {
  std::memcpy(b->data() + at, &v, sizeof v);
}
inline bool Fail(std::string* why, const char* what) {
  *why = what;
  return false;
}
inline std::size_t Up(std::size_t n, std::size_t a) { return a < 2 ? n : (n + a - 1) / a * a; }

/// The 56-byte header in front of the game's arrays: +8 bytes, +24 alignment, +40 room, +48 count.
struct Array {
  std::size_t header = 0, stride = 0, align = 0, room = 0, count = 0;
  Bytes rows;

  bool Read(const Bytes& b, std::size_t at, std::size_t rowSize, std::size_t rowAlign, std::size_t* cursor) {
    header = at, stride = rowSize;
    const u64 size = Get<u64>(b, at + 8), r = Get<u64>(b, at + 40), n = Get<u64>(b, at + 48);
    if (at + 56 > b.size() || n > r || r > 0x100000 || size != r * rowSize) return false;
    align = std::max<std::size_t>(Get<std::uint32_t>(b, at + 24), rowAlign);
    if (align > 64) return false;
    room = r, count = n;
    if (n == 0) return true;
    const std::size_t from = Up(*cursor, align);
    if (from > b.size() || n * rowSize > b.size() - from) return false;
    rows.assign(b.begin() + from, b.begin() + from + n * rowSize);
    *cursor = from + n * rowSize;
    return true;
  }
  void Append(const void* row) {
    const auto* p = static_cast<const std::uint8_t*>(row);
    rows.insert(rows.end(), p, p + stride);
    ++count;
  }
  void Write(Bytes* out) {
    room = std::max(room, count);
    Put<u64>(out, header + 8, room * stride);
    Put<u64>(out, header + 40, room);
    Put<u64>(out, header + 48, count);
    if (count == 0) return;
    out->resize(Up(out->size(), align));
    out->insert(out->end(), rows.begin(), rows.end());
  }
};

/// The rows of a table that is nothing but rows: how many there are; 0 when it is anything else.
inline std::size_t Flat(const Bytes& b, std::size_t stride) {
  const u64 room = Get<u64>(b, 40), n = Get<u64>(b, 48);
  return n != 0 && n == room && n < 0x100000 && Get<u64>(b, 8) == n * stride && b.size() == 56 + n * stride ? n : 0;
}

}  // namespace detail

/// CTransformCR (176), CLevelAABBCR (56), and the first step for the two cull tables (32): a copy of the one
/// row of `from` for each new actor. A pose is written where `poseAt` says (0: the table has none).
inline bool AppendRows(const Bytes& in, std::size_t stride, std::size_t poseAt, const std::vector<Copy>& copies, Bytes* out,
                       std::string* why) {
  using namespace detail;
  const std::size_t n = Flat(in, stride);
  if (n == 0) return Fail(why, "not the known table");
  Bytes b(in);
  b.reserve(in.size() + copies.size() * stride);
  for (const Copy& c : copies) {
    std::size_t row = 0;
    for (std::size_t at = 56; at < in.size(); at += stride) {
      const u64 owner = Get<u64>(in, at + 8);
      if (owner == c.id) return Fail(why, "already there");
      if (owner != c.from) continue;
      if (row != 0) return Fail(why, "the piece to copy has several rows");
      row = at;
    }
    if (row == 0) return Fail(why, "the piece to copy is not there");
    const std::size_t to = b.size();
    b.resize(to + stride);
    std::memcpy(b.data() + to, in.data() + row, stride);
    Put(&b, to + 8, c.id);
    if (poseAt != 0) std::memcpy(b.data() + to + poseAt, c.pose.data(), sizeof(Pose));
  }
  Put<u64>(&b, 8, (n + copies.size()) * stride);
  Put<u64>(&b, 40, n + copies.size());
  Put<u64>(&b, 48, n + copies.size());
  *out = std::move(b);
  return true;
}

/// CActorDataResource: a header of 784 bytes with 13 arrays; the new actors come last, without a parent, a name or a group.
inline bool AppendActors(const Bytes& in, const std::vector<Copy>& copies, Bytes* out, std::string* why) {
  using namespace detail;
  constexpr std::size_t kHeader = 784;
  constexpr std::size_t kAt[13] = {0, 64, 128, 184, 240, 296, 352, 408, 464, 528, 592, 656, 720};
  constexpr std::size_t kStride[13] = {16, 64, 8, 8, 8, 48, 2, 2, 8, 8, 8, 8, 8};
  constexpr std::size_t kAlign[13] = {8, 8, 8, 8, 8, 4, 2, 2, 8, 8, 8, 8, 8};
  constexpr std::size_t kBits[5] = {520, 584, 648, 712, 776};
  if (in.size() < kHeader) return Fail(why, "too short");
  Array a[13];
  std::size_t cursor = kHeader;
  Bytes groups;  // the arrays of the groups' members, behind their rows
  for (int i = 0; i < 13; ++i) {
    if (!a[i].Read(in, kAt[i], kStride[i], kAlign[i], &cursor)) return Fail(why, "not the known actor table");
    if (i != 1) continue;
    const std::size_t from = cursor;
    for (std::size_t g = 0; g < a[1].count; ++g) {
      Array m;
      Bytes head(a[1].rows.begin() + g * 64 + 8, a[1].rows.begin() + g * 64 + 64);
      const u64 n = Get<u64>(head, 48);
      if (n > in.size() || Get<std::uint32_t>(head, 24) > 2) return Fail(why, "a group is not the known one");
      if (n != 0) cursor = Up(cursor, 2) + n * 2;
      if (cursor > in.size()) return Fail(why, "a group is not the known one");
    }
    groups.assign(in.begin() + from, in.begin() + cursor);
  }
  const std::size_t n = a[2].count;
  if (cursor != in.size() || n == 0 || n + copies.size() >= 0xffff) return Fail(why, "not the known actor table");
  for (int i = 3; i < 8; ++i)
    if (a[i].count != n) return Fail(why, "not the known actor table");
  for (int i = 0; i < 5; ++i)
    if (a[8 + i].count != (n + 63) / 64 || Get<u64>(in, kBits[i]) != n) return Fail(why, "not the known actor table");
  std::size_t next = n;
  for (const Copy& c : copies) {
    std::size_t from = n;
    for (std::size_t i = 0; i < n; ++i)
      if (Get<u64>(a[2].rows, i * 8) == c.from) from = i;
    if (from == n) return Fail(why, "the piece to copy is not there");
    // the keys are sorted as signed numbers
    std::size_t k = 0;
    while (k < a[0].count && Get<std::int64_t>(a[0].rows, k * 16) < static_cast<std::int64_t>(c.id)) ++k;
    if (k < a[0].count && Get<u64>(a[0].rows, k * 16) == c.id) return Fail(why, "already there");
    const u64 key[2] = {c.id, next}, none = ~0ull;
    const auto* p = reinterpret_cast<const std::uint8_t*>(key);
    a[0].rows.insert(a[0].rows.begin() + k * 16, p, p + 16);
    ++a[0].count;
    a[2].Append(&c.id), a[3].Append(&none), a[4].Append(&none);
    std::uint8_t row[48];
    std::memcpy(row, a[5].rows.data() + from * 48, 48);
    std::memcpy(row, c.pose.data(), sizeof(Pose));
    a[5].Append(row);
    const std::uint16_t pooled = Get<std::uint16_t>(a[6].rows, from * 2), parent = 0xffff;
    a[6].Append(&pooled), a[7].Append(&parent);
    for (int i = 8; i < 13; ++i) {
      const u64 zero = 0;
      if (next / 64 == a[i].count) a[i].Append(&zero);
      if (Get<u64>(a[i].rows, from / 64 * 8) >> (from % 64) & 1)
        Put<u64>(&a[i].rows, next / 64 * 8, Get<u64>(a[i].rows, next / 64 * 8) | 1ull << (next % 64));
    }
    ++next;
  }
  Bytes b(in.begin(), in.begin() + kHeader);
  b.reserve(in.size() + copies.size() * 256);
  for (int i = 0; i < 13; ++i) {
    a[i].Write(&b);
    if (i == 1) b.insert(b.end(), groups.begin(), groups.end());
  }
  for (const std::size_t at : kBits) Put<u64>(&b, at, next);
  *out = std::move(b);
  return true;
}

/// CStaticInstanceModelCR: twelve arrays, all but two with a row for each piece; the new pieces come last.
inline bool AppendPieces(const Bytes& in, const std::vector<Copy>& copies, Bytes* out, std::string* why) {
  using namespace detail;
  constexpr int kArrays = 12, kBits = 1, kNames = 2, kNone = 9, kRows = 11;
  constexpr std::size_t kAt[kArrays] = {0, 56, 120, 176, 232, 288, 344, 400, 456, 512, 568, 624};
  constexpr std::size_t kStride[kArrays] = {24, 8, 8, 2, 8, 16, 2, 2, 4, 8, 2, 88};
  constexpr std::size_t kAlign[kArrays] = {8, 8, 8, 2, 8, 4, 2, 2, 4, 8, 2, 8};
  constexpr std::size_t kHeader = 680, kBitCount = 112;
  if (in.size() < kHeader) return Fail(why, "too short");
  Array a[kArrays];
  std::size_t cursor = kHeader;
  for (int i = 0; i < kArrays; ++i)
    if (!a[i].Read(in, kAt[i], kStride[i], kAlign[i], &cursor)) return Fail(why, "not the known table of pieces");
  const std::size_t n = a[kRows].count;
  for (int i = 0; i < kArrays; ++i)
    if (i != kBits && i != kNames && a[i].count != (i == kNone ? 0 : n)) return Fail(why, "not the known table of pieces");
  if (cursor != in.size() || n == 0 || Get<u64>(in, kBitCount) != n || a[kBits].count != (n + 63) / 64)
    return Fail(why, "not the known table of pieces");
  for (const Copy& c : copies) {
    std::size_t from = n;
    for (std::size_t i = 0; i < a[kRows].count; ++i) {
      const u64 owner = Get<u64>(a[kRows].rows, i * kStride[kRows] + 8);
      if (owner == c.id) return Fail(why, "already there");
      if (owner == c.from) from = i;
    }
    if (from == n) return Fail(why, "the piece to copy is not there");
    const std::size_t to = a[kRows].count;
    for (int i = 0; i < kArrays; ++i) {
      if (i == kBits || i == kNames || i == kNone) continue;
      Bytes row(a[i].rows.begin() + from * kStride[i], a[i].rows.begin() + (from + 1) * kStride[i]);
      if (i == 0 || i == kRows) Put(&row, 8, c.id);
      a[i].Append(row.data());
    }
    const u64 zero = 0;
    if (to / 64 == a[kBits].count) a[kBits].Append(&zero);
    if (Get<u64>(a[kBits].rows, from / 64 * 8) >> (from % 64) & 1)
      Put<u64>(&a[kBits].rows, to / 64 * 8, Get<u64>(a[kBits].rows, to / 64 * 8) | 1ull << (to % 64));
  }
  Bytes b(in.begin(), in.begin() + kHeader);
  b.reserve(in.size() + copies.size() * 256);
  for (Array& x : a) x.Write(&b);
  Put<u64>(&b, kBitCount, a[kRows].count);
  *out = std::move(b);
  return true;
}

/// CFrustumCullCR and COcclusionCullCR: the fixed pieces first, in one block, then the loose ones (u32 +20: 0 and 1). The game
/// keeps what is seen of the fixed ones only for that block: a new one behind the loose ones is never drawn.
inline bool AddCullRows(const Bytes& in, const std::vector<Copy>& copies, Bytes* out, std::string* why) {
  using namespace detail;
  constexpr std::size_t kRow = 32, kKind = 20;
  const std::size_t n = Flat(in, kRow);
  if (n == 0) return Fail(why, "not the known table");
  std::size_t fixed = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const auto kind = Get<std::uint32_t>(in, 56 + i * kRow + kKind);
    if (kind > 1 || (kind == 0 && fixed != i)) return Fail(why, "the fixed pieces are not in one block");
    if (kind == 0) fixed = i + 1;
  }
  Bytes all;
  if (!AppendRows(in, kRow, 0, copies, &all, why)) return false;
  for (std::size_t i = n; i < n + copies.size(); ++i)
    if (Get<std::uint32_t>(all, 56 + i * kRow + kKind) != 0) return Fail(why, "the piece to copy is not a fixed one");
  std::rotate(all.begin() + 56 + fixed * kRow, all.begin() + 56 + n * kRow, all.end());
  *out = std::move(all);
  return true;
}

/// CGStaticInstanceResource: how each piece is lit. Its second array has a row for each piece, sorted by piece as signed
/// numbers: piece, lightmap (-1: none, as a station's stand), light probe, the piece's number in the table above.
inline bool AppendLight(const Bytes& in, const std::vector<Copy>& copies, Bytes* out, std::string* why) {
  using namespace detail;
  constexpr std::size_t kHeader = 0x178, kFirst = 24, kRow = 24, kAt = 0x40;
  if (in.size() < kHeader || Get<u64>(in, 0x28) != Get<u64>(in, 0x30) || Get<u64>(in, 8) != Get<u64>(in, 0x30) * kFirst ||
      Get<u64>(in, kAt + 0x28) != Get<u64>(in, kAt + 0x30) || Get<u64>(in, kAt + 8) != Get<u64>(in, kAt + 0x30) * kRow)
    return Fail(why, "not the known light table");
  const u64 before = Get<u64>(in, 0x30);
  u64 n = Get<u64>(in, kAt + 0x30);
  if (before > in.size() || n == 0 || n > in.size() || kHeader + before * kFirst + n * kRow > in.size())
    return Fail(why, "not the known light table");
  const std::size_t rows = kHeader + before * kFirst;
  Bytes b(in);
  for (const Copy& c : copies) {
    std::size_t from = 0, to = rows + n * kRow;
    for (std::size_t i = n; i-- > 0;) {
      const std::size_t at = rows + i * kRow;
      const u64 piece = Get<u64>(b, at);
      if (piece == c.id) return Fail(why, "already there");
      if (piece == c.from) from = at;
      if (static_cast<std::int64_t>(piece) > static_cast<std::int64_t>(c.id)) to = at;
    }
    if (from == 0) return Fail(why, "the piece to copy is not there");
    if (Get<std::int32_t>(b, from + 8) != -1) return Fail(why, "the piece to copy has a lightmap");
    std::uint8_t row[kRow];
    std::memcpy(row, b.data() + from, kRow);
    // +16, the piece's number in the level's baked sight data, stays that of the piece it is a copy of: there is nothing
    // baked for a new number, and the game takes that for "seen from nowhere".
    std::memcpy(row, &c.id, 8);
    b.insert(b.begin() + to, row, row + kRow);
    ++n;
  }
  Put<u64>(&b, kAt + 8, n * kRow);
  Put<u64>(&b, kAt + 0x28, n);
  Put<u64>(&b, kAt + 0x30, n);
  // After the four arrays: the pieces whose model has a replacement in this level, sorted as signed numbers. A copy of
  // such a piece that is not listed is loaded but never seen.
  constexpr std::size_t kList = 0xf8;
  std::size_t list = kHeader;
  for (std::size_t i = 0; i < 4; ++i) {
    const u64 size = Get<u64>(b, i * kAt + 8);
    if (size > b.size() - list) return Fail(why, "not the known light table");
    list += static_cast<std::size_t>(size);
  }
  u64 m = Get<u64>(b, kList + 0x30);
  if (m > (b.size() - list) / 8 || Get<u64>(b, kList + 0x28) != m || Get<u64>(b, kList + 8) != m * 8)
    return Fail(why, "not the known light table");
  for (const Copy& c : copies) {
    bool listed = false;
    std::size_t to = list + static_cast<std::size_t>(m) * 8;
    for (std::size_t i = static_cast<std::size_t>(m); i-- > 0;) {
      const u64 piece = Get<u64>(b, list + i * 8);
      if (piece == c.from) listed = true;
      if (static_cast<std::int64_t>(piece) > static_cast<std::int64_t>(c.id)) to = list + i * 8;
    }
    if (!listed) continue;
    std::uint8_t id[8];
    std::memcpy(id, &c.id, 8);
    b.insert(b.begin() + to, id, id + 8);
    ++m;
  }
  Put<u64>(&b, kList + 8, m * 8);
  Put<u64>(&b, kList + 0x28, m);
  Put<u64>(&b, kList + 0x30, m);
  *out = std::move(b);
  return true;
}

/// CListCR: the new place in the first free entry of the ten's list. `places`: how many there are now.
inline bool AddToList(const Bytes& in, Bytes* out, int* places, std::string* why) {
  using namespace detail;
  constexpr std::size_t kEntry = 16;
  std::size_t first = 0;
  for (std::size_t at = 56; at + 8 <= in.size(); at += 8) {
    if (Get<u64>(in, at) == kPlace) return Fail(why, "already there");
    if (Get<u64>(in, at) != kOldPlace) continue;
    if (first != 0) return Fail(why, "the first place is there twice");
    first = at;
  }
  if (first == 0) return Fail(why, "the list of places is not there");
  int n = 1;
  while (n < 16 && Get<u64>(in, first + n * kEntry) != ~0ull) ++n;
  if (n != 10 || first + 16 * kEntry > in.size() + 8) return Fail(why, "not the ten places");
  *out = in;
  Put<u64>(out, first + n * kEntry, kPlace);
  *places = n + 1;
  return true;
}

/// CScriptCR: list_count of the script that moves the screen, 10 -> 11. Its row: name, ~0, value. Another script of the
/// lobby has the same variable, so the owner counts: 720-byte rows, then each row's own data (twelve arrays) in order.
inline bool CountOneMore(const Bytes& in, Bytes* out, std::string* why) {
  using namespace detail;
  constexpr std::size_t kRow = 720, kArrays = 12;
  const u64 n = Get<u64>(in, 48);
  if (n == 0 || n > in.size() / kRow || Get<u64>(in, 40) != n || Get<u64>(in, 8) != n * kRow || 56 + n * kRow > in.size())
    return Fail(why, "not the known script table");
  std::size_t data = 56 + n * kRow, found = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t row = 56 + i * kRow, from = data;
    for (std::size_t k = 0; k < kArrays; ++k) {
      const std::size_t a = row + 48 + 56 * k;
      const u64 size = Get<u64>(in, a + 48) != 0 ? Get<u64>(in, a + 8) : 0;
      if (size > in.size() - data) return Fail(why, "not the known script table");
      data += size;
    }
    if (Get<u64>(in, row + 8) != kJumper) continue;
    for (std::size_t at = from; at + 24 <= data; at += 8) {
      if (Get<u64>(in, at) != kListCount || Get<u64>(in, at + 8) != ~0ull || Get<u64>(in, at + 16) != 10) continue;
      if (found != 0) return Fail(why, "list_count is there twice");
      found = at + 16;
    }
  }
  if (data != in.size()) return Fail(why, "not the known script table");
  if (found == 0) return Fail(why, "list_count is not there");
  *out = in;
  Put<u64>(out, found, 11);
  return true;
}

/// CActorLODCR (48): the script that moves the screen sleeps while the player is 16 m or more from the lobby's centre.
inline bool StayAwake(const Bytes& in, Bytes* out, std::string* why) {
  using namespace detail;
  if (Flat(in, 48) == 0) return Fail(why, "not the known table");
  for (std::size_t at = 56; at < in.size(); at += 48) {
    if (Get<u64>(in, at + 8) != kJumper) continue;
    if (Get<float>(in, at + 40) != 0.0f || Get<float>(in, at + 44) != 16.0f) return Fail(why, "not the known distance");
    *out = in;
    Put(out, at + 44, kAwake);
    return true;
  }
  return Fail(why, "the script is not there");
}

/// The tables that put something to sleep while its part of the lobby is out of sight: takes the row of `owner` out.
/// CActorRegionLODCR (32) is nothing but rows; in CComponentRegionLODCR (88) each row has a list behind the rows.
inline bool RemoveRow(const Bytes& in, std::size_t stride, bool lists, u64 owner, Bytes* out, std::string* why) {
  using namespace detail;
  const u64 n = Get<u64>(in, 48);
  if (n < 2 || n > 0x10000 || Get<u64>(in, 40) != n || Get<u64>(in, 8) != n * stride || in.size() < 56 + n * stride)
    return Fail(why, "not the known table");
  std::size_t list = 56 + n * stride, row = 0, from = 0, to = 0;
  for (std::size_t at = 56; at < 56 + n * stride; at += stride) {
    const u64 size = lists ? Get<u64>(in, at + 40) : 0;
    if (size % 8 != 0 || size > in.size() - list) return Fail(why, "not the known table");
    if (Get<u64>(in, at + 8) == owner) {
      if (row != 0) return Fail(why, "the row is there twice");
      row = at, from = list, to = list + size;
    }
    list += size;
  }
  if (list != in.size()) return Fail(why, "not the known table");
  if (row == 0) return Fail(why, "the row is not there");
  Bytes b(in);
  b.erase(b.begin() + from, b.begin() + to);
  b.erase(b.begin() + row, b.begin() + row + stride);
  Put<u64>(&b, 8, (n - 1) * stride), Put<u64>(&b, 40, n - 1), Put<u64>(&b, 48, n - 1);
  *out = std::move(b);
  return true;
}

/// The stations' rows in CTransformCR say "no node" (1 at +84). A piece with a shape needs one, else the game crashes
/// at 0x140448c83 on loading: every solid piece has 0 there. For the last `count` rows.
inline bool GiveNodes(std::size_t count, Bytes* table, std::string* why) {
  using namespace detail;
  for (std::size_t i = 1; i <= count; ++i) {
    const std::size_t at = table->size() - i * 176 + 84;
    if (Get<std::uint32_t>(*table, at) > 1) return Fail(why, "a transform is not the known one");
    Put(table, at, std::uint32_t{0});
  }
  return true;
}

/// CPhysicsCR (48): a fixed piece is only drawn, and the stations are solid through the level's own mesh. Ours gets a
/// row with flag 0x10: the shape is the one the row names, here the one that belongs to the piece's model.
inline bool AddShapes(const Bytes& in, Bytes* out, std::string* why) {
  using namespace detail;
  const std::size_t n = Flat(in, 48);
  if (n == 0) return Fail(why, "not the known table");
  const u64 shapes[2][2] = {{kBody, kBodyShape}, {kPanel, kPanelShape}};
  Bytes b(in);
  for (const auto& s : shapes) {
    for (std::size_t at = 56; at < in.size(); at += 48)
      if (Get<u64>(in, at + 8) == s[0]) return Fail(why, "already there");
    const std::size_t to = b.size();
    b.resize(to + 48);
    Put(&b, to, Get<u64>(in, 56)), Put(&b, to + 8, s[0]);
    Put(&b, to + 16, ~std::uint32_t{0}), Put(&b, to + 24, std::uint32_t{0x10});
    Put(&b, to + 36, 1.0f), Put(&b, to + 40, s[1]);
  }
  Put<u64>(&b, 8, (n + 2) * 48), Put<u64>(&b, 40, n + 2), Put<u64>(&b, 48, n + 2);
  *out = std::move(b);
  return true;
}

/// Every table the terminal needs. `lobby`: the lobby's level, else the Combat section's.
struct Table {
  const char* name;
  u64 type;
  bool lobby;
};
inline constexpr Table kTables[] = {
    {"CActorDataResource", evr::Symbol64("CActorDataResource"), true},
    {"CTransformCR", evr::Symbol64("CTransformCR"), true},
    {"CListCR", evr::Symbol64("CListCR"), true},
    {"CScriptCR", evr::Symbol64("CScriptCR"), true},
    {"CActorDataResource", evr::Symbol64("CActorDataResource"), false},
    {"CTransformCR", evr::Symbol64("CTransformCR"), false},
    {"CStaticInstanceModelCR", evr::Symbol64("CStaticInstanceModelCR"), false},
    {"CGStaticInstanceResource", evr::Symbol64("CGStaticInstanceResource"), false},
    {"CFrustumCullCR", evr::Symbol64("CFrustumCullCR"), false},
    {"COcclusionCullCR", evr::Symbol64("COcclusionCullCR"), false},
    {"CLevelAABBCR", evr::Symbol64("CLevelAABBCR"), false},
    {"CActorLODCR", evr::Symbol64("CActorLODCR"), true},
    {"CActorRegionLODCR", evr::Symbol64("CActorRegionLODCR"), true},
    {"CComponentRegionLODCR", evr::Symbol64("CComponentRegionLODCR"), true},
    {"CPhysicsCR", evr::Symbol64("CPhysicsCR"), false},
};
inline constexpr std::size_t kFrustumTable = 8;  // of kTables
inline constexpr std::size_t kTableCount = sizeof kTables / sizeof kTables[0];

/// The number of a piece in a cull table; the sight tables on Quest count the pieces like this.
inline unsigned CullRowOf(const Bytes& table, u64 id) {
  unsigned i = 0;
  for (std::size_t at = 56; at + 32 <= table.size(); at += 32, ++i)
    if (detail::Get<u64>(table, at + 8) == id) break;
  return i;
}

inline bool Edit(std::size_t table, const Bytes& in, Bytes* out, std::string* why) {
  int places = 0;
  const std::vector<Copy>& c = kTables[table].lobby ? Places() : Stand();
  switch (table) {
    case 0: case 4: return AppendActors(in, c, out, why);
    case 1: return AppendRows(in, 176, 0x20, c, out, why);
    case 5: return AppendRows(in, 176, 0x20, c, out, why) && GiveNodes(c.size(), out, why);
    case 2: return AddToList(in, out, &places, why);
    case 3: return CountOneMore(in, out, why);
    case 6: return AppendPieces(in, c, out, why);
    case 7: return AppendLight(in, c, out, why);
    case 8: case 9: return AddCullRows(in, c, out, why);
    case 10: return AppendRows(in, 56, 0, c, out, why);
    case 11: return StayAwake(in, out, why);
    case 12: return RemoveRow(in, 32, false, kJumper, out, why);
    case 13: return RemoveRow(in, 88, true, kScreen, out, why);
    case 14: return AddShapes(in, out, why);
  }
  *why = "no such table";
  return false;
}

}  // namespace evr_combat_terminal
