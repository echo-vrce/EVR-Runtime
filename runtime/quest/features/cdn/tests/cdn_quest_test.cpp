// The Quest CDN client against stand-in servers of its own (tests/run_container.sh runs it with --network none).
// Every key is generated here; every guild id is made up; every server is a socket on 127.0.0.1 / 127.0.0.2 in this
// process. Cases (a)-(g) are lane Q1's brief; (h) the two switches.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

extern "C" {
#include "monocypher-ed25519.h"
}

#include "cdn/cdn_catalog.h"
#include "features/cdn/cdn_quest.h"
#include "platform/platform.h"

namespace {

namespace cdn = evr::quest::cdn;
namespace fp = nevr_friends_package;

// ---- a stand-in HTTP/1.1 server: one connection at a time, Connection: close ----
struct Req {
    std::string path, auth;
};
struct Resp {
    int status = 200;
    std::string body;
    std::string extra;         // more header lines, each ending "\r\n"
    std::size_t bigBytes = 0;  // > 0: announce and stream this many zero bytes instead of body
};

class Server {
public:
    explicit Server(const char* ip) {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        inet_pton(AF_INET, ip, &a.sin_addr);
        bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(fd_, 16);
        socklen_t n = sizeof a;
        getsockname(fd_, reinterpret_cast<sockaddr*>(&a), &n);
        url = std::string("http://") + ip + ":" + std::to_string(ntohs(a.sin_port));
        th_ = std::thread([this] { Loop(); });
    }
    ~Server() {
        stop_ = true;
        shutdown(fd_, SHUT_RDWR);
        close(fd_);
        th_.join();
    }
    void Set(const std::string& path, Resp r) {
        std::lock_guard<std::mutex> l(mu_);
        routes_[path] = std::move(r);
    }
    std::vector<Req> Reqs() {
        std::lock_guard<std::mutex> l(mu_);
        return reqs_;
    }
    void Clear() {
        std::lock_guard<std::mutex> l(mu_);
        reqs_.clear();
    }
    bool Saw(const std::string& path) {
        for (const Req& r : Reqs())
            if (r.path == path) return true;
        return false;
    }
    std::string AuthOf(const std::string& path) {
        for (const Req& r : Reqs())
            if (r.path == path) return r.auth;
        return "<not requested>";
    }
    std::string url;
    std::atomic<std::size_t> bigSent{0};

private:
    void Loop() {
        while (!stop_) {
            const int c = accept(fd_, nullptr, nullptr);
            if (c < 0) {
                if (stop_) return;
                continue;
            }
            Serve(c);
            close(c);
        }
    }
    void Serve(int c) {
        std::string in;
        char buf[4096];
        while (in.find("\r\n\r\n") == std::string::npos && in.size() < 65536) {
            const ssize_t k = recv(c, buf, sizeof buf, 0);
            if (k <= 0) return;
            in.append(buf, static_cast<std::size_t>(k));
        }
        Req q;
        const std::size_t sp1 = in.find(' '), sp2 = in.find(' ', sp1 + 1);
        q.path = in.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string lower = in;
        for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const std::size_t ah = lower.find("\r\nauthorization:");
        if (ah != std::string::npos) {
            std::size_t s = ah + 16;
            while (s < in.size() && in[s] == ' ') ++s;
            q.auth = in.substr(s, in.find("\r\n", s) - s);
        }
        Resp r;
        {
            std::lock_guard<std::mutex> l(mu_);
            reqs_.push_back(q);
            auto it = routes_.find(q.path);
            if (it == routes_.end()) r.status = 404;
            else r = it->second;
        }
        const std::size_t len = r.bigBytes ? r.bigBytes : r.body.size();
        std::string head = "HTTP/1.1 " + std::to_string(r.status) + " X\r\nContent-Length: " + std::to_string(len) +
                           "\r\nConnection: close\r\n" + r.extra + "\r\n";
        if (!SendAll(c, head)) return;
        if (!r.bigBytes) {
            SendAll(c, r.body);
            return;
        }
        const std::string chunk(65536, '\0');
        std::size_t sent = 0;
        while (sent < r.bigBytes) {
            const ssize_t k = send(c, chunk.data(), chunk.size(), MSG_NOSIGNAL);
            if (k <= 0) break;
            sent += static_cast<std::size_t>(k);
        }
        bigSent = sent;
    }
    static bool SendAll(int c, const std::string& s) {
        std::size_t at = 0;
        while (at < s.size()) {
            const ssize_t k = send(c, s.data() + at, s.size() - at, MSG_NOSIGNAL);
            if (k <= 0) return false;
            at += static_cast<std::size_t>(k);
        }
        return true;
    }
    int fd_ = -1;
    std::atomic<bool> stop_{false};
    std::thread th_;
    std::mutex mu_;
    std::map<std::string, Resp> routes_;
    std::vector<Req> reqs_;
};

// ---- test keys, envelopes, files ----
struct Keypair {
    std::uint8_t sk[64], pk[32];
};
Keypair NewKey() {
    Keypair k;
    std::uint8_t seed[32];
    const int f = open("/dev/urandom", O_RDONLY);
    EXPECT_EQ(read(f, seed, sizeof seed), 32);
    close(f);
    crypto_ed25519_key_pair(k.sk, k.pk, seed);
    return k;
}
std::string B64(const std::uint8_t* p, std::size_t n) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (std::size_t i = 0; i < n; i += 3) {
        const std::uint32_t v = (p[i] << 16) | ((i + 1 < n ? p[i + 1] : 0) << 8) | (i + 2 < n ? p[i + 2] : 0);
        o += t[(v >> 18) & 63];
        o += t[(v >> 12) & 63];
        o += i + 1 < n ? t[(v >> 6) & 63] : '=';
        o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}
std::string Hex16(std::uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}
std::string Bytes(std::size_t n, unsigned seed) {
    std::string s(n, '\0');
    for (std::size_t i = 0; i < n; ++i) s[i] = static_cast<char>((i * 131 + seed * 7919) >> 3);
    return s;
}
struct File {
    std::string id, kind, platform;
    std::uint64_t type, name;
    std::string bytes;
    std::string sha() const { return evr::Sha256Hex(bytes); }
};
std::uint64_t Now() { return static_cast<std::uint64_t>(std::time(nullptr)); }
std::string IndexJson(const std::vector<File>& files, std::uint64_t serial, const std::string& guild) {
    nlohmann::json idx = {{"schema", 1}, {"serial", serial}, {"expires", Now() + 3600}, {"guild_id", guild}};
    idx["entries"] = nlohmann::json::array();
    for (const File& f : files) {
        nlohmann::json e = {{"id", f.id},           {"kind", f.kind}, {"type", Hex16(f.type)}, {"name", Hex16(f.name)},
                            {"sha256", f.sha()},    {"size", f.bytes.size()}};
        if (!f.platform.empty()) e["platform"] = f.platform;
        idx["entries"].push_back(e);
    }
    return idx.dump();
}
std::string Envelope(const std::string& index, const Keypair& k, const std::string& label = "TEST") {
    std::uint8_t sig[64];
    crypto_ed25519_sign(sig, k.sk, reinterpret_cast<const std::uint8_t*>(index.data()), index.size());
    return nlohmann::json({{"index", index}, {"sigs", {{{"key", label}, {"sig", B64(sig, 64)}}}}}).dump();
}

const std::string kFiles = "/evr/cdn/files/";
const std::string kIndex = "/evr/cdn/index";

class Cdn : public ::testing::Test {
protected:
    void SetUp() override {
        const char* r = std::getenv("EVR_CDN_SCRATCH");
        dir = std::string(r && *r ? r : "/tmp/evr-cdn-test") + "/" +
              ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::system(("rm -rf '" + dir + "'").c_str());
        ASSERT_TRUE(evr::MakeDirs(dir));
        key = NewKey();
        f1 = {"poster-d", "poster", "quest", fp::kAndroid.descriptor_type, 0x1111222233334444ULL, Bytes(248, 1)};
        f2 = {"poster-p", "poster", "quest", fp::kAndroid.payload_type, 0x1111222233334444ULL, Bytes(70000, 2)};
        f3 = {"poster-pc", "poster", "pc", fp::kWin10.descriptor_type, 0x1111222233334444ULL, Bytes(256, 3)};
        f4 = {"item", "cosmetic", "", evr_cdn::kCosmeticItemType, 0x5555666677778888ULL,
              R"({"template":"rwd_decal_ramen_a","internal_name":"rwd_decal_gtest_fox","display_name":"Fox"})"};
    }
    cdn::Settings S(const std::string& base, const char* token = "tok-q1-test") {
        cdn::Settings s;
        s.dir = dir + "/cdn";
        s.base = base;
        const std::string t = token;
        s.token = [t] { return t; };
        s.keys = {{"TEST", std::vector<std::uint8_t>(key.pk, key.pk + 32)}};
        return s;
    }
    void Publish(Server& srv, const std::vector<File>& files, std::uint64_t serial, const std::string& guild) {
        Resp idx;
        idx.body = Envelope(IndexJson(files, serial, guild), key);
        srv.Set(kIndex, idx);
        for (const File& f : files) {
            Resp r;
            r.body = f.bytes;
            srv.Set(kFiles + f.sha(), r);
        }
    }
    std::string Cached(const File& f) { return evr::ReadFile(dir + "/cdn/files/" + f.sha()); }
    std::string dir;
    Keypair key;
    File f1, f2, f3, f4;
};

// (a) a good list is accepted; its files (this platform's and the platform-less one) are cached and match.
TEST_F(Cdn, A_GoodListAcceptedAndCached) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2, f3, f4}, 7, "guild-made-up-1");
    cdn::Client c(S(a.url));
    ASSERT_TRUE(c.Refresh());
    EXPECT_EQ(c.Serving(), 3u);
    for (const File* f : {&f1, &f2, &f4}) {
        ASSERT_NE(c.Lookup(f->type, f->name), nullptr) << f->id;
        EXPECT_EQ(*c.Lookup(f->type, f->name), f->bytes) << f->id;
        EXPECT_EQ(Cached(*f), f->bytes) << f->id;
        EXPECT_EQ(evr::Sha256Hex(Cached(*f)), f->sha()) << f->id;
    }
    EXPECT_EQ(c.Lookup(f3.type, f3.name), nullptr);  // the PC entry is not this client's
    EXPECT_FALSE(a.Saw(kFiles + f3.sha()));
    EXPECT_EQ(a.AuthOf(kIndex), "Bearer tok-q1-test");
    EXPECT_EQ(a.AuthOf(kFiles + f1.sha()), "");  // files are public: no token
    EXPECT_EQ(c.Applied(), 8u);
    EXPECT_EQ(c.AppliedGuild(), "guild-made-up-1");
    EXPECT_NE(evr::ReadFile(dir + "/cdn/state.json").find("\"guild-made-up-1\": 7"), std::string::npos);
    std::printf("MEASURE a: serving=%zu requests=%zu\n", c.Serving(), a.Reqs().size());
}

