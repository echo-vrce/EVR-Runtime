// tablet/volume_pc.cpp: addresses of the stock Win10 echovr.exe (timestamp 0x6452dff6), each checked against its bytes.
#include "tablet/volume_pc.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>

#include "evr/core.h"
#include "evr/events.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "social/social.h"
#include "tablet/clip.h"
#include "tablet/moderator_page.h"
#include "tablet/moderator_panel.h"
#include "tablet/moderator_site.h"
#include "tablet/volume_page.h"
#include "tablet/volume_panel.h"

namespace evr_volume {
namespace {

// CR15ButtonInteractCS
constexpr std::uint64_t kUpdateVA = 0x14092F3F0;
constexpr std::uint8_t kUpdateBytes[] = {0x40, 0x55, 0x57, 0x41, 0x54, 0x48, 0x8D, 0xAC, 0x24, 0x40, 0xFE, 0xFF, 0xFF, 0x48, 0x81, 0xEC, 0xC0, 0x02, 0x00, 0x00};
constexpr std::uint64_t kEnableVA = 0x14092BD10;
constexpr std::uint8_t kEnableBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                                         0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8D, 0xB9, 0xD8, 0x00, 0x00, 0x00};
constexpr std::uint64_t kDisableVA = 0x14092B9E0;
constexpr std::uint8_t kDisableBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
                                          0x89, 0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xF9};
// CCanvasUICS::ShowUIElement (system, handle, element, value)
constexpr std::uint64_t kShowVA = 0x1403810F0;
constexpr std::uint8_t kShowBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x40, 0x41, 0x8B, 0xD9, 0x48, 0x8D, 0x44, 0x24, 0x38, 0x4D, 0x8B, 0xC8};
// CCanvasUICS::FindPrimitiveID (system, &number, handle, name, &instance)
constexpr std::uint64_t kElementVA = 0x1403037C0;
constexpr std::uint8_t kElementBytes[] = {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x53, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x58,
                                          0x49, 0x8B, 0xC1, 0x41, 0x8B, 0xD8, 0x45, 0x0F, 0xB7, 0xC8, 0x4C, 0x8B, 0xF9, 0x4C};
// CR15NetGame::UserName(index)
constexpr std::uint64_t kNameVA = 0x1401C98C0;
constexpr std::uint8_t kNameBytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x0F, 0xB7, 0xFA};

// CUICanvasInstance::SetCanvasAlpha
constexpr std::uint64_t kAlphaVA = 0x140726F00;
constexpr std::uint8_t kAlphaBytes[] = {0xF3, 0x0F, 0x10, 0x81, 0x58, 0x03, 0x00, 0x00, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xF3, 0x0F, 0x5C, 0xC1};

// CTransformCS::ComputeLocalToWorldTransfQ (system, &out, handle)
constexpr std::uint64_t kPlaceVA = 0x1403C4470;
constexpr std::uint8_t kPlaceBytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x81, 0xC8, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xDA, 0x45, 0x0F, 0xB7, 0xC8};

void* (*g_place)(const void*, float*, std::uint32_t) = nullptr;
int (*g_show)(void*, std::uint32_t, std::uint64_t, std::uint32_t) = nullptr;
const char* (*g_name)(void*, std::uint16_t) = nullptr;
std::uint32_t* (*g_element)(void*, std::uint32_t*, std::uint32_t, std::uint64_t, const void**) = nullptr;

// CR15NetGame: a slot for each user in the game: u16 index, u16 generation.
constexpr std::size_t kUserSlots = 0x138;
constexpr unsigned kMaxUsers = 0x10;
const char* UserName(void* netGame, std::uint32_t user) {
  const std::uint16_t slot = static_cast<std::uint16_t>(user), generation = static_cast<std::uint16_t>(user >> 16);
  if (slot >= kMaxUsers || generation == 0xFFFF) return nullptr;
  const auto* const at = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(netGame) + kUserSlots) + slot * 2;
  return at[1] == generation && at[0] != 0xFFFF ? g_name(netGame, at[0]) : nullptr;
}

std::string Read(const char* name) {
  std::string text;
  if (FILE* f = std::fopen((evr::PluginsDir() + name).c_str(), "rb")) {
    char part[4096];
    for (std::size_t n; text.size() < 1 << 20 && (n = std::fread(part, 1, sizeof(part), f)) > 0;) text.append(part, n);
    std::fclose(f);
  }
  return text;
}

constexpr char kLevels[] = "\\evr-voice-volume.txt", kModerator[] = "\\evr-moderator.txt";

