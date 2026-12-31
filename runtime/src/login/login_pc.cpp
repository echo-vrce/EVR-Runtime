// The game's login (our reading of 0x14017EF10, "[NETGAME] Logging in...") builds the login profile in a CJson on its
// stack: lobbyversion, publisher_lock, hmdserialnumber, hmdproductname, then the game's own fields (0x140129B40), and
// hands it to the login service's send (0x14060C370, (service, CJson*)). The call returns to 0x14017F048. We hook that
// send and, only for that call site, add our object with the game's own path setters (0x1405FDB30 string,
// 0x1405FD4F0 integer; "a|b" is a nested path, as the game's own "incident_categories[%llu]|id").
//
// The provider the login goes through (pnsovr.dll with Oculus, pnsdemo.dll without) does not pass that object on: it
// builds its own from the fields it knows, so ours would stop there. Its last step before the wire is its own
// SendLogInRequest (service, CJson*), which we hook too, as on Quest (login_quest.cpp).
#include "login/login.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#include <windows.h>
#include <bcrypt.h>

#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "social/login_key.h"
#include "updates/channel_after_login.h"

#ifndef EVR_BUILD
#define EVR_BUILD "dev"
#endif
#ifndef EVR_COMMIT
#define EVR_COMMIT ""
#endif

namespace evr_login {
namespace {

using SendFn = std::uint64_t (*)(void* service, void* json);
using SetStringFn = void* (*)(void* json, const char* path, const char* value);
using SetIntFn = void* (*)(void* json, const char* path, std::int64_t value);
using ProviderSendFn = void (*)(void* user, void* json);

constexpr std::uint64_t kSendVA = 0x14060C370;
constexpr std::uint8_t kSendPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
                                          0xEC, 0x20, 0x8B, 0x81, 0x9C, 0x00, 0x00, 0x00};
constexpr std::uint64_t kLoginReturnVA = 0x14017F048;
constexpr std::uint64_t kSetStringVA = 0x1405FDB30, kSetIntVA = 0x1405FD4F0;
constexpr std::uint8_t kSetterPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C,
                                            0x24, 0x18, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81};

struct Provider {
  const char* module;
  std::uint32_t send, setString, setInt;  // RVAs
};
constexpr Provider kProviders[] = {{"pnsovr.dll", 0xABC00, 0xA6850, 0xA63C0}, {"pnsdemo.dll", 0x85890, 0x993D0, 0x98F30}};
constexpr std::uint8_t kProviderSendPrologue[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x60,
                                                  0x83, 0xA1, 0x9C, 0x00, 0x00, 0x00, 0xFD, 0x48, 0x8B, 0xDA};

SendFn g_send = nullptr;
ProviderSendFn g_providerSend[std::size(kProviders)] = {};
HMODULE g_provider[std::size(kProviders)] = {};
const std::string g_version = EVR_VERSION;  // this build's, not the name of the folder it was put in
std::string g_channel = "stable";

bool Matches(std::uint64_t va, const std::uint8_t (&prologue)[16]) {
  void* at = evr::ResolveVA(va);
  return at != nullptr && evr::IsReadable(at, 16) && std::memcmp(at, prologue, 16) == 0;
}

std::string PluginsText(const char* name) {
  std::string text;
  if (FILE* f = std::fopen((evr::PluginsDir() + "\\" + name).c_str(), "rb")) {
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

// plugins\config.json "channel" (the updater's), "stable" when absent.
std::string ChannelSetting() {
  const nlohmann::json c = nlohmann::json::parse(PluginsText("config.json"), nullptr, false);
  if (c.is_object() && c.contains("channel") && c["channel"].is_string() && !c["channel"].get<std::string>().empty())
    return c["channel"].get<std::string>();
  return "stable";
}

}  // namespace

std::string Sha256Hex(const std::string& s) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "";
  std::uint8_t digest[32] = {};
  BCRYPT_HASH_HANDLE h = nullptr;
  bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0;
  ok = ok && BCryptHashData(h, reinterpret_cast<PUCHAR>(const_cast<char*>(s.data())), static_cast<ULONG>(s.size()), 0) == 0;
  ok = ok && BCryptFinishHash(h, digest, sizeof(digest), 0) == 0;
  if (h) BCryptDestroyHash(h);
  BCryptCloseAlgorithmProvider(alg, 0);
  std::string out;
  for (std::uint8_t b : digest) (out += "0123456789abcdef"[b >> 4]) += "0123456789abcdef"[b & 15];
  return ok ? out : "";
}

