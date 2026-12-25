// login_core.h: the fresh-install sign-in, driven against a stand-in of Atlas's device-auth RPCs.
#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <utility>

#include "features/login/game_config.h"
#include "features/login/login_core.h"
#include "features/social/social_token.h"

using namespace evr::quest::login;
using nlohmann::json;

namespace {

std::string B64(const std::string& s) {
    static const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string o;
    std::uint32_t v = 0;
    int bits = 0;
    for (unsigned char c : s) {
        v = (v << 8) | c;
        bits += 8;
        while (bits >= 6) o += a[(v >> (bits -= 6)) & 63];
    }
    if (bits) o += a[(v << (6 - bits)) & 63];
    return o;
}
std::string Jwt(const std::string& did, int n, bool refresh = false) {
    json p = {{"uid", "u"}, {"exp", n}, {"vrs", {{"did", did}}}};
    if (refresh) p["vrs"]["refresh"] = "true";
    return B64("{\"alg\":\"HS256\"}") + "." + B64(p.dump()) + ".c2ln" + std::to_string(n);
}

struct Server {  // Atlas's three RPCs
    std::string key = "k&y";
    std::string code = "ACDE";
    std::string status = "pending";
    int requests = 0, polls = 0, refreshes = 0, issued = 0;
    bool down = false, refuseRefresh = false;
    std::string lastBearer, goodRefresh;
    json Pair() {
        ++issued;
        goodRefresh = Jwt("123456789012345678", 1000 + issued, true);
        return {{"status", "verified"}, {"access_token", Jwt("123456789012345678", issued)}, {"refresh_token", goodRefresh},
                {"expires_in", 3600}, {"refresh_token_expires_in", 2592000}};
    }
    HttpReply Post(const std::string& url, const std::string& bearer, const std::string& body) {
        HttpReply r;
        if (down) return r;
        r.ok = true;
        lastBearer = bearer;
        const bool keyed = url.find("http_key=k%26y") != std::string::npos;
        if (!keyed && bearer.empty()) return r.status = 401, r.body = "{\"error\":\"HTTP key required\"}", r;
        const json j = json::parse(body);
        r.status = 200;
        if (url.find("/v2/rpc/device/auth/request?unwrap") != std::string::npos) {
            ++requests;
            r.body = json{{"code", code}, {"expires_in", 300}}.dump();
        } else if (url.find("/device/auth/poll") != std::string::npos) {
            ++polls;
            r.body = j["code"] != code ? "{\"status\":\"expired\"}" : status == "verified" ? Pair().dump() : json{{"status", status}}.dump();
        } else {
            ++refreshes;
            if (refuseRefresh || (!goodRefresh.empty() && j["refresh_token"] != goodRefresh))
                return r.status = 401, r.body = "{\"message\":\"invalid or expired refresh token\"}", r;
            r.body = Pair().dump();
        }
        return r;
    }
    PostFn Fn() {
        return [this](const std::string& u, const std::string& b, const std::string& p) { return Post(u, b, p); };
    }
};

const char* kNotLinked =
    "[OVR-ORG-1234567890123456]\n Your Code is:\n>>> WXYZ <<<\nVisit https://echovrce.com/login/device to link your\nheadset";

}  // namespace

TEST(LoginConfig, DefaultHasServersAndNobody) {
    const std::string text = DefaultGameConfig();
    const ConfigView v = ReadConfig(text);
    EXPECT_TRUE(v.parsed);
    EXPECT_FALSE(v.passwordLogin);
    EXPECT_EQ(v.apiHost, "http://g.echovrce.com");
    EXPECT_EQ(text.find('?'), std::string::npos);  // no query: no account, no password
    const json j = json::parse(text);
    for (const char* k : {"loginservice_host", "configservice_host", "matchingservice_host", "transactionservice_host"})
        EXPECT_EQ(j[k].get<std::string>().rfind("ws://g.echovrce.com:80/", 0), 0u) << k;
    EXPECT_EQ(j["apiservice_host"], "http://g.echovrce.com/api");
    EXPECT_EQ(j["publisher_lock"], "echovrce");
    EXPECT_EQ(j.size(), 6u);
}

