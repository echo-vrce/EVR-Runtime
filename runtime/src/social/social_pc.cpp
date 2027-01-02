// social_pc.cpp: Atlas access for the runtime on PC (social.h).
#include "social/login_key.h"
#include "social/friend_accounts.h"
#include "social/presence.h"
#include "social/social.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "evr/symbol.h"
#include "login/login.h"
#include "social/roster_cell.h"
#include "updates/channel_after_login.h"

namespace evr_social {
namespace {

using evr::Log;
using evr::LogLevel;

constexpr std::uint64_t kRosterEveryMs = 20000;
constexpr std::uint64_t kTokenRetryMs = 60000;
constexpr std::uint64_t kTokenMarginS = 120;  // refresh this long before the access token expires

// ---- the game's own config ----

struct Config {
  std::string base;       // apiservice_host without the trailing '/'
  std::string discordId;  // from loginservice_host
  std::string password;   // from loginservice_host; never logged
};

std::string UrlDecode(const std::string& s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
      i += 2;
    } else {
      out.push_back(s[i] == '+' ? ' ' : s[i]);
    }
  }
  return out;
}

std::string QueryValue(const std::string& url, const std::string& key) {
  const std::size_t q = url.find('?');
  if (q == std::string::npos) return "";
  std::size_t at = q + 1;
  while (at < url.size()) {
    std::size_t end = url.find('&', at);
    if (end == std::string::npos) end = url.size();
    const std::string pair = url.substr(at, end - at);
    const std::size_t eq = pair.find('=');
    if (eq != std::string::npos && pair.substr(0, eq) == key) return UrlDecode(pair.substr(eq + 1));
    at = end + 1;
  }
  return "";
}

Config ReadConfig() {
  Config c;
  const std::string path = evr::GameDir() + "\\..\\..\\_local\\config.json";
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  }
  try {
    const nlohmann::json j = nlohmann::json::parse(text);
    c.base = j.value("apiservice_host", "");
    while (!c.base.empty() && c.base.back() == '/') c.base.pop_back();
    const std::string login = j.value("loginservice_host", "");
    c.discordId = QueryValue(login, "discordid");
    if (c.discordId.empty()) c.discordId = QueryValue(login, "discord_id");
    c.password = QueryValue(login, "password");
  } catch (const nlohmann::json::exception&) {
  }
  Log(LogLevel::Info, "[EVR.SOCIAL] game config %s api=%s login_credentials=%s", text.empty() ? "missing" : "read",
      c.base.empty() ? "none" : c.base.c_str(), !c.discordId.empty() && !c.password.empty() ? "yes" : "no");
  return c;
}

// ---- token ----

struct TokenState {
  std::mutex mutex;
  std::string access;
  std::uint64_t expiresAtMs = 0;
  std::uint64_t retryAtMs = 0;     // the config's login
  std::uint64_t keyRetryAtMs = 0;  // the login key
  bool keyPending = false;         // Atlas knows no login with our key yet
  std::string refusedNevr;  // nEVR's token this Atlas did not take: our own sign-in is used until nEVR has another
  std::string why;          // why there is no token (social.h, RpcReply::error)
};

TokenState& T() {
  static TokenState t;
  return t;
}

const Config& Cfg() {  // read once; no lock, for the game's threads
  static const Config* c = new Config(ReadConfig());
  return *c;
}

std::atomic<std::uint64_t> g_account{0};  // the player's Discord id as the login key's reply has it

// ---- roster ----

struct RosterState {
  std::mutex mutex;
  std::condition_variable wake;
  bool wakeSoon = false;
  RosterCell roster;  // has its own lock
  std::atomic<bool> started{false};
};

RosterState& R() {
  static RosterState r;
  return r;
}

bool RefuseNevrToken(const std::string& token);

// The game has no login with our key yet: the friends come seconds after the player has entered their code.
bool WaitingForLogin() {
  std::lock_guard<std::mutex> lock(T().mutex);
  return T().access.empty() && (T().keyPending || T().why == "not_logged_in");
}

