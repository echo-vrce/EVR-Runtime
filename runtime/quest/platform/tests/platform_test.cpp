// platform_test: runs the Quest platform layer's checks as a plain program (no game). Prints one line per check,
// "PASS <name>: <detail>" or "FAIL <name>: <detail>", and exits with the number of failures.
//   platform_test <scratch-dir> [offline]
// Network checks contact public TEST services only: example.com, httpbin.org, badssl.com.
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <mutex>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

#include "platform/evr_http_quest.h"
#include "platform/platform.h"

namespace {

int g_fail = 0;

void Check(bool ok, const char* name, const std::string& detail) {
  std::printf("%s %s: %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
  std::fflush(stdout);
  if (!ok) ++g_fail;
}

std::vector<std::uint8_t> Hex(const char* h) {
  std::vector<std::uint8_t> v;
  for (std::size_t i = 0; h[i] && h[i + 1]; i += 2) v.push_back(static_cast<std::uint8_t>(std::stoi(std::string(h + i, 2), nullptr, 16)));
  return v;
}

std::string Describe(const evr::HttpReply& r) {
  return "ok=" + std::to_string(r.ok) + " status=" + std::to_string(r.status) + " bytes=" + std::to_string(r.body.size());
}

double Seconds(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void Crypto() {
  Check(evr::Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256-empty",
        evr::Sha256Hex(""));
  Check(evr::Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256-abc",
        evr::Sha256Hex("abc"));
  // RFC 8032 section 7.1, TEST 1 (empty message) and TEST 2 (one byte 0x72).
  auto k1 = Hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
  auto s1 = Hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
  auto k2 = Hex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
  auto s2 = Hex("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
  Check(evr::Ed25519(s1.data(), k1.data(), ""), "ed25519-rfc8032-test1", "valid signature accepted");
  Check(evr::Ed25519(s2.data(), k2.data(), "\x72"), "ed25519-rfc8032-test2", "valid signature accepted");
  Check(!evr::Ed25519(s2.data(), k2.data(), "\x73"), "ed25519-wrong-message", "refused");
  s2[10] ^= 1;
  Check(!evr::Ed25519(s2.data(), k2.data(), "\x72"), "ed25519-flipped-signature-bit", "refused");
  Check(!evr::Ed25519(s1.data(), k2.data(), ""), "ed25519-wrong-key", "refused");
}

void Paths(const std::string& scratch) {
  evr::SetDataDir(scratch + "/data/");
  Check(evr::DataDir() == scratch + "/data" && evr::PluginsDir() == evr::DataDir() &&
            evr::ContentDir() == evr::DataDir() + "/content",
        "data-dir-set-at-start", evr::DataDir() + " content=" + evr::ContentDir());
  Check(evr::MakeDirs(evr::DataDir() + "/cdn/files"), "make-dirs", evr::DataDir() + "/cdn/files");
  Check(evr::ReadFile(evr::DataDir() + "/missing") == "", "read-missing-is-empty", "\"\"");
  const std::string p = evr::DataDir() + "/cdn/state.json";
  Check(evr::WriteFileAtomic(p, "{\"a\":1}") && evr::ReadFile(p) == "{\"a\":1}", "write-then-read", p);
  Check(!evr::WriteFileAtomic(evr::DataDir() + "/no/such/dir/x", "y"), "write-into-missing-dir-fails", "false");
}

// A reader loops while a writer replaces the file. Atomic: every read is all-A or all-B. The control writer
// truncates and writes in place in 4 KiB pieces, so the same reader must catch torn reads (proves it can see them).
std::pair<long, long> Race(const std::string& path, bool atomic, int writes) {
  const std::string a(256 * 1024, 'a'), b(384 * 1024, 'b');
  evr::WriteFileAtomic(path, a);
  std::atomic<bool> done{false};
  long reads = 0, torn = 0;
  std::thread reader([&] {
    while (!done.load()) {
      const std::string s = evr::ReadFile(path);
      ++reads;
      if (s != a && s != b) ++torn;
    }
  });
  for (int i = 0; i < writes; ++i) {
    const std::string& x = (i % 2) ? a : b;
    if (atomic) {
      evr::WriteFileAtomic(path, x);
    } else {
      const int fd = ::open(path.c_str(), O_WRONLY | O_TRUNC);
      for (std::size_t at = 0; at < x.size(); at += 4096) {
        if (::write(fd, x.data() + at, 4096) < 0) break;
      }
      ::close(fd);
    }
  }
  done = true;
  reader.join();
  return {reads, torn};
}

void Atomic() {
  const std::string p = evr::DataDir() + "/race.bin";
  auto [reads, torn] = Race(p, true, 400);
  Check(torn == 0 && reads > 100, "atomic-write-no-torn-reads",
        std::to_string(reads) + " reads during 400 atomic writes, " + std::to_string(torn) + " torn");
  auto [creads, ctorn] = Race(p, false, 400);
  Check(ctorn > 0, "control-in-place-write-is-seen-torn",
        std::to_string(creads) + " reads during 400 in-place writes, " + std::to_string(ctorn) + " torn");
}

void Network() {
  // 1. HTTPS GET.
  const evr::HttpReply home = evr::Http("GET", "https://example.com/", "", "");
  Check(home.ok && home.status == 200 && !home.body.empty(), "https-get-200",
        Describe(home) + " sha256=" + evr::Sha256Hex(home.body));
  // 2. Redirects: a 302 to another host, and a chain of two relative redirects on plain HTTP.
  const evr::HttpReply r302 =
      evr::Http("GET", "https://httpbin.org/redirect-to?url=https%3A%2F%2Fexample.com%2F&status_code=302", "", "");
  Check(r302.ok && r302.status == 200 && r302.body == home.body, "redirect-302-followed",
        Describe(r302) + " sha256=" + evr::Sha256Hex(r302.body) + (r302.body == home.body ? " (= example.com body)" : ""));
  const evr::HttpReply r2 = evr::Http("GET", "http://httpbin.org/redirect/2", "", "");
  Check(r2.ok && r2.status == 200 && r2.body.find("\"url\"") != std::string::npos, "redirect-chain-of-2-followed",
        Describe(r2));
  // 3. Size cap: refused at the cap. /drip sends 200 bytes over 10 s: stopping at the cap returns long before that.
  const evr::HttpReply big = evr::Http("GET", "https://httpbin.org/bytes/65536", "", "", 1000);
  Check(!big.ok && big.status == 200 && big.body.size() <= 1000, "cap-refuses-65536-at-1000", Describe(big));
  auto t0 = std::chrono::steady_clock::now();
  const evr::HttpReply drip = evr::Http("GET", "https://httpbin.org/drip?numbytes=200&duration=10&delay=0", "", "", 20);
  const double dt = Seconds(t0);
  Check(!drip.ok && drip.body.size() <= 20 && dt < 6.0, "cap-stops-reading-early",
        Describe(drip) + " after " + std::to_string(dt) + " s (whole body takes 10 s)");
  auto t1 = std::chrono::steady_clock::now();
  const evr::HttpReply dripAll = evr::Http("GET", "https://httpbin.org/drip?numbytes=200&duration=10&delay=0", "", "", 1000);
  Check(dripAll.ok && dripAll.body.size() == 200, "cap-control-whole-drip-under-cap",
        Describe(dripAll) + " after " + std::to_string(Seconds(t1)) + " s");
  // 4. Certificates: refused for expired / wrong host / self-signed / untrusted root; control: badssl.com itself.
  // A refusal counts only when the REASON is the certificate (a network timeout proves nothing), so these call the
  // C ABI directly for its reason, retrying up to 4 times when the network, not TLS, failed.
  auto tls = [](const std::string& url, std::string* why) {
    int ok = 0;
    for (int attempt = 1; attempt <= 4; ++attempt) {
      std::int64_t status = 0;
      std::uint8_t* body = nullptr;
      std::size_t len = 0;
      char err[512] = {};
      ok = evr_http_request("GET", url.c_str(), "", nullptr, 0, 1u << 20, &status, &body, &len, err, sizeof(err));
      evr_http_free(body, len);
      *why = "attempt " + std::to_string(attempt) + ": " + (ok ? "status " + std::to_string(status) : std::string(err));
      if (ok || std::strstr(err, "invalid peer certificate") != nullptr) break;
    }
    return ok == 1;
  };
  std::string why;
  const bool good = tls("https://badssl.com/", &why);
  Check(good, "tls-control-badssl-com-ok", why);
  for (const char* host : {"expired", "wrong.host", "self-signed", "untrusted-root"}) {
    const bool ok = tls(std::string("https://") + host + ".badssl.com/", &why);
    Check(!ok && why.find("invalid peer certificate") != std::string::npos,
          (std::string("tls-refuses-") + host).c_str(), why);
  }
  // 5. POST with a JSON body and a Bearer token arrives as sent.
  const std::string sent = R"({"evrq":"b4","n":42,"list":[1,2,3]})";
  const evr::HttpReply post = evr::Http("POST", "https://httpbin.org/anything", "evrq-test-token", sent);
  const nlohmann::json echo = nlohmann::json::parse(post.body, nullptr, false);
  bool same = false;
  std::string detail = Describe(post);
  if (echo.is_object()) {
    const auto& h = echo["headers"];
    same = echo["method"] == "POST" && echo["json"] == nlohmann::json::parse(sent) && echo["data"] == sent &&
           h.value("Authorization", "") == "Bearer evrq-test-token" &&
           h.value("Content-Type", "") == "application/json";
    detail += " method=" + echo.value("method", "") + " auth=" + h.value("Authorization", "") +
              " content-type=" + h.value("Content-Type", "") + " data=" + echo.value("data", "");
  }
  Check(post.ok && post.status == 200 && same, "post-json-bearer-arrives-as-sent", detail);
  // 6. Plain HTTP is allowed; a non-2xx status is a completed transfer (ok) with its status, as on PC.
  const evr::HttpReply plain = evr::Http("GET", "http://example.com/", "", "");
  Check(plain.ok && plain.status == 200, "plain-http-allowed", Describe(plain));
  const evr::HttpReply nf = evr::Http("GET", "https://httpbin.org/status/404", "", "");
  Check(nf.ok && nf.status == 404, "status-404-is-ok-with-status", Describe(nf));
  // 7. Bearer goes to the same host on a redirect but not to another host.
  const evr::HttpReply same_host = evr::Http("GET", "https://httpbin.org/redirect-to?url=%2Fheaders", "tok-1", "");
  Check(same_host.ok && same_host.body.find("Bearer tok-1") != std::string::npos, "bearer-kept-same-host-redirect",
        Describe(same_host));
  const evr::HttpReply bad_url = evr::Http("GET", "not a url", "", "");
  Check(!bad_url.ok && bad_url.status == 0, "malformed-url-fails", Describe(bad_url));
}

// Local stand-in HTTP servers on 127.0.0.1 (no outside network). Paths:
//   /to/<host:port>/<rest>  -> 302, Location: http://<host:port>/<rest>
//   /rel/<rest>             -> 302, Location: /<rest>
//   anything else           -> 200, body = the Authorization header received, or "none"
// Every request is logged as "<port> <path> <authorization or none>".
std::mutex g_seen_mu;
std::vector<std::string> g_seen;

std::vector<std::string> Seen() {
  std::lock_guard<std::mutex> l(g_seen_mu);
  return g_seen;
}

void ServeOne(int c, int port) {
  std::string req;
  char buf[2048];
  while (req.find("\r\n\r\n") == std::string::npos && req.size() < 65536) {
    const ssize_t n = ::recv(c, buf, sizeof(buf), 0);
    if (n <= 0) break;
    req.append(buf, static_cast<std::size_t>(n));
  }
  const std::size_t sp1 = req.find(' '), sp2 = req.find(' ', sp1 + 1);
  const std::string path = (sp1 != std::string::npos && sp2 != std::string::npos) ? req.substr(sp1 + 1, sp2 - sp1 - 1) : "";
  std::string auth = "none";
  std::string lower = req;
  for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  const std::size_t a = lower.find("\r\nauthorization:");
  if (a != std::string::npos) {
    std::size_t v = a + 16;
    while (v < req.size() && req[v] == ' ') ++v;
    auth = req.substr(v, req.find("\r\n", v) - v);
  }
  {
    std::lock_guard<std::mutex> l(g_seen_mu);
    g_seen.push_back(std::to_string(port) + " " + path + " " + auth);
  }
  std::string out;
  if (path.rfind("/to/", 0) == 0) {
    out = "HTTP/1.1 302 Found\r\nLocation: http://" + path.substr(4) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    const std::size_t slash = path.find('/', 4);  // "/to/<host:port>" alone -> Location needs a path
    if (slash == std::string::npos) out.insert(out.find("\r\nContent-Length"), "/");
  } else if (path.rfind("/rel/", 0) == 0) {
    out = "HTTP/1.1 302 Found\r\nLocation: " + path.substr(4) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  } else {
    out = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(auth.size()) +
          "\r\nConnection: close\r\n\r\n" + auth;
  }
  (void)!::send(c, out.data(), out.size(), 0);
  ::close(c);
}

// Starts a server thread (detached; it lives until the program ends). Returns its port, 0 on failure.
int StartStandIn() {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return 0;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sa.sin_port = 0;
  socklen_t len = sizeof(sa);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0 || ::listen(fd, 16) != 0 ||
      ::getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &len) != 0) {
    ::close(fd);
    return 0;
  }
  const int port = ntohs(sa.sin_port);
  std::thread([fd, port] {
    for (;;) {
      const int c = ::accept(fd, nullptr, nullptr);
      if (c >= 0) ServeOne(c, port);
    }
  }).detach();
  return port;
}

// The redirect token rule (same ORIGIN: scheme, host, port) against the stand-ins. The scheme part (https -> http)
// is tested at the unit level in crates/evr-http-quest (a local TLS stand-in cannot hold a trusted certificate).
void LocalRedirects() {
  const int pa = StartStandIn(), pb = StartStandIn();
  Check(pa > 0 && pb > 0, "local-stand-ins-started", "A=" + std::to_string(pa) + " B=" + std::to_string(pb));
  if (pa <= 0 || pb <= 0) return;
  const std::string A = "127.0.0.1:" + std::to_string(pa), B = "127.0.0.1:" + std::to_string(pb);
  const std::string tok = "Bearer tok-local";
  auto get = [](const std::string& url) { return evr::Http("GET", url, "tok-local", ""); };
  auto hops = [](std::size_t from) {
    const auto s = Seen();
    std::string d;
    for (std::size_t i = from; i < s.size(); ++i) d += (d.empty() ? "" : " | ") + s[i];
    return d;
  };

  std::size_t n0 = Seen().size();
  const evr::HttpReply direct = get("http://" + A + "/echo");
  Check(direct.ok && direct.status == 200 && direct.body == tok, "local-control-token-arrives", Describe(direct) + " body=" + direct.body);

  n0 = Seen().size();
  const evr::HttpReply rel = get("http://" + A + "/rel/echo");
  Check(rel.ok && rel.status == 200 && rel.body == tok, "local-same-origin-relative-keeps-token",
        "body=" + rel.body + " hops: " + hops(n0));

  n0 = Seen().size();
  const evr::HttpReply abs = get("http://" + A + "/to/" + A + "/echo");
  Check(abs.ok && abs.status == 200 && abs.body == tok, "local-same-origin-absolute-keeps-token",
        "body=" + abs.body + " hops: " + hops(n0));

  n0 = Seen().size();
  const evr::HttpReply port = get("http://" + A + "/to/" + B + "/echo");
  const auto sp = Seen();
  const bool first_had = sp.size() > n0 && sp[n0].find(tok) != std::string::npos;
  Check(port.ok && port.status == 200 && port.body == "none" && first_had, "local-other-port-drops-token",
        "body=" + port.body + " hops: " + hops(n0));

  n0 = Seen().size();
  const evr::HttpReply host = get("http://" + A + "/to/localhost:" + std::to_string(pa) + "/echo");
  Check(host.ok && host.status == 200 && host.body == "none", "local-other-host-drops-token",
        Describe(host) + " body=" + host.body + " hops: " + hops(n0));

  // A -> B -> A: once the chain leaves the origin, the token stays dropped (also when it comes back).
  n0 = Seen().size();
  const evr::HttpReply aba = get("http://" + A + "/to/" + B + "/to/" + A + "/echo");
  const auto sa = Seen();
  bool b_clean = sa.size() >= n0 + 3 && sa[n0 + 1].find(tok) == std::string::npos;
  Check(aba.ok && aba.status == 200 && aba.body == "none" && b_clean && sa.size() == n0 + 3,
        "local-chain-a-b-a-stays-dropped", "body=" + aba.body + " hops: " + hops(n0));

  // Redirect count: 10 redirects are followed, an 11th is refused.
  std::string ten = "/echo", eleven;
  for (int i = 0; i < 10; ++i) ten = "/rel" + ten;
  eleven = "/rel" + ten;
  const evr::HttpReply r10 = get("http://" + A + ten);
  const evr::HttpReply r11 = get("http://" + A + eleven);
  Check(r10.ok && r10.body == tok && !r11.ok && r11.status == 0, "local-ten-redirects-followed-eleventh-refused",
        Describe(r10) + " / " + Describe(r11));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: platform_test <scratch-dir> [offline]\n");
    return 100;
  }
  const std::string scratch = argv[1];
  evr::MakeDirs(scratch);
  Crypto();
  Paths(scratch);
  Atomic();
  LocalRedirects();
  if (!(argc > 2 && std::strcmp(argv[2], "offline") == 0)) Network();
  std::printf("%s: %d failed\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
  return g_fail;
}
