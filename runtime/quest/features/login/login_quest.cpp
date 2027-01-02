// The login feature's hooks, storage and worker (login_quest.h). The logic is login_core.cpp.
#include "features/login/login_quest.h"

#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include "features/cdn/cdn_quest.h"
#include "features/login/game_config.h"
#include "features/login/login_core.h"
#include "features/login/login_pins.h"
#include "features/social/social_token.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"
#include "login/login.h"
#include "login/login_watch.h"
#include "login/sign_in.h"
#include "login/sign_in_card.h"
#include "social/login_key.h"
#include "module/module.h"
#include "platform/platform.h"

#ifndef EVR_QUEST_HTTP_KEY
#define EVR_QUEST_HTTP_KEY ""  // set at release (CMake cache variable of the same name); never in git
#endif
#ifndef EVR_BUILD
#define EVR_BUILD "dev"
#endif
#ifndef EVR_COMMIT
#define EVR_COMMIT ""
#endif

namespace evr::quest::login {
namespace {

namespace P = pins;
constexpr const char* kStorePackage = "com.readyatdawn.r15";
constexpr std::int64_t kPrefetchFor = 600;   // seconds after start a code is kept ready with no failure page yet
constexpr int kTokenWaitMs = 2500;           // the login connection waits this long, once, for a renewal under way

struct State {  // never destroyed: the worker is detached
    Session session;
    std::string version = "0.0.0";
    std::string storePath, apiHost;
    std::string apiAddress;  // returned by ApiAddress, set once
    std::mutex mutex;
    std::condition_variable wake;
    bool poke = false;
    bool passwordLogin = false;
    std::string serverText;  // of the last failure page, under mutex
    std::string shown;       // what the page shows now
    std::string button;      // the code under the SIGN IN button
    std::string testText;    // `evr-test-login-failure`: in place of the server's text of any failed login
};
State& S() {
    static State* s = new State;
    return *s;
}

std::atomic<bool> g_on{false}, g_act{false};
std::atomic<void*> g_netgame{nullptr};
std::atomic<bool> g_page{false};
std::atomic<bool> g_startedSignedIn{false};
BearerWatch g_bearer;
std::atomic<bool> g_ovrTried{false};
void* volatile g_handshake = nullptr;
void* volatile g_failed = nullptr;
void* volatile g_sendLogin = nullptr;
void* g_setError = nullptr;
void* g_setString = nullptr;
void* g_setInt = nullptr;

std::int64_t Now() { return static_cast<std::int64_t>(std::time(nullptr)); }

bool SafeRead(std::uint64_t at, void* out, std::size_t n) {
    if (at == 0) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

HttpReply Post(const std::string& url, const std::string& bearer, const std::string& body) {
    const evr::HttpReply r = evr::Http("POST", url, bearer, body, 64 * 1024);
    HttpReply out;
    out.ok = r.ok;
    out.status = r.status;
    out.body = r.body;
    return out;
}

void Poke() {
    {
        std::lock_guard<std::mutex> lock(S().mutex);
        S().poke = true;
    }
    S().wake.notify_all();
}

void Worker() {
    State& s = S();
    const std::int64_t started = Now();
    Phase last = Phase::kOff;
    for (;;) {
        if (!g_page.load() && Now() - started > kPrefetchFor) s.session.WantCode(false);
        bool save = false;
        const int wait = s.session.Step(Now(), Post, &save);
        if (save) {
            const Stored st = s.session.Snapshot();
            if (st.refresh.empty()) {
                unlink(s.storePath.c_str());
            } else if (evr::WriteFileAtomic(s.storePath, EncodeStored(st))) {
                chmod(s.storePath.c_str(), 0600);
            } else {
                log::Log("login: the session could not be stored; the next start asks for a code again");
            }
        }
        const Phase now = s.session.Where();
        if (now != last) log::Log("login: %s", PhaseName(now));
        last = now;
        std::unique_lock<std::mutex> lock(s.mutex);
        s.wake.wait_for(lock, std::chrono::seconds(wait < 1 ? 1 : wait), [&s] { return s.poke; });
        s.poke = false;
    }
}

// ---- the login connection's Authorization header ----

struct View {
    const char* data;
    std::uint64_t size;
};
using OutFn = std::uint64_t (*)(void* instance, const void* method, const View* view);
thread_local OutFn t_out = nullptr;

std::uint64_t OutWithBearer(void* instance, const void* method, const View* view) {
    const OutFn out = t_out;
    if (view == nullptr || view->data == nullptr || view->size == 0 || view->size > 16384) return out(instance, method, view);
    const std::string request(view->data, view->size);
    if (!IsLoginRequest(request)) return out(instance, method, view);
    State& s = S();
    if (g_bearer.Refused()) {  // without it the server still answers: at worst with a link code
        log::Log("login: the server did not take the session; connecting without it while it is renewed");
        s.session.DropAccess();
        Poke();
        return out(instance, method, view);
    }
    std::string token = s.session.Access(Now());
    if (token.empty() && s.session.RenewalDue(Now())) {
        Poke();
        for (int waited = 0; token.empty() && waited < kTokenWaitMs && s.session.RenewalDue(Now()); waited += 25) {
            usleep(25000);
            token = s.session.Access(Now());
        }
    }
    const std::string with = WithBearer(request, token);
    const bool added = with.size() != request.size();
    if (added) g_bearer.Sent();
    log::Log("login: connection to the login service %s", added ? "carries the player's session" : "has no session");
    if (!added) return out(instance, method, view);
    const View v{with.data(), with.size()};
    return out(instance, method, &v);
}

std::uint64_t HandshakeHook(std::uint8_t* codec) {
    const auto orig = reinterpret_cast<std::uint64_t (*)(std::uint8_t*)>(g_handshake);
    OutFn* slot = reinterpret_cast<OutFn*>(codec + P::kCodecProxy);
    OutFn was = nullptr;
    if (!g_act.load() || !SafeRead(reinterpret_cast<std::uint64_t>(slot), &was, sizeof was) || was == nullptr ||
        was == &OutWithBearer)
        return orig(codec);
    const OutFn outer = t_out;
    t_out = was;
    *slot = &OutWithBearer;
    const std::uint64_t r = orig(codec);
    *slot = was;
    t_out = outer;
    return r;
}

// ---- the login-failed page ----

// The last failure was of a login on its way in: only that one opens the page with RETRY and the button.
std::atomic<bool> g_wayIn{false};

bool SignedInHere() { return !g_startedSignedIn.load() && S().session.Where() == Phase::kSignedIn; }

std::string PageNow(const std::string& serverText) {
    const std::string web = S().session.Code(Now());
    const bool signedIn = SignedInHere();
    if (!signedIn && g_wayIn.load() && evr_sign_in::CardReady() && !ButtonCode(serverText, web).empty()) return evr_sign_in::kPageText;
    return LinkPage(serverText, web, signedIn);
}

// The code under the button follows the page. A web code that ran out stays until the next one is there.
void UpdateButton(const std::string& serverText, bool failed) {
    State& s = S();
    const bool signedIn = SignedInHere();
    const std::string code = signedIn || !g_wayIn.load() ? "" : ButtonCode(serverText, s.session.Code(Now()));
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!failed && (code == s.button || (code.empty() && !signedIn))) return;
        s.button = code;
    }
    evr_sign_in::CardFailed(code);
}

void FailedHook(std::uint8_t* game, void* user, std::uint32_t code, const char* text, void* json) {
    const auto orig = reinterpret_cast<void (*)(std::uint8_t*, void*, std::uint32_t, const char*, void*)>(g_failed);
    std::string server;
    if (text != nullptr) {
        char c = 0;
        for (std::uint64_t p = reinterpret_cast<std::uint64_t>(text); server.size() < 2048 && SafeRead(p, &c, 1) && c; ++p)
            server += c;
    }
    if (!S().testText.empty() && g_act.load()) {
        server = S().testText;
        text = server.c_str();
        log::Log("login: evr-test-login-failure: the file's text in place of the server's");
    }
    std::int32_t state = 0;
    g_wayIn = SafeRead(reinterpret_cast<std::uint64_t>(game), &state, 4) && state == P::kLoggingInState;
    if (g_wayIn.load() && g_act.load()) evr_sign_in::LoginFailed();
    const std::string first = LinkPage(server, "", false);
    const bool withSession = g_bearer.Answered();
    log::Log("login failed: code %u, %s", code, first.empty() ? "not about linking" : "this headset is not signed in");
    if (!g_act.load() || first.empty()) {
        evr_sign_in::CardFailed("");
        return orig(game, user, code, text, json);
    }
    State& s = S();
    if (withSession) {  // the server did not accept our session: renew it, or get a new code
        s.session.DropAccess();
        g_startedSignedIn = false;
    }
    std::string page = PageNow(server);
    if (page.empty()) page = first;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.serverText = server;
        s.shown = page;
    }
    UpdateButton(server, true);
    s.session.WantCode(true);
    g_netgame = game;
    g_page = true;
    Poke();
    orig(game, user, code, page.c_str(), json);
}

