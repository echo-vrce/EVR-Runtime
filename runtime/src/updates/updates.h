// The main menu's UPDATES card and its panel (PC first; the logic headers are shared with Quest).
#pragma once

#include <cstdint>
#include <string>

namespace evr_updates {

/// Places the UPDATES card, then shows the loader's update offer on it and in its panel. Call after the friends panel
/// installs (its level edits run first) and before the event hook. `artBase`: where test builds look for the offered
/// release's poster (offer_art.h Base); empty: the releases.
void Install(const std::string& artBase = {});

/// The texture a dynamic picture element is to load instead of `texture`: the offered release's poster in our open panel
/// (offer_art.h). The friends panel owns the hook on the game's set-texture function and asks here. Any thread.
std::uint64_t PictureFor(std::uint64_t element, std::uint64_t texture);

/// Serves the release's update art (news/ui_mnu_news_latest.dds beside the DLL) in place of the stock UPDATE NEWS
/// texture, when the release has one (news_texture.h). Call after the CDN starts, so it wins over any pack.
void InstallNewsTexture();

}  // namespace evr_updates
