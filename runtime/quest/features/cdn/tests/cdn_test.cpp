// The Quest CDN against a stand-in server (standin_cdn.py): the store and its downloads, content packs and their merge,
// the redirected opens, textures and items, the terminals. Runs on an arm64 Android device or emulator:
//   cdn_test <url of the stand-in> <folder with its installed/ as media/> <folder with libr15.so and libvrapi.so>
//            [<real files> [<small disk>]]
// <real files>: base_48037dc70b0ecab2, addon_48037dc70b0ecab2, quest_items.bin (game data, never in git); <small disk>:
// a mounted file system of a few MB. Exit code: the number of failed checks.
#include <algorithm>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#include "cdn/cdn_catalog.h"
#include "cdn/quest_manifest.h"
#include "evr/resources.h"
#include "features/cdn/cdn_net.h"
#include "features/cdn/cdn_quest.h"
#include "features/cdn/cdn_redirect.h"
#include "features/cdn/cdn_sight.h"
#include "features/cosmetics/cosmetics_quest.h"
#include "features/fullview/blocks.h"
#include "features/fullview/movers.h"
#include "features/maps/lobby_swap.h"
#include "features/maps/maps_quest.h"
#include "features/resources/resources_core.h"
#include "features/uitext/uitext_quest.h"
#include "friends/friends_package.h"
#include "platform/platform.h"

using namespace evr::quest;
using namespace evr::quest::cdn;
namespace fp = nevr_friends_package;

// ---- the registry, seen from outside (features/resources has its own tests) ----
namespace {
struct Registered {
    std::uint64_t type, name;
    int index;
    evr::ResourceTransform fn;
    void* user;
};
std::vector<Registered> g_registered;
std::map<std::uint64_t, std::string> g_sources;
}  // namespace
namespace evr {
bool RegisterResourceTransform(std::uint64_t t, std::uint64_t n, ResourceTransform fn, void* user, const char*) {
    g_registered.push_back({t, n, -1, fn, user});
    return true;
}
namespace quest::resources {
bool RegisterQuestTransform(std::uint64_t t, std::uint64_t n, std::uint32_t i, evr::ResourceTransform fn, void* user, const char*) {
    g_registered.push_back({t, n, static_cast<int>(i), fn, user});
    return true;
}
}  // namespace quest::resources
namespace quest::cosmetics {
void SetSourceLines(std::map<std::uint64_t, std::string> lines) { g_sources = std::move(lines); }
}  // namespace quest::cosmetics
static bool g_christmas = false;
bool quest::maps::ChristmasLobby() { return g_christmas; }
}  // namespace evr

namespace {
int g_failed = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) ++g_failed;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    std::fflush(stdout);
}
#define EXPECT(x) Check(x, std::string(__func__) + ": " #x)

std::string g_url, g_dir;

/// A headset of its own, playing against scenario `scenario` (its folder is kept between calls).
Settings Headset(const std::string& name, const std::string& scenario) {
    static const std::vector<evr_cdn::PinnedKey> kTestKeys = [] {
        const evr::HttpReply r = evr::Http("GET", g_url + "/pubkey", "", "", 4096);
        return r.ok && r.status == 200 ? evr_cdn::ParsePinned(r.body) : std::vector<evr_cdn::PinnedKey>{};
    }();
    Settings s;
    s.dir = g_dir + "/" + name + "/EVR/cdn";
    s.privateDir = g_dir + "/" + name + "/data/cdn";
    s.channel = "beta";
    s.manifest = g_url + "/" + scenario + "/manifest.json";
    s.url = g_url + "/" + scenario + "/";
    s.bytesPerSecond = 1ull << 30;
    s.spare = 0;
    s.retryMs = 20;
    s.pinnedKeys = kTestKeys;
    ReleaseForTests();
    return s;
}
std::vector<Pack> StartOf(const Settings& s) {  // a new start of the game
    ReleaseForTests();
    return Prepare(s);
}
std::string ServerLog(const std::string& scenario) {
    return evr::Http("GET", g_url + "/" + scenario + "/log", "", "", 1 << 20).body;
}
int Count(const std::string& text, const std::string& what) {
    int n = 0;
    for (std::size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += what.size()) ++n;
    return n;
}
std::string Text(const std::string& path) { return evr::ReadFile(path); }
int Parts(const Settings& s) {
    int n = 0;
    for (const auto& [path, sha] : LoadState(s.dir).wanted) n += IsFile(s.dir + "/" + sha + ".part");
    return n;
}
int OnDisk(const Settings& s) {
    int n = 0;
    for (const auto& [path, sha] : LoadState(s.dir).wanted) n += IsDir(s.dir + "/packs/" + sha);
    return n;
}

void Good() {
    Settings s = Headset("good", "good");
    EXPECT(StartOf(s).empty());
    Work(s, 1);
    EXPECT(OnDisk(s) == 5);
    EXPECT(Parts(s) == 0);
    const State st = LoadState(s.dir);
    EXPECT(st.wanted.size() == 5 && st.packs.empty());  // not in use in the run that downloaded them
    EXPECT(st.inUse.size() == 3);                        // xmas, combat, other: the highest order first
    const std::string xmas = st.wanted.at("quest/dev/content-xmas.zip");
    EXPECT(!st.inUse.empty() && st.inUse[0].sha256 == xmas && st.inUse[0].packJson == HashFile(s.dir + "/packs/" + xmas + "/pack.json"));
    EXPECT(CurrentProgress().phase == evr_cdn::Phase::Idle);
    EXPECT(StartOf(s).size() == 5);
    EXPECT(Prepare(s).size() == 5);
    Work(s, 1);  // nothing new
    EXPECT(Count(ServerLog("good"), "GET quest/dev/") == 5);

    // The loader has not read about a pack with scripts: it waits one more start.
    const State late = LoadState(s.dir);
    evr::WriteFileAtomic(s.dir + "/cdn.json", nlohmann::json{{"wanted", late.wanted}, {"packs", late.packs}}.dump());
    EXPECT(StartOf(s).size() == 4);
    EXPECT(StartOf(s).size() == 5);

    // A channel without any files takes nothing away.
    Settings none = s;
    none.manifest = g_url + "/none/manifest.json";
    Work(none, 1);
    EXPECT(OnDisk(s) == 5 && LoadState(s.dir).inUse.size() == 3);

    // The CDN no longer lists all but one.
    Settings less = s;
    less.manifest = g_url + "/less/manifest.json";
    Work(less, 1);
    EXPECT(IsDir(s.dir + "/packs/" + xmas));  // still in use in this run
    EXPECT(StartOf(less).size() == 1);
    Work(less, 1);
    EXPECT(!IsDir(s.dir + "/packs/" + xmas));
    EXPECT(LoadState(s.dir).inUse.empty());
    EXPECT(Count(ServerLog("less"), "GET quest/dev/") == 0);
}