// (b) a list with a bad signature is refused: signed by a key the build does not pin, and a signed list altered.
TEST_F(Cdn, B_BadSignatureRefused) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    const Keypair other = NewKey();
    Resp r1;
    r1.body = Envelope(IndexJson({f1, f2}, 7, "guild-made-up-1"), other);  // label TEST, wrong key
    a.Set(kIndex, r1);
    cdn::Client c(S(a.url));
    EXPECT_FALSE(c.Refresh());
    Resp r2;
    std::string good = Envelope(IndexJson({f1, f2}, 7, "guild-made-up-1"), key);
    const std::size_t at = good.find("\\\"serial\\\":7");
    ASSERT_NE(at, std::string::npos);
    good.replace(at, 12, "\\\"serial\\\":9");  // the signed bytes changed after signing
    r2.body = good;
    a.Set(kIndex, r2);
    EXPECT_FALSE(c.Refresh());
    EXPECT_EQ(c.Serving(), 0u);
    EXPECT_FALSE(a.Saw(kFiles + f1.sha()));
    EXPECT_EQ(evr::ReadFile(dir + "/cdn/index.signed.json"), "");
    EXPECT_EQ(evr::ReadFile(dir + "/cdn/state.json"), "");
    EXPECT_EQ(c.Applied(), 0u);
}