namespace {
struct Folder {
    std::string dir;
    Folder() {
        char t[] = "/data/local/tmp/evr_config_XXXXXX";
        const char* d = mkdtemp(t);
        dir = d != nullptr ? d : "";
    }
    ~Folder() {
        if (!dir.empty()) std::system(("rm -rf '" + dir + "'").c_str());
    }
    std::string Media() const { return dir + "/media/com.example"; }
    std::string Root() const { return Media() + "/files/EVR"; }
    std::string Config() const { return Media() + "/config.json"; }
};
}  // namespace

TEST(GameConfig, MissingFileAndFolderGetTheDefault) {
    Folder f;
    ASSERT_FALSE(f.dir.empty());
    EXPECT_STREQ(EnsureGameConfig(f.Config(), f.Root(), false).state, "missing");  // the test package
    EXPECT_NE(access(f.Media().c_str(), F_OK), 0);
    const GameConfigFile r = EnsureGameConfig(f.Config(), f.Root(), true);
    EXPECT_EQ(std::string(r.state).rfind("missing: the default one was written", 0), 0u) << r.state;
    EXPECT_EQ(r.text, DefaultGameConfig());
    EXPECT_EQ(evr::ReadFile(f.Config()), DefaultGameConfig());
    EXPECT_STREQ(EnsureGameConfig(f.Config(), f.Root(), true).state, "is the player's own");  // the next start
}

TEST(GameConfig, ExistingFileKeepsItsBytes) {
    Folder f;
    ASSERT_FALSE(f.dir.empty());
    ASSERT_TRUE(evr::MakeDirs(f.Media()));
    // The default up to 0.11.13, which later versions up to 1.0.2 replaced with theirs.
    const std::string old = R"({
  "apiservice_host": "https://g.echovrce.com",
  "configservice_host": "ws://g.echovrce.com:80/config",
  "loginservice_host": "ws://g.echovrce.com:80/login",
  "matchingservice_host": "ws://g.echovrce.com:80/matching",
  "publisher_lock": "echovrce",
  "serverdb_host": "ws://g.echovrce.com:80/serverdb",
  "transactionservice_host": "ws://g.echovrce.com:80/transaction"
}
)";
    const std::pair<std::string, const char*> cases[] = {
        {old, "player's own"},
        {"{ \"apiservice_host\" : \"http://global.echovrce.com:80/api\" }\r\n", "player's own"},
        {"", "EMPTY"},
        {" \n", "EMPTY"},
        {"{\"apiservice_host\": \"http", "NOT VALID JSON"},
        {"[1]", "NOT VALID JSON"},
    };
    for (const auto& [text, says] : cases) {
        ASSERT_TRUE(evr::WriteFileAtomic(f.Config(), text));
        const GameConfigFile r = EnsureGameConfig(f.Config(), f.Root(), true);
        EXPECT_NE(std::string(r.state).find(says), std::string::npos) << r.state;
        EXPECT_EQ(r.text, text);
        EXPECT_EQ(evr::ReadFile(f.Config()), text);
    }
}

TEST(GameConfig, UnwritablePlaceIsOnlyReported) {
    Folder f;
    ASSERT_FALSE(f.dir.empty());
    ASSERT_TRUE(evr::WriteFileAtomic(f.dir + "/media", "a file where the folder should be"));
    GameConfigFile r = EnsureGameConfig(f.Config(), f.Root(), true);  // ENOTDIR
    EXPECT_NE(std::string(r.state).find("left alone"), std::string::npos) << r.state;
    r = EnsureGameConfig("/proc/evr/config.json", "/proc/evr/files", true);
    EXPECT_NE(std::string(r.state).find("could NOT be written"), std::string::npos) << r.state;
    EXPECT_EQ(r.text, "");
    EXPECT_STREQ(EnsureGameConfig("", f.Root(), true).state, "has no known place");
}