void Dropped() {
    const Settings s = Headset("drop", "drop");
    StartOf(s);
    Work(s, 1);
    EXPECT(OnDisk(s) == 0 && Parts(s) == 1);
    EXPECT(LoadState(s.dir).wanted.size() == 1 && CurrentProgress().phase == evr_cdn::Phase::Idle);
    StartOf(s);
    Work(s, 1);  // the next start goes on where it stopped
    EXPECT(OnDisk(s) == 1 && Parts(s) == 0);
    const std::string log = ServerLog("drop");
    EXPECT(Count(log, "GET ") == 2 && Count(log, "bytes=") == 1 && Count(log, "bytes=0-") == 0);

    const Settings n = Headset("norange", "drop_norange");  // a server that cannot resume: from the start
    StartOf(n);
    Work(n, 2);
    EXPECT(OnDisk(n) == 1 && Count(ServerLog("drop_norange"), "GET ") == 2);

    const Settings w = Headset("whole", "big");  // the whole file was there already: 416, the hash decides
    StartOf(w);
    Work(w, 1);
    const std::string sha = LoadState(w.dir).wanted.begin()->second;
    RemoveTree(w.dir + "/packs/" + sha);
    {
        const std::string mb(1 << 20, 'x');
        std::ofstream f(w.dir + "/" + sha + ".part");
        for (int i = 0; i < 3; ++i) f << mb;  // longer than the file, and wrong
    }
    Work(w, 1);
    EXPECT(OnDisk(w) == 1 && Parts(w) == 0);  // nobody knows what it was: removed, and from the start
}

void Phase(const std::string& scenario, int n) { evr::Http("GET", g_url + "/" + scenario + "/phase/" + std::to_string(n), "", "", 1 << 10); }
bool UsesCombat(const Settings& s, const std::string& version) {  // at the next start, scripts included
    ReleaseForTests();
    bool pack = false, listed = false;
    for (const Pack& p : Prepare(s))
        if (p.content == "combat") pack = Text(p.dir + "/pack.json").find("\"version\": \"" + version + "\"") != std::string::npos;
    const State st = LoadState(s.dir);
    for (const Listed& l : st.inUse) listed = listed || l.sha256 == st.packs.at("quest/dev/content-combat.zip");
    return pack && listed;
}

/// The manifest is ahead of the server (2026-12-23: a player had no Combat, then half an old and half a new file).
void AheadOfTheServer() {
    const auto gets = [](const char* scenario) { return Count(ServerLog(scenario), "GET quest/dev/content-combat.zip"); };
    const Settings s = Headset("swap", "swap");
    StartOf(s);
    Work(s, 1);
    EXPECT(UsesCombat(s, "1"));
    Phase("swap", 2);
    Work(s, 3);
    EXPECT(gets("swap") == 1);  // the file there is the one we have: never asked for again
    EXPECT(CurrentProgress().phase == evr_cdn::Phase::Idle);
    EXPECT(UsesCombat(s, "1"));  // the old pack stays, its scripts too
    StartIsGood(s);
    EXPECT(UsesCombat(s, "1"));
    Work(s, 1);
    EXPECT(gets("swap") == 1 && UsesCombat(s, "1"));  // the same at each start
    Phase("swap", 3);
    Work(s, 1);
    EXPECT(gets("swap") == 2 && Parts(s) == 0);
    EXPECT(UsesCombat(s, "2"));

    const Settings f = Headset("swapfresh", "swapfresh");  // never seen before: one download shows it, then no more
    Phase("swapfresh", 2);
    StartOf(f);
    Work(f, 3);
    EXPECT(gets("swapfresh") == 1 && OnDisk(f) == 1 && Parts(f) == 0);
    StartOf(f);
    Work(f, 1);
    EXPECT(gets("swapfresh") == 1);
    Phase("swapfresh", 3);
    Work(f, 1);
    EXPECT(gets("swapfresh") == 2);
    StartOf(f);
    EXPECT(UsesCombat(f, "2"));

    const Settings m = Headset("swapmix", "swapmix");  // broken off in the old file, then the server gets the new one
    Phase("swapmix", 2);
    StartOf(m);
    Work(m, 1);
    EXPECT(Parts(m) == 2);
    Phase("swapmix", 3);
    StartOf(m);
    Work(m, 1);
    EXPECT(OnDisk(m) == 2 && Parts(m) == 0);
    EXPECT(Count(ServerLog("swapmix"), "GET quest/dev/content-combat.zip bytes=") == 0);  // from the start
    EXPECT(Count(ServerLog("swapmix"), "GET quest/dev/posters.zip bytes=") == 1);        // this one had not changed: goes on

    const Settings h = Headset("swaphash", "swaphash");  // a server that says its files' sha256: not even one
    Phase("swaphash", 2);
    StartOf(h);
    Work(h, 2);
    EXPECT(gets("swaphash") == 0 && OnDisk(h) == 1);
    Phase("swaphash", 3);
    Work(h, 1);
    EXPECT(OnDisk(h) == 2);

    Settings b = Headset("swapmain", "swapmain");  // only the main server is behind: the other one is asked, for this file only
    b.backup = g_url + "/swapbackup/";
    Phase("swapmain", 2);
    StartOf(b);
    Work(b, 1);
    EXPECT(OnDisk(b) == 2 && gets("swapmain") == 1 && gets("swapbackup") == 1);
    EXPECT(Count(ServerLog("swapbackup"), "GET quest/dev/posters.zip") == 0);

    const Settings n = Headset("swapnotag", "swapnotag");  // a server without tags: once a start, as before
    Phase("swapnotag", 2);
    StartOf(n);
    Work(n, 3);
    EXPECT(gets("swapnotag") == 1 && OnDisk(n) == 1);
}

void Bad() {
    for (const char* scenario : {"wronghash", "missing"}) {
        const Settings s = Headset(scenario, scenario);
        StartOf(s);
        Work(s, 3);
        Check(OnDisk(s) == 1 && Parts(s) == 0, std::string("Bad: ") + scenario + ": only the good pack is there");
        Check(Count(ServerLog(scenario), "GET quest/dev/posters.zip") == 1, std::string("Bad: ") + scenario + ": not asked for again in this run");
    }
    const Settings b = Headset("busy", "busy");
    StartOf(b);
    Work(b, 2);
    EXPECT(OnDisk(b) == 1);
    for (const char* scenario : {"truncated", "crc", "escape", "inside", "unlisted", "misnamed"}) {
        const Settings s = Headset(scenario, scenario);
        StartOf(s);
        Work(s, 1);
        Check(LoadState(s.dir).wanted.size() == 1 && OnDisk(s) == 0 && Parts(s) == 0 && StartOf(s).empty(),
              std::string("Bad: ") + scenario + ": refused");
        Check(!IsFile(s.dir + "/escaped") && !IsFile(s.dir + "/packs/escaped"), std::string("Bad: ") + scenario + ": nothing outside its folder");
    }
    Settings n = Headset("good2", "good");
    StartOf(n);
    Work(n, 1);
    n.manifest = g_url + "/noindex/manifest.json";  // the manifest cannot be read: what is there stays
    Work(n, 1);
    n.manifest = "http://127.0.0.1:1/manifest.json";
    Work(n, 1);
    EXPECT(StartOf(n).size() == 5);
    // Rubbish in the folder on shared storage.
    evr::WriteFileAtomic(n.dir + "/cdn.json", R"({"wanted":{"../x":"y"},"packs":{"quest/dev/posters.zip":"../../.."},"in_use":[7]})");
    EXPECT(StartOf(n).empty());
    evr::WriteFileAtomic(n.dir + "/cdn.json", "\x01\x02 not json");
    EXPECT(StartOf(n).empty());
}

