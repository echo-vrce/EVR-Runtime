// CHANGE CONFIG on Quest: the PC's feature (menu/config_switch.cpp) over the Quest's platform half, with stand-in
// canvases in this process's memory and a stand-in Atlas. The configs are made up.
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "features/configswitch/configswitch_quest.h"
#include "features/regions/guild_row_quest.h"
#include "platform/platform.h"
#include "social/social.h"

namespace cs = evr::quest::configswitch;

namespace {

constexpr std::uint64_t kPopup = 0xd5a6defebc9d0340ULL, kInfo = 0x0fb32c3be4168307ULL, kAbout = 0xc5f04bccddcc74b6ULL,
                        kButton = 0x66257b519be74b46ULL, kClicked = 0xf111358b713670cbULL;
const std::string kHome = R"({"configservice_host":"ws://10.0.0.1:4280/config","loginservice_host":"ws://10.0.0.1:4280/login?password=x"})";
const std::string kAdded = R"({"configservice_host":"ws://a:1/config"})";
const std::string kOther = R"({"configservice_host":"wss://echo.example.org/config"})";

// A CUICanvasInstance as far as the feature reads one: resource -> asset id, elements, text table.
struct Canvas {
    alignas(8) std::uint8_t object[0x3b8] = {}, resource[0x80] = {};
    std::vector<std::uint8_t> elements;
    std::vector<std::uint32_t> offsets;
    std::vector<char> pool;
    Canvas(std::uint64_t asset, std::uint32_t count) : elements(count * 0xe0), pool(std::size_t{count} * 64) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t type = 1;
            std::memcpy(&elements[i * 0xe0 + 8], &type, 4);
            std::memcpy(&elements[i * 0xe0 + 0x90], &i, 4);
            offsets.push_back(i * 64);
        }
        Put(0x08, resource), Put(0x90, elements.data()), Put(0x268, offsets.data()), Put(0x2a0, pool.data());
        const std::uint64_t n = count;
        std::memcpy(object + 0xb8, &n, 8);
        std::memcpy(resource + 0x38, &asset, 8);
    }
    void Put(std::size_t at, const void* p) { std::memcpy(object + at, &p, 8); }
    void Set(std::uint32_t id, const char* text) { std::snprintf(&pool[id * 64], 64, "%s", text); }
    std::string Text(std::uint32_t id) const { return &pool[id * 64]; }
    void Show(std::uint32_t id, bool on = true) { cs::OnElementVisible(reinterpret_cast<std::uint64_t>(object), id, on); }
};

std::map<void*, Canvas*> g_canvases;
std::atomic<int> g_restarts{0}, g_writes{0};
std::string g_dir;
int Restart() { return ++g_restarts, 1; }

bool Click(std::uint64_t symbol = kClicked) {  // true: the game gets it
    std::uint64_t event[5] = {symbol, 0, ~0ull, 0, ~0ull};
    cs::OnComponentEvent(0, reinterpret_cast<std::uint64_t>(event));
    return event[0] == symbol;
}
void Frames(int ms) {
    for (int i = 0; i < ms; i += 10) cs::OnFrame(), usleep(10 * 1000);
}

}  // namespace

namespace evr::quest::regions {
bool SetCanvasText(void* canvas, std::uint32_t id, const char* text) {
    ++g_writes;
    g_canvases.at(canvas)->Set(id, text);
    return true;
}
bool CanSetCanvasText() { return true; }
void SetEnableListener(EnableListenerFn) {}
}  // namespace evr::quest::regions
namespace evr {
void OnComponentEvent(void (*)(std::uint64_t, std::uint64_t)) {}
}  // namespace evr
namespace evr_social {
RpcReply CallRpc(const std::string& id, const std::string&) {
    EXPECT_EQ(id, "echo/configs");
    RpcReply r;
    r.ok = true;
    r.body = nlohmann::json{{"configs", {{{"name", "Home"}, {"server", "10.0.0.1:4280"}, {"saved", "2026-12-20T00:00:00Z"}, {"config", kHome}},
                                         {{"name", "Friends"}, {"server", "echo.example.org"}, {"saved", "2026-12-20T00:00:00Z"}, {"config", kOther}}}}}.dump();
    return r;
}
}  // namespace evr_social

class ConfigSwitch : public ::testing::Test {
 protected:
    static void SetUpTestSuite() {
        const char* tmp = std::getenv("TMPDIR");
        std::string t = std::string(tmp ? tmp : "/data/local/tmp") + "/configswitch.XXXXXX";
        g_dir = ::mkdtemp(&t[0]);
        evr::SetDataDir(g_dir + "/private");
        ASSERT_TRUE(evr::MakeDirs(g_dir + "/private"));
        ASSERT_TRUE(evr::WriteFileAtomic(g_dir + "/config.json", kHome));
        // As the installer writes it
        ASSERT_TRUE(evr::WriteFileAtomic(g_dir + "/evr-configs-added.json",
            nlohmann::json{{"configs", {{{"name", "Added"}, {"server", "a:1"}, {"saved", "2026-12-21T00:00:00Z"}, {"config", kAdded}}}}}.dump()));
    }
    Canvas popup{kPopup, 57}, info{kInfo, 27}, about{kAbout, 29}, button{kButton, 5}, share{kButton, 5}, other{0x1234, 5};
    void SetUp() override {
        for (Canvas* c : {&popup, &info, &about, &button, &share, &other}) g_canvases[c->object] = c;
        button.Set(4, "CHANGE LOBBY");
        share.Set(4, "SHARE CODE");
    }
    void TearDown() override {
        for (Canvas* c : {&popup, &info, &about, &button, &share, &other}) cs::OnCanvasShutdown(c->object), g_canvases.erase(c->object);
    }
};