// (c) a file whose bytes do not match its hash (same size) is refused and not cached; the other file is kept.
TEST_F(Cdn, C_WrongBytesRefusedNotCached) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    Resp bad;
    bad.body = f2.bytes;
    bad.body[1234] ^= 0x5a;
    a.Set(kFiles + f2.sha(), bad);
    cdn::Client c(S(a.url));
    ASSERT_TRUE(c.Refresh());
    EXPECT_TRUE(a.Saw(kFiles + f2.sha()));
    EXPECT_EQ(c.Lookup(f2.type, f2.name), nullptr);
    EXPECT_EQ(Cached(f2), "");
    ASSERT_NE(c.Lookup(f1.type, f1.name), nullptr);
    EXPECT_EQ(c.Serving(), 1u);
}

// (d) an older serial is refused, also after a restart (the serial is kept on disk); the same serial is not.
TEST_F(Cdn, D_OlderSerialRefused) {
    Server a("127.0.0.1");
    Publish(a, {f1}, 5, "guild-made-up-1");
    {
        cdn::Client c(S(a.url));
        ASSERT_TRUE(c.Refresh());
        Publish(a, {f1, f2}, 4, "guild-made-up-1");
        EXPECT_FALSE(c.Refresh());
        EXPECT_EQ(c.Applied(), 6u);
        EXPECT_EQ(c.Serving(), 1u);
    }
    cdn::Client restarted(S(a.url));
    EXPECT_FALSE(restarted.Refresh());
    EXPECT_FALSE(a.Saw(kFiles + f2.sha()));
    Publish(a, {f1}, 5, "guild-made-up-1");
    EXPECT_TRUE(restarted.Refresh());
    Publish(a, {f1}, 3, "guild-made-up-2");  // another guild keeps its own serial
    EXPECT_TRUE(restarted.Refresh());
}

