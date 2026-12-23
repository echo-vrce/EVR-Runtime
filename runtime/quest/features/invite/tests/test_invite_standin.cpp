// The invite feature end to end against a stand-in Atlas on 127.0.0.1 inside this process (the container runs with
// --network none), through the real evr::Http, and a stand-in for the game's join (a fake CR15Game and a stand-in
// BeginMultiplayer that consumes the staged id the way 0x1201d88 does). Tests run in order and share state.
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "evr/actors.h"
#include "evr/events.h"
#include "evr/symbol.h"
#include "features/actors/actors_quest.h"
#include "features/invite/invite_quest.h"
#include "features/uitext/uitext_quest.h"
#include "menu/invite_texts.h"

namespace iv = evr::quest::invite;

namespace {
bool SendToMenu(std::uint64_t space, const void* event);
bool HomeLoaded();
std::uint64_t HomeSpace() {
    static std::uint64_t space[16];
    space[0x58 / 8] = 77;  // its id
    return reinterpret_cast<std::uint64_t>(space);
}
}  // namespace
// features/actors, as this feature uses it.
namespace evr {
void OnComponentEvent(EventListener) {}
int ActorIndex(std::uint64_t, std::uint64_t actor) { return actor == 0x05ce113632359ce3ULL ? 12 : -1; }
bool SendComponentEvent(std::uint64_t space, const void* event) { return SendToMenu(space, event); }
}  // namespace evr
namespace evr::quest::actors {
std::uint64_t FindSpace(std::uint64_t actor) { return HomeLoaded() && actor == 0x05ce113632359ce3ULL ? HomeSpace() : 0; }
}  // namespace evr::quest::actors

namespace {

struct Seen {
    std::string method, path, auth, body;
};

class StandIn {
  public:
    StandIn() {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a);
        socklen_t n = sizeof a;
        getsockname(fd_, reinterpret_cast<sockaddr*>(&a), &n);
        port_ = ntohs(a.sin_port);
        listen(fd_, 16);
        std::thread([this] { Loop(); }).detach();
    }
    std::string Base() const { return "http://127.0.0.1:" + std::to_string(port_); }
    std::vector<Seen> Take() {
        std::lock_guard<std::mutex> l(m_);
        std::vector<Seen> out;
        out.swap(seen_);
        return out;
    }

  private:
    void Loop() {
        for (;;) {
            const int c = accept(fd_, nullptr, nullptr);
            if (c < 0) return;
            std::string req;
            char buf[4096];
            std::size_t need = std::string::npos;
            for (;;) {
                const ssize_t k = read(c, buf, sizeof buf);
                if (k <= 0) break;
                req.append(buf, static_cast<std::size_t>(k));
                const std::size_t he = req.find("\r\n\r\n");
                if (he != std::string::npos && need == std::string::npos) {
                    std::size_t len = 0;
                    const std::size_t cl = req.find("ontent-Length: ");
                    const std::size_t cl2 = req.find("ontent-length: ");
                    const std::size_t at = cl != std::string::npos ? cl : cl2;
                    if (at != std::string::npos && at < he) len = std::stoul(req.substr(at + 15));
                    need = he + 4 + len;
                }
                if (need != std::string::npos && req.size() >= need) break;
            }
            Seen s;
            s.method = req.substr(0, req.find(' '));
            const std::size_t p0 = req.find(' ') + 1;
            s.path = req.substr(p0, req.find(' ', p0) - p0);
            for (const char* h : {"Authorization: ", "authorization: "}) {
                const std::size_t ah = req.find(h);
                if (ah != std::string::npos) s.auth = req.substr(ah + 15, req.find("\r\n", ah) - ah - 15);
            }
            s.body = req.substr(req.find("\r\n\r\n") + 4);
            std::string body = "{}";
            if (s.path.find("invite/create") != std::string::npos)
                body = R"({"code":"Q7X2","match_id":"e4fc4864-c557-4de4-a471-ffe0eddabb55","expires_at":"2026-12-20T09:00:00Z"})";
            else if (s.path.find("invite/resolve") != std::string::npos)
                body = R"({"match_id":"11223344-5566-7788-99aa-bbccddeeff00.n1","mode":"social","level":"lobby"})";
            else if (s.path.find("invite/regions") != std::string::npos)
                body = R"([{"code":"uswest-1","location":"US West"}])";
            {
                std::lock_guard<std::mutex> l(m_);
                seen_.push_back(s);
            }
            const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                                     std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            (void)!write(c, resp.data(), resp.size());
            close(c);
        }
    }
    int fd_ = -1, port_ = 0;
    std::mutex m_;
    std::vector<Seen> seen_;
};

