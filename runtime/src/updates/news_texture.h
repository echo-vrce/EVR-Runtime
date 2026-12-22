// The UPDATES card's art (ui_mnu_news_latest) from the runtime release.
//
// A release carries news/ui_mnu_news_latest.dds beside evr-runtime.dll when its runtime/news/update.png changed since
// the channel's last release (release.yml, tools/make_news_texture.py). The runtime serves it in place of the stock
// texture; a release without one shows the stock UPDATE NEWS art. The lobby poster is a different texture
// (evr_lobby_poster, cdn_catalog.h), so the two never change together.
//
// Pure, header only: PC and Quest. Tests: tests/updates/test_news_texture.cpp.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace evr_news {

inline constexpr std::uint64_t kNewsTexture = 0x4BC2590A55DC5B9EULL;  // ui_mnu_news_latest
inline constexpr const char* kFile = "news\\ui_mnu_news_latest.dds";
inline constexpr std::uint32_t kWidth = 2048, kHeight = 1024, kMips = 12;
inline constexpr std::uint32_t kBc1Srgb = 72;  // DXGI_FORMAT_BC1_UNORM_SRGB, the stock texture's format

// The Quest's: the same size and mips as bare ASTC 8 x 8 sRGB blocks, no header (the stock one's 248-byte descriptor stays).
inline constexpr const char* kQuestFile = "news/ui_mnu_news_latest.astc";
inline constexpr std::size_t kQuestBytes = 699104;

/// Bytes of a BC1 mip chain.
inline std::size_t Bc1Bytes(std::uint32_t w, std::uint32_t h, std::uint32_t mips) {
  std::size_t n = 0;
  for (std::uint32_t m = 0; m < mips; ++m) {
    const std::uint32_t mw = w >> m ? w >> m : 1, mh = h >> m ? h >> m : 1;
    n += static_cast<std::size_t>((mw + 3) / 4) * ((mh + 3) / 4) * 8;
  }
  return n;
}

/// Whether `dds` can stand in for the stock texture: the same size, format and mips (so the stock descriptor fits).
inline bool Fits(const std::string& dds, std::string* why) {
  auto u32 = [&](std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, dds.data() + at, 4);
    return v;
  };
  if (dds.size() < 148 || dds.compare(0, 4, "DDS ") != 0 || dds.compare(84, 4, "DX10") != 0) return *why = "not a DX10 DDS", false;
  if (u32(16) != kWidth || u32(12) != kHeight) return *why = "not 2048 x 1024", false;
  if (u32(128) != kBc1Srgb || u32(28) != kMips) return *why = "not BC1 sRGB with 12 mips", false;
  if (dds.size() != 148 + Bc1Bytes(kWidth, kHeight, kMips)) return *why = "wrong size", false;
  return true;
}

}  // namespace evr_news