namespace {

void Declare(void* json, SetStringFn setString, SetIntFn setInt, const char* where) {
  setString(json, "evr_runtime|version", g_version.c_str());
  setString(json, "evr_runtime|build", EVR_BUILD);
  setString(json, "evr_runtime|commit", EVR_COMMIT);
  setString(json, "evr_runtime|platform", "pc");
  std::string channel = UpdateChannel();
  if (channel.empty()) channel = g_channel;
  setString(json, "evr_runtime|channel", channel.c_str());
  setInt(json, "evr_runtime|social", kSocialLevel);
  static const std::string key = Sha256Hex(evr_social::login_key::Secret());
  if (!key.empty()) {
    setString(json, "evr_runtime|login_key", key.c_str());
    evr_social::login_key::DeclaredFlag() = true;
  }
  evr::Log(evr::LogLevel::Info, "[EVR.LOGIN] declared evr_runtime to %s version=%s build=%s channel=%s platform=pc social=%d",
           where, g_version.c_str(), EVR_BUILD, channel.c_str(), kSocialLevel);
}

template <std::size_t I>
void ProviderSend(void* user, void* json) {
  const auto base = reinterpret_cast<std::uint8_t*>(g_provider[I]);
  if (json != nullptr)
    Declare(json, reinterpret_cast<SetStringFn>(base + kProviders[I].setString),
            reinterpret_cast<SetIntFn>(base + kProviders[I].setInt), kProviders[I].module);
  g_providerSend[I](user, json);
}

/// Hooks the providers' own sends. They are loaded by the time the game logs in, and send later than that call.
template <std::size_t I>
void HookProvider() {
  const Provider& p = kProviders[I];
  if (g_provider[I] != nullptr) return;
  const HMODULE at = GetModuleHandleA(p.module);
  if (at == nullptr) return;
  const auto base = reinterpret_cast<std::uint8_t*>(at);
  const auto is = [base](std::uint32_t rva, const std::uint8_t* bytes, std::size_t n) {
    return evr::IsReadable(base + rva, n) && evr::CheckBytes(base + rva, bytes, n);
  };
  if (!is(p.send, kProviderSendPrologue, sizeof(kProviderSendPrologue)) || !is(p.setString, kSetterPrologue, sizeof(kSetterPrologue)) ||
      !is(p.setInt, kSetterPrologue, sizeof(kSetterPrologue))) {
    evr::Log(evr::LogLevel::Warning, "[EVR.LOGIN] evr_runtime not declared: %s differs", p.module);
    return;
  }
  g_provider[I] = at;
  if (!evr::Hook(base + p.send, reinterpret_cast<void*>(&ProviderSend<I>), reinterpret_cast<void**>(&g_providerSend[I]), p.module))
    g_provider[I] = nullptr;
}

std::uint64_t SendHook(void* service, void* json) {
  const auto ret = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  if (json != nullptr && ret == reinterpret_cast<std::uintptr_t>(evr::ResolveVA(kLoginReturnVA))) {
    HookProvider<0>();
    HookProvider<1>();
    if (Matches(kSetStringVA, kSetterPrologue) && Matches(kSetIntVA, kSetterPrologue))
      Declare(json, reinterpret_cast<SetStringFn>(evr::ResolveVA(kSetStringVA)), reinterpret_cast<SetIntFn>(evr::ResolveVA(kSetIntVA)),
              "the game");
    else
      evr::Log(evr::LogLevel::Warning, "[EVR.LOGIN] evr_runtime not declared: game build differs");
  }
  return g_send(service, json);
}

}  // namespace

std::string UpdateChannel() {
  using ChannelFn = std::size_t (*)(char*, std::size_t);
  HMODULE h = GetModuleHandleA((evr::GameDir() + "\\hid.dll").c_str());
  auto fn = h != nullptr ? reinterpret_cast<ChannelFn>(GetProcAddress(h, "EvrUpdateChannel")) : nullptr;
  if (fn == nullptr) return ChannelSetting();  // a loader from before channels
  char buf[32] = {};
  const std::size_t n = fn(buf, sizeof(buf));
  const std::string channel = n < sizeof(buf) ? std::string(buf, n) : std::string();
  if (channel != "beta") return channel;
  static const std::string kept = PluginsText("channel.json");  // once: a later answer is the next start's
  return evr_updates::ShownChannel(channel, kept);
}

bool Install() {
  g_channel = ChannelSetting();
  return evr::HookVA(kSendVA, kSendPrologue, reinterpret_cast<void*>(&SendHook), reinterpret_cast<void**>(&g_send),
                     "login service send (evr_runtime declaration)");
}

}  // namespace evr_login