// ---- a login that would wait for ever (login/login_watch.h) ----

void* volatile g_updateParty = nullptr;
void (*g_logIn)(void* game) = nullptr;
void (*g_refreshProfile)(void* game) = nullptr;
unsigned (*g_loginConnected)() = nullptr;

void WatchLogin(std::uint8_t* game) {
    using evr_login::LoginWatch;
    static LoginWatch watch;  // this thread only
    const std::uint64_t at = reinterpret_cast<std::uint64_t>(game);
    std::int32_t state = 0;
    std::uint64_t user = 0;
    std::uint32_t flags = 0;
    if (!SafeRead(at, &state, 4)) return;
    if (state != LoginWatch::kLoggingIn || !SafeRead(at + P::kUserInNetGame, &user, 8) || !SafeRead(user + P::kUserFlags, &flags, 4)) {
        watch.Step(0, 0, false, 0);
        return;
    }
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const LoginWatch::Do what = watch.Step(state, flags, g_loginConnected() != 0, static_cast<std::uint64_t>(now));
    if (what == LoginWatch::Do::kNothing) return;
    log::Log("login: still waiting for %s (0x%x): %s", watch.MissingText(), flags,
             what == LoginWatch::Do::kFail ? "the failure page, with RETRY" : "asking again");
    if (what == LoginWatch::Do::kProfile) return g_refreshProfile(game);
    // As the game's own CNSUser::LogInFailed does; with one of them set LogIn would do nothing.
    *reinterpret_cast<std::uint32_t*>(user + P::kUserFlags) = flags & ~(LoginWatch::kBegun | LoginWatch::kSent);
    if (what == LoginWatch::Do::kLogIn) return g_logIn(game);
    FailedHook(game, reinterpret_cast<void*>(user), 503, "Login took too long.\nPress RETRY.", nullptr);  // json: read for code 403 only
}

