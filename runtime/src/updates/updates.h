// The main menu's UPDATES card and its panel (PC first; the logic headers are shared with Quest).
#pragma once

namespace evr_updates {

/// Places the UPDATES card, then shows the loader's update offer on it and in its panel. Call after the friends panel
/// installs (its level edits run first) and before the event hook.
void Install();

/// Serves the release's update art (news/ui_mnu_news_latest.dds beside the DLL) in place of the stock UPDATE NEWS
/// texture, when the release has one (news_texture.h). Call after the CDN starts, so it wins over any pack.
void InstallNewsTexture();

}  // namespace evr_updates