StandIn& Server() {
    static StandIn* s = new StandIn;
    return *s;
}

std::vector<std::uint8_t> g_game(0x8600, 0);
const std::uint8_t g_nil[16] = {};
std::atomic<int> g_begins{0};
std::uint8_t g_consumed[16];

extern "C" __attribute__((noinline)) void iv_standin_begin(void* game) {
    auto* g = static_cast<std::uint8_t*>(game);
    ++g_begins;
    std::memcpy(g_consumed, g + iv::route::kLobbyId, 16);
    std::memset(g + iv::route::kLobbyId, 0, 16);  // 0x1202198: the id is cleared after the call
}

// The menu: whether the home page is loaded, and whether its PLAY makes the game begin multiplayer.
bool g_home = false, g_playWorks = true;
std::vector<std::uint64_t> g_event;

evr::HttpReply RealHttp(const char* m, const std::string& u, const std::string& b, const std::string& p, std::size_t mx) {
    return evr::Http(m, u, b, p, mx);
}

void Click(const std::string& line) { iv::OnMetricLog(reinterpret_cast<std::uint64_t>(line.data()), line.size()); }

const std::string kCreate =
    R"({"panel_type":"deep_linking","panel_name":"create_game_review_settings","event_name":"create_invite",)"
    R"("event_detail":{"game_type":"Lobby","Password":"","Server_region":"US WEST","Expires_after":"3 HOURS"}})";
std::string CreateLine(const std::string& gameType) {
    std::string line = kCreate;
    return line.replace(line.find("Lobby"), 5, gameType);
}
const std::string kJoin =
    R"({"panel_type":"deep_linking","panel_name":"join_via_code","event_name":"join","join_code":"Q7X2"})";

iv::Targets Join() {
    iv::Targets t;
    t.begin = reinterpret_cast<void*>(&iv_standin_begin);
    t.nil = g_nil;
    return t;
}

}  // namespace

TEST(InviteStandIn, StageASendsNothing) {
    iv::SetTokenSource([] { return std::string("test-token-1"); });
    iv::InstallAt(Join(), false, Server().Base(), RealHttp);
    Click(kCreate);
    Click(kJoin);
    iv::WaitIdleForTest();
    usleep(200000);
    EXPECT_EQ(Server().Take().size(), 0u);
    EXPECT_EQ(iv::RequestsForTest(), 0);
}

TEST(InviteStandIn, SwitchWithoutAddressSendsNothing) {
    iv::InstallAt(Join(), true, "", RealHttp);
    Click(kCreate);
    iv::WaitIdleForTest();
    usleep(200000);
    EXPECT_EQ(Server().Take().size(), 0u);
    EXPECT_EQ(iv::RequestsForTest(), 0);
}

TEST(InviteStandIn, AddressWithoutTokenSendsNothing) {
    iv::SetTokenSource(nullptr);
    iv::InstallAt(Join(), true, Server().Base(), RealHttp);
    Click(kCreate);
    iv::WaitIdleForTest();
    usleep(200000);
    EXPECT_EQ(Server().Take().size(), 0u);
}

