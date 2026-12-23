// The menu text writer against stand-ins of the game's three functions, and the texts of a created invite.
#include <gtest/gtest.h>
#include <unistd.h>

#include <cstring>
#include <map>
#include <string>

#include "evr/ui_text.h"
#include "features/uitext/uitext_quest.h"
#include "menu/invite_texts.h"

namespace ut = evr::quest::uitext;

namespace {

alignas(16) unsigned char g_game[0x2000];
int g_spaces[3], g_canvas;
std::uint64_t g_loaded = 0;  // the actor that is there, in space 1
std::map<std::uint64_t, std::string> g_written;
int g_finds = 0;

void* Space(const void* game, std::uint64_t i) { return game == g_game && i != 0 ? &g_spaces[i] : nullptr; }
void Find(void* handle, void* space, std::uint64_t actor, std::uint64_t component) {
    ++g_finds;
    auto* h = static_cast<unsigned char*>(handle);
    std::uint64_t flags;
    std::memcpy(&flags, h + 0x20, 8);
    EXPECT_EQ(flags, 0xffffu);  // empty index, no flags: what the game's Find starts from
    EXPECT_EQ(component, ~0ULL);
    void* game = space == &g_spaces[1] && actor == g_loaded ? g_game : nullptr;
    void* canvas = game ? &g_canvas : nullptr;
    const std::uint64_t pool = game ? 0x70003 : 0xffff;
    std::memcpy(h, &game, 8);
    std::memcpy(h + 0x40, &canvas, 8);
    std::memcpy(h + 0x48, &pool, 8);
}
std::uint32_t Set(void* canvas, std::uint64_t handle, std::uint64_t item, const char* text) {
    EXPECT_EQ(canvas, &g_canvas);
    EXPECT_EQ(handle, 0x70003u);
    g_written[item] = text;
    return 1;
}

std::map<std::uint64_t, std::pair<float, float>> g_moved;
std::uint32_t Position(void* canvas, std::uint64_t handle, std::uint64_t item, const float* xy, int space) {
    EXPECT_EQ(canvas, &g_canvas);
    EXPECT_EQ(handle, 0x70003u);
    EXPECT_NE(space, 2);
    g_moved[item] = {xy[0], xy[1]};
    return 1;
}

TEST(UiText, RefusedUntilInstalled) {
    EXPECT_EQ(evr::PostUiText(1, 2, "x"), evr::UiTextResult::Refused);
}

TEST(UiText, WaitsForThePageAndKeepsTheNewestText) {
    const std::uint64_t spaces = 3;
    std::memcpy(g_game + 0x1f78, &spaces, 8);
    ut::InstallAt({&Space, &Find, &Set});
    ut::OnFrame(g_game);
    EXPECT_EQ(g_finds, 0);  // nothing waits, nothing is looked up
    EXPECT_EQ(evr::PostUiText(0xAA, 5, "OLD"), evr::UiTextResult::Queued);
    EXPECT_EQ(evr::PostUiText(0xAA, 5, "NEW"), evr::UiTextResult::Queued);
    ut::OnFrame(g_game);
    EXPECT_TRUE(g_written.empty());
    const int finds = g_finds;
    g_loaded = 0xAA;
    ut::OnFrame(g_game);
    EXPECT_EQ(g_finds, finds);  // not every frame
    usleep(550 * 1000);
    ut::OnFrame(g_game);
    EXPECT_EQ(g_written[5], "NEW");
    g_written.clear();
    usleep(550 * 1000);
    ut::OnFrame(g_game);
    EXPECT_TRUE(g_written.empty());  // once
}

TEST(UiText, MovesWaitForThePageToo) {
    EXPECT_EQ(evr::PostUiMove(0xAA, 5, 1, 2), evr::UiTextResult::Refused);  // this game has no SetElementPosition
    ut::InstallAt({&Space, &Find, &Set, &Position});
    g_loaded = 0;
    EXPECT_EQ(evr::PostUiMove(0xAA, 5, 1, 2), evr::UiTextResult::Queued);
    usleep(550 * 1000);
    ut::OnFrame(g_game);
    EXPECT_TRUE(g_moved.empty());
    g_loaded = 0xAA;
    EXPECT_EQ(evr::PostUiMove(0xAA, 5, 3, 4), evr::UiTextResult::Queued);
    usleep(550 * 1000);
    ut::OnFrame(g_game);
    EXPECT_EQ(g_moved[5], (std::pair<float, float>{3, 4}));
}

TEST(UiText, OnlyWhatTheFontHas) {
    EXPECT_EQ(evr::PostUiText(1, 2, "caf\xC3\xA9"), evr::UiTextResult::Refused);
    EXPECT_EQ(evr::PostUiText(1, 2, std::string(128, 'a')), evr::UiTextResult::Refused);
    ut::OnFrame(nullptr);  // no game object: nothing happens
}

TEST(InviteTexts, CodeExpiryAndSharePage) {
    evr_invite::Result r;
    EXPECT_TRUE(evr_invite::CreateTexts(r, "", false).empty());
    r.kind = evr_invite::Kind::Create;
    r.error = "limit";
    auto t = evr_invite::CreateTexts(r, "", false);
    ASSERT_EQ(t.size(), 3u);
    EXPECT_EQ(t[0].text, "ERROR: limit");
    r.ok = true;
    r.code = "ABCD";
    t = evr_invite::CreateTexts(r, "12-21 22:00", true);
    ASSERT_EQ(t.size(), 9u);
    EXPECT_EQ(t[3].text, "EXPIRES: 12-21 22:00");
    EXPECT_EQ(t[8].text, "Copied to your clipboard. Expires 12-21 22:00.");
    EXPECT_EQ(evr_invite::CreateTexts(r, "12-21 22:00", false)[8].text, "Expires 12-21 22:00.");
    EXPECT_EQ(evr_invite::CreateTexts(r, "", true)[7].text, "Copied to your clipboard.");
}

}  // namespace
