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
    const std::string d = std::string("/tmp/evr-social-") + name + "-" + std::to_string(getpid());
    std::string cmd = "mkdir -p " + d;
    EXPECT_EQ(std::system(cmd.c_str()), 0);
    return d;
}
void Put(const std::string& path, const std::string& text) { std::ofstream(path) << text; }

}  // namespace

TEST(SocialStandIn, NoSwitchNoTokenNoRequest) {
    const std::string d = Dir("off");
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
