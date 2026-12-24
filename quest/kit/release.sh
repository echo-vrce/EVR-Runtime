#!/bin/bash
# The Quest part of a release (docs: ../README.md, "Release"): the files a headset updates to, and the installer's kit.
#   quest/kit/release.sh <quest/build.sh's output> <byte table> <version> <channel> <rel folder> <upload folder>
# <rel>/quest/: evr-runtime.so and libevr_loader.so, for evr-sign (the UPDATES menu's feed); the update art may be there already.
# <upload>/evr-runtime-quest.zip(.sha256): the kit.
# Fails when a part is missing or anything but our own files would be published. After evr-sign: check_release.py.
set -eu
LIBS=$1 TABLE=$2 VERSION=$3 CHANNEL=$4 REL=$5 UPLOAD=$6
HERE=$(dirname "$0")
PY=${EVR_PYTHON:-python}
[ -s "$TABLE" ] || { echo "::error::no byte table: the repository secret QUEST_BYTE_TABLE (quest/README.md, Release) is not set"; exit 1; }
mkdir -p "$REL/quest" "$UPLOAD"
cp "$LIBS/libevr_runtime.so" "$REL/quest/evr-runtime.so"
cp "$LIBS/libevr_loader.so" "$REL/quest/libevr_loader.so"
"$PY" "$HERE/make_kit.py" --libs "$LIBS" --table "$TABLE" --version "$VERSION" --channel "$CHANNEL" --out "$UPLOAD"
"$PY" -I "$HERE/guard.py" "$REL/quest" "$UPLOAD/evr-runtime-quest.zip"
