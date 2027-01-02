// evr-runtime.dll entry. Loaded by the loader (hid.dll) from the active loose folder before echovr.exe's own entry point
// runs, so engine hooks are in place before CEngine::Init.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include <nlohmann/json.hpp>

#include "core/gpu_lost.h"
#include "evr/actors.h"
#include "evr/core.h"
#include "evr/events.h"
#include "evr/frame.h"
#include "evr/launch_args.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "cdn/cdn.h"
#include "cdn/cdn_store.h"
#include "content/content.h"
#include "cosmetics/cosmetics.h"
#include "earlyquit/lockout.h"
#include "effects/effects.h"
#include "menu/wording.h"
#include "friends/friends_install.h"
#include "logs/logs.h"
#include "login/login.h"
#include "maps/maps.h"
#include "login/sign_in_pc.h"
#include "login/ovr_platform.h"
#include "login/ovr_diag.h"
#include "login/unlocks_probe.h"
#include "maps/combat_terminal_install.h"
#include "menu/create_join.h"
#include "menu/invite.h"
#include "menu/regions.h"
#include "menu/config_switch.h"
#include "menu/queue.h"
#include "menu/multiplayer.h"
#include "menu/settings_page.h"
#include "evr/crashlog.h"
#include "evr/seh.h"
#include "combat/combat.h"
#include "combat/links.h"
#include "party/party.h"
#include "updates/updates.h"
#include "tablet/volume_pc.h"
#include "voice/voice_pc.h"