void UpdatePartyHook(std::uint8_t* game) {
    reinterpret_cast<void (*)(std::uint8_t*)>(g_updateParty)(game);
    WatchLogin(game);
}

// ---- evr_runtime in the login ----

std::uint64_t SendLoginHook(void* user, void* json) {
    const auto orig = reinterpret_cast<std::uint64_t (*)(void*, void*)>(g_sendLogin);
    if (g_act.load() && json != nullptr && g_setString != nullptr && g_setInt != nullptr) {
        const auto str = reinterpret_cast<void (*)(void*, const char*, const char*)>(g_setString);
        const auto num = reinterpret_cast<void (*)(void*, const char*, long long)>(g_setInt);
        str(json, "evr_runtime|version", S().version.c_str());
        str(json, "evr_runtime|build", EVR_BUILD);
        str(json, "evr_runtime|commit", EVR_COMMIT);
        str(json, "evr_runtime|platform", "quest");
        const std::string channel = cdn::LoaderChannel();
        if (!channel.empty()) str(json, "evr_runtime|channel", channel.c_str());
        num(json, "evr_runtime|social", evr_login::kSocialLevel);
        static const std::string key = evr::Sha256Hex(evr_social::login_key::Secret());
        str(json, "evr_runtime|login_key", key.c_str());
        evr_social::login_key::DeclaredFlag() = true;
        log::Log("login: declared evr_runtime version=%s build=%s channel=%s platform=quest", S().version.c_str(), EVR_BUILD,
                 channel.empty() ? "(not known yet)" : channel.c_str());
    } else {
        log::Log("login: request sent, evr_runtime not declared");
    }
    return orig(user, json);
}