TEST(InviteStandIn, CreateSendsRegionsThenCreate) {
    iv::SetTokenSource([] { return std::string("test-token-1"); });
    Click(kCreate);
    iv::WaitIdleForTest();
    const std::vector<Seen> s = Server().Take();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].path, "/v2/rpc/invite/regions?unwrap");
    EXPECT_EQ(s[1].method, "POST");
    EXPECT_EQ(s[1].path, "/v2/rpc/invite/create?unwrap");
    EXPECT_EQ(s[1].auth, "Bearer test-token-1");
    EXPECT_NE(s[1].body.find(R"("region":"uswest-1")"), std::string::npos);
    EXPECT_NE(s[1].body.find(R"("expires_s":10800)"), std::string::npos);
    const evr_invite::Result r = evr_invite::Last();
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.code, "Q7X2");
}

// Every match type of the wizard: Atlas is asked for that match, and JOIN goes into the match Atlas made.
TEST(InviteStandIn, EveryMatchTypeIsCreatedAsChosenAndJoined) {
    const struct { const char *text, *experience, *map, *ai; } kAll[] = {
        {"Lobby", "social", "", ""},
        {"Arena / Standard", "arena", "", ""},
        {"Arena / AI Teammates / BEGINNER", "arena", "", "beginner"},
        {"Arena / AI Teammates / INTERMEDIATE", "arena", "", "intermediate"},
        {"Arena / AI Teammates / ADVANCED", "arena", "", "advanced"},
        {"Arena / AI Teammates / EXPERT", "arena", "", "expert"},
        {"Arena / AI Teammates / MASTER", "arena", "", "master"},
        {"Combat / Random", "combat", "", ""},
        {"Combat / Capture Point / Dyson", "combat", "mpl_combat_dyson", ""},
        {"Combat / Capture Point / Combustion", "combat", "mpl_combat_combustion", ""},
        {"Combat / Payload / Fission", "combat", "mpl_combat_fission", ""},
        {"Combat / Payload / Surge", "combat", "mpl_combat_gauss", ""},
    };
    for (const auto& c : kAll) {
        Click(CreateLine(c.text));
        iv::WaitIdleForTest();
        const std::vector<Seen> s = Server().Take();
        ASSERT_EQ(s.size(), 2u) << c.text;
        const auto field = [&](const char* key, const std::string& value) {
            const std::string want = "\"" + std::string(key) + "\":\"" + value + "\"";
            if (value.empty()) EXPECT_EQ(s[1].body.find("\"" + std::string(key) + "\""), std::string::npos) << s[1].body;
            else EXPECT_NE(s[1].body.find(want), std::string::npos) << c.text << " sent " << s[1].body;
        };
        field("experience", c.experience);
        field("map", c.map);
        field("ai", c.ai);
        const int before = g_begins;
        Click(R"({"panel_type":"deep_linking","panel_name":"create_game_summary","event_name":"join","event_detail":{}})");
        iv::OnFrame(g_game.data());
        EXPECT_EQ(g_begins, before + 1) << c.text;
        const std::uint8_t id[4] = {0x64, 0x48, 0xfc, 0xe4};  // e4fc4864-..., the created match
        EXPECT_EQ(std::memcmp(g_consumed, id, 4), 0) << c.text;
    }
}

TEST(InviteStandIn, RegenerateMakesTheSameMatchAgain) {
    Click(CreateLine("Combat / Payload / Surge"));
    iv::WaitIdleForTest();
    Server().Take();
    Click(R"({"panel_type":"deep_linking","panel_name":"current_code","event_name":"regenerate_code"})");
    iv::WaitIdleForTest();
    const std::vector<Seen> s = Server().Take();
    ASSERT_EQ(s.size(), 3u);  // revoke, regions, create
    EXPECT_NE(s[2].body.find(R"("map":"mpl_combat_gauss")"), std::string::npos) << s[2].body;
}

TEST(InviteStandIn, AnUnreadableTypeMakesNoLobby) {
    Click(CreateLine("Something new"));
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 0u);
    EXPECT_EQ(evr_invite::Last().error, "unknown match type");
    Click(kCreate);  // the tests below read the lobby's code
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 2u);
}

