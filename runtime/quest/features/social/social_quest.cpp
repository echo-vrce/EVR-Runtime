// The runtime's sign-in on the Quest (social_quest.h): switch, settings files, token sources.
#include "features/social/social_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#include "features/social/social_pins.h"
#include "features/social/social_token.h"
#include "log/log.h"
#include "game/switches.h"
#include "platform/platform.h"
#include "social/login_key.h"

namespace evr::quest::social {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::social::pins;

constexpr const char* kAddressFile = "evr-social-service";
constexpr const char* kTokenFile = "evr-social-token";
constexpr const char* kLoginFile = "evr-social-login";
constexpr const char* kAccountFile = "evr-social-account";
constexpr const char* kGameTokenFile = "evr-social-gametoken";

struct State {
    std::mutex mutex;
    bool stageB = false;
    std::string base;
    std::string fileToken;
    std::string discordId;  // never logged
    std::string password;   // never logged
    const char* exchangeSource = nullptr;  // where discordId/password came from (a name only): login file | game config
    std::uint64_t account = 0;
    // game-held token (candidate)
    std::uint64_t bias = 0;
    void* getGlobal = nullptr;
    void* getString = nullptr;
    TokenCache cache;
    TokenCache byLogin;  // the token of the game's own login
    TokenEvent lastLoginEvent = TokenEvent::kNone;
    TokenEvent lastEvent = TokenEvent::kNone;
    bool saidNoSource = false;
    int lastSource = -1;
};
State& S() {  // never destroyed: a detached worker may call Token() during process exit (friends_quest.cpp, MEASURED)
    static State* s = new State;
    return *s;
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

bool SafeRead(std::uint64_t address, void* out, std::size_t n) {
    if (address == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

HttpReply PostJson(const std::string& url, const std::string& body, std::size_t maxBytes) {
    const evr::HttpReply r = evr::Http("POST", url, "", body, maxBytes);
    HttpReply out;
    out.ok = r.ok;
    out.status = r.status;
    out.body = r.body;
    return out;
}

bool ResolveGamePins(std::uint64_t bias, void** getGlobal, void** getString) {
    if (bias == 0) return false;
    void* h = dlopen("libr15.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) return false;
    void* out[P::kSocialPinCount] = {};
    for (int i = 0; i < P::kSocialPinCount; ++i) {
        const auto& pin = P::kPins[i];
        void* p = dlsym(h, pin.mangled);
        if (!p || reinterpret_cast<std::uint64_t>(p) != bias + pin.vaddr) {
            log::Log("social pin %s %s: game token not available", pin.label, p ? "at another address" : "NOT FOUND");
            return false;
        }
        std::uint32_t w = 0;
        if (pin.first != 0 && (!SafeRead(bias + pin.vaddr, &w, 4) || w != pin.first)) {
            // GetGlobal carries game.cpp's observer patch when that hook is in: a near B. Accept a B (0x14000000 class)
            // there, since the call goes through the detour to the original.
            if ((w & 0xfc000000u) != 0x14000000u) {
                log::Log("social pin %s first word differs: game token not available", pin.label);
                return false;
            }
        }
        out[i] = p;
    }
    *getGlobal = out[P::kGetGlobal];
    *getString = out[P::kGetString];
    return true;
}

// The game's own token: CEnvironment::GetGlobal(env, CNSLoggedInUserAccessToken, 0) -> object; [object+0x30] != 0 ->
// CMemBlock::GetString(object). The shape of F1's MEASURED read of the queue's Join (FOUND-F1 section 6).
std::string GameToken(State& s) {
    if (!s.getGlobal || !s.getString) return "";
    std::uint64_t env = 0;
    if (!SafeRead(s.bias + P::kEnvironmentSlot, &env, sizeof(env)) || env == 0) return "";
    std::uint64_t probe = 0;
    if (!SafeRead(env, &probe, sizeof(probe))) return "";
    using GetGlobalFn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t);
    using GetStringFn = const char* (*)(std::uint64_t);
    const std::uint64_t obj = reinterpret_cast<GetGlobalFn>(s.getGlobal)(env, P::kTokenGlobalSymbol, 0);
    std::uint64_t word = 0;
    if (obj == 0 || !SafeRead(obj + P::kTokenObjectString, &word, sizeof(word)) || word == 0) return "";
    const char* t = reinterpret_cast<GetStringFn>(s.getString)(obj);
    if (t == nullptr) return "";
    char buf[kMaxTokenBytes + 1] = {};
    std::size_t n = 0;
    while (n < kMaxTokenBytes && SafeRead(reinterpret_cast<std::uint64_t>(t) + n, &buf[n], 1) && buf[n] != 0) ++n;
    return ParseTokenFile(std::string(buf, n));
}

std::atomic<int> g_gameThread{0};

std::string DefaultReader(const std::string& path) { return evr::ReadFile(path); }
std::string (*g_reader)(const std::string&) = &DefaultReader;  // tests count the game config's reads through this
std::string (*g_sessionToken)() = nullptr;    // features/login; set once before any reader
std::uint64_t (*g_sessionAccount)() = nullptr;

}  // namespace

void GameThread() { g_gameThread.store(gettid(), std::memory_order_relaxed); }

void SetSessionSource(std::string (*token)(), std::uint64_t (*account)()) {
    g_sessionToken = token;
    g_sessionAccount = account;
}

void SetFileReaderForTest(std::string (*reader)(const std::string&)) { g_reader = reader ? reader : &DefaultReader; }

InstallResult Install(const std::string& root, std::uint64_t libr15Bias) {
    return Install(root, libr15Bias, GameConfigPathFromRoot(root));
}

InstallResult Install(const std::string& root, std::uint64_t libr15Bias, const std::string& gameConfigPath) {
    InstallResult out;
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    // A second Install (tests) starts from nothing.
    s.stageB = false;
    s.base.clear();
    s.fileToken.clear();
    s.discordId.clear();
    s.password.clear();
    s.exchangeSource = nullptr;
    s.account = 0;
    s.bias = 0;
    s.getGlobal = s.getString = nullptr;
    s.cache.Clear();
    s.byLogin.Clear();
    s.lastLoginEvent = TokenEvent::kNone;
    s.lastEvent = TokenEvent::kNone;
    s.saidNoSource = false;
    s.lastSource = -1;
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "social");  // default B (game/switches.h)
    out.stageB = sw.stageB;
    if (!out.stageB) {  // the game config is not opened at all
        log::Log("social stage B off (%s): game config not read, no token, no request",
                 evr::quest::switches::StageText("social", sw).c_str());
        return out;
    }
    s.stageB = true;
    // The runtime's own files (overrides for tests).
    const std::string fileBase = ParseServiceAddress(g_reader(root + "/" + kAddressFile));
    s.fileToken = ParseTokenFile(g_reader(root + "/" + kTokenFile));
    std::string fileId, filePw;
    const bool loginFile = ParseLoginFile(g_reader(root + "/" + kLoginFile), &fileId, &filePw);
    // The default: the game's config.json, read as the PC reads it (social_pc.cpp:72-96).
    GameConfig cfg;
    if (!gameConfigPath.empty()) cfg = ParseGameConfig(g_reader(gameConfigPath));
    // One address: the override file, else the game's apiservice_host.
    s.base = !fileBase.empty() ? fileBase : cfg.base;
    const char* addressFrom = !fileBase.empty() ? kAddressFile : !cfg.base.empty() ? "game config" : "none";
    // One credential pair for the exchange: the login file WITH the address file, else the game config.
    if (loginFile && !fileBase.empty()) {
        s.discordId = fileId;
        s.password = filePw;
        s.exchangeSource = kLoginFile;
    } else if (cfg.HasLogin() && !s.base.empty()) {
        s.discordId = cfg.discordId;
        s.password = cfg.password;
        s.exchangeSource = "game config";
    }
    s.account = ParseAccountId(g_reader(root + "/" + kAccountFile));
    if (s.account == 0 && loginFile) s.account = ParseAccountId(fileId);
    if (s.account == 0) s.account = ParseAccountId(cfg.discordId);
    if (FileExists(root + "/" + kGameTokenFile) && ResolveGamePins(libr15Bias, &s.getGlobal, &s.getString))
        s.bias = libr15Bias;
    out.address = !s.base.empty();
    out.tokenFile = !s.fileToken.empty();
    out.loginFile = loginFile;
    out.gameConfig = cfg.present;
    out.gameConfigLogin = cfg.HasLogin();
    out.gameToken = s.getGlobal != nullptr;
    out.accountId = s.account != 0;
    out.source = !s.fileToken.empty() ? kTokenFile : s.exchangeSource ? s.exchangeSource : out.gameToken ? kGameTokenFile : "none";
    log::Log("social stage B on: source=%s; game config %s (api=%s login=%s); address from %s; token-file=%s login-file=%s "
             "game-token=%s account=%s",
             out.source, gameConfigPath.empty() ? "path unknown" : !cfg.present ? "missing" : cfg.parsed ? "read" : "unreadable",
             cfg.base.empty() ? "no" : "yes", cfg.HasLogin() ? "yes" : "no", addressFrom, out.tokenFile ? "yes" : "no",
             loginFile ? "yes" : "no", out.gameToken ? "yes" : "no", out.accountId ? "yes" : "no");
    return out;
}

namespace {
std::string TokenFrom(bool mayWait) {
    State& s = S();
    std::string fileToken, base, id, pw;
    const char* exchange = nullptr;
    bool game = false;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.stageB) return "";
        fileToken = s.fileToken;
        base = s.base;
        id = s.discordId;
        pw = s.password;
        exchange = s.exchangeSource;
        game = s.getGlobal != nullptr;
    }
    auto said = [&](int source, const char* name, std::size_t len) {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.lastSource != source) {
            log::Log("social token from %s (%zu bytes)", name, len);
            s.lastSource = source;
        }
    };
    if (!fileToken.empty()) {
        said(1, kTokenFile, fileToken.size());
        return fileToken;
    }
    if (exchange != nullptr) {
        TokenEvent ev;
        long status = 0;
        const std::string t = !mayWait ? s.cache.Ready(NowMs()) : s.cache.Get(NowMs(), base, id, pw, PostJson, &ev, &status);
        if (mayWait) {
            std::lock_guard<std::mutex> lock(s.mutex);
            if (ev != TokenEvent::kCached && ev != TokenEvent::kRetryWait && ev != s.lastEvent)
                log::Log("social token exchange (%s) %s status=%ld", exchange, TokenEventName(ev), status);
            if (ev != TokenEvent::kCached && ev != TokenEvent::kRetryWait) s.lastEvent = ev;
        }
        if (!t.empty()) {
            said(2, exchange, t.size());
            return t;
        }
    }
    if (exchange == nullptr && g_sessionToken != nullptr) {
        const std::string t = g_sessionToken();
        if (!t.empty()) {
            said(4, "the player's web session", t.size());
            return t;
        }
    }
    // A player who linked with the server's own code has no password and no web session, only the game's login.
    if (!base.empty() && evr_social::login_key::Declared()) {
        TokenEvent ev = TokenEvent::kCached;
        long status = 0;
        const std::string t = mayWait ? s.byLogin.GetByLogin(NowMs(), base, PostJson, &ev, &status) : s.byLogin.Ready(NowMs());
        if (ev != TokenEvent::kCached && ev != TokenEvent::kRetryWait) {
            std::lock_guard<std::mutex> lock(s.mutex);
            if (ev != s.lastLoginEvent) log::Log("social token by the game's login: %s status=%ld", TokenEventName(ev), status);
            s.lastLoginEvent = ev;
        }
        if (!t.empty()) {
            said(5, "the game's login", t.size());
            return t;
        }
    }
    if (game) {
        std::string t;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            t = GameToken(s);
        }
        if (!t.empty()) {
            said(3, kGameTokenFile, t.size());
            return t;
        }
    }
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.saidNoSource) {
        log::Log("social: no token source gave a token (%s, %s + %s, game config, %s)", kTokenFile, kLoginFile,
                 kAddressFile, kGameTokenFile);
        s.saidNoSource = true;
    }
    return "";
}
}  // namespace

std::string Token() { return TokenFrom(g_gameThread.load(std::memory_order_relaxed) != gettid()); }
std::string TokenNow() { return TokenFrom(false); }

std::string ServiceBase() {
    std::lock_guard<std::mutex> lock(S().mutex);
    return S().stageB ? S().base : std::string();
}

std::uint64_t AccountId() {
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        if (!S().stageB) return 0;
        if (S().account != 0) return S().account;
    }
    const std::uint64_t session = g_sessionAccount != nullptr ? g_sessionAccount() : 0;
    return session != 0 ? session : S().byLogin.Account();
}

}  // namespace evr::quest::social
