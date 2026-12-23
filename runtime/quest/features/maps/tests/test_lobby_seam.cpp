// maps_quest.cpp and manifest_mem.cpp on arm64 with stand-ins: a block of memory laid out like libr15.so (the two
// functions with their own first 16 bytes, the resource table), the real hook engine, a server on 127.0.0.1. Argument 1:
// a folder holding evr-on-maps; argument 2: yes | join (yes, and only the game's own
// message says where the server is) | no | silent (the server), season, config, lobbygone. Static program, see
// features/combat/tests/test_seam.cpp. Exit code = number of failed checks.
#include <arpa/inet.h>
#include <dlfcn.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "crash/guard.h"
#include "evr/symbol.h"
#include "evr/resources.h"
#include "features/combat/combat_quest.h"
#include "features/maps/manifest_mem.h"
#include "features/maps/maps_quest.h"
#include "features/maps/maps_rules.h"
#include "features/social/social_token.h"
#include "platform/platform.h"

using namespace evr::quest;
using namespace evr::quest::maps;

static int g_fail = 0;
static void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_fail;
}
constexpr uint64_t kLevel = 0x17e5484, kSpace = 0x17f8ab8, kPackages = 0x376ed60, kJoin = 0x1240ba8;
static unsigned char* g_lib = nullptr;
static std::map<std::string, std::string> g_files;
static std::mutex g_filesMu;  // the watcher reads and writes them too
static std::string File(const std::string& p) {
    const std::lock_guard<std::mutex> hold(g_filesMu);
    return g_files.count(p) ? g_files[p] : "";
}
static bool Put(const std::string& p, const std::string& s) {
    const std::lock_guard<std::mutex> hold(g_filesMu);
    return g_files[p] = s, true;
}
static bool g_server = true, g_loaded = false;
static uint16_t g_port = 0;

extern "C" int __android_log_write(int, const char*, const char* m) { return std::printf("  log: %s\n", m); }
extern "C" int __android_log_print(int, const char*, const char* f, ...) {
    va_list a;
    va_start(a, f);
    std::printf("  log: ");
    std::vprintf(f, a);
    va_end(a);
    return std::printf("\n");
}
extern "C" void* dlsym(void*, const char* name) {
    if (std::strstr(name, "9LoadLevelE")) return g_lib + kLevel;
    if (std::strstr(name, "ClientLobby4Join")) return g_lib + kJoin;
    if (std::strstr(name, "LoadedGameSpace")) return g_lib + kSpace;
    return nullptr;
}
static int g_smokeEdits = 0;
namespace evr {
bool RegisterResourceTransform(std::uint64_t type, std::uint64_t name, ResourceTransform fn, void*, const char*) {
    return g_smokeEdits += type == evr::Symbol64("CParticleEffectCR") && name == 0x05361c73bb73db19ULL && fn != nullptr, true;
}
std::string ReadFile(const std::string& p) { return File(p); }
bool WriteFileAtomic(const std::string& p, const std::string& s) { return Put(p, s); }
}  // namespace evr
namespace evr::quest::social {
std::string GameConfigPathFromRoot(const std::string&) { return "/none"; }
}  // namespace evr::quest::social
namespace evr::quest::combat {
bool JoiningServer(uint32_t* ip, uint16_t* port) { return *ip = htonl(INADDR_LOOPBACK), *port = g_port, g_server; }
}  // namespace evr::quest::combat

// The game's table: three resources of a lobby, two of them changed by the pack; blocks moved by 10 as after an earlier
// package.
static Entry E(uint32_t block, unsigned char fill) {
    Entry e;
    std::memset(&e, fill, sizeof e);
    std::memcpy(e.place, &block, 4);
    return e;
}
static unsigned char g_res[3 * 32], g_info[3 * 40];
static Plan g_plan;
static void PutEntry(int i, uint64_t type, uint64_t name, const Entry& e) {
    std::memcpy(g_res + 32 * i, &type, 8), std::memcpy(g_res + 32 * i + 8, &name, 8), std::memcpy(g_res + 32 * i + 16, e.place, 16);
    std::memcpy(g_info + 40 * i, &type, 8), std::memcpy(g_info + 40 * i + 8, &name, 8), std::memcpy(g_info + 40 * i + 16, e.info, 24);
}
static Side Now() {
    std::vector<Entry> now;
    uint32_t moved = 0;
    return ReadEntries(g_plan, &now) ? SideOf(g_plan, now, &moved) : Side::kNeither;
}