bool FetchRoster(Roster* out) {
  const std::string base = ServiceBase();
  std::string token = Token();
  if (base.empty() || token.empty()) return false;
  // state 0: mutual friends.
  const std::string url = base + "/v2/friend?limit=100&state=0";
  evr::HttpReply reply = evr::Http("GET", url, token, "");
  if (reply.ok && reply.status == 401 && RefuseNevrToken(token)) {
    token = Token();
    if (token.empty()) return false;
    reply = evr::Http("GET", url, token, "");
  }
  if (!reply.ok || reply.status != 200) {
    Log(LogLevel::Warning, "[EVR.SOCIAL] friend list request failed status=%ld", reply.status);
    return false;
  }
  try {
    const nlohmann::json doc = nlohmann::json::parse(reply.body);
    for (const auto& f : doc.value("friends", nlohmann::json::array())) {
      if (f.value("state", 0) != 0) continue;
      const auto& u = f.value("user", nlohmann::json::object());
      Friend fr;
      fr.userId = u.value("id", "");
      if (fr.userId.empty()) continue;
      fr.id = evr::Symbol64(fr.userId);
      fr.name = u.value("display_name", "");
      if (fr.name.empty()) fr.name = u.value("username", "");
      fr.avatarUrl = u.value("avatar_url", "");
      fr.online = u.value("online", false);
      out->friends_.push_back(std::move(fr));
    }
  } catch (const nlohmann::json::exception&) {
    Log(LogLevel::Warning, "[EVR.SOCIAL] friend list unreadable bytes=%zu", reply.body.size());
    return false;
  }
  SortFriends(&out->friends_);
  FetchPresence(out);
  if (const int known = FetchAccounts(out); known >= 0)
    Log(LogLevel::Info, "[EVR.SOCIAL] friends the game can ask about: %d of %u", known, out->Count());
  return true;
}

std::string ReadText(const std::string& path) {
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[1024];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
    std::fclose(f);
  }
  return text;
}

bool WriteText(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".runtime.tmp";  // the loader has a .tmp of its own
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  return std::fclose(f) == 0 && ok && MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// /beta for players without a password in the config (updates/channel_after_login.h).
void AskChannel() {
  static evr_updates::ChannelAfterLogin channel;
  static const std::string file = evr::PluginsDir() + "\\channel.json";
  static const evr_updates::ChannelAfterLogin::Io io{
      [](const std::string& url, const std::string& token) {
        const evr::HttpReply r = evr::Http("GET", url, token, "", 64 * 1024);
        return evr_updates::ChannelAfterLogin::Reply{r.ok, r.status, r.body};
      },
      &evr_login::Sha256Hex, [] { return ReadText(file); }, [](const std::string& text) { return WriteText(file, text); }};
  const std::string line = channel.Step(GetTickCount64(), ServiceBase(), Token(), io);
  if (!line.empty()) Log(LogLevel::Info, "[EVR.UPDATE] %s", line.c_str());
}

void Worker() {
  RosterState& r = R();
  std::size_t lastCount = static_cast<std::size_t>(-1);
  for (;;) {
    auto roster = std::make_shared<Roster>();
    if (FetchRoster(roster.get())) {
      if (roster->friends_.size() != lastCount) {
        Log(LogLevel::Info, "[EVR.SOCIAL] friends=%zu online=%u", roster->friends_.size(), roster->Online());
        lastCount = roster->friends_.size();
      }
      r.roster.Fetched(std::move(roster));
    }
    AskChannel();
    std::unique_lock<std::mutex> lock(r.mutex);
    r.wake.wait_for(lock, std::chrono::milliseconds(WaitingForLogin() ? login_key::kPendingRetryMs + 500 : kRosterEveryMs),
                    [&] { return r.wakeSoon; });
    r.wakeSoon = false;
  }
}

// nEVR signs the player in through echovrce.com/device and keeps the session token; friends and parties use that
// token when nEVR is loaded, so a player's nEVR friends are the friends shown here. nEVR loads as the game folder's
// BugSplat64.dll, which exports TokenAuth_* (thunks into nevr-runtime.dll, which exports them too). The stock
// BugSplat64.dll has no such export, so finding one is what says nEVR is there.
FARPROC NevrExport(const char* name) {
  for (const wchar_t* module : {L"BugSplat64.dll", L"nevr-runtime.dll"}) {
    if (HMODULE h = GetModuleHandleW(module))
      if (FARPROC fn = GetProcAddress(h, name)) return fn;
  }
  return nullptr;
}

bool Nevr() { return NevrExport("TokenAuth_GetToken") != nullptr; }

std::string NevrToken() {
  using GetToken = const char* (*)();
  auto fn = reinterpret_cast<GetToken>(NevrExport("TokenAuth_GetToken"));
  const char* token = fn ? fn() : nullptr;
  return token != nullptr ? std::string(token) : std::string();
}

std::uint64_t NevrDiscordId() {
  using GetId = std::uint64_t (*)();
  auto fn = reinterpret_cast<GetId>(NevrExport("TokenAuth_GetDiscordId"));
  return fn ? fn() : 0;
}

// nEVR's sign-in is for its own service; another Atlas refuses it. True when `token` was nEVR's: ask Token() again.
bool RefuseNevrToken(const std::string& token) {
  if (!Nevr() || NevrToken() != token) return false;
  TokenState& t = T();
  std::lock_guard<std::mutex> lock(t.mutex);
  t.refusedNevr = token;
  Log(LogLevel::Warning, "[EVR.SOCIAL] this server does not take nEVR's sign-in: trying our own");
  return true;
}

}  // namespace

