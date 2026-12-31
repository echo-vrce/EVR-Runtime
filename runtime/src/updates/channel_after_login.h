// updates/channel_after_login.h: the player's update channel, asked from Atlas once the game has logged in. PC and Quest.
//
// The loader asks for it at start with the password in the game's config, and most players have none: they entered the
// login's code once (social/login_key.h). So /beta in Discord never reached them. The runtime has a token after the login,
// asks GET /evr/runtime/channel with it and leaves the answer in the loader's own channel.json (crates/evr-updater
// channel.rs, `Kept`), which every loader goes by at the next start when it cannot ask. The rules here are `settle_for`'s.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <nlohmann/json.hpp>

namespace evr_updates {

struct ChannelAnswer {
  bool valid = false;
  std::string feed;  // empty: stable
  std::string name;  // a test channel's, for showing only; empty: none given
};

inline bool IsFeed(const std::string& s) { return s.rfind("https://", 0) == 0 || s.rfind("http://", 0) == 0; }

/// A test channel's name, by the loader's rule (channel.rs `is_name`).
inline bool IsName(const std::string& s) {
  return !s.empty() && s.size() <= 24 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos &&
         s.front() != '-' && s.back() != '-' && s.find("--") == std::string::npos && s != "stable" && s != "main" && s != "devtest";
}

/// The name to show for the loader's `channel`: a test channel's own from channel.json's text, "beta" without one.
inline std::string ShownChannel(const std::string& channel, const std::string& kept) {
  if (channel != "beta") return channel;
  const nlohmann::json j = nlohmann::json::parse(kept, nullptr, false);
  const auto it = j.is_object() ? j.find("name") : j.end();
  if (!j.is_object() || it == j.end() || !it->is_string()) return channel;
  const std::string name = it->get<std::string>();
  return IsName(name) ? name : channel;
}

/// Atlas's reply. Anything but its two answers is none: another page's text must not end a player's beta.
inline ChannelAnswer ParseChannelAnswer(const std::string& body) {
  const nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
  const auto text = [&](const char* key) {
    const auto it = j.is_object() ? j.find(key) : j.end();
    return j.is_object() && it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  const std::string channel = text("channel"), feed = text("feed"), name = text("name");
  if (channel == "stable") return {true, "", ""};
  if (channel == "beta" && IsFeed(feed)) return {true, feed, IsName(name) ? name : ""};
  return {};
}

/// What the loader hashes to know a server: its address without the last '/', in small letters.
inline std::string ServerText(std::string base) {
  while (!base.empty() && base.back() == '/') base.pop_back();
  for (char& c : base)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return base;
}

/// The new text of channel.json; empty when it stays as it is. `server`: the first 16 digits of ServerText's SHA-256.
/// Only the server that made this player a beta tester can end it. `changed`: the server has changed its answer, which a
/// loader that offers the other channel's release whatever its number goes by; older ones pass over it.
inline std::string KeepChannel(const std::string& old, const std::string& server, const ChannelAnswer& a) {
  if (!a.valid || server.empty()) return "";
  const nlohmann::json j = nlohmann::json::parse(old, nullptr, false);
  const auto text = [&](const char* key, std::string* out) {
    const auto it = j.is_object() ? j.find(key) : j.end();
    if (!j.is_object() || it == j.end() || !it->is_string()) return false;
    *out = it->get<std::string>();
    return true;
  };
  std::string oldServer, oldFeed, oldName;
  text("name", &oldName);
  const bool kept = text("server", &oldServer) && text("feed", &oldFeed) && (oldFeed.empty() || IsFeed(oldFeed));
  if (kept && a.feed.empty() && !oldFeed.empty() && oldServer != server) return "";
  if (kept && oldServer == server && oldFeed == a.feed && oldName == a.name) return "";
  bool changed = false;
  if (kept) {
    const auto it = j.find("changed");
    changed = (it != j.end() && it->is_boolean() && it->get<bool>()) || oldFeed.empty() != a.feed.empty();
  }
  nlohmann::json out{{"server", server}, {"feed", a.feed}, {"changed", changed}};
  if (!a.name.empty()) out["name"] = a.name;
  return out.dump();
}

/// Asks after the login, then now and again, so a /beta given while the player is in the game counts at their next start.
class ChannelAfterLogin {
 public:
  static constexpr std::uint64_t kAgainMs = 600000, kRetryMs = 60000;

  struct Reply {
    bool ok = false;
    long status = 0;
    std::string body;
  };
  struct Io {
    std::function<Reply(const std::string& url, const std::string& token)> get;
    std::function<std::string(const std::string&)> sha256;  // hex
    std::function<std::string()> read;                      // channel.json; "" when there is none
    std::function<bool(const std::string&)> write;
  };

  /// One thread calls it. A line for the log, empty when there is nothing new to say.
  std::string Step(std::uint64_t now, const std::string& base, const std::string& token, const Io& io) {
    if (base.empty() || token.empty() || now < nextMs_) return "";
    nextMs_ = now + kRetryMs;
    const Reply r = io.get(base + "/evr/runtime/channel", token);
    const ChannelAnswer a = r.ok && r.status == 200 ? ParseChannelAnswer(r.body) : ChannelAnswer{};
    if (!a.valid) {
      if (r.ok && r.status == 404) nextMs_ = now + kAgainMs;  // an Atlas without the question
      return Say("channel after login: no answer status=" + std::to_string(r.status));
    }
    const std::string name = a.feed.empty() ? "stable" : a.name.empty() ? "beta" : a.name;
    const std::string text = KeepChannel(io.read(), io.sha256(ServerText(base)).substr(0, 16), a);
    if (!text.empty() && !io.write(text)) return Say("channel after login: " + name + ", could NOT be saved");
    nextMs_ = now + kAgainMs;
    return Say("channel after login: " + name + (text.empty() ? "" : ", saved for the next start"));
  }

 private:
  std::string Say(const std::string& line) {
    if (line == said_) return "";
    return said_ = line;
  }
  std::uint64_t nextMs_ = 0;
  std::string said_;
};

}  // namespace evr_updates
