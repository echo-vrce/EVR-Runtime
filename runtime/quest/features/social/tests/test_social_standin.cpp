// social::Install / Token against a STAND-IN token service on 127.0.0.1 (a tiny HTTP server in this process), through
// the real platform layer (evr::Http). Checks the gates: no switch -> no request; switch + token file -> the token, no
// request; switch + login file + address -> exactly one POST /evr/runtime/token, then the cache. All credentials are
// test strings.
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#include "features/social/social_quest.h"
#include "social/login_key.h"

using namespace evr::quest::social;

namespace {

struct StandIn {
    int fd = -1;
    int port = 0;
    std::atomic<int> requests{0};
    std::mutex m;
    std::string lastRequest;
    std::string replyBody = "{\"access_token\":\"standin-token-0001\",\"expires_in\":3600}";
    void Start() {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        listen(fd, 8);
        socklen_t len = sizeof(a);
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        std::thread([this] { Loop(); }).detach();
    }
    void Loop() {
        for (;;) {
            const int c = accept(fd, nullptr, nullptr);
            if (c < 0) return;
            std::string req;
            char buf[4096];
            std::size_t want = std::string::npos;
            for (;;) {
                const ssize_t n = recv(c, buf, sizeof(buf), 0);
                if (n <= 0) break;
                req.append(buf, static_cast<std::size_t>(n));
                const std::size_t h = req.find("\r\n\r\n");
                if (h != std::string::npos && want == std::string::npos) {
                    std::size_t cl = 0;
                    const std::size_t p = req.find("ontent-Length:");
                    if (p != std::string::npos) cl = std::strtoul(req.c_str() + p + 14, nullptr, 10);
                    want = h + 4 + cl;
                }
                if (want != std::string::npos && req.size() >= want) break;
            }
            ++requests;
            {
                std::lock_guard<std::mutex> l(m);
                lastRequest = req;
            }
            const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                                     std::to_string(replyBody.size()) + "\r\nConnection: close\r\n\r\n" + replyBody;
            send(c, resp.data(), resp.size(), 0);
            close(c);
        }
    }
};

StandIn& Server() {
    static StandIn* s = [] {
        auto* x = new StandIn;
        x->Start();
        return x;
    }();
    return *s;
}

std::string Dir(const char* name) {
    const std::string d = std::string("tmp/evr-social-") + name + "-" + std::to_string(getpid());
    std::string cmd = "mkdir -p " + d;
    EXPECT_EQ(std::system(cmd.c_str()), 0);
    return d;
}
void Put(const std::string& path, const std::string& text) { std::ofstream(path) << text; }

}  // namespace

TEST(SocialStandIn, NoSwitchNoTokenNoRequest) {
    const std::string d = Dir("off");
    Put(d + "/evr-look-social", "");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port));
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    Put(d + "/evr-social-token", "file-token-0001");
    const int before = Server().requests;
    const InstallResult r = Install(d, 0);
    EXPECT_FALSE(r.stageB);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(ServiceBase(), "");
    EXPECT_EQ(AccountId(), 0u);
    EXPECT_EQ(Server().requests, before);
}

TEST(SocialStandIn, TokenFileWinsWithoutARequest) {
    const std::string d = Dir("file");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port));
    Put(d + "/evr-social-token", "file-token-0001\n");
    Put(d + "/evr-social-account", "123456789012345678\n");
    const int before = Server().requests;
    const InstallResult r = Install(d, 0);
    EXPECT_TRUE(r.stageB && r.address && r.tokenFile && r.accountId);
    EXPECT_FALSE(r.gameToken);
    EXPECT_EQ(Token(), "file-token-0001");
    EXPECT_EQ(AccountId(), 123456789012345678ULL);
    EXPECT_EQ(Server().requests, before);
}

TEST(SocialStandIn, LoginFileExchangesOnceThenCaches) {
    const std::string d = Dir("login");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port) + "/");
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    const int before = Server().requests;
    const InstallResult r = Install(d, 0);
    EXPECT_TRUE(r.loginFile && r.accountId);
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(Server().requests, before + 1);
    std::string req;
    {
        std::lock_guard<std::mutex> l(Server().m);
        req = Server().lastRequest;
    }
    EXPECT_EQ(req.rfind("POST /evr/runtime/token ", 0), 0u) << req.substr(0, 40);
    EXPECT_NE(req.find("{\"discord_id\":\"42\",\"password\":\"test-pw\"}"), std::string::npos);
    EXPECT_EQ(req.find("Authorization"), std::string::npos);
    EXPECT_EQ(AccountId(), 42u);
}

