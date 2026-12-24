// evr::Http for Android (declared in runtime/include/evr/core.h), on crates/evr-http-quest (ureq + rustls).
// Same contract as the WinHTTP version in runtime/src/core/core_pc.cpp: CONTRACT.md § Http.
#include <cstdint>
#include <string>

#include "evr/core.h"
#include "features/profiler/stopwatch.h"
#include "platform/evr_http_quest.h"

namespace evr {

HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload,
               std::size_t maxBytes) {
  HttpReply reply;
  std::int64_t status = 0;
  std::uint8_t* body = nullptr;
  std::size_t bodyLen = 0;
  char err[256] = {};
  quest::profiler::Scope timed(quest::profiler::kHttp);
  const int ok = evr_http_request(method, url.c_str(), bearer.c_str(),
                                  reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size(), maxBytes,
                                  &status, &body, &bodyLen, err, sizeof(err));
  reply.ok = ok == 1;
  reply.status = static_cast<long>(status);
  if (body != nullptr) {
    reply.body.assign(reinterpret_cast<const char*>(body), bodyLen);
    evr_http_free(body, bodyLen);
  }
  if (!reply.ok) {
    // Lane B14: the address never reaches a log line (it may be the game config's apiservice_host). A reason that
    // names the URL or its host is withheld.
    std::string host = url;
    const std::size_t sch = host.find("://");
    if (sch != std::string::npos) host = host.substr(sch + 3);
    host = host.substr(0, host.find_first_of("/:"));
    const std::string e = err;
    const bool names = e.find("://") != std::string::npos || (!host.empty() && e.find(host) != std::string::npos);
    Log(LogLevel::Warning, "[EVR.HTTP] %s failed (status %ld): %s", method, reply.status,
        names ? "(reason withheld: it names the address)" : err);
  }
  return reply;
}

}  // namespace evr
