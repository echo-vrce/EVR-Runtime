// The FRIENDS panel's Quest half (panel_quest.cpp) with the shared panel code, over stand-ins of the game: a canvas with
// a vtable, the behaviour calls, the text writer, the registries. Order matters: the gate is asked once per process.
#include <gtest/gtest.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "evr/core.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "evr/ui_text.h"
#include "features/friends/astc_encode.h"
#include "features/friends/panel_quest.h"
#include "features/resources/resources_core.h"
#include "features/uitext/uitext_quest.h"
#include "friends/friends_canvas.h"
#include "friends/friends_layout.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_pack.h"
#include "logs/logs.h"
#include "social/social.h"

namespace fq = evr::quest::friends;
namespace np = nevr_friends_platform;

namespace {

constexpr std::uint64_t kPanelActor = 0x9E0BF5FE92ABA570ULL;

evr_social::Roster g_roster;
std::map<std::uint64_t, std::string> g_texts;  // what the panel's items show
int g_posts = 0;
std::map<std::uint64_t, std::array<float, 2>> g_places;
std::atomic<int> g_asked{0};

std::string g_base, g_token;  // the service; empty: no request is made
std::mutex g_httpMutex;       // the requests come from the panel's workers
std::vector<std::string> g_profileRequests;

struct Canvas {
    void** vtable = nullptr;
    std::uint32_t alive = 1;
};
std::uint32_t Valid(void* canvas, std::uint32_t pool) { return static_cast<Canvas*>(canvas)->alive && pool == 7; }
std::array<void*, 0x240 / 8> g_vtable{};
Canvas g_canvas, g_canvas2;
Canvas* g_shownCanvas = nullptr;

alignas(8) std::uint8_t g_behaviour[0x400], g_moved[0x400];
void* g_now = g_behaviour;  // where the game keeps the behaviour at the moment
std::uint64_t g_applied = 0, g_element = 0;
std::uint32_t ElementId(void*, std::uint32_t, std::uint64_t element) { return g_element = element, element == 0xdead ? ~0u : 3u; }
void* FindBehavior(void*, std::uint64_t type, const void* id) {
    std::uint64_t w[3];
    std::memcpy(w, id, sizeof w);
    EXPECT_EQ(w[0], (std::uint64_t{3} << 32) | 7);
    EXPECT_EQ(w[1], 0u);
    EXPECT_EQ(w[2], type);
    EXPECT_EQ(type, nevr_friends_canvas::kDynLoadTexture);
    return g_now;
}
void Apply(void* b, std::uint64_t texture) {
    EXPECT_EQ(b, g_now);
    g_applied = texture;
}

struct Registered {
    std::uint64_t type, name;
    std::uint32_t index;
    evr::ResourceTransform fn;
    void* user;
};
std::vector<Registered> g_transforms;

void Frame() {
    usleep(520 * 1000);  // the canvas is looked for twice a second, the roster read less often than every frame
    fq::OnPanelFrame();
}

struct Click {
    std::uint64_t names[4] = {1, kPanelActor, 2, 3};
    std::uint8_t table[0x100] = {}, space[0x400] = {};
    std::uint64_t event[5];
    Click(const char* symbol, const char* component, std::uint64_t sender)
        : event{evr::Symbol64(symbol), 0, sender, evr::Symbol64(component), ~0ull} {
        const std::uint64_t n = reinterpret_cast<std::uint64_t>(names), cap = 4, t = reinterpret_cast<std::uint64_t>(table);
        std::memcpy(table + 0x80, &n, 8);
        std::memcpy(table + 0xa8, &cap, 8);
        std::memcpy(space + 0x370, &t, 8);
    }
    void Send() { fq::OnComponentEvent(reinterpret_cast<std::uint64_t>(space), reinterpret_cast<std::uint64_t>(event)); }
};

std::string Text(const char* item) { return g_texts[evr::Symbol64(item)]; }
std::array<float, 2> Place(const char* item) { return g_places[evr::Symbol64(item)]; }

}  // namespace

