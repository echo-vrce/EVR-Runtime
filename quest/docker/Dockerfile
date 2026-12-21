# evrq-ndk: the Quest (aarch64-linux-android) toolchain for EVR-Runtime in one image.
# Rust 1.88.0 + the aarch64-linux-android target + cargo-ndk 3.5.4, Android NDK r27c, cmake, ninja.
# Every input is pinned: the base image by digest, the NDK zip by sha256, cargo-ndk by version with --locked.
# The NDK zip is not downloaded here: put it next to this file first (quest/docker/fetch-ndk.sh does, and checks it).
# Build: docker build -t evrq-ndk quest/docker
FROM rust:1.88.0-slim-bookworm@sha256:38bc5a86d998772d4aec2348656ed21438d20fcdce2795b56ca434cf21430d89

RUN apt-get update \
 && apt-get install -y --no-install-recommends unzip cmake ninja-build make file binutils \
 && rm -rf /var/lib/apt/lists/*

COPY android-ndk-r27c-linux.zip /tmp/ndk.zip
RUN echo "59c2f6dc96743b5daf5d1626684640b20a6bd2b1d85b13156b90333741bad5cc  /tmp/ndk.zip" | sha256sum -c - \
 && unzip -q /tmp/ndk.zip -d /opt && rm /tmp/ndk.zip
ENV ANDROID_NDK_HOME=/opt/android-ndk-r27c \
    ANDROID_NDK_ROOT=/opt/android-ndk-r27c \
    ANDROID_NDK=/opt/android-ndk-r27c

RUN rustup target add aarch64-linux-android \
 && cargo install cargo-ndk --version 3.5.4 --locked \
 && rm -rf /usr/local/cargo/registry \
 && chmod -R a+rX /usr/local/cargo /usr/local/rustup

# The packer's ELF edit (quest/pack.sh adds one DT_NEEDED entry) and zip tools.
RUN apt-get update \
 && apt-get install -y --no-install-recommends patchelf zip python3 \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