TEST(InviteStandIn, TheSummaryPageShowsTheCode) {  // after a create: "<notset>" in the code's item becomes the code
    const auto last = evr_invite::Last();
    ASSERT_TRUE(last.ok);
    const char* t = iv::FilterText(evr_invite::kCodeItem, "<notset>");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(std::string(t), last.code);
    EXPECT_EQ(iv::FilterText(evr_invite::kCodeItem, "WXYZ"), nullptr);
    EXPECT_EQ(iv::FilterText(5, "<notset>"), nullptr);
}

TEST(InviteStandIn, JoinCodeResolvesStagesAndBegins) {
    const int begun = g_begins;
    Click(kJoin);
    iv::WaitIdleForTest();
    const std::vector<Seen> s = Server().Take();
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].path, "/v2/rpc/invite/resolve?unwrap");
    EXPECT_EQ(s[0].body, R"({"code":"Q7X2"})");
    iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins.load(), begun + 1);
    const std::uint8_t want[16] = {0x44, 0x33, 0x22, 0x11, 0x66, 0x55, 0x88, 0x77,
                                   0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00};
    EXPECT_EQ(std::memcmp(g_consumed, want, 16), 0);
    EXPECT_EQ(g_game[iv::route::kTeam], 0xFF);
    iv::OnFrame(g_game.data());  // nothing queued: no second begin
    EXPECT_EQ(g_begins.load(), begun + 1);
}

TEST(InviteStandIn, JoinRefusedWhileAnotherRouteIsPending) {
    const int begun = g_begins;
    g_game[iv::route::kGroupId] = 1;
    Click(kJoin);
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 1u);  // resolved, so a join is queued
    iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins.load(), begun);  // refused: the lobby-group route is pending
    EXPECT_EQ(g_game[iv::route::kLobbyId], 0);
    g_game[iv::route::kGroupId] = 0;
}

TEST(InviteStandIn, JoinWithoutTheGameFunctionStartsNothing) {
    const int begun = g_begins;
    iv::InstallAt(iv::Targets{}, true, Server().Base(), RealHttp);
    Click(kJoin);
    iv::WaitIdleForTest();
    Server().Take();
    iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins.load(), begun);
}

#include <fstream>

// Lane B14: one address for every feature. Without evr-invite-service the base is features/social's; with it, the file.
TEST(InviteStandIn, BaseFromSocialUnlessOwnFileExists) {
    const std::string root = "tmp/evrq-b14-invite-root";
    std::system(("rm -rf " + root + " && mkdir -p " + root).c_str());
    const char* from = "";
    iv::SetBaseSource(nullptr);
    EXPECT_EQ(iv::StageBAddress(root, &from), "");
    iv::SetBaseSource([] { return std::string("http://127.0.0.1:7"); });
    EXPECT_EQ(iv::StageBAddress(root, &from), "http://127.0.0.1:7");
    EXPECT_STREQ(from, "social");
    std::ofstream(root + "/evr-invite-service") << "http://127.0.0.1:9/\n";
    EXPECT_EQ(iv::StageBAddress(root, &from), "http://127.0.0.1:9");
    EXPECT_STREQ(from, "evr-invite-service");
    iv::SetBaseSource(nullptr);
}

// 0.10.6 (invite_pc.cpp Create -> evr_regions::NoteCreated): the sink is told once per answered create, made or refused.
TEST(InviteStandIn, CreatedSinkToldForMadeAndRefusedCreates) {
    std::atomic<int> told{0};
    iv::SetCreatedSink([&told] { ++told; });
    iv::SetTokenSource([] { return std::string("test-token-1"); });
    iv::InstallAt(Join(), true, Server().Base(), RealHttp);
    Click(kCreate);
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 2u);
    EXPECT_EQ(told.load(), 1);  // made
    iv::SetTokenSource(nullptr);
    Click(kCreate);
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 0u);
    EXPECT_FALSE(evr_invite::Last().ok);
    EXPECT_EQ(told.load(), 2);  // refused (nothing sent): the game opens the share page for it too
    iv::InstallAt(Join(), false, Server().Base(), RealHttp);
    Click(kCreate);
    iv::WaitIdleForTest();
    EXPECT_EQ(told.load(), 2);  // stage A runs no create
    iv::SetCreatedSink(nullptr);
}

