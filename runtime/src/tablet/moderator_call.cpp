#include <chrono>
#include <nlohmann/json.hpp>

#include "evr/core.h"
#include "social/social.h"
#include "tablet/clip.h"
#include "tablet/moderator_site.h"
#include "tablet/volume_panel.h"

namespace evr_moderator {

// evr_social::CallRpc with room for a guild's whole history.
Reply CallAtlas(const std::string& id, const std::string& body, std::size_t most) {
  const std::string base = evr_social::ServiceBase(), token = evr_social::Token();
  if (base.empty() || token.empty()) return {false, 0, "no_token", ""};
  const auto ask = [=] {
    const evr::HttpReply r = evr::Http("POST", AddressOf(base, id), token, body, most);
    return Reply{r.ok && r.status == 200, r.ok ? r.status : 0, "", r.body};
  };
  // The suspension waits for this one: with the replay site down it goes on without a replay.
  const Reply r = id == "clip/new" ? Within(std::chrono::seconds(5), ask) : ask();
  if (!r.ok) evr::Log(evr::LogLevel::Info, "[EVR.MODERATOR] moderator: %s was refused, status %ld", id.rfind("clip/", 0) == 0 ? "clip" : id.c_str(), r.status);
  return {r.ok, !Unanswered(r.status) ? r.status : 0, "", r.body};
}

std::string ReplaySite() { return ThroughTheWebsite(evr_social::ServiceBase()) ? kReplaySite : ""; }

std::string CutClip(const std::string& name, const std::string& about) {
  std::string file = evr_clip::Get().Cut(name, about, evr_volume::g_platform.now());
  evr::Log(evr::LogLevel::Info, "[EVR.MODERATOR] moderator: %s (%u KB)", file.empty() ? "no clip" : "a clip of the last 2 minutes", static_cast<unsigned>(file.size() / 1024));
  return file;
}

}  // namespace evr_moderator
