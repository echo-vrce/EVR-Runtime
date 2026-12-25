// A small pnsovr (what its LogIn and update were read to do, +0x8f650 and +0x95e90) against a Meta whose replies the test
// decides, with the guard (login/meta_replies.h) between them.
#include "login/meta_replies.h"

#include <gtest/gtest.h>

#include <deque>
#include <map>

namespace {

using namespace evr_platform;
using u64 = std::uint64_t;

constexpr u64 kApp = 4000000000000001, kOrg = 6000000000000001;
constexpr char kTransient[] = R"({"error":{"message":"try again","is_transient":true}})";

struct Msg {
  u64 id = 0;
  bool error = false;
  std::string text;  // error text, token, name or nonce
  u64 number = 0;    // org-scoped id
};

struct Meta {
  u64 next = 1;
  std::vector<std::pair<Ask, u64>> asked;
  std::deque<Msg*> queue;
  bool refuse = false;  // gives no request ids
  int freed = 0;
  u64 Take(Ask a) {
    asked.push_back({a, next});
    return refuse ? 0 : next++;
  }
  u64 Last(Ask a) const {
    u64 id = 0;
    for (const auto& [ask, n] : asked)
      if (ask == a) id = n;
    return id;
  }
  int Count(Ask a) const {
    int n = 0;
    for (const auto& e : asked) n += e.first == a;
    return n;
  }
  void Send(u64 id, const std::string& text, u64 number = 0) { queue.push_back(new Msg{id, false, text, number}); }
  void Fail(u64 id, const std::string& text) { queue.push_back(new Msg{id, true, text, 0}); }
} meta;

Msg* M(void* m) { return static_cast<Msg*>(m); }

MetaFns Fns() {
  MetaFns f;
  f.askName = [] { return meta.Take(Ask::kName); };
  f.askOrg = [](u64) { return meta.Take(Ask::kOrg); };
  f.askToken = [] { return meta.Take(Ask::kToken); };
  f.askProof = [] { return meta.Take(Ask::kProof); };
  f.pop = []() -> void* {
    if (meta.queue.empty()) return nullptr;
    Msg* m = meta.queue.front();
    meta.queue.pop_front();
    return m;
  };
  f.free = [](void* m) { ++meta.freed; delete M(m); };
  f.requestId = [](void* m) { return M(m)->id; };
  f.type = [](void*) -> std::uint32_t { return 7; };
  f.isError = [](void* m) { return M(m)->error; };
  f.error = [](void* m) { return m; };
  f.errorText = [](void* h) { return M(h)->text.c_str(); };
  f.string = [](void* m) { return M(m)->text.c_str(); };
  f.user = f.org = f.proof = [](void* m) { return m; };
  f.userName = f.nonce = [](void* h) { return M(h)->text.c_str(); };
  f.orgId = [](void* h) { return M(h)->number; };
  return f;
}

class MetaRepliesTest : public testing::Test {
 protected:
  void SetUp() override { meta = Meta{}; }
  void TearDown() override {
    for (Msg* m : meta.queue) delete m;
    meta.queue.clear();
  }

  // ---- pnsovr ----
  MetaReplies guard;
  u64 now = 1000;
  u64 org = 0;  // ~0: failed
  std::string name, token, sentToken, sentNonce;
  u64 sentOrg = 0;
  bool pending = false, sent = false, failed = false;
  std::map<u64, Ask> callbacks;
  int othersSeen = 0;
  std::vector<std::string> log;
  std::vector<MetaUser> saved;

