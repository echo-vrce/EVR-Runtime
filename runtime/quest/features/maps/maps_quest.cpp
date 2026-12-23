#include "features/maps/maps_quest.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include "crash/guard.h"
#include "features/combat/combat_quest.h"
#include "features/combat/content_switch.h"
#include "evr/resources.h"
#include "features/maps/lobby_smoke.h"
#include "features/maps/lobby_swap.h"
#include "features/maps/manifest_mem.h"
#include "features/maps/maps_rules.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"
#include "maps/lobby_ask_rules.h"
#include "platform/platform.h"

namespace evr::quest::maps {
namespace {

// libr15 md5 2b58d424...: name, address and first 16 bytes, all three compared.
struct Pin {
    const char* label;
    const char* mangled;
    uint64_t vaddr;
    uint32_t code[4];
};
// CncaGameSpace::LoadLevel(this, CSymbol64, SncaLevelLoadOptions&): every level goes through it, one at a time, and it reads
// nothing of the level before it (it logs "Loading level"). It runs on a fiber and comes back seconds later.
// Not LoadCombinedLevelSet: on a Quest 3 (2026-12-22) that came 3 s after the lobby had begun to load, so the lobby itself
// was the stock one and what loaded after it the Christmas one.
constexpr Pin kLoadLevel = {"LoadLevel", "_ZN10NRadEngine13CncaGameSpace9LoadLevelENS_9CSymbol64ERNS_20SncaLevelLoadOptionsE",
                            0x17e5484, {0xd10243ff, 0xf90023fa, 0xa90563f9, 0xa9065bf7}};
constexpr uint64_t kSpaceGame = 0x8;  // CncaGameSpace: its CncaGame
constexpr Pin kLoadedSpace = {"LoadedGameSpace", "_ZN10NRadEngine8CncaGame15LoadedGameSpaceENS_9CSymbol64E", 0x17f8ab8,
                              {0xd10103ff, 0xf90013f4, 0xa9037bf3, 0xf94fbc08}};
// A game server was given to us and the game goes there: CR15NetClientLobby::Join(this, SNSLobbySessionSuccessv5 const&,
// const void*). The message's own address fields, in network order as they came: +0x28 the server's address inside its
// network (0: none), +0x2c outside, +0x30 the port (CNSLobby::RequestJoin 0x0192a3a0 reads them so). So the Christmas
// lobby needs nothing of the combat pack.
constexpr Pin kJoin = {"ClientLobbyJoin", "_ZN10NRadEngine8NRadGame18CR15NetClientLobby4JoinERKNS_24SNSLobbySessionSuccessv5EPKv",
                       0x1240ba8, {0xd10183ff, 0xf9001bf6, 0xa90453f5, 0xa9057bf3}};
constexpr uint64_t kJoinAddresses = 0x28;

constexpr uint64_t kAnswerMs = 500, kResendMs = 80;  // as on PC
constexpr uint64_t kSurvivedMs = 20000;  // in the lobby this long, and
constexpr int kSurvivedFrames = 600;     // this many frames drawn: it did not hang the GPU

struct Pack {
    Plan plan;
    std::string key, from, to;
};
std::mutex g_mu;
Pack g_pack;  // under g_mu until the first lobby; then only the game thread reads it

using LoadLevelFn = uint64_t (*)(void*, uint64_t, void*);
using SpaceFn = void* (*)(void*, uint64_t);
using JoinFn = void (*)(void*, const void*, const void*);
void* volatile g_loadLevel = nullptr;
void* volatile g_join = nullptr;
struct Server {
    uint32_t ip = 0;  // as port: network order
    uint16_t port = 0;
};
std::mutex g_serverMu;
Server g_servers[2];  // outside, inside; under g_serverMu
SpaceFn g_space = nullptr;
std::atomic<bool> g_on{false};
bool g_wanted = true;
std::string g_file;
std::atomic<int> g_report{-1};

std::mutex g_trialMu;
Trial g_trial;             // under g_trialMu, as the next three
std::string g_trialKey;    // the lobby on trial: from before its load until it ran for a while, or another lobby loads
bool g_watching = false;
std::atomic<bool> g_onTrial{false};  // written under g_trialMu
std::atomic<uint64_t> g_lastFrame{0};

// Game thread.
bool g_trialRead = false;
void* g_game = nullptr;
uint64_t g_decidedAt = 0;   // a lobby load was decided on and has not been seen loaded yet
uint64_t g_christmasIn = 0;  // the Christmas lobby is loaded since
int g_frames = 0;

guard::Site s_space("maps.space");
guard::Site s_pin("maps.pins");
guard::Site s_join("maps.join");

uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000 + static_cast<uint64_t>(ts.tv_nsec) / 1000000;
}

void Save(const Trial& t) {  // g_trialMu held
    g_trial = t;
    if (!evr::WriteFileAtomic(g_file, WriteTrial(t))) log::Log("maps: %s could not be written", g_file.c_str());
}

// While the lobby is on trial: a player who closes or leaves the game takes the note back, one who returns puts it there again.
void Watch() {
    for (;;) {
        usleep(200000);
        const bool away = Away(evr::ReadFile("/proc/self/oom_score_adj"));
        const std::lock_guard<std::mutex> hold(g_trialMu);
        if (!g_onTrial) {
            g_watching = false;
            return;
        }
        const uint64_t last = g_lastFrame.load(), now = NowMs(), since = now > last ? now - last : 0;
        if (!g_trial.loading.empty() && PlayerLeft(away, since)) {
            Save(LeftEarly(g_trial));
            log::Log("maps: the player left the game in the Christmas lobby (last frame %llu ms ago): not a crash",
                     static_cast<unsigned long long>(since));
        } else if (g_trial.loading.empty() && !away) {
            Save(BeforeLoad(g_trial, g_trialKey));
        }
    }
}
void BeginTrial(const std::string& key) {
    const std::lock_guard<std::mutex> hold(g_trialMu);
    g_trialKey = key;
    g_lastFrame = NowMs();
    g_onTrial = true;
    Save(BeforeLoad(g_trial, key));
    if (!g_watching) std::thread(&Watch).detach(), g_watching = true;
}
void EndTrial(Trial (*how)(Trial)) {
    const std::lock_guard<std::mutex> hold(g_trialMu);
    g_onTrial = false;
    Save(how(g_trial));
}

// What the headset has left, for the log and the rule. 0: not known.
unsigned long FreeNow() {
    char b[512];
    const int f = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    const ssize_t n = f < 0 ? -1 : read(f, b, sizeof b);
    if (f >= 0) close(f);
    return n > 0 ? FreeMb(std::string(b, static_cast<std::size_t>(n))) : 0;
}

struct Reply {
    bool answered = false;
    uint8_t grant = 0;
    unsigned ms = 0;
};
// From sockets of our own, so the game's never has a packet it does not know. connect() keeps other senders out. A server
// may have two addresses and only one that works from here: both are asked at once, the first answer counts.
Reply Ask(const Server* servers, int count) {
    Reply r;
    pollfd p[2];
    int n = 0;
    for (int i = 0; i < count && n < 2; ++i) {
        const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (s < 0) continue;
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = servers[i].ip;
        to.sin_port = servers[i].port;
        if (connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) p[n++] = {s, POLLIN, 0};
        else close(s);
    }
    if (n > 0) {
        const uint64_t start = NowMs();
        const uint32_t token = static_cast<uint32_t>(start) * 2654435761u ^ static_cast<uint32_t>(getpid());
        const evr_maps::AskPacket ask = evr_maps::MakeAsk(token, evr_maps::kWantChristmas);
        uint64_t nextSend = start;
        for (uint64_t now = start; !r.answered && now - start < kAnswerMs; now = NowMs()) {
            if (now >= nextSend) {
                for (int i = 0; i < n; ++i) send(p[i].fd, ask.data(), ask.size(), MSG_NOSIGNAL);
                nextSend = now + kResendMs;
            }
            if (poll(p, static_cast<nfds_t>(n), 20) <= 0) continue;
            bool any = false;
            for (int i = 0; i < n && !r.answered; ++i) {
                if (p[i].revents == 0) continue;
                char in[64];
                const ssize_t got = recv(p[i].fd, in, sizeof in, 0);
                if (got <= 0) continue;  // "port unreachable": nobody there (yet)
                any = true;
                if (const auto grant = evr_maps::ReadAnswer(in, static_cast<std::size_t>(got), token)) {
                    r.answered = true;
                    r.grant = *grant;
                }
            }
            if (!any) usleep(5000);
        }
        r.ms = static_cast<unsigned>(NowMs() - start);
    }
    for (int i = 0; i < n; ++i) close(p[i].fd);
    return r;
}

// Where the lobby about to load is hosted: the message that sent the game there, else what the combat layer sees.
int Servers(Server* out) {
    int n = 0;
    {
        const std::lock_guard<std::mutex> hold(g_serverMu);
        for (const Server& s : g_servers)
            if (s.ip != 0 && s.port != 0 && (n == 0 || s.ip != out[0].ip)) out[n++] = s;
    }
    if (n == 0 && combat::JoiningServer(&out[0].ip, &out[0].port)) n = 1;
    return n;
}
void DJoin(void* lobby, const void* message, const void* keys) {
    struct {
        uint32_t inside, outside;
        uint16_t port;
    } a{};
    if (guard::Read(s_join, reinterpret_cast<uint64_t>(message) + kJoinAddresses, &a, 10)) {
        const std::lock_guard<std::mutex> hold(g_serverMu);
        g_servers[0] = {a.outside, a.port};
        g_servers[1] = {a.inside, a.port};
    }
    void* f;
    while ((f = g_join) == nullptr) {
    }
    reinterpret_cast<JoinFn>(f)(lobby, message, keys);
}

// Whether the lobby about to load is the Christmas one; sets g_report. The reason goes to the log.
bool Decide(const Pack& pack) {
    g_report = -1;
    if (pack.plan.empty()) return false;  // no Christmas pack: nothing to say
    if (!g_wanted) return log::Log("maps: lobby: stock (config.json \"maps\": false)"), false;
    const time_t t = time(nullptr);
    tm day{};
    localtime_r(&t, &day);
    if (!InSeason(pack.from, pack.to, day.tm_mon + 1, day.tm_mday))
        return log::Log("maps: lobby: stock (out of season)"), false;
    evr_maps::GpuGuard guard;
    {
        const std::lock_guard<std::mutex> hold(g_trialMu);
        guard = g_trial.guard;
    }
    if (evr_maps::ChristmasOff(guard, pack.key)) {
        g_report = 0;
        log::Log("maps: lobby: stock (the Christmas lobby is off here: %s; it gets another go with a new pack, or delete "
                 "evr-maps-guard.json)", guard.reason.c_str());
        return false;
    }
    const unsigned long room = FreeNow();
    if (!RoomForChristmas(room))
        return log::Log("maps: lobby: stock (only %lu MB free, the Christmas one wants %lu)", room, kLeastFreeMb), false;
    Server servers[2];
    const int known = Servers(servers);
    if (known == 0)
        return log::Log("maps: lobby: stock (no game server to ask)"), false;
    const Reply r = Ask(servers, known);
    const bool yes = r.answered && (r.grant & evr_maps::kWantChristmas) != 0;
    if (r.answered) g_report = yes ? 1 : 0;
    log::Log("maps: lobby: %s (the server %s, %u ms)", yes ? "Christmas" : "stock",
             yes ? "hosts it" : r.answered ? "said no" : "did not answer: it only has the stock one", r.ms);
    if (yes) log::Log("maps: %lu MB free before the Christmas lobby", room);
    return yes;
}

bool LobbyLoaded(void* game) {
    return g_space(game, kLobbyLowspec) != nullptr || g_space(game, kLobbyFull) != nullptr;
}

void BeforeLobby(void* space) {
    void* game = nullptr;
    if (!guard::Read(s_space, reinterpret_cast<uint64_t>(space) + kSpaceGame, &game, 8) || game == nullptr)
        return log::Log("maps: lobby: left as it is (its game cannot be read)");
    const uint64_t now = NowMs();
    Pack pack;
    {
        const std::lock_guard<std::mutex> hold(g_mu);
        pack = g_pack;
    }
    if (!g_trialRead) {
        g_trialRead = true;
        const std::lock_guard<std::mutex> hold(g_trialMu);
        const Trial was = ReadTrial(evr::ReadFile(g_file));
        const Trial t = AtStart(was, pack.key);
        if (WriteTrial(t) != WriteTrial(was)) Save(t);
        g_trial = t;
        if (!was.loading.empty()) log::Log("maps: the last session ended in the Christmas lobby before it had run %llu s",
                                           static_cast<unsigned long long>(kSurvivedMs / 1000));
    }
    if (g_christmasIn != 0) {  // left in an orderly way
        g_christmasIn = 0;
        EndTrial(&Survived);
    } else if (g_onTrial) {
        EndTrial(&LeftEarly);
    }
    const bool christmas = Decide(pack);
    if (!pack.plan.empty()) {
        const char* why = "";
        if (!PointAt(pack.plan, christmas ? Side::kChristmas : Side::kStock, &why)) {
            // Nothing was written: the table is as mounted or as the last lobby left it.
            log::Log("maps: lobby: stock (%s)", why);
            if (g_report == 1) g_report = 0;
        } else if (christmas) {
            BeginTrial(pack.key);
        }
    }
    g_game = game;
    g_frames = 0;
    g_decidedAt = now;
}

uint64_t DLoadLevel(void* space, uint64_t level, void* options) {
    if (IsLobby(level)) BeforeLobby(space);
    void* f;
    while ((f = g_loadLevel) == nullptr) {
    }
    return reinterpret_cast<LoadLevelFn>(f)(space, level, options);
}

void* Resolve(void* libr15, uint64_t bias, const Pin& p) {
    void* at = libr15 ? dlsym(libr15, p.mangled) : nullptr;
    uint32_t w[4] = {};
    if (at == nullptr || reinterpret_cast<uint64_t>(at) != bias + p.vaddr ||
        !guard::Read(s_pin, bias + p.vaddr, w, sizeof w) || std::memcmp(w, p.code, sizeof w) != 0) {
        log::Log("maps pin %s differs: no Christmas lobby", p.label);
        return nullptr;
    }
    return at;
}

}  // namespace