namespace {
bool HomeLoaded() { return g_home; }
bool SendToMenu(std::uint64_t space, const void* event) {
    EXPECT_EQ(space, HomeSpace());
    const auto* w = static_cast<const std::uint64_t*>(event);
    g_event.assign(w, w + 5);
    if (g_playWorks) iv_standin_begin(g_game.data());  // the connecting page asks the game to begin, which takes the stage
    return true;
}
void QueueJoinByCode() {
    Click(kJoin);
    iv::WaitIdleForTest();
    ASSERT_EQ(Server().Take().size(), 1u);
}
}  // namespace

// The menu's own PLAY, so the player sees the stock connecting screen; the direct begin only when the menu did not take it.
TEST(InviteStandIn, JoinGoesThroughTheMenusPlay) {
    iv::SetTokenSource([] { return std::string("test-token-1"); });
    iv::InstallAt(Join(), true, Server().Base(), RealHttp);
    g_home = true;
    int before = g_begins;
    QueueJoinByCode();
    iv::OnFrame(g_game.data());
    const std::vector<std::uint64_t> want = {evr::Symbol64("evt_card_clicked"), 77, 0x0000FFFFFFFF000CULL,
                                             0x35ec861316abbb34ULL, ~0ull};
    EXPECT_EQ(g_event, want);
    EXPECT_EQ(g_begins, before + 1);
    EXPECT_EQ(g_consumed[0], 0x44);
    for (int i = 0; i < 100; ++i) iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins, before + 1);  // taken: no second begin

    g_playWorks = false;
    before = g_begins;
    QueueJoinByCode();
    for (int i = 0; i < 90; ++i) iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins, before);
    iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins, before + 1);
    for (int i = 0; i < 100; ++i) iv::OnFrame(g_game.data());
    EXPECT_EQ(g_begins, before + 1);
    g_home = false;
    g_playWorks = true;
}

// CREATE to the pages: the code, its expiry and the SHARE CODE page are written, and again when the page comes back.
TEST(InviteStandIn, ThePagesShowTheCodeAndKeepIt) {
    static std::map<std::uint64_t, std::string> shown;
    static int writes = 0;
    std::vector<std::uint8_t> game(0x2000, 0);
    const std::uint64_t spaces = 1;
    std::memcpy(&game[0x1f78], &spaces, 8);
    evr::quest::uitext::InstallAt({[](const void* g, std::uint64_t) { return const_cast<void*>(g); },
                                   [](void* handle, void* space, std::uint64_t, std::uint64_t) {
                                       std::memcpy(handle, &space, 8);
                                       std::memcpy(static_cast<std::uint8_t*>(handle) + 0x40, &space, 8);
                                   },
                                   [](void*, std::uint64_t, std::uint64_t item, const char* text) -> std::uint32_t {
                                       ++writes;
                                       shown[item] = text;
                                       return 1;
                                   }});
    iv::InstallAt(Join(), true, Server().Base(), RealHttp);
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) iv::OnFrame(g_game.data()), evr::quest::uitext::OnFrame(game.data());
    };
    Click(kCreate);
    iv::WaitIdleForTest();
    EXPECT_EQ(Server().Take().size(), 2u);
    frames(1);
    EXPECT_EQ(shown[evr_invite::kCodeItem], "Q7X2");
    EXPECT_EQ(shown[evr_invite::kButtonText], "SHARE CODE");
    EXPECT_EQ(shown[evr_invite::kExpiresItem].rfind("EXPIRES: ", 0), 0u);
    shown[evr_invite::kCodeItem] = "<notset>";  // the page is shown and resets its text
    frames(30);
    EXPECT_EQ(shown[evr_invite::kCodeItem], "Q7X2");
    const int settled = writes;
    frames(100);
    EXPECT_EQ(writes, settled);  // not for ever
}