std::uint32_t Roster::Online() const {
  return static_cast<std::uint32_t>(std::count_if(friends_.begin(), friends_.end(), [](const Friend& f) { return f.online; }));
}

bool Roster::IdAt(std::uint32_t row, std::uint64_t* id) const {
  if (row >= Count()) return false;
  *id = friends_[row].id;
  return true;
}

const Friend* Roster::Find(std::uint64_t id) const {
  for (const Friend& f : friends_)
    if (f.id == id) return &f;
  return nullptr;
}

void Start() {
  if (R().started.exchange(true)) return;
  std::thread(Worker).detach();
}

void Adopt() { R().roster.Adopt(); }

std::shared_ptr<const Roster> Friends() { return R().roster.Get(); }

void Remove(std::uint64_t id) {
  R().roster.Remove(id);
  RefreshSoon();
}

void RefreshSoon() {
  {
    std::lock_guard<std::mutex> lock(R().mutex);
    R().wakeSoon = true;
  }
  R().wake.notify_all();
}

std::string ServiceBase() { return Cfg().base; }

std::uint64_t AccountId() {  // the game's threads ask: it never waits for a request
  if (const std::uint64_t id = NevrDiscordId()) return id;
  const std::string& id = Cfg().discordId;
  if (id.empty() || id.size() > 20 || id.find_first_not_of("0123456789") != std::string::npos) return g_account.load();
  return std::strtoull(id.c_str(), nullptr, 10);
}