/// The second file server.
void Backup() {
    Settings s = Headset("dead", "dead");  // the main one fails: asked once, the other gives everything
    s.backup = g_url + "/backup/";
    StartOf(s);
    Work(s, 1);
    EXPECT(OnDisk(s) == 5 && Parts(s) == 0);
    EXPECT(Count(ServerLog("dead"), "GET quest/dev/") == 1 && Count(ServerLog("backup"), "GET quest/dev/") == 5);

    Settings n = Headset("noanswer", "good");  // nothing listens there
    n.url = "http://127.0.0.1:1/";
    n.backup = g_url + "/backup2/";
    StartOf(n);
    Work(n, 1);
    EXPECT(OnDisk(n) == 5 && Count(ServerLog("backup2"), "GET quest/dev/") == 5);

    Settings d = Headset("dropmain", "drop_main");  // broken off: goes on at the other one where it stopped
    d.backup = g_url + "/drop_backup/";
    StartOf(d);
    Work(d, 1);
    EXPECT(OnDisk(d) == 1);
    const std::string log = ServerLog("drop_backup");
    EXPECT(Count(log, "GET ") == 1 && Count(log, "bytes=") == 1 && Count(log, "bytes=0-") == 0);

    Settings g = Headset("mainworks", "good");  // the main one works: the other hears nothing
    g.backup = g_url + "/unused/";
    StartOf(g);
    Work(g, 1);
    EXPECT(OnDisk(g) == 5 && ServerLog("unused").empty());

    Settings b = Headset("bothdead", "good");
    b.url = b.backup = "http://127.0.0.1:1/";
    StartOf(b);
    Work(b, 2);
    EXPECT(OnDisk(b) == 0 && CurrentProgress().phase == evr_cdn::Phase::Idle);
}

void Disk(const char* small) {
    Settings s = Headset("full", "big");
    s.freeBytes = [](std::uint64_t* n) { return *n = 1000000, true; };
    StartOf(s);
    Work(s, 1);
    EXPECT(OnDisk(s) == 0 && Parts(s) == 0);  // not even begun
    EXPECT(CurrentProgress().shortBytes > 1000000 && !evr_cdn::HoldsMatchmaking(CurrentProgress()));
    // Room is made while the game runs: downloaded then, without a restart.
    static int asked;
    asked = 0;
    s.freeBytes = [](std::uint64_t* n) { return *n = ++asked < 6 ? 1000000 : 1ull << 40, true; };
    Work(s, 20);
    EXPECT(OnDisk(s) == 1 && CurrentProgress().shortBytes == 0);
    if (small == nullptr) return;
    // A disk that really is full, though the free space looked fine: 2.5 MB for a 1.5 MB zip that unpacks to 1.5 MB.
    Settings f = Headset("small", "big");
    f.dir = std::string(small) + "/cdn";
    f.freeBytes = [](std::uint64_t* n) { return *n = 1ull << 40, true; };
    StartOf(f);
    Work(f, 1);
    EXPECT(OnDisk(f) == 0 && Parts(f) == 1);  // the download is kept
    EXPECT(CurrentProgress().shortBytes > 0 && !evr_cdn::HoldsMatchmaking(CurrentProgress()));
    EXPECT(!IsDir(f.dir + "/packs/" + LoadState(f.dir).wanted.begin()->second + ".tmp"));
}

