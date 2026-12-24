# What the UPDATES card shows

`notes.txt` is the changelog in the UPDATES pop-up: the version on the first line, then one line per change, together at
most 72 plain characters. Write it anew with every version number: a release whose notes are for another version stops
before anything is built (`runtime/tools/release_notes.py`).

## Update art

`update.png` is the picture on the main menu's UPDATES card for the next release. Replace it (2:1, ideally
2048 x 1024) in the commit you release with: the release workflow turns it into `news/ui_mnu_news_latest.dds` beside
`evr-runtime.dll`, and into `news/ui_mnu_news_latest.astc` for Quest, and attaches it to the release as `update-news-<tag>.png`.

Keep text and logos in the top 70 %: the card shows the whole picture, the pop-up only about its top 74 %.

The game reads the picture from the version a player has installed, not from the one offered. The pop-up does not use it
yet: signed out it shows `ui_mnu_news_default` (the stock picture again), signed in the texture the server names.

A release whose `update.png` did not change since the channel's last release carries no art, and the card shows the
game's stock UPDATE NEWS picture. The lobby poster is separate: it is `evr_lobby_poster`, served from the CDN.