namespace evr {
void OnComponentEvent(void (*)(std::uint64_t, std::uint64_t)) {}
bool SetActorEnabled(std::uint64_t, std::uint64_t, bool) { return true; }
int ActorIndex(std::uint64_t, std::uint64_t) { return -1; }
bool SendComponentEvent(std::uint64_t, const void*) { return false; }
UiTextResult PostUiText(std::uint64_t, std::uint64_t item, const std::string& text) {
    ++g_posts;
    g_texts[item] = text;
    return UiTextResult::Queued;
}
UiTextResult PostUiMove(std::uint64_t, std::uint64_t item, float x, float y) {
    g_places[item] = {x, y};
    return UiTextResult::Queued;
}
bool RegisterResourceTransform(std::uint64_t, std::uint64_t, ResourceTransform, void*, const char*) { return true; }
HttpReply Http(const char*, const std::string& url, const std::string&, const std::string& payload, std::size_t) {
    HttpReply r;
    if (url.find("/v2/rpc/player/profile") == std::string::npos) return r;
    std::lock_guard<std::mutex> lock(g_httpMutex);
    g_profileRequests.push_back(payload);
    r.ok = true;
    r.status = 200;
    r.body = R"({"stats":{"arena":{"Level":{"cnt":1,"op":"add","val":50},"ArenaWins":{"cnt":1132,"op":"add","val":751},)"
             R"("ArenaLosses":{"cnt":1132,"op":"add","val":381},"Goals":{"cnt":1132,"op":"add","val":1347}}}})";
    return r;
}
void Log(LogLevel, const char*, ...) {}
}  // namespace evr
namespace evr::quest::resources {
bool RegisterQuestTransform(uint64_t type, uint64_t name, uint32_t index, evr::ResourceTransform fn, void* user, const char*) {
    g_transforms.push_back({type, name, index, fn, user});
    return true;
}
}  // namespace evr::quest::resources
namespace evr::quest::uitext {
CanvasRef FindCanvas(std::uint64_t actor) { return actor == kPanelActor ? CanvasRef{g_shownCanvas, 7} : CanvasRef{}; }
}  // namespace evr::quest::uitext
namespace evr_social {
std::shared_ptr<const Roster> Friends() { return std::make_shared<Roster>(g_roster); }
std::string ServiceBase() { return g_base; }
std::string Token() { return g_token; }
void Remove(std::uint64_t) {}
void RefreshSoon() {}
std::uint64_t AccountId() { return 0; }
RpcReply CallRpc(const std::string& id, const std::string&) {
    RpcReply r;
    r.ok = true;
    if (id == "friends/recent") r.body = R"({"players":[{"id":"m1","name":"test_met","where":"match","state":"none"}]})";
    else if (id == "friends/request") ++g_asked, r.body = R"({"state":"sent"})";
    else r.ok = false;
    return r;
}
RpcReply InviteToParty(const std::string&) { return {}; }
const char* PartyInviteLabel(const RpcReply&) { return ""; }
}  // namespace evr_social

class Panel : public ::testing::Test {
 protected:
    static void SetUpTestSuite() {
        g_vtable[0x1d0 / 8] = reinterpret_cast<void*>(&Valid);
        g_canvas.vtable = g_canvas2.vtable = g_vtable.data();
        std::memset(g_behaviour, 1, sizeof g_behaviour);  // its customization system is there
        g_roster.friends_ = {{11, 0, "u1", "test_alpha", "", true}, {12, 0, "u2", "test_bravo", "", false}};
    }
};

TEST_F(Panel, ANothingWithoutThePictures) {
    g_shownCanvas = &g_canvas;
    fq::InstallPanelAt({&ElementId, &FindBehavior, &Apply});
    Frame();
    Click c("evt_friends_invite_btn_clicked", "play_btn", 0xFFFFFFFF0001ull);
    c.Send();
    EXPECT_EQ(g_posts, 0);
    EXPECT_EQ(g_applied, 0u);
}

TEST_F(Panel, BRowsAreWrittenOnceAndAgainForANewCanvas) {
    nevr_menu_friends_pack::MarkPackageAdded();
    Frame();
    EXPECT_EQ(Text("friend0_name"), "test_alpha");
    EXPECT_EQ(Text("friend0_status"), "ONLINE");
    EXPECT_EQ(Text("friend1_status"), "OFFLINE");
    const int posts = g_posts;
    Frame();
    EXPECT_NE(g_applied, 0u);  // the placeholder, once the pictures were asked for
    EXPECT_EQ(g_posts, posts);
    g_shownCanvas = &g_canvas2;  // the menu after a match
    g_texts.clear();
    Frame();
    EXPECT_EQ(Text("friend0_name"), "test_alpha");
    g_shownCanvas = nullptr;  // in a match
    const int before = g_posts;
    g_roster.friends_[0].name = "test_other";
    Frame();
    EXPECT_EQ(g_posts, before);
    g_shownCanvas = &g_canvas2;
    Frame();
    EXPECT_EQ(Text("friend0_name"), "test_other");
}

