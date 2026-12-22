# Update art

`update.png` is the picture on the main menu's UPDATES card for the next release. Replace it (2:1, ideally
2048 x 1024) in the commit you release with: the release workflow turns it into `news/ui_mnu_news_latest.dds` beside
`evr-runtime.dll`, and into `news/ui_mnu_news_latest.astc` for Quest, and attaches it to the release as `update-news-<tag>.png`.

A release whose `update.png` did not change since the channel's last release carries no art, and the card shows the
game's stock UPDATE NEWS picture. The lobby poster is separate: it is `evr_lobby_poster`, served from the CDN.
