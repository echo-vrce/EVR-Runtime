// Platform-free tests of the FRIENDS roster logic (friends_roster.h), with a fake HTTP function.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "evr/symbol.h"
#include "features/friends/friends_roster.h"

using namespace evr::quest::friends;

namespace {

struct Call {
    std::string method, url, bearer;
    std::size_t maxBytes;
};

HttpFn Fake(std::vector<Call>* calls, evr::HttpReply reply) {
    return [calls, reply](const char* m, const std::string& u, const std::string& b, const std::string&, std::size_t mx) {
        calls->push_back({m, u, b, mx});
        return reply;
    };
}

const char* kTwo =
    R"({"friends":[{"state":0,"user":{"id":"u-b","username":"bob","online":false}},)"
    R"({"state":0,"user":{"id":"u-a","display_name":"Alice","username":"al","online":true,"avatar_url":"https://x/a.png"}},)"
    R"({"state":1,"user":{"id":"u-c","username":"carol"}},{"state":0,"user":{"username":"noid"}}]})";

}  // namespace

TEST(FriendsAddress, AcceptsHttpAndHttps) {
    EXPECT_EQ(ParseServiceAddress("https://svc.example.test/\n"), "https://svc.example.test");
    EXPECT_EQ(ParseServiceAddress("  http://127.0.0.1:7350  \r\nsecond line"), "http://127.0.0.1:7350");
}

TEST(FriendsAddress, RefusesEverythingElse) {
    EXPECT_EQ(ParseServiceAddress(""), "");
    EXPECT_EQ(ParseServiceAddress("\n\n"), "");
    EXPECT_EQ(ParseServiceAddress("ftp://x"), "");
    EXPECT_EQ(ParseServiceAddress("svc.example.test"), "");
    EXPECT_EQ(ParseServiceAddress("https://"), "");
    EXPECT_EQ(ParseServiceAddress("https:///path"), "");
    EXPECT_EQ(ParseServiceAddress("https://a b"), "");
    EXPECT_EQ(ParseServiceAddress("https://a\"b"), "");
    EXPECT_EQ(ParseServiceAddress("https://" + std::string(300, 'a')), "");
}

TEST(FriendsParse, MutualOnlyOnlineFirstThenName) {
    evr_social::Roster r;
    std::size_t skipped = 99;
    ASSERT_TRUE(ParseFriendList(kTwo, &r, &skipped));
    ASSERT_EQ(r.Count(), 2u);
    EXPECT_EQ(skipped, 2u);
    EXPECT_STREQ(r.NameAt(0), "Alice");
    EXPECT_TRUE(r.OnlineAt(0));
    EXPECT_STREQ(r.NameAt(1), "bob");
    EXPECT_FALSE(r.OnlineAt(1));
    EXPECT_EQ(r.Online(), 1u);
    std::uint64_t id = 0;
    ASSERT_TRUE(r.IdAt(0, &id));
    EXPECT_EQ(id, evr::Symbol64("u-a"));
    ASSERT_NE(r.Find(id), nullptr);
    EXPECT_EQ(r.Find(id)->avatarUrl, "https://x/a.png");
    EXPECT_FALSE(r.IdAt(2, &id));
    EXPECT_STREQ(r.NameAt(5), "");
}

TEST(FriendsParse, MalformedLeavesRosterUntouched) {
    evr_social::Roster r;
    ASSERT_TRUE(ParseFriendList(kTwo, &r, nullptr));
    for (const char* bad : {"", "not json", "[1,2]", "{\"friends\":7}", "{\"friends\":[1,", "null"}) {
        EXPECT_FALSE(ParseFriendList(bad, &r, nullptr)) << bad;
        EXPECT_EQ(r.Count(), 2u) << bad;
    }
}

TEST(FriendsParse, WrongTypesAreSkippedNotThrown) {
    evr_social::Roster r;
    std::size_t skipped = 0;
    ASSERT_TRUE(ParseFriendList(
        R"({"friends":[7,{"state":"x","user":{"id":5}},{"user":[]},{"user":{"id":"ok","online":"yes"}}]})", &r, &skipped));
    ASSERT_EQ(r.Count(), 1u);
    EXPECT_FALSE(r.OnlineAt(0));
    EXPECT_EQ(skipped, 3u);
}

TEST(FriendsParse, EmptyObjectIsZeroFriends) {
    evr_social::Roster r;
    ASSERT_TRUE(ParseFriendList(kTwo, &r, nullptr));
    ASSERT_TRUE(ParseFriendList("{}", &r, nullptr));
    EXPECT_EQ(r.Count(), 0u);
}

