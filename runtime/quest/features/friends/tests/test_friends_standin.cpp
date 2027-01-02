// The FRIENDS request side against a stand-in server of our own (made-up friends, made-up ids), through the Quest's
// real evr::Http (runtime/quest/platform + crates/evr-http-quest), and the stage-B gate of Install end to end.
// The server listens on 127.0.0.1 inside this process; the container runs with --network none.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "features/friends/friends.h"
#include "features/friends/friends_roster.h"
#include "platform/evr_http_quest.h"
#include "platform/platform.h"
#include "social/social.h"

// platform/crypto_quest.cpp's, without the Monocypher that file needs.
std::string evr::Sha256Hex(const std::string& bytes) {
    uint8_t d[32];
    evr_sha256(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), d);
    std::string out;
    for (uint8_t b : d) (out += "0123456789abcdef"[b >> 4]) += "0123456789abcdef"[b & 15];
    return out;
}

using namespace evr::quest::friends;

namespace {

const char* kChannel = R"({"channel":"beta","feed":"https://x/devtest/manifest.signed.json"})";

struct Seen {
    std::string method, target, auth;
};

class StandIn {
public:
    StandIn() {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        socklen_t n = sizeof(a);
        getsockname(fd_, reinterpret_cast<sockaddr*>(&a), &n);
        port_ = ntohs(a.sin_port);
        listen(fd_, 16);
        thread_ = std::thread([this] { Loop(); });
    }
    ~StandIn() {
        stop_ = true;
        shutdown(fd_, SHUT_RDWR);
        close(fd_);
        thread_.join();
    }
    std::string Base() const { return "http://127.0.0.1:" + std::to_string(port_); }
    void Answer(int status, std::string body) {
        std::lock_guard<std::mutex> l(mu_);
        status_ = status;
        body_ = std::move(body);
    }
    std::vector<Seen> Requests() {
        std::lock_guard<std::mutex> l(mu_);
        return seen_;
    }

private:
    void Loop() {
        while (!stop_) {
            const int c = accept(fd_, nullptr, nullptr);
            if (c < 0) continue;
            std::string req;
            char buf[4096];
            while (req.find("\r\n\r\n") == std::string::npos) {
                const ssize_t k = read(c, buf, sizeof(buf));
                if (k <= 0) break;
                req.append(buf, static_cast<size_t>(k));
            }
            Seen s;
            const size_t sp1 = req.find(' '), sp2 = req.find(' ', sp1 + 1);
            if (sp1 != std::string::npos && sp2 != std::string::npos) {
                s.method = req.substr(0, sp1);
                s.target = req.substr(sp1 + 1, sp2 - sp1 - 1);
            }
            for (const char* h : {"\r\nauthorization: ", "\r\nAuthorization: "}) {
                const size_t at = req.find(h);
                if (at != std::string::npos) s.auth = req.substr(at + std::strlen(h), req.find("\r\n", at + 2) - at - std::strlen(h));
            }
            int status;
            std::string body;
            {
                std::lock_guard<std::mutex> l(mu_);
                seen_.push_back(s);
                status = status_;
                body = s.target == "/evr/runtime/channel" ? kChannel : body_;
            }
            const std::string head = "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\n"
                                     "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
            const std::string all = head + body;
            size_t off = 0;
            while (off < all.size()) {
                const ssize_t k = write(c, all.data() + off, all.size() - off);
                if (k <= 0) break;
                off += static_cast<size_t>(k);
            }
            close(c);
        }
    }
    int fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex mu_;
    int status_ = 200;
    std::string body_ = "{}";
    std::vector<Seen> seen_;
};

// Made-up friends with made-up ids.
const char* kRoster =
    R"({"friends":[{"state":0,"user":{"id":"00000000-0000-4000-8000-00000000000b","username":"test_bravo","online":false}},)"
    R"({"state":0,"user":{"id":"00000000-0000-4000-8000-00000000000a","display_name":"Test Alpha","online":true}},)"
    R"({"state":2,"user":{"id":"00000000-0000-4000-8000-00000000000c","username":"test_pending"}}]})";

evr::HttpReply RealHttp(const char* m, const std::string& u, const std::string& b, const std::string& p, std::size_t mx) {
    return evr::Http(m, u, b, p, mx);
}

}  // namespace

TEST(FriendsStandIn, RosterFilledThroughRealHttp) {
    StandIn s;
    s.Answer(200, kRoster);
    evr_social::Roster r;
    const FetchResult f = FetchRoster(s.Base(), "test-token-1", RealHttp, &r);
    ASSERT_EQ(f.status, FetchStatus::kOk) << FetchStatusName(f.status) << " status=" << f.httpStatus;
    ASSERT_EQ(r.Count(), 2u);
    EXPECT_STREQ(r.NameAt(0), "Test Alpha");
    EXPECT_TRUE(r.OnlineAt(0));
    EXPECT_STREQ(r.NameAt(1), "test_bravo");
    EXPECT_EQ(f.skipped, 1u);
    const auto seen = s.Requests();
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0].method, "GET");
    EXPECT_EQ(seen[0].target, "/v2/friend?limit=100&state=0");
    EXPECT_EQ(seen[0].auth, "Bearer test-token-1");
}