TEST(LoginConfig, PasswordAndKeyAreSeen) {
    EXPECT_TRUE(ReadConfig(R"({"loginservice_host":"ws://h/login?discordid=1&password=x"})").passwordLogin);
    EXPECT_TRUE(ReadConfig(R"({"login_host":"ws://h/login?discordid=1&password=x"})").passwordLogin);
    EXPECT_FALSE(ReadConfig(R"({"loginservice_host":"ws://h/login?discordid=1"})").passwordLogin);
    EXPECT_EQ(ReadConfig(R"({"nevr_http_key":"abc"})").httpKey, "abc");
    EXPECT_FALSE(ReadConfig("not json").parsed);
}

TEST(LoginConfig, ApiAddress) {
    const std::string h = "https://g.echovrce.com";
    EXPECT_EQ(RedirectApi("https://api.readyatdawn.com/x", h), h + "/api");
    EXPECT_EQ(RedirectApi("http://192.168.1.2:80/api", h), h + "/api");
    EXPECT_EQ(RedirectApi("http://192.168.1.2:80/api", "http://192.168.1.2:7350"), "");
    EXPECT_EQ(RedirectApi("https://127.0.0.1:9", h), "");
    EXPECT_EQ(RedirectApi("http://g.echovrce.com:80/api", h), "");
    EXPECT_EQ(RedirectApi("http://g.echovrce.com:80/api", ReadConfig(DefaultGameConfig()).apiHost), "");  // the same server
    EXPECT_EQ(RedirectApi("http://g.echovrce.com:80/api", "http://global.echovrce.com:80"), "http://global.echovrce.com:80/api");
    EXPECT_EQ(RedirectApi("https://notreadyatdawn.com.example.org/", h), "");
    EXPECT_EQ(RedirectApi("https://api.readyatdawn.com", ""), "");
}

TEST(LoginSession, FreshInstallToSignedIn) {
    Server srv;
    Session s;
    std::int64_t t = 1000;
    bool save = false;
    s.Start("https://h", srv.key, Stored(), t);
    EXPECT_EQ(s.Where(), Phase::kNoCode);
    s.Step(t, srv.Fn(), &save);
    EXPECT_EQ(srv.requests, 0);  // nothing is asked for until a code is wanted
    s.WantCode(true);
    EXPECT_EQ(s.Step(t, srv.Fn(), &save), 4);
    EXPECT_EQ(s.Code(t), "ACDE");
    EXPECT_EQ(s.Account(), 0u);
    s.Step(t += 4, srv.Fn(), &save);
    EXPECT_FALSE(save);
    srv.status = "verified";
    s.Step(t += 4, srv.Fn(), &save);
    EXPECT_TRUE(save);
    EXPECT_EQ(s.Where(), Phase::kSignedIn);
    EXPECT_EQ(s.Code(t), "");
    EXPECT_EQ(s.Account(), 123456789012345678ull);
    EXPECT_FALSE(s.Access(t).empty());
    // The next start needs no request while the access token lasts.
    const Stored kept = DecodeStored(EncodeStored(s.Snapshot()));
    EXPECT_TRUE(kept == s.Snapshot());
    Session next;
    next.Start("https://h", srv.key, kept, t + 60);
    const int before = srv.requests + srv.polls + srv.refreshes;
    next.Step(t + 60, srv.Fn(), &save);
    EXPECT_EQ(srv.requests + srv.polls + srv.refreshes, before);
    EXPECT_EQ(next.Access(t + 60), kept.access);
    EXPECT_EQ(next.Account(), 123456789012345678ull);
}

TEST(LoginSession, RenewsAndRotates) {
    Server srv;
    srv.goodRefresh = Jwt("5", 1, true);
    Session s;
    bool save = false;
    Stored st{srv.goodRefresh, Jwt("5", 1), 5000, 900000};
    s.Start("https://h", srv.key, st, 6000);
    EXPECT_TRUE(s.RenewalDue(6000));
    EXPECT_EQ(s.Access(6000), "");
    s.Step(6000, srv.Fn(), &save);
    EXPECT_TRUE(save);
    EXPECT_FALSE(s.RenewalDue(6000));
    EXPECT_EQ(s.Snapshot().refresh, srv.goodRefresh);
    s.Step(6000 + 3600 - 299, srv.Fn(), &save);  // five minutes before it ends
    EXPECT_EQ(srv.refreshes, 2);
}

TEST(LoginSession, NoNetworkKeepsTheSession) {
    Server srv;
    srv.down = true;
    Session s;
    bool save = false;
    Stored st{Jwt("5", 1, true), "", 0, 900000};
    s.Start("https://h", srv.key, st, 6000);
    std::int64_t t = 6000;
    for (int i = 0; i < 50; ++i) {
        t += s.Step(t, srv.Fn(), &save);
        EXPECT_FALSE(save);
    }
    EXPECT_EQ(s.Snapshot().refresh, st.refresh);
    srv.down = false;
    srv.goodRefresh = st.refresh;
    for (int i = 0; i < 20 && !save; ++i) t += s.Step(t, srv.Fn(), &save);
    EXPECT_EQ(s.Where(), Phase::kSignedIn);
}

TEST(LoginSession, RefusedSessionGoesBackToACode) {
    Server srv;
    srv.refuseRefresh = true;
    Session s;
    bool save = false;
    s.Start("https://h", srv.key, Stored{Jwt("5", 1, true), "", 0, 900000}, 6000);
    s.WantCode(true);
    s.Step(6000, srv.Fn(), &save);
    EXPECT_TRUE(save);
    EXPECT_TRUE(s.Snapshot().refresh.empty());
    EXPECT_EQ(s.Account(), 0u);
    s.Step(6001, srv.Fn(), &save);
    EXPECT_EQ(s.Code(6001), "ACDE");
}

TEST(LoginSession, WithoutAServerKey) {
    Server srv;
    Session s;
    bool save = false;
    s.Start("https://h", "", Stored(), 1);
    s.WantCode(true);
    s.Step(1, srv.Fn(), &save);
    EXPECT_EQ(s.Where(), Phase::kOff);
    EXPECT_EQ(srv.requests, 0);
    // A held session is renewed under its own access token while that still lasts.
    srv.goodRefresh = Jwt("5", 1, true);
    s.Start("https://h", "", Stored{srv.goodRefresh, Jwt("5", 1), 1200, 900000}, 1000);
    s.Step(1000, srv.Fn(), &save);
    EXPECT_TRUE(save);
    EXPECT_EQ(srv.lastBearer, Jwt("5", 1));
    // A missing key is not a refused session: nothing is thrown away.
    s.Start("https://h", "", Stored{srv.goodRefresh, "", 0, 900000}, 9000);
    s.Step(9000, srv.Fn(), &save);
    EXPECT_FALSE(save);
    EXPECT_EQ(s.Snapshot().refresh, srv.goodRefresh);
}

TEST(LoginSession, CodeRunsOutAndIsReplaced) {
    Server srv;
    Session s;
    bool save = false;
    s.Start("https://h", srv.key, Stored(), 0);
    s.WantCode(true);
    s.Step(0, srv.Fn(), &save);
    srv.code = "WXYZ";
    EXPECT_EQ(s.Code(299), "");
    s.Step(300, srv.Fn(), &save);
    EXPECT_EQ(s.Code(300), "WXYZ");
    EXPECT_EQ(srv.requests, 2);
}

TEST(LoginSession, StoredGarbageIsNoSession) {
    for (const char* t : {"", "x", "[]", "{}", R"({"refresh_token":5})", R"({"refresh_token":"a b\r\nX: y"})"})
        EXPECT_TRUE(DecodeStored(t).refresh.empty()) << t;
    EXPECT_EQ(AccountOfToken("a.b.c"), 0u);
    EXPECT_EQ(AccountOfToken("nodots"), 0u);
    EXPECT_EQ(AccountOfToken(Jwt("12x", 1)), 0u);
}

TEST(LoginPage, TellsThePlayerWhatToDo) {
    EXPECT_EQ(ServerLinkCode(kNotLinked), "WXYZ");
    EXPECT_EQ(ServerLinkCode("Your Code is: >>> \nWXYZ <<<"), "WXYZ");
    const std::string both = LinkPage(kNotLinked, "ACDE", false);
    EXPECT_NE(both.find("echovrce.com/device and enter   ACDE"), std::string::npos);
    EXPECT_NE(both.find("/link WXYZ"), std::string::npos);
    EXPECT_NE(LinkPage(kNotLinked, "", false).find("/link WXYZ"), std::string::npos);
    EXPECT_EQ(LinkPage(kNotLinked, "", false).find("echovrce.com/device"), std::string::npos);  // a build without the server key
    EXPECT_NE(LinkPage(kNotLinked, "", true).find("Restart"), std::string::npos);
    const std::string pw = "name/OVR-ORG-1\n session authentication failed:\naccount requires password\nauthentication";
    EXPECT_TRUE(NeedsWebSignIn(pw));
    EXPECT_NE(LinkPage(pw, "ACDE", false).find("ACDE"), std::string::npos);
    EXPECT_EQ(LinkPage(pw, "ACDE", false).find("/link"), std::string::npos);
    EXPECT_EQ(LinkPage("Account disabled by EchoVRCE Admins\nx", "ACDE", false), "");
    for (const std::string& t : {both, LinkPage(pw, "", false), LinkPage(kNotLinked, "", false), LinkPage(pw, "", true)})
        EXPECT_LE(std::count(t.begin(), t.end(), '\n'), 3) << t;  // the game shows four lines
}

TEST(LoginPage, TheButtonsCode) {
    const std::string link = "Your Code is: >>> HSHD <<<\nGo to the Discord and use /link";
    const std::string web = "account requires password authentication";
    EXPECT_EQ(ButtonCode(link, "ACDE"), "HSHD");  // the server's own first
    EXPECT_EQ(ButtonCode(web, "ACDE"), "ACDE");
    EXPECT_EQ(ButtonCode(web, ""), "");  // none on offer yet
    EXPECT_EQ(ButtonCode("Account disabled by EchoVRCE Admins", "ACDE"), "");
    EXPECT_EQ(ButtonCode("Select code >>> 32 <<<", "ACDE"), "");
}

TEST(LoginConnection, AnUnansweredTokenIsNotSentAgain) {
    BearerWatch w;
    EXPECT_FALSE(w.Refused());  // first connection
    w.Sent();
    EXPECT_TRUE(w.Answered());
    EXPECT_FALSE(w.Refused());  // it was answered: a later reconnect carries a token again
    w.Sent();
    EXPECT_TRUE(w.Refused());   // 401: this one goes without
    EXPECT_FALSE(w.Refused());  // and the next may carry the renewed one
    EXPECT_FALSE(w.Answered());
}

TEST(LoginConnection, BearerOnTheLoginRequestOnly) {
    const std::string req =
        "GET /login?a=1 HTTP/1.1\r\nHost: g.echovrce.com:80\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\n\r\n";
    EXPECT_TRUE(IsLoginRequest(req));
    EXPECT_TRUE(IsLoginRequest("GET /login HTTP/1.1\r\n\r\n"));
    EXPECT_FALSE(IsLoginRequest("GET /config HTTP/1.1\r\n\r\n"));
    EXPECT_FALSE(IsLoginRequest("GET /config?x=/login HTTP/1.1\r\n\r\n"));
    const std::string tok = Jwt("5", 1);
    const std::string out = WithBearer(req, tok);
    EXPECT_EQ(out, "GET /login?a=1 HTTP/1.1\r\nAuthorization: Bearer " + tok + req.substr(req.find("\r\n")));
    EXPECT_EQ(WithBearer(out, tok), out);  // once
    EXPECT_EQ(WithBearer(req, ""), req);
    EXPECT_EQ(WithBearer(req, "abcdefgh\r\nX: y"), req);
    EXPECT_EQ(WithBearer("not http", tok), "not http");
}