// (e) a file answered with a redirect to ANOTHER host is followed and accepted by hash; the token never reaches that
// host. Also the index itself redirected: the platform layer drops the Bearer on the cross-host hop.
TEST_F(Cdn, E_RedirectToOtherHostNoToken) {
    Server a("127.0.0.1"), b("127.0.0.2");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    Resp moved;
    moved.status = 302;
    moved.extra = "Location: " + b.url + "/bucket/" + f2.sha() + "\r\n";
    a.Set(kFiles + f2.sha(), moved);
    Resp bytes;
    bytes.body = f2.bytes;
    b.Set("/bucket/" + f2.sha(), bytes);
    cdn::Client c(S(a.url));
    ASSERT_TRUE(c.Refresh());
    ASSERT_NE(c.Lookup(f2.type, f2.name), nullptr);
    EXPECT_EQ(*c.Lookup(f2.type, f2.name), f2.bytes);
    EXPECT_EQ(Cached(f2), f2.bytes);
    EXPECT_TRUE(b.Saw("/bucket/" + f2.sha()));
    EXPECT_EQ(a.AuthOf(kIndex), "Bearer tok-q1-test");
    for (const Req& r : b.Reqs()) EXPECT_EQ(r.auth, "") << r.path;

    Server a2("127.0.0.1"), b2("127.0.0.2");
    Publish(b2, {f1}, 8, "guild-made-up-1");
    Resp idxMoved;
    idxMoved.status = 302;
    idxMoved.extra = "Location: " + b2.url + kIndex + "\r\n";
    a2.Set(kIndex, idxMoved);
    cdn::Client c2(S(a2.url));
    EXPECT_TRUE(c2.Refresh());
    EXPECT_EQ(a2.AuthOf(kIndex), "Bearer tok-q1-test");
    EXPECT_EQ(b2.AuthOf(kIndex), "");
    std::printf("MEASURE e: file hop auth at other host=\"%s\"; index hop auth at other host=\"%s\"\n",
                b.AuthOf("/bucket/" + f2.sha()).c_str(), b2.AuthOf(kIndex).c_str());
}

// (e') measurement only: the index redirected to the SAME address on another port. Printed, not asserted.
TEST_F(Cdn, E2_RedirectSameIpOtherPortMeasured) {
    Server a("127.0.0.1"), b("127.0.0.1");
    Publish(b, {f1}, 8, "guild-made-up-1");
    Resp idxMoved;
    idxMoved.status = 302;
    idxMoved.extra = "Location: " + b.url + kIndex + "\r\n";
    a.Set(kIndex, idxMoved);
    cdn::Client c(S(a.url));
    const bool ok = c.Refresh();
    std::printf("MEASURE e2: index via %s -> %s accepted=%d auth at second port=\"%s\"\n", a.url.c_str(),
                b.url.c_str(), ok ? 1 : 0, b.AuthOf(kIndex).c_str());
}

