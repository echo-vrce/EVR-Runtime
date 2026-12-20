// invite_logic: the PC's parsing rules, the RPC gate (fake transport) and the lobby staging on a fake CR15Game.
#include <gtest/gtest.h>

#include <cstring>
#include <vector>

#include "features/invite/invite_logic.h"

using namespace evr::quest::invite;

TEST(InviteLogic, CreateClickCarriesRegionAndExpiry) {
    const Click c = ParseClick(
        R"({"panel_type":"deep_linking","panel_name":"create_game_review_settings","event_name":"create_invite",)"
        R"("event_detail":{"Server_region":"US WEST","Expires_after":"3 HOURS"}})");
    EXPECT_EQ(c.kind, Click::kCreate);
    EXPECT_EQ(c.region, "US WEST");
    EXPECT_EQ(c.expires, "3 HOURS");
}

TEST(InviteLogic, JoinClicksAndOthers) {
    EXPECT_EQ(ParseClick(R"({"panel_type":"deep_linking","panel_name":"join_via_code","event_name":"join","join_code":"AB12"})")
                  .code,
              "AB12");
    EXPECT_EQ(ParseClick(R"({"panel_type":"deep_linking","panel_name":"join_via_code","event_name":"join","join_code":"<invalid>"})")
                  .kind,
              Click::kJoinNoCode);
    EXPECT_EQ(ParseClick(R"({"panel_type":"deep_linking","panel_name":"create_game_summary","event_name":"join"})").kind,
              Click::kJoinCreated);
    EXPECT_EQ(ParseClick(R"({"panel_type":"deep_linking","panel_name":"current_code","event_name":"regenerate_code"})").kind,
              Click::kRegenerate);
    EXPECT_EQ(ParseClick(R"({"panel_type":"other","panel_name":"join_via_code","event_name":"join","join_code":"X"})").kind,
              Click::kNone);
    EXPECT_EQ(ParseClick("not json {").kind, Click::kNone);
    EXPECT_STREQ(ClickName(Click::kJoinCode), "join_code");
}

TEST(InviteLogic, ExpirySeconds) {
    EXPECT_EQ(ExpirySeconds("3 HOURS"), 10800);
    EXPECT_EQ(ExpirySeconds("30 MINUTES"), 1800);
    EXPECT_EQ(ExpirySeconds("1 DAY"), 86400);
    EXPECT_EQ(ExpirySeconds("7 DAYS"), 604800);
    EXPECT_EQ(ExpirySeconds("NEVER"), 0);
    EXPECT_EQ(ExpirySeconds(""), 0);
}

TEST(InviteLogic, GuidLayout) {
    std::uint8_t g[16];
    ASSERT_TRUE(ParseGuid("e4fc4864-c557-4de4-a471-ffe0eddabb55.node1", g));
    const std::uint8_t want[16] = {0x64, 0x48, 0xfc, 0xe4, 0x57, 0xc5, 0xe4, 0x4d,
                                   0xa4, 0x71, 0xff, 0xe0, 0xed, 0xda, 0xbb, 0x55};
    EXPECT_EQ(std::memcmp(g, want, 16), 0);
    EXPECT_FALSE(ParseGuid("e4fc4864-c557-4de4", g));
    EXPECT_FALSE(ParseGuid("zzfc4864-c557-4de4-a471-ffe0eddabb55", g));
}

TEST(InviteLogic, RegionCode) {
    const std::string rows = R"([{"code":"default"},{"code":"uswest-1","location":"US West"},{"code":"eu-2","location":"Frankfurt, EU"}])";
    EXPECT_EQ(RegionCode("US WEST", true, rows), "uswest-1");
    EXPECT_EQ(RegionCode("frankfurt", true, rows), "eu-2");
    EXPECT_EQ(RegionCode("Mars", true, rows), "default");
    EXPECT_EQ(RegionCode("DEFAULT", true, rows), "default");
    EXPECT_EQ(RegionCode("US WEST", false, rows), "default");
    EXPECT_FALSE(RegionNeedsLookup("<notset>"));
}