bool Hook(void* target, void* detour, void* volatile* orig, const char* label) {
    if (target == nullptr) return false;
    const hook::Result r = hook::Install(target, detour, const_cast<void**>(orig));
    log::Log("hook login.%s %s", label, r.ok ? "ok" : r.reason.c_str());
    return r.ok;
}

}  // namespace

void Prepare(const std::string& root, const std::string& package, const char* version) {
    State& s = S();
    const switches::Decision sw = switches::Decide(root, "login");
    log::Log("login stage %s", switches::StageText("login", sw).c_str());
    if (sw.why == switches::Why::kOffFile) return;
    if (version != nullptr && *version) s.version = *version == 'v' ? version + 1 : version;
    g_on = true;
    g_act = sw.stageB;
    if (!sw.stageB) return;
    s.testText = evr::ReadFile(root + "/evr-test-login-failure");

    const std::string path = social::GameConfigPathFromRoot(root);
    const GameConfigFile config = EnsureGameConfig(path, root, package == kStorePackage);
    const auto store = [](const std::string& host) {
        return evr::DataDir() + "/session-" + evr::Sha256Hex(host).substr(0, 16) + ".json";
    };
    const ConfigView v = ReadConfig(config.text);
    s.passwordLogin = v.passwordLogin;
    s.apiHost = v.apiHost;
    const std::string key = !v.httpKey.empty() ? v.httpKey : EVR_QUEST_HTTP_KEY;
    // One session per server: after CHANGE CONFIG (or an edited config.json) no server is sent another one's token.
    const std::string old = evr::DataDir() + "/session.json";  // up to 0.10.12: the server of the config in use
    s.storePath = store(v.apiHost);
    if (!v.apiHost.empty() && access(old.c_str(), F_OK) == 0 &&
        (access(s.storePath.c_str(), F_OK) == 0 ? unlink(old.c_str()) : rename(old.c_str(), s.storePath.c_str())) != 0)
        log::Log("login: the old session file could not be moved");
    const Stored stored = DecodeStored(evr::ReadFile(s.storePath));
    const bool use = !v.passwordLogin && !v.apiHost.empty();  // a config with a password signs in by itself, as on PC
    if (use) s.session.Start(v.apiHost, key, stored, Now());
    g_startedSignedIn = use && !s.session.Snapshot().refresh.empty();
    log::Log("login: game config %s; sign-in by %s; server key %s; stored session %s", config.state,
             v.passwordLogin ? "the config's password" : "code", key.empty() ? "none" : "yes",
             g_startedSignedIn.load() ? "yes" : "no");
    if (!use) return;
    if (s.session.Where() == Phase::kOff)
        log::Log("login: no server key: only the server's own code (Discord /link) can be shown");
    s.session.WantCode(!g_startedSignedIn.load());
    std::thread(Worker).detach();
}

void Install(void* libr15, std::uint64_t bias) {
    if (!g_on.load()) return;
    void* fn[P::kR15Count];
    for (int i = 0; i < P::kR15Count; ++i) fn[i] = ResolvePin(libr15, bias, P::kR15[i]);
    g_setError = fn[P::kSetError];
    if (!S().passwordLogin)  // the config's own query already authenticates the connection
        Hook(fn[P::kSendHandshake], reinterpret_cast<void*>(&HandshakeHook), &g_handshake, "WsHandshake");
    Hook(fn[P::kLogInFailed], reinterpret_cast<void*>(&FailedHook), &g_failed, "LogInFailed");
    g_logIn = reinterpret_cast<void (*)(void*)>(fn[P::kLogIn]);
    g_refreshProfile = reinterpret_cast<void (*)(void*)>(fn[P::kRefreshProfile]);
    g_loginConnected = reinterpret_cast<unsigned (*)()>(fn[P::kLoginConnected]);
    if (Acts() && g_failed != nullptr && g_logIn != nullptr && g_refreshProfile != nullptr && g_loginConnected != nullptr)
        Hook(fn[P::kUpdateParty], reinterpret_cast<void*>(&UpdatePartyHook), &g_updateParty, "UpdateParty");
}

