// The picture in the update pop-up: the poster of the release being OFFERED.
//
// The loader's verified offer carries the release's title, "EVR-Runtime v<version>[-beta]", which names its tag; the
// release's assets have the poster under fixed names (news_texture.h, release.yml). The runtime downloads it when the
// offer appears, takes it only when it is exactly the stock texture's size and format, and serves it under a texture name
// of its own (evr_update_art, listed by the CDN's names set). While our panel is open the pop-up's picture element then
// loads that name, whatever name the game or the server gave it. A release without a poster (404), a failed download, or
// one that takes too long: the stock UPDATE NEWS picture.
//
// Pure, header only: PC and Quest. The platform downloads (a worker thread) and hooks the game's set-texture function.
// Tests: tests/updates/test_offer_art.cpp.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

#include "evr/symbol.h"
#include "updates/news_texture.h"

namespace evr_offer_art {

inline constexpr std::uint64_t kOfferTexture = evr::Symbol64("evr_update_art");
inline constexpr std::uint64_t kStockTexture = 0x333AC2FED0BD721AULL;  // ui_mnu_news_default: the stock picture, never replaced
// MEASURED in the game: 34 ms after the open event the pop-up's picture element gets its texture.
inline constexpr std::uint64_t kPopupPicture = 0x6123E9EBE2B13B7EULL;
inline constexpr std::uint64_t kCardPicture = 0x82EEA8BD15A151B9ULL;  // the main menu's UPDATE card (another card has it too)

inline constexpr const char* kReleases = "https://github.com/echo-vrce/EVR-Runtime/releases/download";
inline constexpr const char* kPcAsset = "pc__news__ui_mnu_news_latest.dds";
inline constexpr const char* kQuestAsset = "quest__news__ui_mnu_news_latest.astc";
inline constexpr std::size_t kMaxBytes = 2u << 20;  // more than either file
inline constexpr std::uint64_t kLongestWaitMs = 8000;  // the panel does not open by itself before the poster, this long

/// The release's tag as its title names it: the word "v<version>" or "v<version>-beta". "" when the title has neither.
inline std::string Tag(const std::string& title, const std::string& version) {
  if (version.empty() || version.size() > 32 || version.find_first_not_of("0123456789.") != std::string::npos) return {};
  for (const std::string& tag : {"v" + version + "-beta", "v" + version}) {
    for (std::size_t at = title.find(tag); at != std::string::npos; at = title.find(tag, at + 1)) {
      const std::size_t end = at + tag.size();
      if ((at == 0 || title[at - 1] == ' ') && (end == title.size() || title[end] == ' ')) return tag;
    }
  }
  return {};
}

/// Where test builds look instead (a setting on this device): https, or this machine. Anything else: the releases.
inline std::string Base(std::string setting) {
  while (!setting.empty() && (static_cast<unsigned char>(setting.back()) <= ' ' || setting.back() == '/')) setting.pop_back();
  const bool ok = setting.rfind("https://", 0) == 0 || setting.rfind("http://127.0.0.1:", 0) == 0;
  return ok ? setting : kReleases;
}

/// The texture resource's descriptor for the poster: the stock picture's own, 256 bytes on PC, 248 on Quest.
inline std::string Descriptor(bool quest) {
  std::string b(quest ? 248 : 256, '\xFF');
  const std::array<std::uint32_t, 16> fields = {
      1, evr_news::kWidth, evr_news::kHeight, evr_news::kMips, 1, 0, quest ? 88u : evr_news::kBc1Srgb, 1, 0, 0,
      evr_news::kWidth, evr_news::kHeight, evr_news::kMips,
      static_cast<std::uint32_t>(quest ? evr_news::kQuestBytes : 148 + evr_news::Bc1Bytes(evr_news::kWidth, evr_news::kHeight, evr_news::kMips)),  // PC: the DDS file
      evr_news::kWidth * 2, 0};  // the last two (the row pitch) on PC only
  std::memcpy(&b[192], fields.data(), b.size() - 192);
  return b;
}

/// Whether the bytes are a poster the descriptor fits.
inline bool Fits(const std::string& bytes, bool quest) {
  std::string why;
  return quest ? bytes.size() == evr_news::kQuestBytes : evr_news::Fits(bytes, &why);
}

/// One offer's poster. The loader checks the feed once per start, so there is one per run. Any thread.
class OfferArt {
 public:
  explicit OfferArt(bool quest) : quest_(quest) {}

  /// The address to download, the first time an offer is seen; "" otherwise. The caller then calls Finish once.
  std::string Claim(const std::string& title, const std::string& version, const std::string& base, std::uint64_t nowMs) {
    if (version.empty()) return {};
    int fresh = kIdle;
    if (!state_.compare_exchange_strong(fresh, kClaimed)) return {};
    const std::string tag = Tag(title, version);
    if (tag.empty()) {
      state_ = kNone;
      return {};
    }
    since_ = nowMs;
    state_ = kLoading;
    return base + "/" + tag + "/" + (quest_ ? kQuestAsset : kPcAsset);
  }

  /// The downloaded bytes ("" when there are none). True when they are the poster.
  bool Finish(std::string bytes) {
    if (state_.load() != kLoading) return false;
    if (!Fits(bytes, quest_)) {
      state_ = kNone;
      return false;
    }
    payload_ = std::move(bytes);  // never changed again: the game may read it at any time from here on
    descriptor_ = Descriptor(quest_);
    state_ = kReady;
    return true;
  }

  bool Ready() const { return state_.load() == kReady; }
  /// The panel should not open by itself yet.
  bool Waiting(std::uint64_t nowMs) const { return state_.load() == kLoading && nowMs - since_.load() < kLongestWaitMs; }

  /// The texture an element is to load instead of `texture`, while an update is shown (`offer`) and our panel is
  /// open (`open`). The card keeps what the server names; only the installed release's own poster gives way there.
  std::uint64_t TextureFor(std::uint64_t element, std::uint64_t texture, bool offer, bool open) const {
    const bool ours = offer && ((open && element == kPopupPicture) || (element == kCardPicture && texture == evr_news::kNewsTexture));
    return !ours ? texture : Ready() ? kOfferTexture : kStockTexture;
  }

  /// The resource registry's transforms. False: the names set's placeholder stays (nothing asks for it then).
  bool Serve(bool payload, const void** out, std::uint64_t* size) const {
    if (!Ready()) return false;
    const std::string& b = payload ? payload_ : descriptor_;
    *out = b.data();
    *size = b.size();
    return true;
  }

 private:
  enum : int { kIdle, kClaimed, kLoading, kReady, kNone };
  const bool quest_;
  std::atomic<int> state_{kIdle};
  std::atomic<std::uint64_t> since_{0};
  std::string payload_, descriptor_;
};

}  // namespace evr_offer_art