namespace {

// POST /evr/runtime/token; takes the token into t on 200. t.mutex is held.
evr::HttpReply Ask(TokenState& t, const nlohmann::json& body, const char* by) {
  const evr::HttpReply reply = evr::Http("POST", Cfg().base + "/evr/runtime/token", "", body.dump(), 64 * 1024);
  t.access.clear();
  if (!reply.ok || reply.status != 200) return reply;
  const nlohmann::json j = nlohmann::json::parse(reply.body, nullptr, false);
  const auto text = [&](const char* key) {
    const auto it = j.is_object() ? j.find(key) : j.end();
    return j.is_object() && it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  t.access = text("access_token");
  long long expires = 3600;
  if (j.is_object() && j.contains("expires_in") && j["expires_in"].is_number_integer()) expires = j["expires_in"].get<long long>();
  const std::uint64_t seconds = static_cast<std::uint64_t>(std::max<long long>(expires - kTokenMarginS, 60));
  t.expiresAtMs = GetTickCount64() + seconds * 1000;
  if (t.access.empty()) return reply;
  if (const std::string id = text("discord_id"); !id.empty() && id.size() <= 20 && id.find_first_not_of("0123456789") == std::string::npos)
    g_account = std::strtoull(id.c_str(), nullptr, 10);
  t.why.clear();
  Log(LogLevel::Info, "[EVR.SOCIAL] token issued by %s, valid for %llus", by, static_cast<unsigned long long>(seconds));
  return reply;
}

void Why(TokenState& t, const char* why, long status) {
  if (t.why != why) Log(LogLevel::Info, "[EVR.SOCIAL] no token: %s status=%ld", why, status);
  t.why = why;
}

}  // namespace

std::string Token() {
  TokenState& t = T();
  std::lock_guard<std::mutex> lock(t.mutex);
  const Config& c = Cfg();
  const std::uint64_t now = GetTickCount64();
  if (Nevr()) {
    std::string token = NevrToken();
    static int logged = -1;
    if (logged != (token.empty() ? 0 : 1)) {
      logged = token.empty() ? 0 : 1;
      Log(LogLevel::Info, "[EVR.SOCIAL] %s", token.empty() ? "nEVR loaded, not signed in yet" : "using nEVR's sign-in token");
    }
    if (!token.empty() && token != t.refusedNevr) return token;
  }
  if (!t.access.empty() && now < t.expiresAtMs) return t.access;
  if (c.base.empty()) {
    Why(t, "no_address", 0);
    return "";
  }
  // The config's own login first: it works before the game has logged in, and with an Atlas that does not know login keys.
  const bool password = !c.discordId.empty() && !c.password.empty();
  if (password && now >= t.retryAtMs) {
    const evr::HttpReply r = Ask(t, {{"discord_id", c.discordId}, {"password", c.password}}, "the config's login");
    if (!t.access.empty()) return t.access;
    t.retryAtMs = now + kTokenRetryMs;
    Why(t, !r.ok ? "unreachable" : r.status == 401 ? "login_refused" : r.status == 404 ? "server_old" : "no_token", r.status);
  }
  if (!login_key::Declared()) {
    if (!password) Why(t, "not_logged_in", 0);
    return "";
  }
  if (now < t.keyRetryAtMs) return "";
  const evr::HttpReply r = Ask(t, {{"login_key", login_key::Secret()}}, "the game's login");
  if (!t.access.empty()) return t.access;
  const login_key::Refusal refusal = login_key::WhyRefused(r.ok, r.status, r.body);
  t.keyRetryAtMs = now + (refusal == login_key::Refusal::kPending     ? login_key::kPendingRetryMs
                          : refusal == login_key::Refusal::kOldServer ? login_key::kOldServerRetryMs
                                                                      : kTokenRetryMs);
  t.keyPending = refusal == login_key::Refusal::kPending;
  if (!password)
    Why(t, t.keyPending ? "not_logged_in" : refusal == login_key::Refusal::kOldServer ? "server_old" : "unreachable", r.status);
  return "";
}

RpcReply InviteToParty(const std::string& userId) {
  if (userId.empty()) {
    RpcReply r;
    r.error = "invalid";
    return r;
  }
  const nlohmann::json body{{"user_id", userId}};
  RpcReply r = CallRpc("party/invite", body.dump());
  if (!r.ok)
    Log(LogLevel::Info, "[EVR.SOCIAL] party invite not sent status=%ld error=%s%s", r.status, r.error.c_str(),
        r.status == 404 ? " (Atlas has no party/invite RPC yet)" : "");
  return r;
}

const char* PartyInviteLabel(const RpcReply& r) {
  if (r.ok) return "INVITED";
  if (r.error == "not_in_game") return "NOT IN GAME";
  if (r.error == "not_in_party") return "NO PARTY";
  if (r.error == "target_offline") return "OFFLINE";
  if (r.status == 404) return "INVITES SOON";
  return "TRY AGAIN";
}

RpcReply CallRpc(const std::string& id, const std::string& json) {
  RpcReply r;
  const std::string base = ServiceBase();
  const std::string token = Token();
  if (base.empty() || token.empty()) {
    std::lock_guard<std::mutex> lock(T().mutex);
    r.error = T().why.empty() ? "no_token" : T().why;
    return r;
  }
  const evr::HttpReply reply = evr::Http("POST", base + "/v2/rpc/" + id + "?unwrap", token, json);
  r.status = reply.status;
  r.body = reply.body;
  r.ok = reply.ok && reply.status == 200;
  if (!r.ok) {
    const nlohmann::json e = nlohmann::json::parse(reply.body, nullptr, false);
    if (e.is_object() && e.contains("message") && e["message"].is_string()) r.error = e["message"].get<std::string>();
    if (r.error.empty()) r.error = reply.ok ? "status" : "unreachable";
  }
  return r;
}

}  // namespace evr_social
