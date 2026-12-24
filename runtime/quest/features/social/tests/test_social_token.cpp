// Platform-free sign-in logic: the settings files' formats and the token cache (social_pc.cpp's Token rules) with a
// fake clock and a fake HTTP call. Credentials here are test strings only.
#include <gtest/gtest.h>

#include <string>
#include <thread>
#include <vector>

#include "features/social/social_token.h"
#include "social/login_key.h"

using namespace evr::quest::social;

TEST(SocialFiles, ServiceAddress) {
    EXPECT_EQ(ParseServiceAddress("https://svc.example.test/\n"), "https://svc.example.test");
    EXPECT_EQ(ParseServiceAddress("https://svc.example.test:8443/api//"), "https://svc.example.test:8443/api");
    EXPECT_EQ(ParseServiceAddress("http://127.0.0.1:7350"), "http://127.0.0.1:7350");
    EXPECT_EQ(ParseServiceAddress("http://127.0.0.10:7350"), "");
    EXPECT_EQ(ParseServiceAddress("http://svc.example.test"), "");
    EXPECT_EQ(ParseServiceAddress("https://user@svc.example.test"), "");
    EXPECT_EQ(ParseServiceAddress("https://svc.example.test:0"), "");
    EXPECT_EQ(ParseServiceAddress(""), "");
}

TEST(SocialFiles, TokenFile) {
    EXPECT_EQ(ParseTokenFile("abcdefgh.ijk-LMN_123\r\n"), "abcdefgh.ijk-LMN_123");
    EXPECT_EQ(ParseTokenFile("short"), "");
    EXPECT_EQ(ParseTokenFile("has a space inside"), "");
    EXPECT_EQ(ParseTokenFile(std::string(9000, 'a')), "");
}

TEST(SocialFiles, LoginFileAndAccount) {
    std::string id, pw;
    EXPECT_TRUE(ParseLoginFile("123456789012345678\nTest pass word!\n", &id, &pw));
    EXPECT_EQ(id, "123456789012345678");
    EXPECT_EQ(pw, "Test pass word!");
    EXPECT_FALSE(ParseLoginFile("123456789012345678\n", &id, &pw));
    EXPECT_FALSE(ParseLoginFile("12a\npw\n", &id, &pw));
    EXPECT_FALSE(ParseLoginFile("123456789012345678901\npw\n", &id, &pw));
    EXPECT_EQ(ParseAccountId("123456789012345678\n"), 123456789012345678ULL);
    EXPECT_EQ(ParseAccountId("x1"), 0u);
    EXPECT_EQ(ParseAccountId(""), 0u);
}

namespace {
struct FakeServer {
    int calls = 0;
    std::string lastUrl, lastBody;
    HttpReply reply;
    HttpFn Fn() {
        return [this](const std::string& url, const std::string& body, std::size_t) {
            ++calls;
            lastUrl = url;
            lastBody = body;
            return reply;
        };
    }
};
HttpReply Ok(const std::string& body) {
    HttpReply r;
    r.ok = true;
    r.status = 200;
    r.body = body;
    return r;
}
}  // namespace

