// cdn/cdn_pack.h: a posters or cosmetics pack from the CDN, pure logic shared by PC and Quest. A zip holding
//   evr_cdn.json                          {"schema": 1 or 2, "entries": [...]}: the entries of cdn_index.h (2: has "when" entries)
//   files/<sha256>                        the bytes of each entry
//   data/rad15/<win10|android>/{manifests/<16 hex>, packages/<16 hex>_<n>}   package sets (models), optional
// made by runtime/tools/make_cdn_pack.py. Any other member is refused, so no name can leave the pack's folder.
#pragma once

#include <string>

#include "cdn/cdn_index.h"

namespace evr_cdn {

inline constexpr const char* kPackIndex = "evr_cdn.json";

inline bool IsPackMember(const std::string& name) {
  if (name == kPackIndex) return true;
  if (name.rfind("files/", 0) == 0) return IsSha256Hex(name.substr(6));
  for (const char* platform : {"data/rad15/win10/", "data/rad15/android/"}) {
    if (name.rfind(platform, 0) != 0) continue;
    const std::string rest = name.substr(std::string(platform).size());
    std::uint64_t id = 0;
    if (rest.rfind("manifests/", 0) == 0) return ParseHex64(rest.substr(10), &id);
    if (rest.rfind("packages/", 0) != 0 || rest.size() < 9 + 18 || rest.size() > 9 + 21 || rest[9 + 16] != '_') return false;
    for (std::size_t i = 9 + 17; i < rest.size(); ++i)
      if (rest[i] < '0' || rest[i] > '9') return false;
    return ParseHex64(rest.substr(9, 16), &id);
  }
  return false;
}

}  // namespace evr_cdn
