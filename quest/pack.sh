#!/bin/bash
# Put libevr_loader.so into the app: add it to the APK and add one DT_NEEDED entry for it to libopenxr_loader.so
# (a library nothing pins: Ducky's libvrapi.so pins only libr15.so's md5, and libvrapi.so needs libopenxr_loader.so,
# so the loader is mapped and its constructor runs when Java loads libvrapi, before libr15.so). Then zipalign + sign.
#   quest/pack.sh [in.apk] [out.apk]     defaults: ~/evrq/out/online-n1.apk  target/quest/evr-quest.apk
#   env: DOCKER ("sudo docker" when not in the docker group), KS (keystore), KS_PASS (pass file)
# The input APK is only read.
set -eu
REPO="$(cd "$(dirname "$0")/.." && pwd)"
IN="${1:-$HOME/evrq/out/online-n1.apk}"
OUT="${2:-$REPO/target/quest/evr-quest.apk}"
DOCKER="${DOCKER:-docker}"
KS="${KS:-$HOME/evrq/keys/echovrce-quest.jks}"
KS_PASS="${KS_PASS:-$HOME/evrq/keys/echovrce-quest.pass}"
W="$REPO/target/quest/pack"
L=lib/arm64-v8a
rm -rf "$W" && mkdir -p "$W"
test -f "$REPO/target/quest/libevr_loader.so" || { echo "build first: quest/build.sh"; exit 1; }
cp "$IN" "$W/in.apk"
cp "$REPO/target/quest/libevr_loader.so" "$W/libevr_loader.so"
(cd "$W" && unzip -q -o in.apk "$L/libopenxr_loader.so" && cp "$L/libopenxr_loader.so" libopenxr_loader.orig.so)
$DOCKER run --rm --user "$(id -u):$(id -g)" -v "$REPO:/src" -w /src/target/quest/pack evrq-ndk bash -euc "
  cp libopenxr_loader.orig.so libopenxr_loader.so
  patchelf --version
  patchelf --page-size 16384 --add-needed libevr_loader.so libopenxr_loader.so
  readelf -d libopenxr_loader.so | grep -E 'NEEDED|SONAME'
  readelf -lW libopenxr_loader.so | grep -E 'LOAD|PHDR|DYNAMIC'
  python3 /src/quest/checkelf.py libopenxr_loader.orig.so
  python3 /src/quest/checkelf.py libopenxr_loader.so
  python3 /src/quest/repack.py in.apk unsigned.apk $L/libopenxr_loader.so=libopenxr_loader.so $L/libevr_loader.so=libevr_loader.so
"
zipalign -f -p 4 "$W/unsigned.apk" "$W/aligned.apk"
zipalign -c -p 4 "$W/aligned.apk"
apksigner sign --ks "$KS" --ks-pass "file:$KS_PASS" --out "$OUT" "$W/aligned.apk"
apksigner verify -v "$OUT" | grep -E "Verified using|Number of signers"
md5sum "$IN" "$OUT"
echo PACK_DONE
