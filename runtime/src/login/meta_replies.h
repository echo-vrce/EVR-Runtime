// login/meta_replies.h: a login on Meta's platform never waits forever for one of Meta's replies.
//
// Read from pnsovr.dll. Its LogIn (+0x8f650) and its update (+0x95e90) send the login only once three replies of Meta's
// are there: the org-scoped id (not 0), the Oculus name (not empty) and an access token of more than one character. Then
// they ask for the user proof, and the login goes out from that reply (+0x8ae80). There is no timeout anywhere, so the
// game stays at "logging in", connected to the server but with nothing sent, when
//   - any of the four replies never comes,
//   - the name request fails (+0x86ab0 only logs it; a failed token or org-scoped id does end in "login failed"),
//   - a reply comes without a value (no name, a token of one character or less, org-scoped id 0), or
//   - Meta keeps answering "is_transient" (pnsovr asks again at once, without end).
//
// This stands between pnsovr and Meta for those four requests only. Meta's good replies pass through untouched. When one
// is not there in time, pnsovr is given a reply of ours:
//   - token, proof: a fixed text. Community servers do not read them.
//   - name: the one Meta gave last time, else a plain one. It is only shown, it identifies nobody.
//   - org-scoped id: this IS the account (OVR-ORG-<id>), so it is never made up. Only the one Meta itself gave before
//     for the same signed-in user (the same app-scoped id) is used. Without one the request fails, and the game shows
//     LOGIN FAILED with RETRY, which asks Meta again.
// Pure logic: Meta's functions come in as pointers and the time as a number, so the tests drive it as pnsovr does.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace evr_platform {

enum class Ask { kName, kOrg, kToken, kProof };
inline constexpr int kAsks = 4;
inline const char* AskText(Ask a) {
  static const char* const text[kAsks] = {"Oculus name", "org-scoped id", "access token", "user proof"};
  return text[static_cast<int>(a)];
}

inline constexpr std::uint64_t kReplyWaitMs = 5000;   // Meta normally answers within half a second
inline constexpr std::uint64_t kOrgIdWaitMs = 10000;  // the org-scoped id when none is saved: failing is all that is left

inline constexpr char kStandinToken[] = "EVR-Runtime";
inline constexpr char kStandinNonce[] = "EVR-Runtime";
inline constexpr char kStandinName[] = "EchoVR player";
inline constexpr char kNoReplyText[] = "Meta's Oculus platform did not give this player's id (EVR-Runtime)";

/// What Meta told us about one signed-in user.
struct MetaUser {
  std::uint64_t app = 0;  // app-scoped id
  std::uint64_t org = 0;  // org-scoped id: the OVR-ORG number
  std::string name;
};

/// One user per line, "<app> <org> <name>"; a line that is not that is left out.
inline std::vector<MetaUser> ParseMetaUsers(const std::string& text) {
  std::vector<MetaUser> users;
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = text.find('\n', at);
    if (end == std::string::npos) break;  // a line without its end was cut off: its id may be too
    std::string line = text.substr(at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] < '0' || line[0] > '9') continue;
    MetaUser u;
    char* p = nullptr;
    u.app = std::strtoull(line.c_str(), &p, 10);
    if (*p != ' ' || p[1] < '0' || p[1] > '9') continue;
    u.org = std::strtoull(p + 1, &p, 10);
    if (*p == ' ') u.name = p + 1;
    else if (*p != 0) continue;
    if (u.app != 0 && u.org != 0) users.push_back(u);
  }
  return users;
}

inline std::string FormatMetaUsers(const std::vector<MetaUser>& users) {
  std::string text;
  for (const MetaUser& u : users) text += std::to_string(u.app) + " " + std::to_string(u.org) + " " + u.name + "\n";
  return text;
}