TEST(SocialStandIn, TheGamesThreadNeverMakesTheRequest) {
    const std::string d = Dir("gamethread");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port) + "/");
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    Install(d, 0);
    const int before = Server().requests;
    std::string first = "x", asked, then;
    std::thread game([&] {
        GameThread();
        first = Token();
        const int after = Server().requests;
        std::thread([&] { asked = Token(); }).join();
        then = Token();
        EXPECT_EQ(after, before);
    });
    game.join();
    EXPECT_EQ(first, "");
    EXPECT_EQ(asked, "standin-token-0001");
    EXPECT_EQ(then, "standin-token-0001");
    EXPECT_EQ(Server().requests, before + 1);
}

TEST(SocialStandIn, TokenNowNeverMakesTheRequestOnAnyThread) {
    const std::string d = Dir("tokennow");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port) + "/");
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    Install(d, 0);
    const int before = Server().requests;
    std::string first = "x";
    std::thread([&] { first = TokenNow(); }).join();  // not the thread GameThread named
    EXPECT_EQ(first, "");
    EXPECT_EQ(Server().requests, before);
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(TokenNow(), "standin-token-0001");
    EXPECT_EQ(Server().requests, before + 1);
}

TEST(SocialStandIn, SwitchWithoutSourceSendsNothing) {
    const std::string d = Dir("none");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-service", "http://127.0.0.1:" + std::to_string(Server().port));
    const int before = Server().requests;
    Install(d, 0);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(Server().requests, before);
}

TEST(SocialStandIn, LoginWithoutAddressSendsNothing) {
    const std::string d = Dir("noaddr");
    Put(d + "/evr-on-social", "");
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    const int before = Server().requests;
    Install(d, 0);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(Server().requests, before);
}

#include <iterator>
#include "features/social/social_token.h"

// ---- Lane B14: the GAME's config.json is the default source (owner's decision 2026-12-20T19:59Z). Every value is a
// made-up test string: id 777000111222, password "madeup-pw+x", the stand-in on 127.0.0.1.
namespace {
std::string Cfg(const std::string& api, const std::string& loginQuery) {
    std::string j = "{";
    if (!api.empty()) j += "\"apiservice_host\":\"" + api + "\",";
    j += "\"loginservice_host\":\"ws://login.invalid/login?" + loginQuery + "&ign=n\"}";
    return j;
}
std::string Here() { return "http://127.0.0.1:" + std::to_string(Server().port); }
std::string LastBody() {
    std::lock_guard<std::mutex> l(Server().m);
    const std::size_t p = Server().lastRequest.find("\r\n\r\n");
    return p == std::string::npos ? "" : Server().lastRequest.substr(p + 4);
}
int g_configReads = 0;
std::string g_configPath;
std::string CountingReader(const std::string& path) {
    if (path == g_configPath) ++g_configReads;
    std::ifstream f(path);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

TEST(SocialGameConfig, PathFromTheLoaderRoot) {
    EXPECT_EQ(GameConfigPathFromRoot("/sdcard/Android/media/com.readyatdawn.afk/files/EVR"),
              "/sdcard/Android/media/com.readyatdawn.afk/config.json");
    EXPECT_EQ(GameConfigPathFromRoot("/sdcard/Android/media/p/files/EVR/"), "/sdcard/Android/media/p/config.json");
    EXPECT_EQ(GameConfigPathFromRoot("tmp/elsewhere"), "");
}

TEST(SocialGameConfig, GoodConfigExchangesWithItsOwnLogin) {
    const std::string d = Dir("cfg-good");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg(Here() + "/", "discordid=777000111222&password=madeup-pw%2Bx"));
    const int before = Server().requests;
    const InstallResult r = Install(d, 0, d + "/config.json");
    EXPECT_TRUE(r.gameConfig && r.gameConfigLogin && r.address && r.accountId);
    EXPECT_STREQ(r.source, "game config");
    EXPECT_EQ(ServiceBase(), Here());
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(Server().requests, before + 1);
    EXPECT_EQ(LastBody(), "{\"discord_id\":\"777000111222\",\"password\":\"madeup-pw+x\"}");
    EXPECT_EQ(AccountId(), 777000111222ULL);
}

TEST(SocialGameConfig, SecondSpellingOfTheId) {
    const std::string d = Dir("cfg-spell");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg(Here(), "discord_id=777000111222&password=madeup-pw"));
    Install(d, 0, d + "/config.json");
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(AccountId(), 777000111222ULL);
}

TEST(SocialGameConfig, NoApiHostSendsNothing) {
    const std::string d = Dir("cfg-noapi");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg("", "discordid=777000111222&password=madeup-pw"));
    const int before = Server().requests;
    const InstallResult r = Install(d, 0, d + "/config.json");
    EXPECT_FALSE(r.address);
    EXPECT_STREQ(r.source, "none");
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(ServiceBase(), "");
    EXPECT_EQ(Server().requests, before);
}

