// evr::Http for Android (declared in runtime/include/evr/core.h), on crates/evr-http-quest (ureq + rustls).
// Same contract as the WinHTTP version in runtime/src/core/core_pc.cpp: CONTRACT.md § Http.
#include <cstdint>
#include <string>

#include "evr/core.h"
#include "platform/evr_http_quest.h"

namespace evr {

HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload,
               std::size_t maxBytes) {
  HttpReply reply;
  std::int64_t status = 0;
  std::uint8_t* body = nullptr;
  std::size_t bodyLen = 0;
  char err[256] = {};
  const int ok = evr_http_request(method, url.c_str(), bearer.c_str(),
                                  reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size(), maxBytes,
                                  &status, &body, &bodyLen, err, sizeof(err));
  reply.ok = ok == 1;
  reply.status = static_cast<long>(status);
  if (body != nullptr) {
    reply.body.assign(reinterpret_cast<const char*>(body), bodyLen);
    evr_http_free(body, bodyLen);
  }
  if (!reply.ok) Log(LogLevel::Warning, "[EVR.HTTP] %s failed (status %ld): %s", method, reply.status, err);
  return reply;
}

}  // namespace evr