  void AskFor(Ask a) {
    callbacks[a == Ask::kName ? guard.AskName(now) : a == Ask::kOrg ? guard.AskOrg(kApp, now)
              : a == Ask::kToken ? guard.AskToken(now) : guard.AskProof(now)] = a;
  }
  void Start(MetaUser user = {kApp, 0, ""}) {  // RadPluginMain
    guard.Start(Fns(), user, [this](bool, const std::string& s) { log.push_back(s); }, [this](const MetaUser& u) { saved.push_back(u); });
    AskFor(Ask::kName);
    AskFor(Ask::kOrg);
    AskFor(Ask::kToken);
  }
  void LogIn() {
    failed = false;
    if (org == ~0ull) org = 0, AskFor(Ask::kOrg);
    if (token == "?") token.clear(), AskFor(Ask::kToken);
    pending = true;
    Update();
  }
  void Reply(Ask a, void* m) {
    if (guard.IsError(m)) {
      const std::string why = guard.ErrorText(guard.Error(m));
      if (why.find("\"is_transient\":true") != std::string::npos) return AskFor(a);
      if (a == Ask::kOrg) org = ~0ull;
      if (a == Ask::kToken) token = "?";
      if (a == Ask::kProof) failed = true;
      return;  // a failed name is only logged
    }
    if (a == Ask::kName) name = guard.UserName(guard.User(m));
    if (a == Ask::kOrg) org = guard.OrgId(guard.Org(m));
    if (a == Ask::kToken) token = guard.String(m);
    if (a == Ask::kProof) sent = true, sentOrg = org, sentToken = token, sentNonce = guard.Nonce(guard.Proof(m));
  }
  void Update() {
    while (void* m = guard.Pop(now)) {
      guard.Type(m);
      const auto it = callbacks.find(guard.RequestId(m));
      if (it != callbacks.end()) {
        const Ask a = it->second;
        callbacks.erase(it);
        Reply(a, m);
      } else {
        ++othersSeen;
      }
      guard.Free(m);
    }
    if (!pending) return;
    if (org == ~0ull || token == "?") {
      pending = false, failed = true;
    } else if (org != 0 && !name.empty() && token.size() > 1) {
      pending = false;
      AskFor(Ask::kProof);
    }
  }
  void Wait(u64 ms) {
    for (const u64 end = now + ms; now < end;) now += 10, Update();
  }
  void Give(Ask a) {
    const u64 id = meta.Last(a);
    if (a == Ask::kOrg) meta.Send(id, "", kOrg);
    else meta.Send(id, a == Ask::kName ? "player" : a == Ask::kToken ? "metas-token" : "metas-nonce");
  }
  bool Logged(const std::string& part) const {
    for (const std::string& l : log)
      if (l.find(part) != std::string::npos) return true;
    return false;
  }
};

TEST_F(MetaRepliesTest, MetasOwnRepliesPassUntouched) {
  Start();
  for (Ask a : {Ask::kName, Ask::kOrg, Ask::kToken}) Give(a);
  LogIn();
  EXPECT_FALSE(sent);  // the proof is still asked for
  Give(Ask::kProof);
  Wait(20);
  ASSERT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);
  EXPECT_EQ(sentToken, "metas-token");
  EXPECT_EQ(sentNonce, "metas-nonce");
  EXPECT_EQ(name, "player");
  EXPECT_EQ(meta.freed, 4);
  ASSERT_FALSE(saved.empty());
  EXPECT_EQ(saved.back().app, kApp);
  EXPECT_EQ(saved.back().org, kOrg);
}

TEST_F(MetaRepliesTest, AnIdButNeverATokenStillLogsIn) {
  Start();
  Give(Ask::kName), Give(Ask::kOrg);
  LogIn();
  Wait(kReplyWaitMs - 100);
  EXPECT_FALSE(sent);
  EXPECT_TRUE(pending);
  Wait(200);
  Give(Ask::kProof);
  Wait(20);
  ASSERT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);  // their own account
  EXPECT_EQ(sentToken, kStandinToken);
  EXPECT_TRUE(Logged("has not answered the request for the access token"));
}

TEST_F(MetaRepliesTest, ALateTokenIsTakenAwayQuietly) {
  Start();
  Give(Ask::kName), Give(Ask::kOrg);
  LogIn();
  Wait(kReplyWaitMs + 100);
  Give(Ask::kProof);
  Give(Ask::kToken);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(token, kStandinToken);
  EXPECT_EQ(othersSeen, 0);
  EXPECT_EQ(meta.freed, 4);  // the late one too
  EXPECT_TRUE(Logged("access token came late"));
}

TEST_F(MetaRepliesTest, ATokenJustInTimeIsMetas) {
  Start();
  Give(Ask::kName), Give(Ask::kOrg);
  LogIn();
  Wait(kReplyWaitMs - 100);
  Give(Ask::kToken);
  Wait(20);
  Give(Ask::kProof);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentToken, "metas-token");
}

TEST_F(MetaRepliesTest, ErrorsForNameTokenAndProofDoNotStopTheLogin) {
  Start();
  Give(Ask::kOrg);
  meta.Fail(meta.Last(Ask::kName), "no such user");  // without the guard pnsovr waits for the name for ever
  meta.Fail(meta.Last(Ask::kToken), "Must call get_signature first");
  LogIn();
  meta.Fail(meta.Last(Ask::kProof), "denied");
  Wait(20);
  ASSERT_TRUE(sent);
  EXPECT_FALSE(failed);
  EXPECT_EQ(sentOrg, kOrg);
  EXPECT_EQ(name, kStandinName);
  EXPECT_EQ(sentNonce, kStandinNonce);
  EXPECT_TRUE(Logged("Must call get_signature first"));
}

TEST_F(MetaRepliesTest, EmptyRepliesCountAsNone) {
  Start();
  meta.Send(meta.Last(Ask::kName), "");
  meta.Send(meta.Last(Ask::kToken), "x");
  Give(Ask::kOrg);
  LogIn();
  meta.Send(meta.Last(Ask::kProof), "");
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentToken, kStandinToken);
}

TEST_F(MetaRepliesTest, TransientErrorsAreTriedAgainButNotForEver) {
  Start();
  Give(Ask::kName), Give(Ask::kOrg);
  pending = true;
  for (u64 t = 0; t < kReplyWaitMs + 100; t += 10) {
    if (callbacks.count(meta.Last(Ask::kToken))) meta.Fail(meta.Last(Ask::kToken), kTransient);
    Wait(10);
  }
  EXPECT_GT(meta.Count(Ask::kToken), 10);
  Give(Ask::kProof);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_LT(log.size(), 15u);  // one line, not one for each try
}