static int g_bodyCalls = 0;
static Side g_atLoad = Side::kNeither;
static uint64_t g_level = 0;
static uint64_t LevelBody(void*, uint64_t level, void*) { return ++g_bodyCalls, g_level = level, g_atLoad = Now(), 0x5e7; }
static int g_joins = 0;
static void JoinBody(void*, const void*, const void*) { ++g_joins; }
static void* SpaceBody(void*, uint64_t level) { return g_loaded && level == kLobbyLowspec ? g_lib : nullptr; }

static void MakeLib() {
    g_lib = static_cast<unsigned char*>(mmap(nullptr, 0x3770000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    // the game's first four words; undo them; ldr x16, #8; br x16; the C++ body
    const auto fn = [](uint64_t at, std::initializer_list<uint32_t> code, void* body) {
        for (uint32_t w : code) std::memcpy(g_lib + at, &w, 4), at += 4;
        const uint32_t jump[2] = {0x58000050, 0xd61f0200};
        std::memcpy(g_lib + at, jump, 8), std::memcpy(g_lib + at + 8, &body, 8);
    };
    fn(kLevel, {0xd10243ff, 0xf90023fa, 0xa90563f9, 0xa9065bf7, 0xa9465bf7, 0xa94563f9, 0xf94023fa, 0x910243ff},
       reinterpret_cast<void*>(&LevelBody));
    fn(kSpace, {0xd10103ff, 0xf90013f4, 0xa9037bf3, 0xf94fbc08, 0xa9437bf3, 0xf94013f4, 0x910103ff},
       reinterpret_cast<void*>(&SpaceBody));
    fn(kJoin, {0xd10183ff, 0xf9001bf6, 0xa90453f5, 0xa9057bf3, 0xa9457bf3, 0xa94453f5, 0xf9401bf6, 0x910183ff},
       reinterpret_cast<void*>(&JoinBody));
    __builtin___clear_cache(reinterpret_cast<char*>(g_lib + 0x1240000), reinterpret_cast<char*>(g_lib + 0x1242000));
    mprotect(g_lib + 0x1240000, 0x2000, PROT_READ | PROT_EXEC);
    __builtin___clear_cache(reinterpret_cast<char*>(g_lib + 0x17e5000), reinterpret_cast<char*>(g_lib + 0x17f9000));
    mprotect(g_lib + 0x17e5000, 0x14000, PROT_READ | PROT_EXEC);
}

int main(int argc, char** argv) {
    guard::Configure(false, 3);  // qemu-user has no process_vm_readv; every address here is ours
    const std::string root = argc > 1 ? argv[1] : "", mode = argc > 2 ? argv[2] : "yes";
    MakeLib();
    g_plan = {{5, kLobbyLowspec, E(1, 1), E(100, 2)}, {9, 77, E(2, 3), E(101, 4)}};
    PutEntry(0, 5, kLobbyLowspec, InTable(g_plan[0].stock, 10));
    PutEntry(1, 6, 1, E(0, 9));
    PutEntry(2, 9, 77, InTable(g_plan[1].stock, 10));
    static uint64_t m[16] = {reinterpret_cast<uint64_t>(g_res), 0, 0, 0, 0, 0, 3, 0, reinterpret_cast<uint64_t>(g_info), 0, 0, 0, 0, 0, 3, 0};
    static uint64_t packages[2] = {0, reinterpret_cast<uint64_t>(m)};
    if (mode == "lobbygone") m[6] = m[14] = 2;  // the last entry is not in the table
    const uint64_t at = reinterpret_cast<uint64_t>(packages);
    std::memcpy(g_lib + kPackages, &at, 8);
    if (mode == "config") g_files[root + "/config.json"] = "{\"maps\": false}";
    if (mode == "deaths") g_files[root + "/evr-maps-guard.json"] = "{\"loading\":\"pack1\",\"deaths\":1,\"rules\":2}";

    // The server: answers every ask as `mode` says.
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t l = sizeof me;
    bind(s, reinterpret_cast<sockaddr*>(&me), l), getsockname(s, reinterpret_cast<sockaddr*>(&me), &l);
    g_port = me.sin_port;
    static std::atomic<int> asks{0};
    static std::atomic<bool> grants{mode != "no"}, silent{mode == "silent"};
    std::thread([s] {
        for (;;) {
            unsigned char b[64];
            sockaddr_in a{};
            socklen_t n = sizeof a;
            if (recvfrom(s, b, sizeof b, 0, reinterpret_cast<sockaddr*>(&a), &n) != 16 || b[4] != 'X') continue;
            ++asks;
            b[4] = 'Y', b[5] = grants ? b[5] & 1 : 0;
            if (!silent) sendto(s, b, 16, 0, reinterpret_cast<sockaddr*>(&a), n);
        }
    }).detach();

    const bool never = mode == "season";
    UseChristmas(PlanBytes(g_plan), "pack1", never ? "02-30" : "", never ? "02-30" : "");
    Install(g_lib, reinterpret_cast<uint64_t>(g_lib), root);  // any handle: dlsym above is ours

    static unsigned char game[0x2000];
    static void* space[4] = {nullptr, game};  // CncaGameSpace: its game at +8
    const auto load = [&](uint64_t level) {
        return reinterpret_cast<uint64_t (*)(void*, uint64_t, void*)>(g_lib + kLevel)(space, level, nullptr) == 0x5e7 && g_level == level;
    };
    Check("OtherLevel_NoAsk", load(0x99) && asks == 0 && g_atLoad == (mode == "lobbygone" ? Side::kNeither : Side::kStock));
    if (mode == "join") {
        g_server = false;  // no combat layer
        unsigned char message[0x40] = {};
        const uint32_t outside = htonl(0x7f000002), inside = htonl(INADDR_LOOPBACK);  // nobody answers at the first
        std::memcpy(message + 0x28, &inside, 4), std::memcpy(message + 0x2c, &outside, 4), std::memcpy(message + 0x30, &g_port, 2);
        reinterpret_cast<void (*)(void*, const void*, const void*)>(g_lib + kJoin)(game, message, nullptr);
        Check("Join_IsTheGames", g_joins == 1);
    }
    // The game names the lobby as on PC (seen on a headset); the table must be right before the game reads it.
    Check("Result_IsTheGames", load(kLobbyFull) && g_bodyCalls == 2);

    const bool christmas = mode == "yes" || mode == "join";
    const std::map<std::string, int> report = {{"yes", 1}, {"join", 1}, {"no", 0}, {"silent", -1}, {"season", -1}, {"config", -1}, {"deaths", 0}, {"lobbygone", 0}};
    Check("Lobby_IsTheRightOne", g_atLoad == (christmas ? Side::kChristmas : mode == "lobbygone" ? Side::kNeither : Side::kStock));
    Check("SmokeEdit_Registered", g_smokeEdits == 1);
    Check("Report", LobbyToReport() == report.at(mode));
    Check("Asked", (asks > 0) == (christmas || mode == "no" || mode == "silent" || mode == "lobbygone"));
    const auto guardFile = [&] { return ReadTrial(File(root + "/evr-maps-guard.json")); };
    if (mode == "deaths") Check("TwoDeaths_Off", guardFile().guard.off_for == "pack1" && guardFile().loading.empty());
    if (!christmas) return std::printf("%d failed\n", g_fail), g_fail;

    Check("Noted_BeforeTheLoad", guardFile().loading == "pack1");
    const int before = asks;
    load(0xcb9977f7fc2b4526ULL);  // mpl_lobby_b_combat, loaded after the lobby
    Check("Wing_SameLobby_NoNewAsk", asks == before && g_atLoad == Side::kChristmas);
    g_loaded = true;
    const auto frames = [](int ms) {
        for (int t = 0; t < ms; t += 10) usleep(10000), maps::OnFrame();
    };
    frames(3000);
    Check("StillNoted", guardFile().loading == "pack1");
    const char* const place = "/proc/self/oom_score_adj";
    Put(place, "900\n"), usleep(700000);
    Check("Quit_NoteTakenBack", guardFile().loading.empty());
    Put(place, "0\n"), frames(700);
    Check("BackAgain_NotedAgain", guardFile().loading == "pack1");
    usleep(5200000), Put(place, "900\n"), usleep(700000);
    Check("QuitAfterAHang_StillNoted", guardFile().loading == "pack1");
    Put(place, "0\n");
    frames(18500);
    Check("Survived_NoteGone", guardFile().loading.empty() && guardFile().deaths == 0);
    g_loaded = false, grants = false;
    load(kLobbyLowspec);
    Check("NextServerWithoutIt_Stock", g_atLoad == Side::kStock && LobbyToReport() == 0);
    Check("StockLobby_NoNote", guardFile().loading.empty());
    std::printf("%d failed\n", g_fail);
    return g_fail;
}