// (f) the size cap stops an oversized file: listed at 1000 bytes, served as 64 MiB.
TEST_F(Cdn, F_SizeCapStopsOversizedFile) {
    Server a("127.0.0.1");
    File big{"big", "poster", "quest", fp::kAndroid.payload_type, 0x9999ULL, Bytes(1000, 9)};
    Publish(a, {f1, big}, 7, "guild-made-up-1");
    Resp huge;
    huge.bigBytes = 64u << 20;
    a.Set(kFiles + big.sha(), huge);
    cdn::Client c(S(a.url));
    ASSERT_TRUE(c.Refresh());
    EXPECT_TRUE(a.Saw(kFiles + big.sha()));
    EXPECT_EQ(c.Lookup(big.type, big.name), nullptr);
    EXPECT_EQ(Cached(big), "");
    EXPECT_EQ(c.Serving(), 1u);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_LT(a.bigSent.load(), static_cast<std::size_t>(64u << 20));
    std::printf("MEASURE f: server got %zu of %u bytes out before the client closed\n", a.bigSent.load(), 64u << 20);
}

// (g) a restart reads the cache without a request and re-verifies it by hash.
TEST_F(Cdn, G_RestartReadsCacheNoRequestReverifies) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2, f3, f4}, 7, "guild-made-up-1");
    {
        cdn::Client c(S(a.url));
        ASSERT_TRUE(c.Refresh());
    }
    a.Clear();
    cdn::Client c2(S(a.url));
    c2.Boot();
    EXPECT_EQ(a.Reqs().size(), 0u);
    EXPECT_EQ(c2.Serving(), 3u);
    EXPECT_EQ(c2.Applied(), 8u);
    ASSERT_NE(c2.Lookup(f2.type, f2.name), nullptr);
    EXPECT_EQ(*c2.Lookup(f2.type, f2.name), f2.bytes);
    const std::vector<std::uint64_t> names = c2.Names();  // the Quest pair (descriptor + payload) and the poster
    EXPECT_EQ(names.size(), 2u);
    EXPECT_NE(std::find(names.begin(), names.end(), f1.name), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), evr_cdn::kLobbyPoster), names.end());
    std::string bad = f2.bytes;  // the cached copy damaged on disk, same size
    bad[10] ^= 1;
    ASSERT_TRUE(evr::WriteFileAtomic(dir + "/cdn/files/" + f2.sha(), bad));
    cdn::Client c3(S(a.url));
    c3.Boot();
    EXPECT_EQ(a.Reqs().size(), 0u);
    EXPECT_EQ(c3.Serving(), 2u);
    EXPECT_EQ(c3.Lookup(f2.type, f2.name), nullptr);
    std::printf("MEASURE g: boot requests=%zu serving=%zu, after damage serving=%zu\n", a.Reqs().size(),
                c2.Serving(), c3.Serving());
}

// (h) off by default, twice: the switch file AND the base address; with no base the client sends nothing.
TEST_F(Cdn, H_OffByDefaultTwice) {
    const std::string root = dir + "/EVR";
    ASSERT_TRUE(evr::MakeDirs(root));
    std::string base, why;
    EXPECT_FALSE(cdn::ReadSwitches(root, &base, &why));
    std::printf("MEASURE h1: %s\n", why.c_str());
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-cdn.json", R"({"cdn_base": "http://127.0.0.1:9/"})"));
    EXPECT_FALSE(cdn::ReadSwitches(root, &base, &why));
    std::printf("MEASURE h2: %s\n", why.c_str());
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-on-cdn", ""));
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-cdn.json", "{}"));
    EXPECT_FALSE(cdn::ReadSwitches(root, &base, &why));
    std::printf("MEASURE h3: %s\n", why.c_str());
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-cdn.json", R"({"cdn_base": "http://127.0.0.1:9/"})"));
    EXPECT_TRUE(cdn::ReadSwitches(root, &base, &why));
    EXPECT_EQ(base, "http://127.0.0.1:9");
    Server a("127.0.0.1");
    Publish(a, {f1}, 7, "guild-made-up-1");
    cdn::Client c(S(""));
    EXPECT_FALSE(c.Refresh());
    EXPECT_EQ(a.Reqs().size(), 0u);
}

}  // namespace