TEST(SocialToken, IssuedThenCachedThenRefreshedBeforeExpiry) {
    FakeServer s;
    s.reply = Ok("{\"access_token\":\"tok-AAAA-1111\",\"expires_in\":600}");
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Get(1000, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "tok-AAAA-1111");
    EXPECT_EQ(ev, TokenEvent::kIssued);
    EXPECT_EQ(s.calls, 1);
    EXPECT_EQ(s.lastUrl, "http://127.0.0.1:1/evr/runtime/token");
    EXPECT_EQ(s.lastBody, "{\"discord_id\":\"42\",\"password\":\"pw\"}");
    EXPECT_EQ(c.ExpiresAtMs(), 1000u + (600u - kTokenMarginS) * 1000u);
    EXPECT_EQ(c.Get(2000, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "tok-AAAA-1111");
    EXPECT_EQ(ev, TokenEvent::kCached);
    EXPECT_EQ(s.calls, 1);
    s.reply = Ok("{\"access_token\":\"tok-BBBB-2222\"}");  // expires_in absent: 3600
    EXPECT_EQ(c.Get(c.ExpiresAtMs(), "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "tok-BBBB-2222");
    EXPECT_EQ(s.calls, 2);
}

TEST(SocialToken, AServerWithoutTheRouteIsToldFromAWrongPassword) {
    const auto reply = [](long status, const char* body) {
        HttpReply r;
        r.ok = true;
        r.status = status;
        r.body = body;
        return r;
    };
    const HttpReply nakama = reply(401, R"({"error":"Auth token or HTTP key required","code":16})");
    EXPECT_TRUE(NoTokenRoute(nakama));
    EXPECT_TRUE(NoTokenRoute(reply(400, "Upgrade header required")));
    EXPECT_TRUE(NoTokenRoute(reply(404, "")));
    EXPECT_FALSE(NoTokenRoute(reply(401, "invalid credentials")));
    EXPECT_FALSE(NoTokenRoute(reply(400, "bad request")));
    EXPECT_FALSE(NoTokenRoute(reply(429, "too many attempts, try again later")));
    FakeServer s;
    s.reply = nakama;
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Get(0, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kNotOnServer);
    EXPECT_EQ(c.Get(kTokenNoRouteRetryMs - 1, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kRetryWait);
    EXPECT_EQ(s.calls, 1);
}

TEST(SocialToken, ByTheGamesLoginAsksAgainUntilThePlayerIsIn) {
    FakeServer s;
    s.reply.ok = true;
    s.reply.status = 401;
    s.reply.body = "not logged in";
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.GetByLogin(0, "http://127.0.0.1:1", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kNotLoggedIn);
    EXPECT_EQ(c.Account(), 0u);
    EXPECT_EQ(s.lastBody, "{\"login_key\":\"" + evr_social::login_key::Secret() + "\"}");
    s.reply = Ok("{\"access_token\":\"tok-DDDD-4444\",\"expires_in\":600,\"discord_id\":\"123456789012345678\"}");
    EXPECT_EQ(c.GetByLogin(evr_social::login_key::kPendingRetryMs - 1, "http://127.0.0.1:1", s.Fn(), &ev, &st), "");
    EXPECT_EQ(c.GetByLogin(evr_social::login_key::kPendingRetryMs, "http://127.0.0.1:1", s.Fn(), &ev, &st), "tok-DDDD-4444");
    EXPECT_EQ(c.Account(), 123456789012345678ULL);
    EXPECT_EQ(s.calls, 2);
    // An Atlas that does not know login keys answers "bad request": asked again rarely.
    TokenCache old;
    s.reply.status = 400;
    s.reply.body = "bad request";
    EXPECT_EQ(old.GetByLogin(0, "http://127.0.0.1:1", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kNotOnServer);
    EXPECT_EQ(old.GetByLogin(kTokenRetryMs, "http://127.0.0.1:1", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kRetryWait);
}

TEST(SocialToken, FailureWaitsTheRetryWindow) {
    FakeServer s;
    s.reply.ok = true;
    s.reply.status = 500;
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Get(0, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kRequestFailed);
    EXPECT_EQ(st, 500);
    EXPECT_EQ(c.Get(kTokenRetryMs - 1, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kRetryWait);
    EXPECT_EQ(s.calls, 1);
    s.reply = Ok("{\"access_token\":\"tok-CCCC-3333\",\"expires_in\":60}");
    EXPECT_EQ(c.Get(kTokenRetryMs, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "tok-CCCC-3333");
    EXPECT_EQ(c.ExpiresAtMs(), kTokenRetryMs + 60u * 1000u);  // at least 60 s even below the margin
}

TEST(SocialToken, ReadyNeverAsksAndNeverWaits) {
    FakeServer s;
    s.reply = Ok("{\"access_token\":\"tok-AAAA-1111\",\"expires_in\":600}");
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Ready(0), "");
    const HttpFn during = [&](const std::string& u, const std::string& b, std::size_t n) {
        std::string seen = "x";
        std::thread([&] { seen = c.Ready(1000); }).join();  // another thread, while the request runs
        EXPECT_EQ(seen, "");
        return s.Fn()(u, b, n);
    };
    EXPECT_EQ(c.Get(1000, "http://127.0.0.1:1", "42", "pw", during, &ev, &st), "tok-AAAA-1111");
    EXPECT_EQ(c.Ready(2000), "tok-AAAA-1111");
    EXPECT_EQ(c.Ready(c.ExpiresAtMs()), "");
    EXPECT_EQ(s.calls, 1);
}

TEST(SocialToken, NoCredentialsOrNoAddressSendsNothing) {
    FakeServer s;
    s.reply = Ok("{\"access_token\":\"tok-DDDD-4444\"}");
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Get(0, "", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kNoCredentials);
    TokenCache d;
    EXPECT_EQ(d.Get(0, "http://127.0.0.1:1", "", "", s.Fn(), &ev, &st), "");
    EXPECT_EQ(s.calls, 0);
}

TEST(SocialToken, UnreadableReply) {
    FakeServer s;
    s.reply = Ok("{\"access_token\":7}");
    TokenCache c;
    TokenEvent ev;
    long st;
    EXPECT_EQ(c.Get(0, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kReplyUnreadable);
    s.reply = Ok("not json");
    EXPECT_EQ(c.Get(kTokenRetryMs, "http://127.0.0.1:1", "42", "pw", s.Fn(), &ev, &st), "");
    EXPECT_EQ(ev, TokenEvent::kReplyUnreadable);
}