namespace {

// The build every pinned address in this runtime was read from (PE header facts of the stock Win10 echovr.exe).
struct GameBuild {
  std::uint32_t timestamp;
  std::uint32_t sizeOfImage;
};

GameBuild ReadBuild() {
  const auto base = evr::GameBase();
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  return {nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage};
}

nlohmann::json ReadConfig() {
  std::string text;
  if (FILE* f = std::fopen((evr::PluginsDir() + "\\config.json").c_str(), "rb")) {
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  try {
    nlohmann::json j = nlohmann::json::parse(text);
    return j.is_object() ? j : nlohmann::json::object();
  } catch (const nlohmann::json::exception&) {
    return nlohmann::json::object();
  }
}

// plugins\config.json "log_events": N logs the first N distinct component events (dev aid; 0 or absent: off).
int LogEventsSetting() {
  try {
    return ReadConfig().value("log_events", 0);
  } catch (const nlohmann::json::exception&) {
    return 0;
  }
}

// plugins\config.json "queue_gate": true opens the matchmaker queue's platform gate (menu/queue_pc.cpp). Off by
// default: with it on the game crashed on the first social lobby find (2026-11-17 22:23 and 22:28).
// plugins\config.json "combat": false turns EchoCombat (combat/) off; on by default.
bool CombatSetting() {
  try {
    return ReadConfig().value("combat", true);
  } catch (const nlohmann::json::exception&) {
    return true;
  }
}

bool CdnSetting() {
  try {
    return ReadConfig().value("cdn", true);
  } catch (const nlohmann::json::exception&) {
    return true;
  }
}

bool MapsSetting() {
  try {
    return ReadConfig().value("maps", true);
  } catch (const nlohmann::json::exception&) {
    return true;
  }
}

// plugins\config.json "update_art": "<address>" looks for the offered release's poster there (dev aid, updates/offer_art.h).
std::string UpdateArtSetting() {
  try {
    return ReadConfig().value("update_art", std::string());
  } catch (const nlohmann::json::exception&) {
    return {};
  }
}

// plugins\config.json "test_login_failure": "<text>" is shown in place of the server's text of any failed login (dev aid,
// login/sign_in.h): "Your Code is: >>> HSHD <<<" shows the SIGN IN button.
std::string TestLoginFailureSetting() {
  try {
    return ReadConfig().value("test_login_failure", std::string());
  } catch (const nlohmann::json::exception&) {
    return {};
  }
}

bool QueueGateSetting() {
  try {
    return ReadConfig().value("queue_gate", false);
  } catch (const nlohmann::json::exception&) {
    return false;
  }
}

// plugins\config.json "ovr_diag": true installs the pnsovr RadPlugin instrumentation (login/ovr_diag.h) in place of
// the entitlement hook, to diagnose the OVR provider standup. "ovr_standup": true additionally drives pnsovr's
// RadPlugin setup (implies ovr_diag). Both off by default.
bool OvrStandupSetting() {
  try {
    return ReadConfig().value("ovr_standup", false);
  } catch (const nlohmann::json::exception&) {
    return false;
  }
}
bool OvrDiagSetting() {
  try {
    return ReadConfig().value("ovr_diag", false) || OvrStandupSetting();
  } catch (const nlohmann::json::exception&) {
    return false;
  }
}

// plugins\config.json "ovr_standin": "always" makes pnsovr use the OVR platform stand-in even when Meta's platform has a
// signed-in Oculus user (login/ovr_platform.h); "auto" (default) uses Meta's when it has one.
bool OvrAlwaysStandinSetting() {
  try {
    return ReadConfig().value("ovr_standin", std::string("auto")) == "always";
  } catch (const nlohmann::json::exception&) {
    return false;
  }
}

// plugins\config.json "queue_estimate_scale": test aid for the FIND MATCH bar's unit (default 1).
int QueueEstimateScaleSetting() {
  try {
    return ReadConfig().value("queue_estimate_scale", 1);
  } catch (const nlohmann::json::exception&) {
    return 1;
  }
}

// plugins\config.json "content_mount": "before_stock" mounts the release's sets before the stock ones (dev
// experiment; default after), "content_override": false only logs which copy the game read (default: serve ours).
evr_content::Options ContentSettings() {
  evr_content::Options o;
  for (const std::string& dir : evr_cdn::PackDirs()) o.roots.push_back(dir + "\\data");
  try {
    const nlohmann::json c = ReadConfig();
    o.before_stock = c.value("content_mount", std::string("after_stock")) == "before_stock";
    o.override_stock = c.value("content_override", true);
    o.probe = c.value("content_probe", false);
  } catch (const nlohmann::json::exception&) {
  }
  return o;
}

}  // namespace

extern "C" __declspec(dllexport) int EvrRuntimeStart(const char* version) {
  const GameBuild b = ReadBuild();
  evr::Log(evr::LogLevel::Info, "[EVR] runtime %s start: game timestamp=0x%08x image=0x%x", version ? version : "?",
           b.timestamp, b.sizeOfImage);
  evr::InstallCrashLog();  // first: names any later crash in evr-runtime.log
  evr::InstallFaultGuard();  // after the crash log: a fault a guard catches is not logged as a crash
  // Custom and seasonal levels: first of every patch, since the map loader refuses functions another hook changed.
  const bool server = evr::HasArg(L"-server");  // a dedicated server
  if (!server) {
    // Before the game makes its graphics device: a lost one (a GPU hang) is reported and the Christmas lobby guarded.
    const nlohmann::json config = ReadConfig();
    const auto flag = [&](const char* name) { return config.contains(name) && config[name].is_boolean() && config[name].get<bool>(); };
    evr_gpu::InstallGpuLost(flag("dev"), flag("gpu_breadcrumbs"));
  }
  // Its maps must be there when the map loader looks: what the last run downloaded; a server downloads now.
  if (server) evr_cdn::PrepareServer();
  else evr_settings_page::Prepare(), evr_cdn::Prepare();
  if (MapsSetting()) evr_maps::Start(server);
  else evr::Log(evr::LogLevel::Info, "[EVR.MAPS] off (config.json \"maps\": false)");
  // EchoCombat, on clients and servers alike (a combat server runs its scripts): its content before the game reads
  // its manifests, its gear once the runtime's own hooks are in (combat/combat.h).
  const bool combat = CombatSetting();
  if (combat) evr_combat::InstallContent(server);
  else evr::Log(evr::LogLevel::Info, "[EVR.COMBAT] off (config.json \"combat\": false)");
  if (server) {
    // A dedicated server (`-server`): the CDN's maps, and login (the runtime declaration). Every client
    // change (menus, item list, content sets, friends, queue, updates) is skipped: with them the server failed
    // to load the lobby level ("[NETGAME] Failed to load level", mpl_lobby_b2, 2026-11-18).
    evr::Log(evr::LogLevel::Info, "[EVR] server launch (-server): client changes skipped");
    evr_login::Install();
    if (combat) evr_combat::InstallGear(true);
    return 0;
  }
  evr_volume::RegisterPc();  // VOLUME on the tablet: its touch box, its press
  evr::InstallResourceHook();
  evr_earlyquit::Install();  // registers frame and event callbacks
  evr_cdn::InstallTerminal();  // the lobby terminals wait for the CDN (a text filter and a frame callback)
  if (QueueGateSetting()) evr_queue::Install(QueueEstimateScaleSetting());  // before login: the queue mode is read when login settings arrive
  evr_wording::Install();  // a text filter: before InstallUiText
  evr::InstallUiText();
  evr_party::Install();  // the Social object and party replies; registers a frame callback
  evr::InstallFrameHook();
  {  // SEND LOGS: before the friends panel, which has its button
    evr_logs::Settings s;
    try {
      const nlohmann::json c = ReadConfig();
      s.address = c.value("log_upload", std::string());
      s.test = c.value("log_upload_test", std::string());
    } catch (const nlohmann::json::exception&) {
    }
    s.runtimeLog = evr::PluginsDir() + "\\evr-runtime.log";
    s.loaderLog = evr::PluginsDir() + "\\evr-loader.log";
    s.version = EVR_VERSION;
    evr_logs::Install(s);
  }
  evr_friends::Install();  // registers its frame and event callbacks
  evr_content::Install(ContentSettings());  // the package sets of the release and the CDN's packs (after friends: same AddPackage hook)
  evr_cosmetics::Install();  // Story rarity, booth source lines, release chassis (needs content; before the CDN)
  evr_create_join::Install();
  evr_combat_terminal::Install(false, [](const char* s) { evr::Log(evr::LogLevel::Info, "[EVR.MAPS] %s", s); });
  evr_multiplayer::Install();  // the menu cannot begin multiplayer twice
  const int logEvents = LogEventsSetting();
  evr_updates::Install(UpdateArtSetting());  // after the friends panel: its level edits run first
  evr_sign_in::Install(TestLoginFailureSetting());  // the last of the menu edits: it uses a card the friends panel hides
  evr::LogDistinctEvents(logEvents);
  evr::ProbeUiText(logEvents > 0 ? 3000 : 0);
  if (combat)
    evr::GateComponentEvents([](std::uint64_t space, std::uint64_t event) {
      EvrCombat_PowerBoostGunEvent(space, event);
      return true;
    });
  evr::InstallEventHook();
  evr::InstallActorHooks(logEvents);
  evr_effects::Install();  // no particle effect plays on at 0,0,0 without its actor
  evr_volume::InstallPc(evr_voice::Install());  // other players' voices at lost packets and slow frames, and how loud each is
  evr_invite::Install(logEvents > 0);
  evr_regions::Install();  // SERVER REGION shows Atlas's live regions
  evr_config_switch::Install();  // CHANGE LOBBY becomes CHANGE CONFIG
  evr_settings_page::Install(MapsSetting() && CdnSetting());  // the page EVR-Runtime: Disable CDN Maps
  // No provider redirect (pnsovr -> pnsdemo): OVR stays active and the real pnsovr provider loads and inits normally.
  // We redirect pnsovr's LibOVRPlatform imports to our stand-in so the delisted app still gets entitlement and a
  // logged-in user, and its sign-in succeeds (login/ovr_platform.h). With "ovr_diag": true, the observe-only RadPlugin
  // instrumentation (login/ovr_diag.h) takes that hook's place.
  if (OvrDiagSetting())
    evr_ovrdiag::Install(OvrStandupSetting());
  else
    evr_platform::Install(OvrAlwaysStandinSetting());
  evr_login::Install();
  if (logEvents > 0) evr_unlocks_probe::Install();
  evr_cdn::Start();
  evr_updates::InstallNewsTexture();  // after the CDN: the release's update art wins over any pack
  if (combat) evr_combat::InstallGear(false);  // last: after every runtime hook (combat/combat.h)
  // Features install here, each guarded by its own prologue checks:
  //   friends panel (resource transforms, AddPackage, avatars), update panel, CDN cosmetics/posters,
  //   early-quit lockout countdown.
  return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID ending) {
  if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h);
  if (reason == DLL_PROCESS_DETACH && ending != nullptr) evr::FinishLog();
  return TRUE;
}