TEST_F(MetaRepliesTest, ATransientErrorThenMetasToken) {
  Start();
  Give(Ask::kName), Give(Ask::kOrg);
  meta.Fail(meta.Last(Ask::kToken), kTransient);
  LogIn();
  Give(Ask::kToken);
  Wait(20);
  Give(Ask::kProof);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentToken, "metas-token");
}

TEST_F(MetaRepliesTest, WithoutTheAccountIdTheLoginFailsAndRetryWorks) {
  Start();
  Give(Ask::kName), Give(Ask::kToken);
  LogIn();
  Wait(kOrgIdWaitMs + 100);
  EXPECT_FALSE(sent);  // never under another id
  EXPECT_TRUE(failed);
  EXPECT_FALSE(pending);
  EXPECT_TRUE(saved.empty());
  Wait(60000);  // the player reads the screen
  LogIn();      // RETRY
  EXPECT_FALSE(failed);
  Give(Ask::kOrg);
  Wait(20);
  Give(Ask::kProof);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);
}

TEST_F(MetaRepliesTest, AnErrorOrZeroForTheAccountIdFailsTheLogin) {
  for (bool zero : {false, true}) {
    meta = Meta{};
    org = 0, callbacks.clear();
    Start();
    Give(Ask::kName), Give(Ask::kToken);
    if (zero) meta.Send(meta.Last(Ask::kOrg), "", 0);
    else meta.Fail(meta.Last(Ask::kOrg), "network down");
    LogIn();
    EXPECT_TRUE(failed);
    EXPECT_FALSE(sent);
  }
}

TEST_F(MetaRepliesTest, TheAccountIdMetaGaveBeforeIsUsed) {
  Start({kApp, kOrg, "player"});
  Give(Ask::kToken);
  meta.Fail(meta.Last(Ask::kOrg), "network down");
  LogIn();
  EXPECT_EQ(org, kOrg);
  Wait(kReplyWaitMs + 100);
  EXPECT_EQ(name, "player");
  Give(Ask::kProof);
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);
}

TEST_F(MetaRepliesTest, ALateAccountIdIsSavedForTheNextTime) {
  Start();
  Give(Ask::kName), Give(Ask::kToken);
  LogIn();
  Wait(kOrgIdWaitMs + 100);
  Give(Ask::kOrg);
  Wait(20);
  ASSERT_FALSE(saved.empty());
  EXPECT_EQ(saved.back().org, kOrg);
}

TEST_F(MetaRepliesTest, NothingFromMetaAtAllAfterOneGoodStart) {
  Start({kApp, kOrg, "player"});
  LogIn();
  Wait(kReplyWaitMs + 100);
  EXPECT_FALSE(sent);
  Wait(kReplyWaitMs + 100);  // the proof
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);
}

TEST_F(MetaRepliesTest, RequestsMetaDoesNotTakeAreAnsweredAtOnce) {
  meta.refuse = true;
  Start({kApp, kOrg, "player"});
  LogIn();
  Wait(20);
  EXPECT_TRUE(sent);
  EXPECT_EQ(sentOrg, kOrg);
}

TEST_F(MetaRepliesTest, OtherMessagesAndOtherPlayersIdsAreLeftAlone) {
  Start();
  const u64 other = guard.AskOrg(77, now);
  EXPECT_EQ(other, meta.Last(Ask::kOrg));
  meta.Send(other, "", 555);
  meta.Send(999, "a notification");
  Update();
  EXPECT_EQ(othersSeen, 2);
  EXPECT_EQ(org, 0u);
  EXPECT_TRUE(saved.empty());
}

TEST(MetaUsers, TheFileGivesBackWhatWasSaved) {
  std::vector<MetaUser> users = WithMetaUser({}, {1, 10, "a b"});
  users = WithMetaUser(users, {2, 20, ""});
  users = WithMetaUser(users, {1, 11, "c"});
  ASSERT_EQ(users.size(), 2u);
  const auto back = ParseMetaUsers(FormatMetaUsers(users));
  ASSERT_EQ(back.size(), 2u);
  EXPECT_EQ(back[0].app, 2u);
  EXPECT_EQ(back[1].org, 11u);
  EXPECT_EQ(back[1].name, "c");
  for (u64 i = 1; i < 40; ++i) users = WithMetaUser(users, {i, i, ""});
  EXPECT_EQ(users.size(), 16u);
}

TEST(MetaUsers, ABrokenLineIsNoAccount) {
  EXPECT_TRUE(ParseMetaUsers("").empty());
  EXPECT_TRUE(ParseMetaUsers("junk\n12\n12 \n0 5 x\n5 0 x\n-1 5\n5 -1\n5 6x\n").empty());
  EXPECT_TRUE(ParseMetaUsers("4000000000000001 60000000").empty());  // cut off
  EXPECT_EQ(ParseMetaUsers("5 6 x\r\n").size(), 1u);
}

}  // namespace