TEST(FriendsStandIn, MalformedAnswerHandled) {
    StandIn s;
    s.Answer(200, "{\"friends\": [ {\"state\":0, \"user\": ");
    evr_social::Roster r;
    r.friends_.push_back({1, 0, "keep", "keep", "", true});
    EXPECT_EQ(FetchRoster(s.Base(), "t", RealHttp, &r).status, FetchStatus::kMalformed);
    EXPECT_EQ(r.Count(), 1u);
    s.Answer(500, "{\"error\":\"x\"}");
    EXPECT_EQ(FetchRoster(s.Base(), "t", RealHttp, &r).status, FetchStatus::kBadStatus);
    EXPECT_EQ(r.Count(), 1u);
}

TEST(FriendsStandIn, SizeCapRespected) {
    StandIn s;
    std::string big = "{\"friends\":[],\"pad\":\"" + std::string(kMaxReplyBytes + 1000, 'p') + "\"}";
    s.Answer(200, big);
    evr_social::Roster r;
    const FetchResult f = FetchRoster(s.Base(), "t", RealHttp, &r);
    EXPECT_EQ(f.status, FetchStatus::kTooBig) << FetchStatusName(f.status) << " bytes=" << f.bytes;
    EXPECT_LE(f.bytes, kMaxReplyBytes);
    // Just under the cap is accepted.
    s.Answer(200, "{\"friends\":[],\"pad\":\"" + std::string(kMaxReplyBytes - 100, 'p') + "\"}");
    EXPECT_EQ(FetchRoster(s.Base(), "t", RealHttp, &r).status, FetchStatus::kOk);
}

// Install's stage-B gate: no switch -> no worker; switch without address -> no worker and no request; switch + address
// without token -> no request; a token -> one request and the panel's data model (evr_social::Friends) filled on OnFrame.
TEST(FriendsStandIn, InstallGateEndToEnd) {
    StandIn s;
    s.Answer(200, kRoster);
    const std::string root = "tmp/evrq-p2-root";
    std::system(("rm -rf " + root + " && mkdir -p " + root).c_str());
    ASSERT_TRUE(evr::MakeDirs(root + "/data"));
    evr::SetDataDir(root + "/data");
    std::ofstream(root + "/evr-look-friends").put('\n');  // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A
    InstallResult a = Install(root, 0);
    EXPECT_FALSE(a.stageB);
    EXPECT_FALSE(a.worker);
    std::remove((root + "/evr-look-friends").c_str());
    std::ofstream(root + "/evr-on-friends").put('\n');
    InstallResult b = Install(root, 0);
    EXPECT_TRUE(b.stageB);
    EXPECT_FALSE(b.worker);
    std::ofstream(root + "/evr-friends-service") << s.Base() << "\n";
    InstallResult c = Install(root, 0);
    EXPECT_TRUE(c.worker);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(s.Requests().size(), 0u) << "no token: no request";
    SetTokenSource([] { return std::string("test-token-2"); });
    evr_social::RefreshSoon();
    for (int i = 0; i < 50 && evr_social::Friends()->Count() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        OnFrame();
    }
    ASSERT_EQ(evr_social::Friends()->Count(), 2u);
    EXPECT_STREQ(evr_social::Friends()->NameAt(0), "Test Alpha");
    const auto seen = s.Requests();
    ASSERT_GE(seen.size(), 1u);
    EXPECT_EQ(seen[0].auth, "Bearer test-token-2");
    EXPECT_EQ(seen[0].target, "/v2/friend?limit=100&state=0");
    for (const auto& q : seen)  // the friends, where they are (social/presence.h), the update channel
        EXPECT_TRUE(q.target == "/v2/friend?limit=100&state=0" || q.target == "/v2/rpc/friends/presence?unwrap" ||
                    q.target == "/evr/runtime/channel") << q.target;
    // The channel goes into the loader's file, one folder above the runtime's data (updates/channel_after_login.h).
    std::string kept;
    for (int i = 0; i < 50 && kept.empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        kept = evr::ReadFile(root + "/channel.json");
    }
    EXPECT_NE(kept.find("\"feed\":\"https://x/devtest/manifest.signed.json\""), std::string::npos) << kept;
    EXPECT_NE(kept.find("\"server\":\"" + evr::Sha256Hex(s.Base()).substr(0, 16) + "\""), std::string::npos) << kept;
}

// Lane B14: one address for every feature. Without evr-friends-service the base is features/social's (the base source);
// with the file, the file decides, even when it is invalid and social has a base.
TEST(FriendsStandIn, BaseFromSocialUnlessOwnFileExists) {
    StandIn s;
    s.Answer(200, kRoster);
    const std::string root = "tmp/evrq-b14-friends-root";
    std::system(("rm -rf " + root + " && mkdir -p " + root).c_str());
    std::ofstream(root + "/evr-on-friends").put('\n');
    SetBaseSource(nullptr);
    EXPECT_FALSE(Install(root, 0).worker) << "no file, no social base: no worker";
    SetBaseSource([&s] { return s.Base(); });
    EXPECT_TRUE(Install(root, 0).worker) << "no file: social's base";
    std::ofstream(root + "/evr-friends-service") << "ftp://not-an-address\n";
    EXPECT_FALSE(Install(root, 0).worker) << "own file wins over social's base";
    SetBaseSource(nullptr);
}
