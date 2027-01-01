#!/bin/bash
# Every Quest feature test, built with the NDK and run on an arm64 Android device or an emulator with ARM translation.
# No Docker. Builds and runs in parallel (JOBS, default 8); prints one line per test and the failures.
# Needs NDK, OUT (a build folder), DEPS (googletest-src, nlohmann_json-src and zstd-src, as CMake's _deps), HTTP_LIB
# (libevr_http_quest.a for aarch64-linux-android), ADB, SERIAL. TABLES: make_tables.py's output; the createjoin,
# updates, regions and script_patches (nine lib<16 hex>.so of the APK) tests that read the game's real tables fail without it. ONLY: a regular expression of test names.
set -u
cd "$(dirname "$0")/../../.."
: "${NDK:?}" "${OUT:?}" "${DEPS:?}" "${HTTP_LIB:?}" "${SERIAL:?}"; ADB="${ADB:-adb} -s $SERIAL"; JOBS=${JOBS:-8}
export MSYS_NO_PATHCONV=1
rm -rf "$OUT/run"
B=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin); G=$DEPS/googletest-src/googletest; D=/data/local/tmp/evr_quest_tests
mkdir -p "$OUT"; rm -f "$OUT"/*.log "$OUT"/*.bin
CC="$B/clang --target=aarch64-linux-android29"
CXX="$B/clang++ --target=aarch64-linux-android29 -std=c++17 -O1 -Wall -Wextra -static-libstdc++ -Wl,-z,max-page-size=16384"
CXX="$CXX -Iruntime/quest -Iruntime/include -Iruntime/src -I$DEPS/nlohmann_json-src/include -I$G/include -I$DEPS/zstd-src/lib"
if [ ! -f "$OUT/gm.o" ]; then
  $CXX -w -I"$G" -c "$G/src/gtest-all.cc" -o "$OUT/gt.o" && $CXX -w -c "$G/src/gtest_main.cc" -o "$OUT/gm.o" || exit 1
fi
if [ ! -f "$OUT/libzstd.a" ]; then
  mkdir -p "$OUT/z"; Z=$DEPS/zstd-src/lib
  (cd "$OUT/z" && $CC -O1 -w -I"$Z" -c "$Z"/common/*.c "$Z"/decompress/*.c "$Z"/compress/*.c) && "$B/llvm-ar" rcs "$OUT/libzstd.a" "$OUT"/z/*.o || exit 1
fi
F=runtime/quest/features; LOG=runtime/quest/log/log.cpp
HOOK="runtime/quest/hook/hook.cpp runtime/quest/hook/arm64_reloc.cpp $LOG"
NET="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp"
t() { # name sources...
  local n=$1; shift
  [[ -z "${ONLY:-}" || "$n" =~ ^($ONLY)$ ]] || return 0
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
  { $CXX -o "$OUT/$n.bin" "$@" "$OUT/gt.o" "$OUT/gm.o" "$HTTP_LIB" -ldl -lm -llog > "$OUT/$n.build.log" 2>&1 || echo "BUILD FAILED $n"; } &
}
$CC -O1 -Wall -Wextra -c runtime/quest/ovrplatform/identity.c -o "$OUT/identity.o" || exit 1
t actors $F/actors/tests/test_actors_quest.cpp $F/actors/actors_quest.cpp $LOG
t log_writer runtime/tests/core/test_log_writer.cpp
t log_file runtime/quest/platform/tests/test_log_file.cpp runtime/quest/crash/crash.cpp $LOG $NET
t freeze runtime/quest/crash/tests/test_freeze.cpp runtime/quest/crash/freeze.cpp runtime/quest/crash/crash.cpp $LOG
t private_dir runtime/quest/platform/tests/test_private_dir.cpp
t permissions $F/permissions/tests/test_permissions.cpp $F/permissions/permissions_quest.cpp $HOOK -landroid
t identity runtime/quest/ovrplatform/tests/test_identity.cpp "$OUT/identity.o"
t cosmetics $F/cosmetics/tests/test_cosmetics_quest.cpp "$OUT/libzstd.a"
t createjoin $F/createjoin/tests/test_createjoin_quest.cpp $F/createjoin/createjoin_quest.cpp $LOG
t earlyquit_core $F/earlyquit/tests/test_earlyquit_core.cpp $F/earlyquit/earlyquit_core.cpp
SCR="$F/scripts/script_patches.cpp $F/scripts/scripts_quest.cpp runtime/quest/hook/import_hook.cpp"
t earlyquit_standin $F/earlyquit/tests/test_earlyquit_standin.cpp $F/earlyquit/tests/standin_flags.S $F/earlyquit/earlyquit_core.cpp $F/earlyquit/earlyquit_quest.cpp $F/actors/actors_quest.cpp $SCR $HOOK
t script_patches $F/scripts/tests/test_script_patches.cpp $F/earlyquit/earlyquit_core.cpp $SCR $HOOK
t queue $F/queue/tests/test_queue_quest.cpp $F/queue/queue_quest.cpp $F/earlyquit/earlyquit_core.cpp $HOOK
t friends_roster $F/friends/tests/test_friends_roster.cpp $F/friends/friends_roster.cpp
t friends_standin $F/friends/tests/test_friends_standin.cpp $F/friends/friends_roster.cpp $F/friends/friends_quest.cpp $NET $HOOK
t friends_astc $F/friends/tests/test_astc_encode.cpp
S=runtime/src/friends
t friends_panel $F/friends/tests/test_panel_quest.cpp $F/friends/panel_quest.cpp $F/friends/friends_roster.cpp $S/menu_friends_pack.cpp $S/menu_friends_profile.cpp $S/menu_friends_avatars.cpp $S/menu_friends_recents.cpp runtime/src/logs/logs.cpp "$OUT/libzstd.a" -lz $LOG
t configswitch $F/configswitch/tests/test_configswitch.cpp $F/configswitch/configswitch_quest.cpp runtime/src/menu/config_switch.cpp $F/social/social_token.cpp $NET $HOOK
t invite_logic $F/invite/tests/test_invite_logic.cpp $F/invite/invite_logic.cpp
t invite_standin $F/invite/tests/test_invite_standin.cpp $F/invite/invite_logic.cpp $F/invite/invite_quest.cpp $F/uitext/uitext_quest.cpp $NET $LOG
t sign_in $F/login/tests/test_sign_in_quest.cpp $F/login/sign_in_quest.cpp runtime/src/login/sign_in_card.cpp $F/actors/actors_quest.cpp $LOG
t login_core $F/login/tests/test_login_core.cpp $F/login/login_core.cpp $F/social/social_token.cpp $NET $LOG
t party_invites $F/party/tests/test_party_invites.cpp
t party_object $F/party/tests/test_party_object.cpp $F/party/party_object.cpp $LOG
t pipeline_file $F/pipelines/tests/test_pipeline_file.cpp
t nullbuffers -Wl,--export-dynamic -lvulkan $F/nullbuffers/tests/test_nullbuffers.cpp $F/nullbuffers/nullbuffers_quest.cpp $LOG
t gameheap $F/gameheap/tests/test_gameheap.cpp $F/gameheap/gameheap_quest.cpp runtime/quest/hook/import_hook.cpp runtime/quest/module/module.cpp $HOOK
t fullview $F/fullview/tests/test_fullview.cpp $F/fullview/fullview_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t drawset $F/drawset/tests/test_drawset.cpp $F/drawset/drawset_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t vkheap $F/vkheap/tests/test_vkheap.cpp $F/vkheap/vkheap_quest.cpp $HOOK
t effects $F/effects/tests/test_effects.cpp $F/effects/effects_quest.cpp $F/effects/effect_load_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t effect_load $F/effects/tests/test_effect_load.cpp $F/effects/effect_load_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t gunvent $F/gunvent/tests/test_gunvent.cpp $F/gunvent/gunvent_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t voice runtime/tests/voice/test_voice.cpp runtime/src/voice/receiver.cpp runtime/src/tablet/clip.cpp runtime/src/tablet/volume_panel.cpp runtime/src/tablet/volume_page.cpp
t volume runtime/tests/tablet/test_volume.cpp runtime/src/tablet/volume_panel.cpp runtime/src/tablet/volume_page.cpp
t moderator runtime/tests/tablet/test_moderator.cpp runtime/src/tablet/moderator.cpp runtime/src/tablet/moderator_page.cpp runtime/src/tablet/moderator_panel.cpp runtime/src/tablet/volume_panel.cpp runtime/src/tablet/volume_page.cpp runtime/src/tablet/clip.cpp
t moderator_site runtime/tests/tablet/test_moderator_site.cpp runtime/src/tablet/moderator_site.cpp runtime/src/tablet/moderator.cpp
t clip runtime/tests/tablet/test_clip.cpp runtime/src/tablet/clip.cpp runtime/src/tablet/volume_panel.cpp runtime/src/tablet/volume_page.cpp
t arena $F/arena/tests/test_arena.cpp $F/arena/arena_quest.cpp $LOG
t foveation $F/foveation/tests/test_foveation.cpp $F/foveation/foveation_quest.cpp runtime/quest/hook/import_hook.cpp $HOOK
t xr_layers $F/sharpmenu/tests/test_xr_layers.cpp
t lobby_rate $F/framerate/tests/test_lobby_rate.cpp
t framewait $F/framewait/tests/test_framewait.cpp
t settingspage $F/settingspage/tests/test_settingspage.cpp $F/settingspage/settingspage_quest.cpp $LOG
t quit $F/quit/tests/test_quit.cpp $F/quit/quit_quest.cpp $HOOK -landroid
t profile_rules $F/profiler/tests/test_profile_rules.cpp
t draw_census $F/profiler/tests/test_draw_census.cpp $F/profiler/draw_census.cpp $HOOK runtime/quest/hook/import_hook.cpp $NET
t profiler_standin -Wl,--export-dynamic $F/profiler/tests/test_profiler_standin.cpp $F/profiler/profiler_quest.cpp $F/profiler/draw_census.cpp $HOOK runtime/quest/hook/import_hook.cpp $NET
R=$F/regions
t regions $R/tests/test_regions.cpp $R/tests/test_guild_row_quest.cpp $R/regions_quest.cpp $R/regions_logic.cpp $R/guild_row_logic.cpp $R/guild_hint.cpp $F/invite/invite_logic.cpp $LOG
t social_standin $F/social/tests/test_social_standin.cpp $F/social/social_quest.cpp $F/social/social_token.cpp $NET $LOG
t social_token $F/social/tests/test_social_token.cpp $F/social/social_token.cpp
t station_core $F/station/tests/test_station_core.cpp $F/station/station_core.cpp
t station_standin $F/station/tests/test_station_standin.cpp $F/station/station_core.cpp $F/station/station_quest.cpp $LOG
t uitext $F/uitext/tests/test_uitext.cpp $F/uitext/uitext_quest.cpp $LOG
t updates $F/updates/tests/test_updates_quest.cpp $F/updates/updates_quest.cpp $F/actors/actors_quest.cpp $LOG
t veilnet_core $F/veilnet/tests/test_veilnet_core.cpp $F/veilnet/veilnet_core.cpp
t veilnet_standin $F/veilnet/tests/test_veilnet_standin.cpp $F/veilnet/tests/standin_bcast.S $F/veilnet/veilnet_core.cpp $F/veilnet/veilnet_quest.cpp $HOOK
t wording $F/wording/tests/test_wording_quest.cpp
{ $CXX -o "$OUT/plain_switches.bin" runtime/quest/tests/switches_test.cpp > "$OUT/plain_switches.build.log" 2>&1 || echo "BUILD FAILED plain_switches"; } &
wait
$ADB shell "rm -rf $D; mkdir -p $D/tmp"
$ADB push "$OUT"/*.bin $D/ > /dev/null 2>&1 || exit 1
[ -n "${TABLES:-}" ] && $ADB push "$TABLES" $D/tables > /dev/null
R=$D/runtime/quest/features/regions/tests; $ADB shell "mkdir -p $R; [ -d $D/tables ] && ln -s $D/tables $R/data"  # where the regions test looks
$ADB shell "cd $D; chmod 755 *.bin; export TMPDIR=$D/tmp EVR_U1_LEVELS=$D/tables ${DEVICE_ENV:-}; for f in *.bin; do (timeout 60 ./\$f > \$f.log 2>&1; echo \"rc=\$?\" >> \$f.log) & done; wait"
$ADB shell "rm -rf $D/runtime $D/tables $D/*.bin"
$ADB pull $D/. "$OUT/run" > /dev/null 2>&1
$ADB shell "rm -rf $D"
bad=0
for l in "$OUT"/run/*.log; do
  rc=$(tail -1 "$l" | tr -d '\r'); n=$(basename "$l" .bin.log)
  echo "$n $rc: $(grep -aE '^\[  (PASSED|SKIPPED|FAILED)  \] [0-9]+|_test: [0-9]+ failed' "$l" | tr -d '\r' | sed 's/^\[ *//;s/ *\]//' | tr '\n' ' ')"
  [ "$rc" = "rc=0" ] || { bad=1; grep -aE -A6 'Failure$|FAIL ' "$l" | head -${SHOW:-12}; }
done
exit $bad
