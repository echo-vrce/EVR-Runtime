// The plugin guard's rules (core/plugin_guard.h): who is a plugin, and how its hooks are found and switched off.
#include "core/plugin_guard.h"

#include <gtest/gtest.h>

#include <map>
#include <vector>

namespace {
using namespace evr::plugin_guard;

constexpr const char* kExe = "c:\\echo\\bin\\win10\\echovr.exe";
constexpr const char* kDir = "c:\\echo\\bin\\win10\\";
constexpr const char* kWindows = "c:\\windows\\";
Kind Of(const char* path) { return KindOf(path, kExe, kDir, kWindows); }

std::map<std::uint64_t, std::uint8_t> g_memory;
bool Read(std::uint64_t at, void* out, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) {
    const auto it = g_memory.find(at + i);
    if (it == g_memory.end()) return false;
    static_cast<std::uint8_t*>(out)[i] = it->second;
  }
  return true;
}
void Put(std::uint64_t at, const std::vector<std::uint8_t>& bytes) {
  for (std::size_t i = 0; i < bytes.size(); ++i) g_memory[at + i] = bytes[i];
}
void PutJump(std::uint64_t at, std::uint64_t to, std::uint8_t op = 0xE9) {
  const auto rel = static_cast<std::uint32_t>(to - at - 5);
  Put(at, {op, std::uint8_t(rel), std::uint8_t(rel >> 8), std::uint8_t(rel >> 16), std::uint8_t(rel >> 24)});
}
void PutFar(std::uint64_t at, std::uint64_t to) {
  Put(at, {0xFF, 0x25, 0, 0, 0, 0});
  for (int i = 0; i < 8; ++i) g_memory[at + 6 + i] = std::uint8_t(to >> (8 * i));
}

constexpr std::uint64_t kGame = 0x140000000, kPlugin = 0x180000000, kPluginEnd = 0x180100000;
constexpr std::uint64_t kSite = 0x140001000, kSlot = 0x13FFF0040, kDetour = 0x180002000;

// kSite hooked by kPlugin as MinHook does it: five bytes of the function, the way back, the relay.
void HookSite() {
  g_memory.clear();
  PutJump(kSite, kSlot + 19);
  Put(kSlot, {0x48, 0x89, 0x5C, 0x24, 0x08});
  PutFar(kSlot + 5, kSite + 5);
  PutFar(kSlot + 19, kDetour);
}

TEST(PluginGuard, KnowsWhoIsAPlugin) {
  EXPECT_EQ(Of(kExe), Kind::kGame);
  EXPECT_EQ(Of("c:\\echo\\bin\\win10\\plugins\\versions\\1.0.4\\evr-runtime.dll"), Kind::kGame);
  EXPECT_EQ(Of("c:\\echo\\bin\\win10\\plugins\\local\\disc.dll"), Kind::kPlugin);
  EXPECT_EQ(Of("c:\\echo\\bin\\win10\\plugins\\echoreplay.dll"), Kind::kPlugin);
  // Spark injects its own copy from outside the game.
  EXPECT_EQ(Of("c:\\users\\a\\appdata\\local\\ignitevr\\spark\\echoreplay\\plugins\\echoreplay.dll"), Kind::kPlugin);
  EXPECT_EQ(Of("c:\\echo\\bin\\win10\\hid.dll"), Kind::kSystem);
  EXPECT_EQ(Of("c:\\windows\\system32\\ntdll.dll"), Kind::kSystem);
  EXPECT_EQ(Of("c:\\program files\\overlay\\overlay64.dll"), Kind::kForeign);
}

TEST(PluginGuard, FollowsAHookIntoThePluginAndSwitchesItOff) {
  HookSite();
  const Lead lead = LeadsInto(&Read, kSite, kPlugin, kPluginEnd);
  ASSERT_TRUE(lead.found);
  EXPECT_EQ(lead.relay, kSlot + 19);
  EXPECT_EQ(lead.target, kDetour);
  ASSERT_EQ(MinHookWayOn(&Read, lead.relay, kPlugin, kPluginEnd), kSlot);
  PutFar(lead.relay, kSlot);  // what the guard writes
  EXPECT_FALSE(LeadsInto(&Read, kSite, kPlugin, kPluginEnd).found);
}

TEST(PluginGuard, LeavesOtherHooksAlone) {
  HookSite();
  EXPECT_FALSE(LeadsInto(&Read, kSite, 0x190000000, 0x190100000).found);  // another module's hook
  // The plugin hooked over someone else's hook: the way on is that one's detour.
  PutFar(kSlot, 0x190000500);
  PutFar(kSlot + 14, kDetour);
  PutJump(kSite, kSlot + 14);
  EXPECT_EQ(MinHookWayOn(&Read, kSlot + 14, kPlugin, kPluginEnd), kSlot);
}

TEST(PluginGuard, DoesNotTouchWhatIsNotMinHooks) {
  HookSite();
  Put(kSlot + 5, {0x90});
  EXPECT_EQ(MinHookWayOn(&Read, kSlot + 19, kPlugin, kPluginEnd), 0u);
  g_memory.clear();
  PutJump(kSite, kDetour);  // straight into the plugin
  const Lead lead = LeadsInto(&Read, kSite, kPlugin, kPluginEnd);
  ASSERT_TRUE(lead.found);
  EXPECT_EQ(MinHookWayOn(&Read, lead.relay, kPlugin, kPluginEnd), 0u);
}

TEST(PluginGuard, SeesHowThePluginWasCalled) {
  HookSite();
  PutJump(kGame + 0x100, kSite, 0xE8);
  EXPECT_TRUE(CalledAHooked(&Read, kGame + 0x105, kPlugin, kPluginEnd));
  Put(kSite + 0x800, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20});  // a function of the game that jumps on at its end
  PutJump(kGame + 0x300, kSite + 0x800, 0xE8);
  EXPECT_FALSE(CalledAHooked(&Read, kGame + 0x305, kPlugin, kPluginEnd));
  Put(kGame + 0x200, {0x48, 0x8B, 0xFF, 0x90, 0x10, 0x01, 0x00, 0x00});  // call [rax+0x110]: a callback
  EXPECT_FALSE(CalledAHooked(&Read, kGame + 0x208, kPlugin, kPluginEnd));
}

}  // namespace