/// The saved users with this one in its place, newest last, at most sixteen.
inline std::vector<MetaUser> WithMetaUser(std::vector<MetaUser> users, const MetaUser& user) {
  users.erase(std::remove_if(users.begin(), users.end(), [&](const MetaUser& u) { return u.app == user.app; }), users.end());
  users.push_back(user);
  if (users.size() > 16) users.erase(users.begin(), users.end() - 16);
  return users;
}

/// Meta's own functions (LibOVRPlatform64_1.dll).
struct MetaFns {
  std::uint64_t (*askName)() = nullptr;
  std::uint64_t (*askOrg)(std::uint64_t) = nullptr;
  std::uint64_t (*askToken)() = nullptr;
  std::uint64_t (*askProof)() = nullptr;
  void* (*pop)() = nullptr;
  void (*free)(void*) = nullptr;
  std::uint64_t (*requestId)(void*) = nullptr;
  std::uint32_t (*type)(void*) = nullptr;
  bool (*isError)(void*) = nullptr;
  void* (*error)(void*) = nullptr;
  const char* (*errorText)(void*) = nullptr;
  const char* (*string)(void*) = nullptr;
  void* (*user)(void*) = nullptr;
  const char* (*userName)(void*) = nullptr;
  void* (*org)(void*) = nullptr;
  std::uint64_t (*orgId)(void*) = nullptr;
  void* (*proof)(void*) = nullptr;
  const char* (*nonce)(void*) = nullptr;

  bool Complete() const {
    return askName && askOrg && askToken && askProof && pop && free && requestId && type && isError && error &&
           errorText && string && user && userName && org && orgId && proof && nonce;
  }
};

class MetaReplies {
 public:
  using Logger = std::function<void(bool warning, const std::string&)>;
  using Saver = std::function<void(const MetaUser&)>;

  /// user: the app-scoped id Meta reports now, with the org-scoped id and name saved for it (0 and "" when none are).
  void Start(const MetaFns& meta, const MetaUser& user, Logger log, Saver save) {
    std::lock_guard<std::mutex> lock(mutex_);
    meta_ = meta;
    user_ = user;
    log_ = std::move(log);
    save_ = std::move(save);
  }

  // ---- what pnsovr calls instead of Meta's functions ----

  std::uint64_t AskName(std::uint64_t now) { return Asked(Ask::kName, meta_.askName(), now); }
  std::uint64_t AskToken(std::uint64_t now) { return Asked(Ask::kToken, meta_.askToken(), now); }
  std::uint64_t AskProof(std::uint64_t now) { return Asked(Ask::kProof, meta_.askProof(), now); }
  std::uint64_t AskOrg(std::uint64_t app, std::uint64_t now) {
    const std::uint64_t id = meta_.askOrg(app);
    return app == user_.app ? Asked(Ask::kOrg, id, now) : id;  // pnsovr also asks for other players' ids
  }

  void* Pop(std::uint64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    while (void* m = meta_.pop()) {
      const std::uint64_t id = meta_.requestId(m);
      if (const auto late = std::find_if(late_.begin(), late_.end(), [&](const Open& o) { return o.id == id; }); late != late_.end()) {
        TakeLate(*late, m, now);
        late_.erase(late);
        meta_.free(m);  // pnsovr has had its answer
        continue;
      }
      const auto open = std::find_if(open_.begin(), open_.end(), [&](const Open& o) { return o.id == id; });
      if (open == open_.end()) return m;
      const Open o = *open;
      open_.erase(open);
      std::string why;
      if (Good(o.ask, m, &why)) {
        Say(false, "Meta gave the %s after %llu ms", AskText(o.ask), now - Since(o.ask));
        Learn(o.ask, m);
        Since(o.ask) = 0;
        return m;
      }
      if (meta_.isError(m) && Transient(why) && now < Deadline(o.ask)) {
        if (!retrying_[static_cast<int>(o.ask)]) Say(true, "Meta could not give the %s yet (%s); pnsovr asks again", AskText(o.ask), why.c_str());
        retrying_[static_cast<int>(o.ask)] = true;
        return m;
      }
      meta_.free(m);
      return Ours(o, now, "Meta did not give the " + std::string(AskText(o.ask)) + " (" + why + ")");
    }
    for (auto it = open_.begin(); it != open_.end(); ++it) {
      if (!it->unsent && now < Deadline(it->ask)) continue;
      const Open o = *it;
      open_.erase(it);
      if (!o.unsent) late_.push_back(o);
      return Ours(o, now, o.unsent ? "Meta did not take the request for the " + std::string(AskText(o.ask))
                                   : "Meta has not answered the request for the " + std::string(AskText(o.ask)) + " after " +
                                         std::to_string(now - Since(o.ask)) + " ms");
    }
    return nullptr;
  }

