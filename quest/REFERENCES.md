# Facts taken from reference material (no code copied)

- The live app `com.readyatdawn.afk` is Vibinator's offline APK + Ducky's release delta, edited by bytes; Ducky's
  `libvrapi.so` carries libr15.so's md5 13 times and refuses a libr15 it does not know: workspace reference
  `mk_online.py:24-26` (tek's own build script for tonight's app, not part of this repo).
- Everything else in `quest/` was measured on the build machine or the headset, not read from a reference:
  the app's Java code loads only `vrapi` (strings of classes.dex), `libr15.so` NEEDs `libvrapi.so`, `libvrapi.so`
  NEEDs `libopenxr_loader.so` (readelf -d), and libvrapi's 32-hex strings do not include libopenxr_loader's md5.
- `runtime/quest/game/pins.h` (lane B3): the function names, vaddrs and sizes were read from our own libr15.so's
  `.dynsym` (lane S's port map section 2.3, re-read by B3's pins.py); the argument registers from each function's
  first instructions. No reference project was used for them.
- Reading the logged 64-bit hashes (offline only, nothing of it is in the runtime): the names of the event hashes
  that SendComponentEvent* receive in their first 8 bytes (e.g. 0x9f1fd357a6ffdf70 = delegate_ongamespaceloaded,
  0xbcde623113ed976e = evt_boot_sequence_finished, tier observed) come from the echo-symbols list
  (github.com/Dualgame/echo-symbols at 8711e25d, `subsets/hash_lookup.json`, `data/names.tsv`).
- The five friends-panel pins (vaddr + first four instruction words) and the behaviour-type word at 0x2ba17a0
  (0xd50027525038ec0a), now the check-only table `kFriendsPins` in `runtime/quest/game/pins.h`: numbers from
  `runtime/src/quest/friends/friends_quest_pins.h:25-40` (a file copied into this tree from elsewhere; it cannot
  compile and is not used). The mangled names beside them were read from libr15's `.dynsym` (nm -D) by lane B5.
- The IO request layout used to read the M9 log (status +0x00, resource +0x08, buffer index +0x10, data +0x18, size
  +0x20; resource +0x40/+0x48 buffers, +0x50/+0x58 sizes): EVR-Runtime's own `runtime/src/core/resources_pc.cpp:4-9`,
  matched against the Quest function's instructions at libr15 0x2543460-0x2543480 (objdump). No reference project.