void UseChristmas(const std::string& plan, const std::string& key, const std::string& from, const std::string& to) {
    Pack p;
    if (key.empty() || !ReadPlan(plan, &p.plan)) return log::Log("maps: the Christmas pack's plan is not readable: stock lobby");
    p.key = key;
    p.from = from;
    p.to = to;
    const std::lock_guard<std::mutex> hold(g_mu);
    g_pack = std::move(p);
}

namespace {
// The lobby's effects, on whichever thread loads them; the bytes stay for as long as the game may read them.
bool NoSmoke(const void* table, uint64_t size, const void** out, uint64_t* outSize, void*) {
    auto* const mine = new std::vector<unsigned char>;
    const int n = WithoutSmoke(table, size, mine);
    if (n == 0) return delete mine, false;
    log::Log("maps: %d effects of smoke left out of the lobby", n);
    *out = mine->data(), *outSize = mine->size();
    return true;
}
}  // namespace

void Install(void* libr15, uint64_t bias, const std::string& root) {
    SetLibR15(bias);
    if (!switches::Decide(root, "maps").stageB)
        return log::Log("maps off (evr-off-maps or evr-look-maps): the normal lobby");
    g_wanted = combat::Wanted(root, "maps");
    g_file = root + "/evr-maps-guard.json";
    void* const load = Resolve(libr15, bias, kLoadLevel);
    g_space = reinterpret_cast<SpaceFn>(Resolve(libr15, bias, kLoadedSpace));
    if (load == nullptr || g_space == nullptr) return;
    const hook::Result r = hook::Install(load, reinterpret_cast<void*>(&DLoadLevel), const_cast<void**>(&g_loadLevel));
    if (!r.ok) return log::Log("maps hook %s refused: %s", kLoadLevel.label, r.reason.c_str());
    void* const join = Resolve(libr15, bias, kJoin);
    if (join != nullptr) {
        const hook::Result j = hook::Install(join, reinterpret_cast<void*>(&DJoin), const_cast<void**>(&g_join));
        if (!j.ok) log::Log("maps hook %s refused: %s; only the combat layer knows the server", kJoin.label, j.reason.c_str());
    }
    if (!evr::RegisterResourceTransform(kEffectsType, kLobbyLowspec, &NoSmoke, nullptr, "lobby without smoke"))
        log::Log("maps: the lobby's smoke stays");
    g_on.store(true);
    log::Log("maps on: the lobby is asked for before it loads");
}

void OnFrame() {
    if (!g_on.load(std::memory_order_relaxed)) return;
    ++g_frames;
    if (g_onTrial.load(std::memory_order_relaxed)) g_lastFrame.store(NowMs(), std::memory_order_relaxed);
    if (g_game == nullptr || g_frames % 60 != 0) return;
    const uint64_t now = NowMs();
    if (g_decidedAt != 0 && LobbyLoaded(g_game)) {
        g_decidedAt = 0;
        g_frames = 0;
        if (g_onTrial) {
            g_christmasIn = now;
            log::Log("maps: the Christmas lobby is loaded, %lu MB free", FreeNow());
        }
    } else if (g_christmasIn != 0 && now - g_christmasIn >= kSurvivedMs && g_frames >= kSurvivedFrames) {
        log::Log("maps: the Christmas lobby ran %llu s, %d frames, %lu MB free", static_cast<unsigned long long>((now - g_christmasIn) / 1000), g_frames, FreeNow());
        g_christmasIn = 0;
        EndTrial(&Survived);
    }
}

int LobbyToReport() { return g_report; }
bool ChristmasLobby() { return g_report == 1; }

}  // namespace evr::quest::maps