void SpeedAndOwner(const char* self) {
    Settings s = Headset("speed", "big");
    s.bytesPerSecond = 1 << 20;  // 1.5 MB: about 1.5 s
    StartOf(s);
    const auto start = std::chrono::steady_clock::now();
    evr_cdn::Progress seen;
    std::thread watch([&] {
        for (int i = 0; i < 100; ++i, std::this_thread::sleep_for(std::chrono::milliseconds(10)))
            if (const evr_cdn::Progress p = CurrentProgress(); p.phase == evr_cdn::Phase::Downloading && p.done > 0) seen = p;
    });
    Work(s, 1);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    watch.join();
    Check(t > 1.2 && t < 4.0, "SpeedAndOwner: 1.5 MB at 1 MB/s took " + std::to_string(t) + " s");
    Check(seen.files == 1 && seen.total > 1500000 && seen.done < seen.total, "SpeedAndOwner: " + evr_cdn::TerminalHeader(seen));
    EXPECT(Owner());
    const pid_t child = ::fork();
    if (child == 0) {  // another process of the game (the descriptor closes on exec)
        ::execl(self, self, "--own", s.dir.c_str(), s.privateDir.c_str(), static_cast<char*>(nullptr));
        ::_exit(9);
    }
    int status = 0;
    ::waitpid(child, &status, 0);
    EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

void Starts() {
    const Settings s = Headset("starts", "good");
    StartOf(s);
    Work(s, 1);
    EXPECT(BeginStart(s) && StartOf(s).size() == 5);
    EXPECT(BeginStart(s) && StartOf(s).size() == 5);  // the first never got through; the second tries again
    EXPECT(LoadState(s.dir).inUse.empty());            // and the loader's list is empty in case it fails too
    EXPECT(!BeginStart(s));                            // the third runs without packs
    StartOf(s);
    EXPECT(LoadState(s.dir).inUse.size() == 3);        // the fourth has them again
    EXPECT(BeginStart(s) && BeginStart(s));
    StartOf(s);
    StartIsGood(s);
    EXPECT(LoadState(s.dir).inUse.size() == 3 && BeginStart(s));
    EXPECT(Unlist(s) && !Unlist(s));
}

/// config.json "combat": false, and back again.
void RemoveCombat() {
    Settings s = Headset("nocombat", "good");
    StartOf(s);
    Work(s, 1);
    EXPECT(BeginStart(s) && StartOf(s).size() == 5);
    const std::string combat = LoadState(s.dir).wanted.at("quest/dev/content-combat.zip");
    const auto line = [&] {
        for (const Listed& l : LoadState(s.dir).inUse)
            if (l.sha256 == combat) return l.part == Part::kEffects ? 1 : l.part == Part::kNoLobby ? 3 : 2;
        return 0;
    };
    const auto listed = [&] { return line() == 2; };
    EXPECT(listed());
    SetWanted("combat", false);
    StartIsGood(s);  // UseContent does these two
    EXPECT(line() == 1 && LoadState(s.dir).inUse.size() == 3);  // Christmas: its VrApi library alone, for the snow
    EXPECT(evr::ReadFile(s.dir + "/cdn.json").find("\"libvrapi.so\"") != std::string::npos);
    SetWanted("xmas", false);
    StartIsGood(s);
    EXPECT(line() == 0 && LoadState(s.dir).inUse.size() == 1);  // no Christmas lobby: nothing of it
    SetWanted("xmas", true);
    StartIsGood(s);
    EXPECT(BeginStart(s) && BeginStart(s));                   // the player's quit was no failed start
    StartIsGood(s);
    Work(s, 1);  // a download worker that started with other settings
    EXPECT(!listed());
    s.unwanted.insert("combat");  // the next start
    std::vector<Pack> packs = StartOf(s);
    EXPECT(packs.size() == 5 && line() == 1 && IsDir(s.dir + "/packs/" + combat));
    for (const Pack& p : packs) EXPECT((p.part == Part::kEffects) == (p.content == "combat"));
    const int gets = Count(ServerLog("good"), "GET quest/dev/content-combat.zip");
    SetWanted("combat", true);
    StartIsGood(s);
    EXPECT(listed());
    s.unwanted.clear();  // and the one after: back at once, nothing downloaded
    EXPECT(StartOf(s).size() == 5);
    Work(s, 1);
    EXPECT(listed() && Count(ServerLog("good"), "GET quest/dev/content-combat.zip") == gets);
}

/// "Remove Lobby Combat" in the game's menu: everything of the pack but the lobby's section and the script that loads it.
void RemoveLobbyCombat() {
    Settings s = Headset("nolobby", "good");
    StartOf(s);
    Work(s, 1);
    EXPECT(BeginStart(s) && StartOf(s).size() == 5);
    const std::string combat = LoadState(s.dir).wanted.at("quest/dev/content-combat.zip");
    const auto line = [&] {
        for (const Listed& l : LoadState(s.dir).inUse)
            if (l.sha256 == combat) return l;
        return Listed{};
    };
    const auto part = [&](const std::vector<Pack>& packs) {
        for (const Pack& p : packs)
            if (p.content == "combat") return static_cast<int>(p.part);
        return -1;
    };
    const std::vector<std::string> scripts{"lib0123456789abcdef.so"};
    EXPECT(line().part == Part::kAll && line().only.empty());
    SetWanted(kCombatLobby, false);
    StartIsGood(s);  // UseContent does these two
    EXPECT(line().part == Part::kNoLobby && line().only == scripts && LoadState(s.dir).inUse.size() == 3);
    s.unwanted.insert(kCombatLobby);  // the next start
    EXPECT(part(StartOf(s)) == static_cast<int>(Part::kNoLobby) && line().only == scripts);
    SetWanted("xmas", false);  // it does not hang on the season
    StartIsGood(s);
    EXPECT(line().part == Part::kNoLobby && LoadState(s.dir).inUse.size() == 2);
    // The first start after an update: the runtime before this one had listed the VrApi library alone.
    std::string old = evr::ReadFile(s.dir + "/cdn.json");
    nlohmann::json j = nlohmann::json::parse(old);
    for (auto& l : j["in_use"])
        if (l["sha256"] == combat) l["only"] = nlohmann::json::array({"libvrapi.so"}), l.erase("part");
    evr::WriteFileAtomic(s.dir + "/cdn.json", j.dump());
    EXPECT(part(StartOf(s)) == static_cast<int>(Part::kEffects) && line().part == Part::kNoLobby);  // the next one has it
    EXPECT(part(StartOf(s)) == static_cast<int>(Part::kNoLobby));
    const int gets = Count(ServerLog("good"), "GET quest/dev/content-combat.zip");
    SetWanted(kCombatLobby, true);
    StartIsGood(s);
    s.unwanted.clear();
    EXPECT(line().part == Part::kAll && part(StartOf(s)) == static_cast<int>(Part::kAll));
    Work(s, 1);
    EXPECT(Count(ServerLog("good"), "GET quest/dev/content-combat.zip") == gets);
}

/// A switch file of EchoCombat's, set without writing it.
void EmptySwitch() {
    ResetRedirectForTests();
    EXPECT(SetInUse(InUse{}));
    const std::string dir = g_dir + "/media/files/afk", path = dir + "/eyecap.off";
    MakeFolders(dir);
    EXPECT(Resolve(path.c_str()).empty());
    ServeEmpty("eyecap.off");
    EXPECT(Resolve(path.c_str()) == "/dev/null" && Resolve((dir + "/other.off").c_str()).empty());
    std::fclose(std::fopen(path.c_str(), "w"));
    EXPECT(Resolve(path.c_str()).empty());  // the player's own
    std::remove(path.c_str());
    ResetRedirectForTests();
}

/// "Remove Combat Particle Effects": the library finds none of these, wherever they come from.
void HiddenEffects() {
    ResetRedirectForTests();
    const std::string dir = g_dir + "/media/files/afk", own = dir + "/fxvfx.on";
    MakeFolders(dir);
    InUse u;
    u.side["pfx.on"] = u.side["fxdecal.on"] = "/of/a/pack";
    EXPECT(SetInUse(std::move(u)));
    std::fclose(std::fopen(own.c_str(), "w"));
    EXPECT(OwnPath("/data/data/com.a.b/files/afk/x.on", 10194).empty() && OwnPath("/sdcard/x", 1010194).empty());
    EXPECT(OwnPath("/data/data/com.a.b/files/afk/x.on", 1010194) == "/data/user/10/com.a.b/files/afk/x.on");
    EXPECT(Resolve((dir + "/pfx.on").c_str()) == "/of/a/pack" && Resolve(own.c_str()).empty());
    HideEffects();
    for (const char* n : {"/pfx.on", "/fxvfx.on", "/fxsprite.on", "/volpfx.on"}) {
        const std::string to = Resolve((dir + n).c_str());
        EXPECT(!to.empty() && ::access(to.c_str(), F_OK) != 0);
    }
    EXPECT(Resolve((dir + "/fxdecal.on").c_str()) == "/of/a/pack" && Resolve((dir + "/pfxlowq.off").c_str()).empty());
    std::remove(own.c_str());
    ResetRedirectForTests();
}

/// EchoCombat's CPU and GPU boost: there without files, and a file of the player's or of a pack wins.
void SpeedSwitches() {
    ResetRedirectForTests();
    const std::string dir = g_dir + "/speed/files/afk", own = g_dir + "/speed/private";
    MakeFolders(dir);
    const auto at = [&](const char* name) { return Resolve((dir + "/" + name).c_str()); };
    InUse u;
    u.side["gpulvl.on"] = "/of/a/pack";
    EXPECT(SetInUse(std::move(u)));
    EXPECT(at("cpulvl.on").empty() && at("cpulvllobby.on").empty());  // nothing before it is asked for
    EXPECT(ServeSpeed(own) && ServeSpeed(own));
    EXPECT(Text(at("cpulvl.on")) == "reboost");
    EXPECT(at("cpulvllobby.on") == "/dev/null" && at("gpulvllobby.on") == "/dev/null" && at("gpulvl.on") == "/of/a/pack");
    EXPECT(at("perfthread.on").empty());
    evr::WriteFileAtomic(dir + "/cpulvl.on", "high");
    EXPECT(at("cpulvl.on").empty());  // the player's own
    ResetRedirectForTests();
    Refuse();  // no pack in use
    EXPECT(ServeSpeed(own) && at("gpulvl.on") == "/dev/null");
    ResetRedirectForTests();
}

// What the game reads for (type, name): the bytes of the package file its row names, unpacked.
std::string GameReads(const std::string& manifest, const std::function<std::string(std::uint32_t)>& package, std::uint64_t type,
                      std::uint64_t name) {
    using evr_combat::merge_detail::Get;
    evr_cdn::Bytes m;
    evr_combat::RawManifest r;
    if (!evr_cdn::OpenManifestFile(Text(manifest), &m) || !evr_combat::ReadRawManifest(m, &r)) return "no manifest";
    for (std::size_t i = r.resources; i-- > 0;) {  // the last row of a key is the one that stays (AddPackage)
        const std::uint8_t* row = r.res + 32 * i;
        if (Get<std::uint64_t>(row) != type || Get<std::uint64_t>(row + 8) != name) continue;
        const std::uint8_t* b = r.blk + 16 * Get<std::uint32_t>(row + 16);
        const std::string file = Text(package(Get<std::uint32_t>(b)));
        std::string out(Get<std::uint32_t>(b + 12), '\0');
        const std::size_t at = Get<std::uint32_t>(b + 4), n = Get<std::uint32_t>(b + 8);
        if (at + n > file.size() || ZSTD_isError(ZSTD_decompress(&out[0], out.size(), file.data() + at, n))) return "bad block";
        return out.substr(Get<std::uint32_t>(row + 20), Get<std::uint32_t>(row + 24));
    }
    return "absent";
}

void Content(const std::string& libs) {
    const std::string files = g_dir + "/media", data = files + "/files" + kDataBelowFiles, stock = std::string("manifests/") + kStockSet;
    EXPECT(IsFile(data + "/" + stock));  // standin_cdn.py's installed/, put there by whoever runs this
    const std::string before = HashFile(data + "/" + stock);
    const Settings s = Headset("content", "good");
    StartOf(s);
    Work(s, 1);
    const std::vector<Pack> packs = StartOf(s);
    const std::string served = s.privateDir + "/served";
    InUse u = BuildInUse(packs, data, served, 12, 24);
    EXPECT(u.packs.size() == 5 && u.names.size() == 3);  // two are always there: the lobby poster and the update poster
    EXPECT(u.chassis);  // the cosmetics pack has the set of that name
    const auto read = [&](std::uint64_t type, std::uint64_t name) {
        const auto package = [&](std::uint32_t n) {
            const std::string key = std::string("packages/") + kStockSet + "_" + std::to_string(n);
            return u.data.count(key) != 0 ? u.data[key] : data + "/" + key;
        };
        return GameReads(u.data[stock], package, type, name);
    };
    EXPECT(read(1, 10) == "stock ten" && read(2, 5) == "stock five");
    // Christmas is there, but dormant: every entry it replaces still is what lies below it.
    EXPECT(read(1, 20) == "combat twenty" && read(3, 1) == "combat new" && read(4, maps::kLobbyLowspec) == "combat lobby");
    EXPECT(read(3, 2) == "xmas new");  // a new entry: nothing asks for it outside the Christmas lobby
    EXPECT(u.christmas.from == "12-01" && u.christmas.to == "01-07" && u.christmas.key.size() == 64);
    maps::Plan plan;
    EXPECT(maps::ReadPlan(u.christmas.plan, &plan) && plan.size() == 3);  // "with": combat is in use, so (3, 1) is one
    {   // the switch, as maps_quest.cpp makes it in the game's table
        evr_cdn::Bytes m;
        evr_combat::RawManifest r;
        EXPECT(evr_cdn::OpenManifestFile(Text(u.data[stock]), &m) && evr_combat::ReadRawManifest(m, &r));
        for (std::size_t i = 0; i < r.resources; ++i)
            for (const maps::Swap& w : plan)
                if (std::memcmp(r.res + 32 * i, &w.type, 16) == 0) {
                    std::memcpy(const_cast<std::uint8_t*>(r.res) + 32 * i + 16, w.christmas.place, 16);
                    std::memcpy(const_cast<std::uint8_t*>(r.info) + 40 * i + 16, w.christmas.info, 24);
                }
        const std::string dormant = u.data[stock], on = served + "/switched";
        evr::WriteFileAtomic(on, evr_cdn::MakeManifestFile(m));
        u.data[stock] = on;
        EXPECT(read(1, 20) == "xmas twenty" && read(3, 1) == "xmas over combat" && read(4, maps::kLobbyLowspec) == "xmas lobby");
        EXPECT(read(1, 10) == "stock ten" && read(7, 7) == "a model");
        u.data[stock] = dormant;
    }
    EXPECT(read(7, 7) == "a model");
    EXPECT(read(fp::kAndroid.descriptor_type, evr_cdn::kLobbyPoster).size() == 248);
    EXPECT(read(fp::kAndroid.payload_type, 0xabcde).size() > 1000);
    EXPECT(u.data.count("manifests/f1125a8b2192945f") == 1);  // content-other's own set, as it is
    EXPECT(u.side.count("season.xmas") == 0 && u.side.count("xmasfx.on") == 1);  // never the marker, only its effects
    EXPECT(u.side.size() == 9 && Text(u.side["decals.bin"]) == "decals of xmas");
    EXPECT(Text(u.side["evr_sight.bin"]) == "seen with combat" && u.side.count("evr_sight_movers.bin") == 0);
    EXPECT(Text(u.side["evr_sight_pieces.bin"]) == "combat's pieces");
    EXPECT(HashFile(data + "/" + stock) == before);

    std::vector<Pack> one;
    for (const Pack& p : packs)
        if (p.content == "xmas") one.push_back(p);
    u = BuildInUse(one, data, served, 1, 1);  // xmas alone
    EXPECT(!u.chassis);
    EXPECT(read(3, 1) == "absent" && read(3, 2) == "xmas new" && Text(u.side["evr_sight.bin"]) == "seen");
    std::vector<Pack> snow = packs;  // combat is removed, its pack is there for the snow: its rooms are not
    for (Pack& p : snow) p.part = p.content == "combat" ? Part::kEffects : Part::kAll;
    EXPECT(Text(BuildInUse(snow, data, served, 12, 24).side["evr_sight.bin"]) == "seen");
    EXPECT(BuildInUse(snow, data, served, 12, 24).side.count("evr_sight_pieces.bin") == 0);
    {   // the runtime's own tables: only with the very packs they were made for, and all of combat's
        std::vector<Pack> live = packs;
        for (Pack& p : live)
            if (p.content == "combat") p.sha256 = kSightCombat;
            else if (p.content == "xmas") p.sha256 = kSightChristmas;
        EXPECT(!BuildInUse(packs, data, served, 12, 24).ownSight && BuildInUse(live, data, served, 12, 24).ownSight);
        for (const Part part : {Part::kEffects, Part::kNoLobby}) {
            std::vector<Pack> less = live;
            for (Pack& p : less) p.part = p.content == "combat" ? part : Part::kAll;
            EXPECT(!BuildInUse(less, data, served, 12, 24).ownSight);
        }
        for (Pack& p : live)
            if (p.content == "xmas") p.sha256[0] = '0';
        EXPECT(!BuildInUse(live, data, served, 12, 24).ownSight);
        fullview::Sight wall, pieces;
        fullview::Movers movers;
        fullview::Blocks blocks;
        EXPECT(wall.Read(OwnSight("evr_sight.bin")) && wall.Pieces() == 950);
        EXPECT(pieces.Read(OwnSight("evr_sight_pieces.bin")) && pieces.Pieces() == 974);
        EXPECT(movers.Read(OwnSight("evr_sight_movers.bin")) && movers.Parts() == 82);
        EXPECT(blocks.Read(OwnSight("evr_sight_blocks.bin")) && blocks.Count() == 2030);
        EXPECT(OwnSight("evr_sight_plain_movers.bin").empty() && OwnSight("decals.bin").empty());
    }
    // Without the lobby's section: Combat's own and what it changes elsewhere are there, the lobby is the game's.
    std::vector<Pack> section = packs;
    for (Pack& p : section) p.part = p.content == "combat" ? Part::kNoLobby : Part::kAll;
    u = BuildInUse(section, data, served, 12, 24);
    EXPECT(u.packs.size() == 5 && read(1, 20) == "combat twenty" && read(3, 1) == "combat new" && read(4, maps::kLobbyLowspec) == "stock lobby");
    EXPECT(Text(u.side["evr_sight.bin"]) == "seen" && maps::ReadPlan(u.christmas.plan, &plan) && plan.size() == 2);  // the walls closed
    section.erase(std::remove_if(section.begin(), section.end(), [](const Pack& p) { return p.content == "xmas"; }), section.end());
    u = BuildInUse(section, data, served, 6, 1);
    EXPECT(read(1, 20) == "combat twenty" && read(4, maps::kLobbyLowspec) == "stock lobby" && u.christmas.plan.empty());
    InUse none = BuildInUse(one, g_dir + "/nowhere", served, 1, 1);  // no installed set
    EXPECT(none.packs.empty() && none.data.empty() && none.side.empty());
    ::truncate((one[0].dir + "/data/rad15/android/packages/48037dc70b0ecab2_1").c_str(), 3);
    none = BuildInUse(one, data, served, 1, 1);  // a file cut short: all of the pack is off
    EXPECT(none.packs.empty() && none.side.empty() && none.names.size() == 2);

    EXPECT(none.christmas.plan.empty());

    u = BuildInUse(packs, data, served, 12, 24);  // xmas is damaged: combat, other, posters, cosmetics
    EXPECT(u.packs.size() == 4 && read(1, 20) == "combat twenty" && read(3, 1) == "combat new");

    // The friends panel's pictures (friends_package.h): in the game's data only when asked for, every slot, read as one.
    EXPECT(!u.friends);
    const nevr_friends_canvas::Pictures pictures = nevr_friends_canvas::StandardPictures();
    const std::uint64_t payload = nevr_friends_package::kAndroid.payload_type;
    EXPECT(read(payload, pictures.rows[4][2]) == "absent");
    u = BuildInUse(packs, data, served, 12, 24, true);
    EXPECT(u.friends && u.packs.size() == 4 && read(1, 20) == "combat twenty" && read(1, 10) == "stock ten");
    for (const auto& row : pictures.rows)
        for (const std::uint64_t name : row) EXPECT(read(payload, name).size() == 16 * 16 * 16);
    none = BuildInUse({}, g_dir + "/nowhere", served, 1, 1, true);
    EXPECT(!none.friends);

    // The opens.
    void* game = ::dlopen((libs + "/libr15.so").c_str(), RTLD_NOW);
    void* vr = ::dlopen((libs + "/libvrapi.so").c_str(), RTLD_NOW);
    EXPECT(game != nullptr && vr != nullptr);
    if (game == nullptr || vr == nullptr) return;
    const auto open = reinterpret_cast<int (*)(const char*)>(::dlsym(game, "in_open"));
    const auto write = reinterpret_cast<int (*)(const char*)>(::dlsym(game, "in_open_write"));
    const auto size = reinterpret_cast<long (*)(const char*)>(::dlsym(vr, "in_stat"));
    const auto access = reinterpret_cast<int (*)(const char*)>(::dlsym(vr, "in_access"));
    const auto fopen = reinterpret_cast<int (*)(const char*)>(::dlsym(vr, "in_fopen"));
    const auto text = [&](const std::string& path) {
        char b[64] = {};
        const int fd = open(path.c_str());
        if (fd < 0) return std::string("none");
        const ssize_t n = ::read(fd, b, sizeof b);
        ::close(fd);
        return std::string(b, n > 0 ? static_cast<std::size_t>(n) : 0);
    };
    const std::string afk = files + "/files/afk", decals = afk + "/decals.bin", marker = afk + "/season.xmas", set = data + "/" + stock;
    MakeFolders(afk);
    EXPECT(text(decals) == "none");
    ResetRedirectForTests();
    EXPECT(HookGameOpens());
    EXPECT(HookRuntimeOpens() == 1 && HookRuntimeOpens() == 1);
    u.side["season.xmas"] = u.side["decals.bin"];
    const std::string merged = Text(u.data[stock]).substr(0, 64), installed = Text(set).substr(0, 64);
    std::thread late([&] {  // the game asks before the packs are read: it waits
        ::usleep(300000);
        SetInUse(u);
    });
    const auto start = std::chrono::steady_clock::now();
    EXPECT(text(files + "/files/_data//5932408047/rad15/android/" + stock) == merged && merged != installed);
    EXPECT(std::chrono::steady_clock::now() - start > std::chrono::milliseconds(250));
    late.join();
    EXPECT(Served().manifest && Served().served == 1);
    EXPECT(size(set.c_str()) == static_cast<long>(Text(u.data[stock]).size()));
    EXPECT(text(data + "/packages/48037dc70b0ecab2_0") == Text(data + "/packages/48037dc70b0ecab2_0").substr(0, 64));
    EXPECT(text(decals) == "decals of combat" && fopen(decals.c_str()) == 1);
    EXPECT(access(marker.c_str()) == 0);
    evr::WriteFileAtomic(afk + "/season.hall", "");
    EXPECT(access(marker.c_str()) != 0);  // never a second season
    evr::WriteFileAtomic(decals, "the player's");
    EXPECT(text(decals) == "the player's");
    const int fd = write((afk + "/new.bin").c_str());
    EXPECT(fd >= 0 && IsFile(afk + "/new.bin"));
    ::close(fd);
    EXPECT(text("/nonexistent") == "none");
    ResetRedirectForTests();
    SetWaitForTests(100);
    EXPECT(text(set) == installed && !SetInUse(u) && text(set) == installed);  // too late: the installed data for the whole run
    ResetRedirectForTests();
    SetInUse(u);
    Refuse();
    EXPECT(text(set) == installed);
    // The packs are ready but the runtime is not: the game's first look at a manifest waits for it, nothing else does.
    const auto ms = [&](const std::string& p, const std::string& want) {
        const auto from = std::chrono::steady_clock::now();
        EXPECT(text(p) == want);
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    };
    ResetRedirectForTests();
    SetInUse(u);
    ExpectSetup();
    EXPECT(ms("/nonexistent", "none") < 100);
    std::thread setup([] {
        ::usleep(300000);
        SetupDone();
    });
    EXPECT(ms(set, merged) > 250);
    setup.join();
    EXPECT(ms(set, merged) < 100);
    ResetRedirectForTests();
    SetInUse(u);
    SetWaitForTests(100);
    ExpectSetup();
    EXPECT(ms(set, merged) >= 100 && ms(set, merged) < 100);  // never done: it goes on, and only once
    SetupDone();
}

void Serve(const Registered& r, const std::string& in, std::string* out) {
    const void* p = nullptr;
    std::uint64_t n = 0;
    if (r.fn(in.data(), in.size(), &p, &n, r.user)) out->assign(static_cast<const char*>(p), n);
}

void Textures(const char* real) {
    const Settings s = Headset("content", "good");
    const std::vector<Pack> packs = StartOf(s);
    const std::uint64_t poster = evr_cdn::kLobbyPoster, payload = fp::kAndroid.payload_type;
    const auto last = [&](std::uint64_t type, std::uint64_t name) {  // the registry runs them in order: the last one shows
        std::string out = "not served";
        for (const Registered& r : g_registered)
            if (r.type == type && r.name == name) Serve(r, "stock", &out);
        return out;
    };
    PackCounts n = ServePacks({}, g_dir);
    EXPECT(n.textures == 0 && last(payload, poster).size() == 64 * 32 * 16 && last(fp::kAndroid.descriptor_type, poster).size() == 248);
    g_registered.clear();
    n = ServePacks(packs, g_dir);
    EXPECT(n.textures == 4 && n.items == 1 && n.fixes == 1 && n.christmas == 1);
    EXPECT(last(payload, poster) == std::string(4096, 'P') && last(payload, 0xabcde) == std::string(2048, 'p'));
    EXPECT(g_sources.size() == 1 && g_sources.begin()->second == "Test Item");
    for (const std::uint64_t list : {evr_cdn::kRewardItemName, evr_cdn::kRewardItemNameLowspec})
        EXPECT(std::count_if(g_registered.begin(), g_registered.end(), [&](const Registered& r) {
                   return r.type == evr_cdn::kRewardItemType && r.name == list;
               }) == 1);  // which of the two a headset reads depends on its spec
    if (real != nullptr) {
        const std::string list = Text(std::string(real) + "/quest_items.bin");
        std::string out;
        for (const Registered& r : g_registered)
            if (r.type == evr_cdn::kRewardItemType) Serve(r, list, &out);
        EXPECT(list.size() > 600000 && out.size() >= list.size() + 664);
        EXPECT(out.find("rwd_booster_evr_test") != std::string::npos && out.find("Fixed") != std::string::npos);
        EXPECT(evr::Symbol64("Android", evr_cdn::kRewardItemClass) == 0x24cbfd54e9a7f2eaull);  // its type in the Quest's data
    }
    evr::g_christmas = true;
    EXPECT(last(payload, poster) == std::string(4096, 'X'));  // the Christmas lobby's
    evr::g_christmas = false;
    EXPECT(last(payload, poster) == std::string(4096, 'P'));  // and the next lobby without it
    for (const Pack& p : packs)  // a file gone after the start: the default shows
        if (p.path == "quest/dev/posters.zip") RemoveTree(p.dir + "/files");
    EXPECT(last(payload, poster).size() == 64 * 32 * 16);
}

void Terminal(const std::string& libs) {
    void* game = ::dlopen((libs + "/libr15.so").c_str(), RTLD_NOW);
    if (game == nullptr) return Check(false, "Terminal: no stand-in");
    void* const at[] = {::dlsym(game, "in_status"),
                        ::dlsym(game, "_ZN10NRadEngine11CCanvasUICS7SetTextENS_18SCompactPoolHandleENS_9CSymbol64EPKc"),
                        ::dlsym(game, "in_send"), ::dlsym(game, "in_find")};
    const auto find = reinterpret_cast<void (*)(std::uint64_t, std::uint64_t)>(at[3]);
    const int* finds = static_cast<const int*>(::dlsym(game, "g_finds"));
    const auto set = reinterpret_cast<void (*)(std::uint64_t, std::uint64_t, std::uint64_t, const char*)>(::dlsym(game, "in_text"));
    const auto status = reinterpret_cast<std::uint64_t (*)(std::uint64_t, std::uint8_t*)>(at[0]);
    const char* text = static_cast<const char*>(::dlsym(game, "g_text"));
    const int* texts = static_cast<const int*>(::dlsym(game, "g_texts"));
    const int* sends = static_cast<const int*>(::dlsym(game, "g_sends"));
    const auto* sent = static_cast<const std::uint64_t*>(::dlsym(game, "g_sent"));
    EXPECT(HookTerminal(at) == 2);
    // A canvas system as SetText walks it: two canvases, handle 1 -> dense 1.
    std::vector<std::uint64_t> space(0x100, 0), system(0x40, 0), pool(0xb8 * 2 / 8, 0);
    std::vector<std::uint16_t> slots(16, 0);
    const auto addr = [](const auto& v) { return reinterpret_cast<std::uint64_t>(v.data()); };
    slots[2] = 1;
    pool[(0xb8 + 0xb0) / 8] = 0x1234;
    system[0] = 0x5678;
    system[0x80 / 8] = addr(space);
    system[0xc8 / 8] = addr(slots);
    system[0xf8 / 8] = addr(pool);
    space[0x58 / 8] = 99;
    const std::uint64_t item = evr_cdn::kTerminalHeaderItem;
    const std::uint64_t press[5] = {0x052C36430F4094CDull, 99, 0, 5, 0}, other[5] = {42, 99, 0, 5, 0};
    const auto event = [](const std::uint64_t* e) { return reinterpret_cast<std::uint64_t>(e); };
    const auto frame = [] {
        ::usleep(260000);
        TerminalFrame();
    };
    std::uint8_t flags[8];
    frame();
    set(addr(system), 0x70001, item, "PUBLIC MATCH");
    EXPECT(std::strcmp(text, "PUBLIC MATCH") == 0 && AllowEvent(addr(space), event(press)));
    find(1, 2);
    EXPECT(*finds == 1);  // nothing downloads: a search goes through
    evr_cdn::Progress p;
    p.phase = evr_cdn::Phase::Downloading;
    p.done = 42, p.total = 100, p.file = 1, p.files = 1;
    SetProgressForTests(p);
    frame();
    EXPECT(std::strcmp(text, "DOWNLOADING 42%") == 0);
    EXPECT(status(0, flags) == 77 && std::memcmp(flags, evr_cdn::DecodeStatus(evr_cdn::kGreyStatus).b, 8) == 0);
    find(1, 2);
    EXPECT(*finds == 1);  // held
    EXPECT(!AllowEvent(addr(space), event(press)) && AllowEvent(addr(space), event(other)) && AllowEvent(addr(slots), event(press)));
    set(addr(system), 0x70001, item, "PUBLIC MATCH");
    EXPECT(std::strcmp(text, "DOWNLOADING 42%") == 0);
    set(addr(system), 0x70001, 7, "Matchmaking Lockout");
    EXPECT(std::strcmp(text, "DOWNLOADING 42%") == 0);
    set(addr(system), 0x70001, item, "SOCIAL");
    EXPECT(std::strcmp(text, "SOCIAL") == 0);
    SetProgressForTests({});
    frame();
    EXPECT(std::strcmp(text, "PUBLIC MATCH") == 0 && *sends == 2 && sent[0] == evr_cdn::kCanceled && sent[1] == evr_cdn::kRedraw);
    status(0, flags);
    EXPECT(flags[2] == 1 && AllowEvent(addr(space), event(press)));
    find(1, 2);
    EXPECT(*finds == 2);
    // The storage is too full for a download: said, and nothing is held.
    evr_cdn::Progress full;
    full.shortBytes = 1166ull << 20;
    SetProgressForTests(full);
    frame();
    EXPECT(std::strcmp(text, "STORAGE FULL: FREE 2 GB") == 0 && *sends == 2);
    set(addr(system), 0x70001, item, "PUBLIC MATCH");
    EXPECT(std::strcmp(text, "STORAGE FULL: FREE 2 GB") == 0);
    set(addr(system), 0x70001, 7, "Matchmaking Lockout");
    EXPECT(std::strcmp(text, "Matchmaking Lockout") == 0);
    status(0, flags);
    find(1, 2);
    EXPECT(flags[2] == 1 && AllowEvent(addr(space), event(press)) && *finds == 3);
    SetProgressForTests({});
    frame();
    EXPECT(std::strcmp(text, "PUBLIC MATCH") == 0 && *sends == 2);
    // Someone leaves the party: the line about them goes, once, and the scripts are asked to write what still holds.
    static std::vector<std::pair<std::uint64_t, std::string>> written;
    evr::quest::uitext::Targets t;
    t.setText = [](void*, std::uint64_t, std::uint64_t i, const char* s) -> std::uint32_t { return written.emplace_back(i, s), 1; };
    evr::quest::uitext::InstallAt(t);
    const auto said = [&](std::uint64_t i, const char* s) { evr::quest::uitext::SawText(addr(system), 0x70001, i, s); };
    said(7, "Party Member Needs Combat");
    said(8, "Party Member In Match");
    said(8, "PLAY");  // the game took this one off itself
    said(9, "Matchmaking Lockout");
    frame();
    EXPECT(written.empty() && *sends == 2);
    evr_cdn::g_partySmaller = true;
    frame();
    EXPECT(written.size() == 1 && written[0].first == 7 && written[0].second.empty() && *sends == 3);
    evr_cdn::g_partySmaller = true;
    frame();
    EXPECT(written.size() == 1 && *sends == 3);
    said(7, "Party Member Needs Combat");
    // The level has gone: its canvas is another one's now, so it is not written.
    pool[(0xb8 + 0xb0) / 8] = 0x9999;
    const int before = *texts;
    SetProgressForTests(p);
    frame();
    EXPECT(*texts == before);
    evr_cdn::g_partySmaller = true;
    frame();
    EXPECT(written.size() == 1);
    find(1, 2);
    EXPECT(*finds == 4);  // no terminal here: a search is not held
    SetProgressForTests({});
    frame();
}

/// The shipped add-on as a pack over the stock manifest, both real; the package file is only as long as it must be.
void Real(const std::string& real) {
    const std::string data = g_dir + "/real/files" + kDataBelowFiles, pack = g_dir + "/real/pack", in = pack + "/data/rad15/android";
    for (const std::string& d : {data + "/manifests", in + "/manifests", in + "/packages"}) MakeFolders(d);
    const std::string stock = Text(real + "/base_48037dc70b0ecab2"), addon = Text(real + "/addon_48037dc70b0ecab2");
    evr::WriteFileAtomic(data + "/manifests/48037dc70b0ecab2", stock);
    evr::WriteFileAtomic(in + "/manifests/48037dc70b0ecab2", addon);
    evr_cdn::Bytes m, merged;
    std::uint64_t size = 0;
    EXPECT(evr_cdn::OpenManifestFile(addon, &m) && evr_cdn::PackageSize(m, 1, &size));
    const std::string package = in + "/packages/48037dc70b0ecab2_1", any(64, 'a');
    evr::WriteFileAtomic(package, "");
    ::truncate(package.c_str(), static_cast<off_t>(size));
    nlohmann::json j{{"format", 1}, {"id", "combat"}};
    j["base_manifest_sha256"][kStockSet] = HashFile(data + "/manifests/48037dc70b0ecab2");
    j["files"]["data/rad15/android/manifests/48037dc70b0ecab2"] = {{"sha256", any}, {"size", addon.size()}};
    j["files"]["data/rad15/android/packages/48037dc70b0ecab2_1"] = {{"sha256", any}, {"size", size}};
    evr::WriteFileAtomic(pack + "/pack.json", j.dump());
    const auto start = std::chrono::steady_clock::now();
    InUse u = BuildInUse({{"quest/dev/content-combat.zip", any, pack, "combat"}}, data, g_dir + "/real/served", 12, 24);
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT(u.packs.size() == 1);
    EXPECT(evr_cdn::OpenManifestFile(Text(u.data["manifests/48037dc70b0ecab2"]), &merged));
    evr_combat::RawManifest r;
    EXPECT(evr_combat::ReadRawManifest(merged, &r) && r.packages == 3 && r.resources == 54397 + 2);  // and the names set
    std::printf("     the merge of the real manifests took %.2f s here\n", t);
}

/// The packs as they will be uploaded, from <url>/manifest.json: downloaded, unpacked and merged over `data`, in `dir`.
/// The merged manifests stay in <dir>/served for whoever compares them (tools/quest_packs/compare_merged.py).
int RealPacks(const std::string& url, const std::string& dir, const std::string& data) {
    Settings s;
    s.dir = dir + "/EVR/cdn";
    s.privateDir = dir + "/data/cdn";
    s.channel = "beta";
    s.manifest = url + "/manifest.json";
    s.url = url + "/";
    s.bytesPerSecond = 1ull << 30;
    s.spare = 0;
    const auto clock = [] { return std::chrono::steady_clock::now(); };
    const auto since = [&](auto t) { return std::chrono::duration<double>(clock() - t).count(); };
    auto t = clock();
    Prepare(s);
    Work(s, 1);
    std::printf("downloaded, checked and unpacked in %.1f s\n", since(t));
    ReleaseForTests();
    Prepare(s);
    ReleaseForTests();
    t = clock();
    const std::vector<Pack> packs = Prepare(s);
    const double prepare = since(t);
    for (const char* only : {"combat", "xmas", "", "nolobby"}) {
        const bool noLobby = std::strcmp(only, "nolobby") == 0;
        std::vector<Pack> use;
        for (const Pack& p : packs)
            if (*only == 0 || noLobby || p.content == only) use.push_back(p);
        for (Pack& p : use)
            if (noLobby && p.content == "combat") p.part = Part::kNoLobby;
        t = clock();
        const InUse u = BuildInUse(use, data, dir + "/served/" + (*only ? only : "all"), 12, 24);
        std::printf("%s: merged in %.2f s (Prepare %.2f s)\n", *only ? only : "all", since(t), prepare);
        Check(u.packs.size() == use.size() && !use.empty(), std::string("RealPacks: ") + (*only ? only : "all") + ": every pack is in use");
    }
    return g_failed;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 5 && std::strcmp(argv[1], "--packs") == 0) return RealPacks(argv[2], argv[3], argv[4]);
    if (argc == 2 && std::strcmp(argv[1], "--symbols") == 0) {
        std::printf("%016llx %016llx", static_cast<unsigned long long>(evr_cdn::kCosmeticItemType),
                    static_cast<unsigned long long>(evr_cdn::kStockFixType));
        return 0;
    }
    if (argc == 4 && std::strcmp(argv[1], "--own") == 0) {
        Settings s;
        s.dir = argv[2];
        s.privateDir = argv[3];
        Prepare(s);
        return Owner() ? 1 : 0;
    }
    if (argc < 4) {
        std::printf("usage: see the top of cdn_test.cpp\n");
        return 2;
    }
    g_url = argv[1];
    g_dir = argv[2];
    MakeFolders(g_dir + "/data");
    evr::SetDataDir(g_dir + "/data");
    const std::string libs = argv[3];
    const char* real = argc > 4 ? argv[4] : nullptr;
    Good();
    Dropped();
    AheadOfTheServer();
    Bad();
    Backup();
    Disk(argc > 5 ? argv[5] : nullptr);
    SpeedAndOwner(argv[0]);
    Starts();
    RemoveCombat();
    RemoveLobbyCombat();
    EmptySwitch();
    HiddenEffects();
    SpeedSwitches();
    Content(libs);
    Textures(real);
    Terminal(libs);
    if (real != nullptr) Real(real);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed;
}