TEST(FriendsParse, CapsFriendsAndNames) {
    std::string body = "{\"friends\":[";
    for (int i = 0; i < 150; ++i) {
        if (i) body += ",";
        body += "{\"state\":0,\"user\":{\"id\":\"u" + std::to_string(i) + "\",\"username\":\"" + std::string(100, 'n') +
                "\"}}";
    }
    body += "]}";
    evr_social::Roster r;
    std::size_t skipped = 0;
    ASSERT_TRUE(ParseFriendList(body, &r, &skipped));
    EXPECT_EQ(r.Count(), kMaxFriends);
    EXPECT_EQ(skipped, 50u);
    EXPECT_EQ(std::string(r.NameAt(0)).size(), kMaxNameChars);
}

// A full list as Atlas sends it: 100 friends with 20 KB of metadata each fit.
TEST(FriendsRoster, AFullListWithItsMetadataFits) {
    std::string body = "{\"friends\":[";
    for (std::size_t i = 0; i < kMaxFriends; ++i)
        body += (i ? "," : "") + std::string("{\"state\":0,\"user\":{\"id\":\"u") + std::to_string(i) + "\",\"display_name\":\"n\",\"metadata\":\"" +
                std::string(20000, 'm') + "\"}}";
    body += "]}";
    evr_social::Roster r;
    const auto http = [&](const char*, const std::string&, const std::string&, const std::string&, std::size_t most) {
        evr::HttpReply reply;  // as evr::Http: cut at the limit and not ok
        reply.status = 200;
        reply.ok = body.size() <= most;
        reply.body = body.substr(0, most);
        return reply;
    };
    EXPECT_EQ(FetchRoster("http://h", "t", http, &r).status, FetchStatus::kOk);
    EXPECT_EQ(r.Count(), kMaxFriends);
}

TEST(FriendsFetch, NoAddressMeansNoRequest) {
    std::vector<Call> calls;
    evr_social::Roster r;
    const FetchResult f = FetchRoster("", "tok", Fake(&calls, {true, 200, kTwo}), &r);
    EXPECT_EQ(f.status, FetchStatus::kNoAddress);
    EXPECT_EQ(f.requests, 0);
    EXPECT_TRUE(calls.empty());
}

TEST(FriendsFetch, NoTokenMeansNoRequest) {
    std::vector<Call> calls;
    evr_social::Roster r;
    const FetchResult f = FetchRoster("http://h", "", Fake(&calls, {true, 200, kTwo}), &r);
    EXPECT_EQ(f.status, FetchStatus::kNoToken);
    EXPECT_TRUE(calls.empty());
}

TEST(FriendsFetch, OneGetWithBearerAndCap) {
    std::vector<Call> calls;
    evr_social::Roster r;
    const FetchResult f = FetchRoster("http://h:1", "tok", Fake(&calls, {true, 200, kTwo}), &r);
    EXPECT_EQ(f.status, FetchStatus::kOk);
    ASSERT_EQ(calls.size(), 1u);
    EXPECT_EQ(calls[0].method, "GET");
    EXPECT_EQ(calls[0].url, "http://h:1/v2/friend?limit=100&state=0");
    EXPECT_EQ(calls[0].bearer, "tok");
    EXPECT_EQ(calls[0].maxBytes, kMaxReplyBytes);
    EXPECT_EQ(r.Count(), 2u);
}

TEST(FriendsFetch, FailuresKeepTheOldRoster) {
    std::vector<Call> calls;
    evr_social::Roster r;
    ASSERT_EQ(FetchRoster("http://h", "t", Fake(&calls, {true, 200, kTwo}), &r).status, FetchStatus::kOk);
    EXPECT_EQ(FetchRoster("http://h", "t", Fake(&calls, {true, 401, "{}"}), &r).status, FetchStatus::kBadStatus);
    EXPECT_EQ(FetchRoster("http://h", "t", Fake(&calls, {false, 0, ""}), &r).status, FetchStatus::kUnreachable);
    EXPECT_EQ(FetchRoster("http://h", "t", Fake(&calls, {true, 200, "<html>"}), &r).status, FetchStatus::kMalformed);
    EXPECT_EQ(FetchRoster("http://h", "t", Fake(&calls, {false, 200, std::string(kMaxReplyBytes, 'x')}), &r).status,
              FetchStatus::kTooBig);
    EXPECT_EQ(r.Count(), 2u);
}