TEST_F(Panel, CShowRecentsAndBack) {
    EXPECT_EQ(Text("header_txt"), "FRIENDS");
    EXPECT_EQ(Place("page_recents")[1], nevr_friends_layout::kHidden);
    EXPECT_EQ(Text("band0_txt"), "ONLINE (1)");
    EXPECT_EQ(Place("band0_row")[1], nevr_friends_layout::kListTop);
    EXPECT_EQ(Place("friend0_row")[1], nevr_friends_layout::kListTop + nevr_friends_layout::kBandPitch);
    EXPECT_EQ(Place("friend2_row")[1], nevr_friends_layout::kHidden);
    Click show("evt_friends_invite_btn_clicked", "play_btn", 0xFFFFFFFF0001ull);
    show.Send();
    Frame();
    Frame();
    EXPECT_EQ(Text("header_txt"), "RECENT PLAYERS");
    EXPECT_EQ(Place("page_recents")[1], 0);
    EXPECT_EQ(Place("page_friends")[1], nevr_friends_layout::kHidden);
    EXPECT_EQ(Text("recent0_name"), "test_met");
    EXPECT_EQ(Text("recent0_addtxt"), "SEND REQUEST");
    Click hidden("evt_friend0_btn_clicked", "friend0_btn", 0xFFFFFFFF0001ull);  // not on screen: nothing opens
    const std::uint64_t was = hidden.event[0];
    hidden.Send();
    EXPECT_EQ(hidden.event[0], was);
    Click add("evt_recent0_add_clicked", "recent0_add", 0xFFFFFFFF0001ull);
    add.Send();
    add.Send();
    Frame();
    Frame();
    EXPECT_EQ(Text("recent0_addtxt"), "REQUEST SENT");
    EXPECT_EQ(g_asked, 1);
    Click other("evt_recents_back_btn_clicked", "someone_elses", 0xFFFFFFFF0000ull);  // another actor's event
    other.Send();
    Frame();
    EXPECT_EQ(Text("header_txt"), "RECENT PLAYERS");
    Click back("evt_recents_back_btn_clicked", "back_btn", 0xFFFFFFFF0001ull);
    back.Send();
    Frame();
    EXPECT_EQ(Text("header_txt"), "FRIENDS");
    EXPECT_EQ(Place("page_friends")[1], 0);
}

TEST_F(Panel, DARowClickOpensTheProfileThroughTheEventsWords) {
    Click row("evt_friend0_btn_clicked", "friend0_btn", 0xFFFFFFFF0001ull);
    const std::uint64_t symbol = row.event[0], component = row.event[3], space = row.event[1];
    row.Send();
    EXPECT_NE(row.event[0], symbol);
    EXPECT_NE(row.event[3], component);  // game.cpp writes both words back
    EXPECT_EQ(row.event[1], space);
    Click empty("evt_friend4_btn_clicked", "friend4_btn", 0xFFFFFFFF0001ull);  // nobody in that row
    const std::uint64_t was = empty.event[0];
    empty.Send();
    EXPECT_EQ(empty.event[0], was);
}

// The pop-up's script writes stock texts (a Discord link) as it opens; an offline friend's party line is empty.
TEST_F(Panel, DBAnEmptyLineStillReplacesTheStockText) {
    const std::uint64_t link = evr::Symbol64("linktext");
    g_texts[link] = "Discord: https://...";
    Click row("evt_friend1_btn_clicked", "friend1_btn", 0xFFFFFFFF0001ull);  // offline
    row.Send();
    fq::OnPanelFrame();
    EXPECT_EQ(g_texts[link], "");
    g_texts[link] = "Discord: https://...";  // the script was later than us
    for (int i = 0; i < 30; ++i) fq::OnPanelFrame();
    EXPECT_EQ(g_texts[link], "");
    for (int i = 0; i < 70; ++i) fq::OnPanelFrame();
    const int posts = g_posts;
    for (int i = 0; i < 100; ++i) fq::OnPanelFrame();
    EXPECT_EQ(g_posts, posts);  // then no more
}

TEST_F(Panel, DTheProfileAsksForTheFriendOfThatRowAndShowsTheirStats) {
    const auto roster = g_roster;
    g_roster.friends_ = {{11, 0, "u1", "same_name", "", true}, {12, 0, "u2", "same_name", "", false}};
    g_base = "http://service";
    g_token = "token";
    Click row("evt_friend1_btn_clicked", "friend1_btn", 0xFFFFFFFF0001ull);
    row.Send();
    for (int i = 0; i < 10 && Text("stat1_value") != "751 / 381"; ++i) Frame();
    {
        std::lock_guard<std::mutex> lock(g_httpMutex);
        ASSERT_EQ(g_profileRequests.size(), 1u);
        EXPECT_NE(g_profileRequests[0].find("\"u2\""), std::string::npos) << g_profileRequests[0];
    }
    EXPECT_EQ(Text("stat0_value"), "50");
    EXPECT_EQ(Text("stat1_value"), "751 / 381");
    EXPECT_EQ(Text("stat3_value"), "1,347");
    g_base.clear();
    g_token.clear();
    g_roster = roster;
}

