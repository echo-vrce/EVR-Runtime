#!/bin/bash
# Fetch the Android NDK r27c zip next to the Dockerfile and check it against the pinned sha256.
set -eu
cd "$(dirname "$0")"
Z=android-ndk-r27c-linux.zip
SUM=59c2f6dc96743b5daf5d1626684640b20a6bd2b1d85b13156b90333741bad5cc
[ -f "$Z" ] || curl -fSL -o "$Z" "https://dl.google.com/android/repository/$Z"
echo "$SUM  $Z" | sha256sum -c -
