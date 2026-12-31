#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "social/social.h"
#include "tablet/moderator_site.h"

namespace evr_moderator {

// evr_social::CallRpc with room for a guild's whole history.
Reply CallAtlas(const std::string& id, const std::string& body, std::size_t most) {
  const std::string base = evr_social::ServiceBase(), token = evr_social::Token();
  if (base.empty() || token.empty()) return {false, 0, "no_token", ""};
  const evr::HttpReply r = evr::Http("POST", AddressOf(base, id), token, body, most);
  if (!r.ok || r.status != 200) evr::Log(evr::LogLevel::Info, "[EVR.MODERATOR] moderator: %s was refused, status %ld", id.c_str(), r.ok ? r.status : 0);
  return {r.ok && r.status == 200, r.ok && !Unanswered(r.status) ? r.status : 0, "", r.body};
}

}  // namespace evr_moderator