// Players' logs, 2026-12-29: a pop-up that opens makes the game move its behaviours. That is no new menu: SEND LOGS stays open
// and its clicks count, and RECENT PLAYERS stays on screen.
TEST_F(Panel, DUAMovedBehaviourIsNoNewMenu) {
    evr_logs::Settings set;
    set.address = "https://logs.example.com/upload";
    evr_logs::Install(set);
    Frame();
    Frame();
    Frame();
    Click recents("evt_friends_invite_btn_clicked", "play_btn", 0xFFFFFFFF0001ull);
    recents.Send();
    Click open("evt_evr_logs_open_clicked", "evr_logs_btn", 0xFFFFFFFF0000ull);
    open.Send();
    EXPECT_EQ(open.event[0], evr::Symbol64("evt_evr_logs_handled"));
    std::memcpy(g_moved, g_behaviour, sizeof g_moved);
    g_now = g_moved;
    for (int i = 0; i < 3; ++i) Frame();
    EXPECT_EQ(Place("logs_page")[1], 0);
    EXPECT_EQ(Text("header_txt"), "RECENT PLAYERS");
    Click day("evt_evr_logs_day3_clicked", "logs_day3", 0xFFFFFFFF0000ull);
    day.Send();
    Frame();
    EXPECT_EQ(Text("logs_detail"), "Sends the logs of the last 3 days.");
    g_shownCanvas = &g_canvas;  // a menu made again does close it
    Frame();
    Frame();
    Frame();
    Click late("evt_evr_logs_day1_clicked", "logs_day1", 0xFFFFFFFF0000ull);
    late.Send();
    Frame();
    EXPECT_EQ(Text("logs_detail"), "Sends the logs of the last 3 days.");
    EXPECT_EQ(Text("header_txt"), "FRIENDS");
    g_now = g_behaviour;
    g_shownCanvas = &g_canvas2;
    Frame();
}

TEST_F(Panel, EPicturesAreAskedForOnlyFromALiveCanvas) {
    EXPECT_EQ(np::FindPicture(kPanelActor, 1).behaviour, g_behaviour);
    const std::uint64_t generation = np::FindPicture(kPanelActor, 1).generation;
    EXPECT_NE(generation, 0u);
    EXPECT_EQ(np::FindPicture(kPanelActor, 0xdead).behaviour, nullptr);
    EXPECT_EQ(np::FindPicture(kPanelActor + 1, 1).behaviour, nullptr);
    g_canvas2.alive = 0;
    EXPECT_EQ(np::FindPicture(kPanelActor, 1).behaviour, nullptr);
    g_canvas2.alive = 1;
    void** const vtable = g_canvas2.vtable;
    g_canvas2.vtable = reinterpret_cast<void**>(0x10);  // not a canvas any more
    EXPECT_EQ(np::FindPicture(kPanelActor, 1).behaviour, nullptr);
    g_canvas2.vtable = vtable;
    std::memset(g_behaviour, 0, sizeof g_behaviour);  // no customization system yet
    EXPECT_EQ(np::FindPicture(kPanelActor, 1).behaviour, nullptr);
}

TEST_F(Panel, FAPictureIsServedInTheTexturesOwnFormat) {
    std::vector<std::uint8_t> rgba(np::kPictureSide * np::kPictureSide * 4, 200);
    np::ServePicture(77, rgba, "test");
    ASSERT_EQ(g_transforms.size(), 1u);
    const Registered t = g_transforms[0];
    EXPECT_EQ(t.type, 0x489BB35D53CA50E9ULL);
    EXPECT_EQ(t.name, 77u);
    EXPECT_EQ(t.index, 1u);
    const std::vector<std::uint8_t> want = evr::quest::friends::astc::Encode(rgba, np::kPictureSide);
    ASSERT_EQ(want.size(), 16u * 16 * 16);
    const void* out = nullptr;
    std::uint64_t size = 0;
    ASSERT_TRUE(t.fn(nullptr, want.size(), &out, &size, t.user));
    ASSERT_EQ(size, want.size());
    EXPECT_EQ(std::memcmp(out, want.data(), size), 0);
    EXPECT_FALSE(t.fn(nullptr, want.size() - 16, &out, &size, t.user));  // not the placeholder: the stock bytes stay
    std::fill(rgba.begin(), rgba.end(), std::uint8_t{20});
    np::ServePicture(77, rgba, "test");  // the slot again: no second registration
    EXPECT_EQ(g_transforms.size(), 1u);
    ASSERT_TRUE(t.fn(nullptr, want.size(), &out, &size, t.user));
    EXPECT_NE(std::memcmp(out, want.data(), size), 0);
}