TEST(SocialGameConfig, NoCredentialsSendsNothingButKeepsTheAddress) {
    const std::string d = Dir("cfg-nologin");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg(Here(), "auth=madeup-pw&displayname=n"));
    const int before = Server().requests;
    const InstallResult r = Install(d, 0, d + "/config.json");
    EXPECT_TRUE(r.address);
    EXPECT_FALSE(r.gameConfigLogin);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(ServiceBase(), Here());
    EXPECT_EQ(Server().requests, before);
}

// The usual player: linked with the code, no password anywhere. The game's login is enough, and says who they are.
TEST(SocialGameConfig, NoCredentialsButLoggedIn) {
    const std::string d = Dir("cfg-code");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg(Here(), "displayname=n"));
    Install(d, 0, d + "/config.json");
    const std::string keep = Server().replyBody;
    Server().replyBody = "{\"access_token\":\"tok-by-login-1\",\"expires_in\":600,\"discord_id\":\"777000111222\"}";
    const int before = Server().requests;
    EXPECT_EQ(Token(), "");  // the game has not logged in
    evr_social::login_key::DeclaredFlag() = true;
    EXPECT_EQ(TokenNow(), "");
    EXPECT_EQ(Server().requests, before);
    EXPECT_EQ(Token(), "tok-by-login-1");
    EXPECT_EQ(TokenNow(), "tok-by-login-1");
    EXPECT_EQ(Server().requests, before + 1);
    EXPECT_EQ(AccountId(), 777000111222ULL);
    evr_social::login_key::DeclaredFlag() = false;
    Server().replyBody = keep;
}

TEST(SocialGameConfig, MalformedJsonSendsNothing) {
    const std::string d = Dir("cfg-bad");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", "{\"apiservice_host\": \"" + Here() + "\", \"loginservice_host\": ");
    const int before = Server().requests;
    const InstallResult r = Install(d, 0, d + "/config.json");
    EXPECT_TRUE(r.gameConfig);
    EXPECT_FALSE(r.address || r.gameConfigLogin);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(Server().requests, before);
}

TEST(SocialGameConfig, OverrideOrder) {
    const std::string d = Dir("cfg-order");
    Put(d + "/evr-on-social", "");
    Put(d + "/config.json", Cfg(Here(), "discordid=777000111222&password=madeup-pw"));
    // 1. the token file beats everything, with no request
    Put(d + "/evr-social-token", "file-token-0001\n");
    int before = Server().requests;
    EXPECT_STREQ(Install(d, 0, d + "/config.json").source, "evr-social-token");
    EXPECT_EQ(Token(), "file-token-0001");
    EXPECT_EQ(Server().requests, before);
    std::remove((d + "/evr-social-token").c_str());
    // 2. a login file WITHOUT the address file does not override: the game config's login is used
    Put(d + "/evr-social-login", "42\ntest-pw\n");
    before = Server().requests;
    EXPECT_STREQ(Install(d, 0, d + "/config.json").source, "game config");
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(LastBody(), "{\"discord_id\":\"777000111222\",\"password\":\"madeup-pw\"}");
    // 3. login file + address file beat the game config
    Put(d + "/evr-social-service", Here() + "/\n");
    EXPECT_STREQ(Install(d, 0, d + "/config.json").source, "evr-social-login");
    EXPECT_EQ(Token(), "standin-token-0001");
    EXPECT_EQ(LastBody(), "{\"discord_id\":\"42\",\"password\":\"test-pw\"}");
    EXPECT_EQ(AccountId(), 42u);
    EXPECT_EQ(Server().requests, before + 2);
}

TEST(SocialGameConfig, NoSwitchNeverOpensTheGameConfig) {
    const std::string d = Dir("cfg-closed");
    g_configPath = d + "/config.json";
    Put(g_configPath, Cfg(Here(), "discordid=777000111222&password=madeup-pw"));
    Put(d + "/evr-look-social", "");  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
    g_configReads = 0;
    SetFileReaderForTest(&CountingReader);
    const int before = Server().requests;
    EXPECT_FALSE(Install(d, 0, g_configPath).stageB);
    EXPECT_EQ(Token(), "");
    EXPECT_EQ(g_configReads, 0);
    EXPECT_EQ(Server().requests, before);
    std::remove((d + "/evr-look-social").c_str());
    Put(d + "/evr-on-social", "");  // positive control: with the switch it is read exactly once
    Install(d, 0, g_configPath);
    EXPECT_EQ(g_configReads, 1);
    SetFileReaderForTest(nullptr);
}
