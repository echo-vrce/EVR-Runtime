#!/bin/bash
# Writes to stdout a tar of what the NDK build of social + party needs (party/README.md "NDK build"): the two feature
# folders, the headers they include, and nlohmann/json from the test volume (/b, sha256-checked by run_container.sh).
mkdir -p /tmp/p/json && cp -a /b/deps/src/json-3.11.3/include/nlohmann /tmp/p/json/ || exit 1
cd / && tar -cf - src/runtime/quest/features/social src/runtime/quest/features/party src/runtime/quest/game \
  src/runtime/quest/log src/runtime/quest/platform/platform.h src/runtime/include src/runtime/src/social/social.h \
  src/runtime/src/party/party_rules.h -C /tmp/p json