template <const char* kName>
void Save(const std::string& text) {
  static std::atomic<unsigned> newest{0};
  const unsigned turn = ++newest;
  std::thread([text, turn] {
    static std::mutex one;
    std::lock_guard<std::mutex> lock(one);
    if (turn != newest.load()) return;  // a later press writes it all
    const std::string file = evr::PluginsDir() + kName, part = file + ".new";
    FILE* f = std::fopen(part.c_str(), "wb");
    const bool written = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if ((f != nullptr && std::fclose(f) != 0) || !written || !MoveFileExA(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
      evr::Log(evr::LogLevel::Warning, "[EVR.VOLUME] volume: %s was not saved (%lu)", kName + 1, GetLastError());
  }).detach();
}

template <class Fn, std::size_t N>
bool Take(std::uint64_t va, const std::uint8_t (&bytes)[N], Fn* fn) {
  void* const at = evr::ResolveVA(va);
  if (at == nullptr || !evr::CheckBytes(at, bytes, N)) return false;
  *fn = reinterpret_cast<Fn>(at);
  return true;
}

void Log(const char* line) { evr::Log(evr::LogLevel::Info, "[EVR.VOLUME] %s", line); }

void StartModerator() {
  evr_moderator::Platform& p = evr_moderator::g_platform;
  p.log = [](const char* line) { evr::Log(evr::LogLevel::Info, "[EVR.MODERATOR] %s", line); };
  if (!Take(kAlphaVA, kAlphaBytes, &p.alpha)) return p.log("moderator: off: the game's code differs");
  p.utc = [] { return static_cast<std::int64_t>(std::time(nullptr)); };
  p.send = [](const evr_moderator::Call& call) {
    std::thread([call] {
      // Never destroyed: a call may still run when the game ends.
      static evr_moderator::Site& site = *new evr_moderator::Site({&evr_moderator::CallAtlas, &evr_social::Token, [] { return static_cast<std::uint64_t>(GetTickCount64()); }, evr_moderator::g_platform.utc, &evr_moderator::CutClip, &evr_moderator::ReplaySite});
      evr_moderator::OnReply(call.number, site.Ask(call));
      site.Follow();
    }).detach();
  };
  p.otherTabs = []() -> const std::uint64_t* {
    if (GetModuleHandleA("EchoTablet.dll") != nullptr) return nullptr;
    // A mod whose tablet page can bear our parts has this export: the names of its own tabs.
    HMODULE all[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), all, sizeof(all), &bytes)) return nullptr;
    const std::size_t n = std::min<std::size_t>(bytes / sizeof(HMODULE), 1024);
    for (std::size_t i = 0; i < n; ++i)
      if (const FARPROC f = GetProcAddress(all[i], "EVR_SharesTablet")) return reinterpret_cast<const std::uint64_t* (*)()>(f)();
    return nullptr;
  };
  p.read = [] { return Read(kModerator); };
  p.save = &Save<kModerator>;
  if (!evr_moderator::Start()) return;
  if (!Take(kPlaceVA, kPlaceBytes, &g_place)) return p.log("moderator: no clips: the game's code differs");
  evr_clip::Start([](const void* transforms, std::uint32_t handle, float out[8]) {
    alignas(16) float at[16] = {};
    g_place(transforms, at, handle);
    std::copy(at, at + 8, out);
  });
}

}  // namespace

/// For another tablet mod: a tab of its own may have the place of our MOD tab.
extern "C" __declspec(dllexport) int EVR_ModeratorTab() { return evr_moderator::TabState(); }

void RegisterPc() {
  evr::RegisterResourceTransform(evr::Symbol64("CR15ButtonInteractCR"), kTableLevel, &ServeTable, nullptr, "tablet volume buttons");
  evr::RegisterResourceTransform(evr::Symbol64("CUICanvasResource"), kPageCanvas, &ServePage, nullptr, "tablet volume page");
  evr::OnComponentEvent(&OnEvent);
  // The MOD tab (moderator.h) is on the same table.
  evr::RegisterResourceTransform(evr::Symbol64("CR15ButtonInteractCR"), kTableLevel, &evr_moderator::ServeTable, nullptr, "tablet moderator buttons");
  evr::RegisterResourceTransform(evr::Symbol64("CUICanvasResource"), evr_moderator::kRootCanvas, &evr_moderator::ServePage, nullptr, "tablet moderator tab");
  evr::OnComponentEvent(&evr_moderator::OnEvent);
}

void InstallPc(bool voices) {
  Platform& p = g_platform;
  p.log = &Log;
  if (!Take(kEnableVA, kEnableBytes, &p.enable) || !Take(kDisableVA, kDisableBytes, &p.disable) || !Take(kShowVA, kShowBytes, &g_show) ||
      !Take(kNameVA, kNameBytes, &g_name) ||
      !Take(kElementVA, kElementBytes, &g_element) || !evr::CanReachUiCanvas())
    return Log("volume: off: the game's code differs");
  p.canvas = [](void* space, std::uint64_t actor) {
    Canvas c;
    evr::FindUiCanvas(space, actor, &c.system, &c.handle);
    return c;
  };
  p.element = [](const Canvas& at, std::uint64_t name, std::uint32_t* number) {
    const void* in = nullptr;
    g_element(at.system, number, at.handle, name, &in);
    return *number != ~0u ? in : nullptr;
  };
  p.show = [](const Canvas& at, std::uint64_t element, bool on) { g_show(at.system, at.handle, element, on ? 1 : 0); };
  p.text = [](const Canvas& at, std::uint64_t element, const char* text) { evr::SetUiCanvasText(at.system, at.handle, element, text); };
  p.now = [] { return static_cast<std::uint64_t>(GetTickCount64()); };
  p.userName = &UserName;
  p.otherMod = [] { return GetModuleHandleA("EchoTablet.dll") != nullptr; };
  p.read = [] { return Read(kLevels); };
  p.save = &Save<kLevels>;
  p.also = &evr_moderator::OnUpdate;
  if (!evr::HookVA(kUpdateVA, kUpdateBytes, reinterpret_cast<void*>(&OnUpdate), reinterpret_cast<void**>(&p.update), "tablet buttons"))
    return Log("volume: off: the tablet's buttons are not hooked");
  Start(voices);
  StartModerator();
}

}  // namespace evr_volume