TEST(InviteLogic, Replies) {
    const evr_invite::Result c = ReadCreate(true, R"({"code":"K3Y","match_id":"m","expires_at":"2026-12-20T00:00:00Z"})", "");
    EXPECT_TRUE(c.ok);
    EXPECT_EQ(c.code, "K3Y");
    EXPECT_EQ(ReadCreate(false, "", "expired").error, "expired");
    EXPECT_EQ(ReadCreate(true, "{}", "").error, "unreadable");
    const evr_invite::Result j = ReadResolve("K3Y", true, R"({"match_id":"m1","mode":"social","level":"lobby"})", "");
    EXPECT_TRUE(j.ok);
    EXPECT_EQ(j.matchId, "m1");
}

TEST(InviteLogic, RpcSendsNothingWithoutAddressOrToken) {
    int calls = 0;
    HttpFn fake = [&](const char*, const std::string&, const std::string&, const std::string&, std::size_t) {
        ++calls;
        return evr::HttpReply{true, 200, "{}"};
    };
    EXPECT_EQ(CallRpc("", "t", "invite/create", "{}", fake).error, "no_address");
    EXPECT_EQ(CallRpc("http://h", "", "invite/create", "{}", fake).error, "no_token");
    EXPECT_EQ(calls, 0);
    std::string url, bearer;
    HttpFn rec = [&](const char*, const std::string& u, const std::string& b, const std::string&, std::size_t) {
        url = u;
        bearer = b;
        return evr::HttpReply{true, 403, R"({"message":"denied"})"};
    };
    const Rpc r = CallRpc("http://h", "tok", "invite/resolve", "{}", rec);
    EXPECT_EQ(url, "http://h/v2/rpc/invite/resolve?unwrap");
    EXPECT_EQ(bearer, "tok");
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "denied");
}

TEST(InviteLogic, ServiceAddress) {
    EXPECT_EQ(ParseServiceAddress("  https://example.invalid/ \nsecond"), "https://example.invalid");
    EXPECT_EQ(ParseServiceAddress("ftp://x"), "");
    EXPECT_EQ(ParseServiceAddress("https://"), "");
    EXPECT_EQ(ParseServiceAddress("https://a b"), "");
    EXPECT_EQ(ParseServiceAddress(""), "");
}

TEST(InviteLogic, StagesOnlyWhenNoOtherRouteIsPending) {
    std::vector<std::uint8_t> game(0x8600, 0);
    const std::uint8_t nil[16] = {};
    std::uint8_t id[16];
    for (int i = 0; i < 16; ++i) id[i] = static_cast<std::uint8_t>(i + 1);
    game[route::kUserFlags] = 1;
    game[route::kUserWord] = 7;
    EXPECT_EQ(StageLobby(game.data(), nil, id), Stage::kUserPending);
    game[route::kUserWord] = 0;  // flags without the word: not that route
    game[route::kGroupId + 3] = 9;
    EXPECT_EQ(StageLobby(game.data(), nil, id), Stage::kGroupPending);
    game[route::kGroupId + 3] = 0;
    ASSERT_EQ(StageLobby(game.data(), nil, id), Stage::kStaged);
    EXPECT_EQ(std::memcmp(&game[route::kLobbyId], id, 16), 0);
    EXPECT_EQ(game[route::kTeam], 0xFF);
    EXPECT_EQ(game[route::kTeam + 1], 0xFF);
    EXPECT_EQ(StageLobby(game.data(), nil, id), Stage::kLobbyPending);  // the first one is not consumed yet
}

// 0.10.4 (invite_pc.cpp): the picked guild goes with invite/regions and invite/create, and only when picked.
TEST(InviteLogic, GuildGoesWithRegionsAndCreateOnlyWhenPicked) {
    EXPECT_EQ(RegionsBody(""), R"({"experience":"social"})");
    EXPECT_EQ(RegionsBody("g7"), R"({"experience":"social","group_id":"g7"})");
    EXPECT_EQ(CreateBody("default", 10800, ""), R"({"experience":"social","expires_s":10800,"region":"default"})");
    EXPECT_EQ(CreateBody("gb-eng-london", 0, "g7"),
              R"({"experience":"social","expires_s":0,"group_id":"g7","region":"gb-eng-london"})");
}