TEST_F(ConfigSwitch, AOffUntilInstalled) {
    cs::OnFrame();
    button.Show(1);
    popup.Show(54);
    EXPECT_TRUE(Click());
    EXPECT_EQ(g_writes, 0);
    cs::InstallForTest(g_dir + "/config.json", &Restart);
}

TEST_F(ConfigSwitch, BTheMenuButtonAndNoOtherIsRenamed) {
    Frames(20);
    button.Show(1), share.Show(1), other.Show(1);
    Frames(1100);
    EXPECT_EQ(button.Text(4), "CHANGE CONFIG");
    EXPECT_EQ(share.Text(4), "SHARE CODE");
}

TEST_F(ConfigSwitch, CThePopupListsTheConfigs) {
    popup.Show(1);
    Frames(300);
    EXPECT_EQ(popup.Text(2), "SELECT CONFIG");
    EXPECT_EQ(popup.Text(19), "HOME");
    EXPECT_EQ(popup.Text(31), "ADDED");
    EXPECT_EQ(popup.Text(41), "FRIENDS");
    EXPECT_EQ(popup.Text(51), "ADD ONE: /ECHO-CONFIG");
    EXPECT_EQ(popup.Text(56), "OK");
    popup.Show(54);  // OK on the running config: the game's own OK
    EXPECT_TRUE(Click());
    EXPECT_EQ(g_restarts, 0);
}

TEST_F(ConfigSwitch, DInfoPages) {
    popup.Show(1);
    Frames(50);
    popup.Show(38);  // the pointer on row 3's INFO
    EXPECT_TRUE(Click());
    popup.Show(38, false);
    info.Show(1), about.Show(1);
    Frames(150);
    EXPECT_EQ(info.Text(2), "FRIENDS");
    EXPECT_EQ(info.Text(6).rfind("Server: echo.example.org", 0), 0u);
    EXPECT_EQ(about.Text(10), "");
    popup.Show(5);
    EXPECT_TRUE(Click());
    popup.Show(5, false);
    about.Show(1);
    Frames(150);
    EXPECT_EQ(about.Text(10), "CHANGE CONFIG");
}

TEST_F(ConfigSwitch, EWhatAnotherThreadShowsIsHandledInTheNextFrame) {  // menu scripts run on task threads too
    const int before = g_writes;
    std::thread([&] { popup.Show(1), popup.Show(54), button.Show(1); }).join();
    EXPECT_EQ(g_writes, before);  // nothing is written on that thread
    Frames(150);
    EXPECT_EQ(popup.Text(2), "SELECT CONFIG");
    EXPECT_EQ(button.Text(4), "CHANGE CONFIG");
    popup.Show(54, false);
}

TEST_F(ConfigSwitch, ETheButtonIsRenamedAsSoonAsItIsMade) {  // no pointer has touched it
    std::thread([&] { cs::OnCanvasCreated(button.object), cs::OnCanvasCreated(share.object), cs::OnCanvasCreated(other.object); }).join();
    EXPECT_EQ(button.Text(4), "CHANGE LOBBY");
    Frames(20);
    EXPECT_EQ(button.Text(4), "CHANGE CONFIG");
    EXPECT_EQ(share.Text(4), "SHARE CODE");
    button.Set(4, "CHANGE LOBBY");  // the menu's script writes its own text while the menu opens
    Frames(20);
    EXPECT_EQ(button.Text(4), "CHANGE CONFIG");
}

TEST_F(ConfigSwitch, EACanvasFreedBeforeTheNextFrameIsNotWritten) {
    Frames(20);
    std::thread([&] { cs::OnCanvasCreated(button.object), cs::OnCanvasShutdown(button.object); }).join();
    Frames(50);
    EXPECT_EQ(button.Text(4), "CHANGE LOBBY");
}

TEST_F(ConfigSwitch, FACanvasShutDownIsNeverWrittenAgain) {
    Frames(2050);  // this popup is at the last one's address: by now it counts as opened anew
    popup.Show(1), button.Show(1);
    Frames(50);
    ASSERT_EQ(popup.Text(2), "SELECT CONFIG");
    for (Canvas* c : {&popup, &button}) cs::OnCanvasShutdown(c->object);
    popup.Set(2, "freed"), button.Set(4, "CHANGE LOBBY");
    Frames(1200);
    EXPECT_EQ(popup.Text(2), "freed");
    EXPECT_EQ(button.Text(4), "CHANGE LOBBY");
}

TEST_F(ConfigSwitch, GRestartOnAnotherConfig) {
    popup.Show(1);
    Frames(50);
    popup.Show(35);  // row 3 picked
    Frames(50);
    EXPECT_EQ(popup.Text(56), "RESTART");
    popup.Show(54, false);
    EXPECT_TRUE(Click());  // not on OK
    popup.Show(54);
    EXPECT_TRUE(Click(1));  // not a click
    EXPECT_EQ(g_restarts, 0);
    EXPECT_FALSE(Click());  // the game never gets this one: it would change the social lobby
    for (int i = 0; i < 100 && g_restarts == 0; ++i) usleep(10 * 1000);
    EXPECT_EQ(g_restarts, 1);
    EXPECT_EQ(nlohmann::json::parse(evr::ReadFile(g_dir + "/config.json")), nlohmann::json::parse(kOther));
    EXPECT_EQ(evr::ReadFile(g_dir + "/private/config.json.evr-prev"), kHome);  // private, not beside config.json
    EXPECT_NE(access((g_dir + "/config.json.evr-prev").c_str(), F_OK), 0);
}