  void Free(void* m) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto it = std::find_if(ours_.begin(), ours_.end(), [&](const std::unique_ptr<Reply>& r) { return r.get() == m; });
      if (it != ours_.end()) {
        ours_.erase(it);
        return;
      }
    }
    meta_.free(m);
  }

  std::uint64_t RequestId(void* m) { const Reply* r = Find(m); return r ? r->id : meta_.requestId(m); }
  std::uint32_t Type(void* m) { return Find(m) ? 0 : meta_.type(m); }
  bool IsError(void* m) { const Reply* r = Find(m); return r ? r->failed : meta_.isError(m); }
  void* Error(void* m) { return Find(m) ? static_cast<void*>(&handle_) : meta_.error(m); }
  const char* String(void* m) { const Reply* r = Find(m); return r ? (r->ask == Ask::kToken ? kStandinToken : "") : meta_.string(m); }
  void* User(void* m) { return Find(m) ? static_cast<void*>(&handle_) : meta_.user(m); }
  void* Org(void* m) { return Find(m) ? static_cast<void*>(&handle_) : meta_.org(m); }
  void* Proof(void* m) { return Find(m) ? static_cast<void*>(&handle_) : meta_.proof(m); }

  const char* ErrorText(void* h) { return h == &handle_ ? kNoReplyText : meta_.errorText(h); }
  const char* UserName(void* h) { return h != &handle_ ? meta_.userName(h) : user_.name.empty() ? kStandinName : user_.name.c_str(); }
  std::uint64_t OrgId(void* h) { return h == &handle_ ? user_.org : meta_.orgId(h); }
  const char* Nonce(void* h) { return h == &handle_ ? kStandinNonce : meta_.nonce(h); }

 private:
  struct Open {  // a request that pnsovr waits for
    Ask ask;
    std::uint64_t id;
    bool unsent;  // Meta gave no request id, so no reply will come
  };
  struct Reply {  // one of ours
    Ask ask;
    std::uint64_t id;
    bool failed;
  };

  std::uint64_t& Since(Ask a) { return since_[static_cast<int>(a)]; }
  std::uint64_t Deadline(Ask a) { return Since(a) + (a == Ask::kOrg && user_.org == 0 ? kOrgIdWaitMs : kReplyWaitMs); }

  std::uint64_t Asked(Ask a, std::uint64_t id, std::uint64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool unsent = id == 0;
    if (unsent) id = 0xE5E0000000000000ull | ++unsent_;  // pnsovr finds a reply by its request id
    if (Since(a) == 0 || now >= Deadline(a)) {  // else the next try after a transient error, which keeps its deadline
      Since(a) = now ? now : 1;
      retrying_[static_cast<int>(a)] = false;
      Say(false, "asked Meta for the %s", AskText(a));
    }
    open_.push_back({a, id, unsent});
    return id;
  }

  bool Good(Ask a, void* m, std::string* why) {
    if (meta_.isError(m)) {
      void* e = meta_.error(m);
      const char* text = e ? meta_.errorText(e) : nullptr;
      *why = text && *text ? text : "an error without a text";
      return false;
    }
    bool good = false;
    if (a == Ask::kToken) {
      const char* s = meta_.string(m);
      good = s && std::strlen(s) > 1;
    } else if (a == Ask::kName) {
      void* h = meta_.user(m);
      const char* s = h ? meta_.userName(h) : nullptr;
      good = s && *s;
    } else if (a == Ask::kOrg) {
      void* h = meta_.org(m);
      good = h && meta_.orgId(h) != 0;
    } else {
      void* h = meta_.proof(m);
      const char* s = h ? meta_.nonce(h) : nullptr;
      good = s && *s;
    }
    if (!good) *why = "an empty reply";
    return good;
  }

  /// pnsovr's own test: a JSON text with "is_transient": true in its error.
  static bool Transient(const std::string& text) {
    if (text.empty() || text[0] != '{') return false;
    std::size_t at = text.find("\"is_transient\"");
    if (at == std::string::npos) return false;
    at = text.find_first_not_of(" \t\r\n:", at + 14);
    return at != std::string::npos && (text.compare(at, 4, "true") == 0 || text[at] == '1');
  }

  void Learn(Ask a, void* m) {
    MetaUser now = user_;
    if (a == Ask::kOrg) now.org = meta_.orgId(meta_.org(m));
    else if (a == Ask::kName) {
      now.name.clear();
      for (const char* p = meta_.userName(meta_.user(m)); *p && now.name.size() < 63; ++p)
        if (static_cast<unsigned char>(*p) >= 0x20) now.name += *p;
    } else return;
    if (now.org == user_.org && now.name == user_.name) return;
    if (user_.org != 0 && now.org != user_.org) Say(true, "Meta gives another %s than the saved one; the new one counts", AskText(a));
    user_ = now;
    if (user_.org != 0 && save_) save_(user_);
  }

  void TakeLate(const Open& o, void* m, std::uint64_t now) {
    std::string why;
    const bool good = Good(o.ask, m, &why);
    Say(true, "Meta's reply with the %s came late, %llu ms after ours%s%s", AskText(o.ask), now - answered_[static_cast<int>(o.ask)],
        good ? "" : ", and is no use: ", good ? "" : why.c_str());
    if (good) Learn(o.ask, m);
  }

  void* Ours(const Open& o, std::uint64_t now, const std::string& what) {
    const bool failed = o.ask == Ask::kOrg && user_.org == 0;
    Say(true, "%s: %s", what.c_str(),
        failed                 ? "none is saved for this player, so the login fails; RETRY asks again"
        : o.ask == Ask::kOrg   ? "the login goes on with the one Meta gave before"
                               : "the login goes on without it");
    Since(o.ask) = 0;
    answered_[static_cast<int>(o.ask)] = now;
    ours_.push_back(std::make_unique<Reply>(Reply{o.ask, o.id, failed}));
    return ours_.back().get();
  }

  const Reply* Find(void* m) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& r : ours_)
      if (r.get() == m) return r.get();
    return nullptr;
  }

  template <class... A>
  void Say(bool warning, const char* format, A... args) {
    char line[320];
    std::snprintf(line, sizeof(line), format, args...);
    if (log_) log_(warning, line);
  }

  std::mutex mutex_;
  MetaFns meta_;
  MetaUser user_;
  Logger log_;
  Saver save_;
  std::vector<Open> open_;  // waiting for Meta
  std::vector<Open> late_;  // answered by us; Meta's own reply may still come
  std::vector<std::unique_ptr<Reply>> ours_;
  std::uint64_t since_[kAsks] = {};     // when pnsovr first asked, 0 when it is not waiting
  std::uint64_t answered_[kAsks] = {};  // when we answered in Meta's place
  bool retrying_[kAsks] = {};
  std::uint64_t unsent_ = 0;
  char handle_ = 0;  // the payload of every reply of ours
};

}  // namespace evr_platform