void OnProviderCreated() {
    if (!g_on.load() || g_ovrTried.load()) return;
    module::Module m;
    if (!module::Find(P::kOvrModule, &m) || g_ovrTried.exchange(true)) return;
    void* h = dlopen(m.path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (h == nullptr) h = dlopen(P::kOvrModule, RTLD_NOW | RTLD_NOLOAD);
    if (h == nullptr) return log::Log("login: no handle on libpnsovr; evr_runtime not declared");
    void* fn[P::kOvrCount];
    for (int i = 0; i < P::kOvrCount; ++i) fn[i] = ResolvePin(h, m.bias, P::kOvr[i]);
    g_setString = fn[P::kSetString];
    g_setInt = fn[P::kSetInt];
    if (g_setString != nullptr && g_setInt != nullptr)
        Hook(fn[P::kSendLogIn], reinterpret_cast<void*>(&SendLoginHook), &g_sendLogin, "OvrSendLogIn");
}

void OnFrame() {
    evr_sign_in::CardFrame();
    if (!g_page.load(std::memory_order_relaxed)) return;
    static std::int64_t lastAt = 0;
    const std::int64_t now = Now();
    if (now == lastAt) return;  // once a second is enough for a page of text
    lastAt = now;
    void* game = g_netgame.load();
    std::int32_t state = 0;
    if (!SafeRead(reinterpret_cast<std::uint64_t>(game), &state, 4) || state != P::kLoginFailedState) {
        g_page = false;  // the player left the page
        return;
    }
    State& s = S();
    std::string server, shown;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        server = s.serverText;
        shown = s.shown;
    }
    UpdateButton(server, false);
    const std::string page = PageNow(server);
    if (page.empty() || page == shown || g_setError == nullptr) return;
    // A code that ran out is replaced by the next one, not by a page without a code.
    if (page != evr_sign_in::kPageText && s.session.Code(now).empty() && s.session.Where() != Phase::kSignedIn && !shown.empty()) return;
    reinterpret_cast<void (*)(void*, const char*)>(g_setError)(game, page.c_str());
    std::lock_guard<std::mutex> lock(s.mutex);
    s.shown = page;
}

std::string ApiHost() { return S().apiHost; }

const char* ApiAddress(const char* gameUrl) {
    if (!g_act.load() || gameUrl == nullptr) return nullptr;
    char buf[257] = {};
    std::size_t n = 0;
    while (n < 256 && SafeRead(reinterpret_cast<std::uint64_t>(gameUrl) + n, &buf[n], 1) && buf[n] != 0) ++n;
    if (n == 0 || n == 256) return nullptr;
    State& s = S();
    const std::string to = RedirectApi(buf, s.apiHost);
    if (to.empty()) return nullptr;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.apiAddress.empty()) {
        s.apiAddress = to;
        log::Log("login: the game's built-in API address is replaced by the config's");
    }
    return s.apiAddress.c_str();
}

bool Acts() { return g_act.load(); }

// dlsym equals bias + vaddr and, when given, the first word matches.
void* ResolvePin(void* lib, std::uint64_t bias, const evr::quest::game::Pin& pin) {
    void* p = dlsym(lib, pin.mangled);
    std::uint32_t w = 0;
    if (p != nullptr && reinterpret_cast<std::uint64_t>(p) == bias + pin.vaddr &&
        (pin.first == 0 || (SafeRead(bias + pin.vaddr, &w, 4) && w == pin.first)))
        return p;
    log::Log("login pin %s %s: not used", pin.label, p == nullptr ? "NOT FOUND" : "differs from the known build");
    return nullptr;
}

void OnLoginSuccess() {
    if (g_act.load()) g_bearer.Answered();
}

std::string Token() { return g_act.load() ? S().session.Access(Now()) : std::string(); }
std::uint64_t Account() { return g_act.load() ? S().session.Account() : 0; }

}  // namespace evr::quest::login
