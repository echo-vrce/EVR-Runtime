// menu/region_labels.h: the CREATE GAME wizard's SERVER REGION labels, from Atlas's live regions (pure).
//
// The wizard's region picker shows 11 localized strings of one small language table (CLanguageTableResource,
// resource type ef3b782fa312db02, 31 strings): US WEST, US EAST (twice), US CENTRAL NORTH/SOUTH, EU WEST/CENTRAL,
// ASIA SOUTH, JAPAN, AUSTRALIA, LATIN AMERICA. The table stays loaded in a writable heap block, and the picker
// looks its label up again on every change, reading to the NUL. So we rewrite those 11 strings in place: each
// region key's offset may point at any of the 11 stock strings' bytes (checked in game: a key pointed at another
// string's bytes shows that text). The other 20 strings are never moved.
//
// Table layout (docs: EchoDecomp docs/formats/rad15-payloads.md section 4.4):
//   u32 count, u64 keys[count], u32 offset_count (== count), u32 offsets[count + 1], then the string pool
//   (offsets[count] == pool length).
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace evr_regions {

/// The picker's label keys, in table order (US EAST is there twice).
inline constexpr std::uint64_t kRegionKeys[] = {
    0x129c2a0d483406ddULL,  // US EAST
    0x149d290a143f0addULL,  // US CENTRAL NORTH
    0x159d2d04486f5bd9ULL,  // EU WEST
    0x41917b581c6c0ad8ULL,  // ASIA SOUTH
    0x4196225e4f6b5fd8ULL,  // US WEST
    0x42972b5e15380789ULL,  // US CENTRAL SOUTH
    0x43c42f0b183a5b8dULL,  // US EAST
    0x45c3780a1e3a0889ULL,  // AUSTRALIA
    0x47957e09493d5d8cULL,  // JAPAN
    0x4f902804156b0cdaULL,  // EU CENTRAL
    0x4f957e041b39068bULL,  // LATIN AMERICA
};
inline constexpr std::size_t kRegionCount = sizeof(kRegionKeys) / sizeof(kRegionKeys[0]);
inline constexpr std::uint32_t kTableCount = 31;
inline constexpr std::uint64_t kTableFirstKey = 0x11c02f08186e5d8cULL;
inline constexpr std::size_t kMaxLabel = 16;  // the longest stock label, "US CENTRAL SOUTH"

/// The label for Atlas's "best ping" choice (region "default").
inline constexpr const char* kAutoLabel = "AUTO";

/// Where a table's parts are, or ok = false when the bytes are not such a table.
struct Layout {
  bool ok = false;
  std::uint32_t count = 0;
  std::size_t offsetsAt = 0;  // offsets[count + 1]
  std::size_t poolAt = 0;
  std::size_t size = 0;  // the whole table
};

inline std::uint32_t Read32(const std::uint8_t* p) {
  std::uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
inline std::uint64_t Read64(const std::uint8_t* p) {
  std::uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}
inline void Write32(std::uint8_t* p, std::uint32_t v) { std::memcpy(p, &v, 4); }

/// The wizard table's layout: count 31, its first key, offset_count == count, every offset inside the pool.
inline Layout Parse(const std::uint8_t* t, std::size_t avail) {
  Layout l;
  if (avail < 4 + 8) return l;
  const std::uint32_t n = Read32(t);
  if (n != kTableCount || Read64(t + 4) != kTableFirstKey) return l;
  const std::size_t countAt = 4 + std::size_t{n} * 8;
  const std::size_t offsetsAt = countAt + 4;
  const std::size_t poolAt = offsetsAt + (std::size_t{n} + 1) * 4;
  if (avail < poolAt || Read32(t + countAt) != n) return l;
  const std::uint32_t poolLen = Read32(t + offsetsAt + std::size_t{n} * 4);
  if (avail < poolAt + poolLen) return l;
  for (std::uint32_t i = 0; i < n; ++i)
    if (Read32(t + offsetsAt + std::size_t{i} * 4) >= poolLen) return l;
  l.ok = true;
  l.count = n;
  l.offsetsAt = offsetsAt;
  l.poolAt = poolAt;
  l.size = poolAt + poolLen;
  return l;
}

/// One stock label's bytes in the pool: where it starts and how many bytes it owns (its text and NUL).
struct Slot {
  std::size_t key = 0;  // index in the table
  std::uint32_t offset = 0;
  std::uint32_t room = 0;
};

inline int KeyIndex(const std::uint8_t* t, const Layout& l, std::uint64_t key) {
  for (std::uint32_t i = 0; i < l.count; ++i)
    if (Read64(t + 4 + std::size_t{i} * 8) == key) return static_cast<int>(i);
  return -1;
}

/// The 11 label slots of an unchanged table (offsets in order, so each string owns up to the next offset), or
/// empty when a key is missing or the table was already changed.
inline std::vector<Slot> StockSlots(const std::uint8_t* t, const Layout& l) {
  std::vector<Slot> slots;
  if (!l.ok) return slots;
  for (std::uint32_t i = 0; i + 1 <= l.count; ++i)
    if (Read32(t + l.offsetsAt + std::size_t{i + 1} * 4) < Read32(t + l.offsetsAt + std::size_t{i} * 4)) return {};
  for (std::uint64_t key : kRegionKeys) {
    const int i = KeyIndex(t, l, key);
    if (i < 0) return {};
    const std::uint32_t at = Read32(t + l.offsetsAt + static_cast<std::size_t>(i) * 4);
    const std::uint32_t end = Read32(t + l.offsetsAt + static_cast<std::size_t>(i + 1) * 4);
    if (end <= at) return {};
    slots.push_back(Slot{static_cast<std::size_t>(i), at, end - at});
  }
  return slots;
}

/// "GB London" for code gb-eng-london at "London, ENG, GB": the country (the code's first part) in capitals,
/// then the city (the location's first part, else the code's last part). Printable ASCII only, at most
/// kMaxLabel characters. A code with no parts is shown in capitals.
inline std::string RegionLabel(const std::string& code, const std::string& location) {
  auto clean = [](const std::string& s) {
    std::string out;
    for (char c : s) {
      const unsigned char u = static_cast<unsigned char>(c);
      if (u >= 0x20 && u <= 0x7E) out += c;
    }
    const std::size_t a = out.find_first_not_of(' '), b = out.find_last_not_of(' ');
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
  };
  std::string country = code.substr(0, code.find('-'));
  for (char& c : country) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  std::string city = clean(location.substr(0, location.find(',')));
  if (city.empty() && code.find('-') != std::string::npos) {
    city = code.substr(code.rfind('-') + 1);
    bool start = true;
    for (char& c : city) {
      c = static_cast<char>(start ? std::toupper(static_cast<unsigned char>(c)) : std::tolower(static_cast<unsigned char>(c)));
      start = c == ' ';
    }
  }
  std::string label = clean(city.empty() ? country : country + " " + city);
  if (label.size() > kMaxLabel) label.resize(kMaxLabel);
  while (!label.empty() && label.back() == ' ') label.pop_back();
  return label;
}

/// Writes `labels` into the slots' bytes (longest first, each into the slot with the most room left; a label
/// longer than any room left is cut to fit) and points the 11 keys at them in turn, so with fewer labels than
/// keys the labels repeat. Returns the labels as written (cut ones cut), in `labels` order, without any that
/// found no room; empty (nothing written) when `labels` or `slots` is empty.
inline std::vector<std::string> Apply(std::uint8_t* t, const Layout& l, const std::vector<Slot>& slots,
                                      const std::vector<std::string>& labels) {
  std::vector<std::string> written;
  if (!l.ok || slots.empty() || labels.empty()) return written;
  struct Room {
    std::uint32_t at, left;
  };
  std::vector<Room> rooms;
  for (const Slot& s : slots) rooms.push_back(Room{s.offset, s.room});
  std::vector<std::size_t> order(labels.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(),
                   [&](std::size_t a, std::size_t b) { return labels[a].size() > labels[b].size(); });
  std::vector<std::string> text(labels.size());
  std::vector<std::int64_t> where(labels.size(), -1);
  std::vector<std::pair<std::uint32_t, std::string>> writes;
  for (std::size_t i : order) {
    auto best = std::max_element(rooms.begin(), rooms.end(),
                                 [](const Room& a, const Room& b) { return a.left < b.left; });
    if (best == rooms.end() || best->left < 2) continue;  // room for one character and the NUL
    std::string s = labels[i].substr(0, best->left - 1);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.empty()) continue;
    text[i] = s;
    where[i] = best->at;
    writes.emplace_back(best->at, s);
    best->at += static_cast<std::uint32_t>(s.size() + 1);
    best->left -= static_cast<std::uint32_t>(s.size() + 1);
  }
  std::vector<std::uint32_t> offsets;
  for (std::size_t i = 0; i < labels.size(); ++i)
    if (where[i] >= 0) {
      written.push_back(text[i]);
      offsets.push_back(static_cast<std::uint32_t>(where[i]));
    }
  if (written.empty()) return written;
  std::uint8_t* pool = t + l.poolAt;
  for (const Slot& s : slots) std::memset(pool + s.offset, 0, s.room);
  for (const auto& w : writes) std::memcpy(pool + w.first, w.second.c_str(), w.second.size() + 1);
  for (std::size_t k = 0; k < slots.size(); ++k)
    Write32(t + l.offsetsAt + slots[k].key * 4, offsets[k % offsets.size()]);
  return written;
}

}  // namespace evr_regions
