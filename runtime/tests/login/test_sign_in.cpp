// The SIGN IN button of the login-failed page (login/sign_in.h). The stock resources (game data, not in the repository)
// are read from NEVR_PCVR_EXTRACTED and NEVR_QUEST_TEXTURES (<on-disk type hex>/<name hex>) when those are set.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "login/sign_in.h"

namespace si = evr_sign_in;
namespace fl = nevr_friends_level;
namespace uc = nevr_ui_canvas;
namespace fc = nevr_friends_canvas;
using si::Bytes;

namespace {

template <typename T>
T Get(const Bytes& b, std::size_t at) {
  T v{};
  std::memcpy(&v, b.data() + at, sizeof(v));
  return v;
}
template <typename T>
void Put(Bytes* b, std::size_t at, const T& v) {
  std::memcpy(b->data() + at, &v, sizeof(v));
}

Bytes FlatTable(std::size_t entry, const std::vector<std::uint64_t>& actors) {
  Bytes b(56 + entry * actors.size(), 0);
  Put<std::uint64_t>(&b, 8, entry * actors.size());
  Put<std::uint64_t>(&b, 40, actors.size());
  Put<std::uint64_t>(&b, 48, actors.size());
  for (std::size_t k = 0; k < actors.size(); ++k) Put<std::uint64_t>(&b, 56 + entry * k + 8, actors[k]);
  return b;
}

Bytes StockCard() {
  uc::Canvas c;
  c.behaviours.push_back(uc::MakeBehaviour(fc::kButtonStates, 0x0E7F320C56265C6CULL, 0, Bytes(304, 7)));
  c.behaviours.push_back(uc::MakeBehaviour(fc::kPointerInteract, fc::kPointerInteract, 0, uc::Words({fc::kPointerInteract, 0})));
  return uc::Encode(c);
}

}  // namespace

TEST(SignIn, OnlyTheLinkMessageHasACode) {
  EXPECT_EQ(si::LinkCode("Your Code is: >>> HSHD <<<\nGo to the Discord and use /link"), "HSHD");
  EXPECT_EQ(si::LinkCode("Your Code is: >>>\nHSHD <<<"), "HSHD");  // the server wraps its text
  // A new location: a number to pick on Discord, not a link code.
  EXPECT_EQ(si::LinkCode("Please authorize this new location.\nCheck your Discord DMs from @bot.\nSelect code >>> 32 <<<"), "");
  EXPECT_EQ(si::LinkCode("Account disabled by EchoVRCE Admins\nbanned\nReport issues at x"), "");
  EXPECT_EQ(si::LinkCode("New location detected. Please contact EchoVRCE support."), "");
  EXPECT_EQ(si::LinkCode(""), "");
  EXPECT_EQ(si::LinkCode(">>> HSHD"), "");
  EXPECT_EQ(si::LinkCode("<<< HSHD >>>"), "");
  EXPECT_EQ(si::LinkCode(">>> 1234 <<<"), "");
  EXPECT_EQ(si::LinkCode(">>> HS/D <<<"), "");
  EXPECT_EQ(si::LinkCode(">>> TOOLONGCODE <<<"), "");
}

TEST(SignIn, TheTextsAreWhatTheGameCanDraw) {
  EXPECT_EQ(si::CodeLine("HSHD"), "This is your code: HSHD");
  EXPECT_EQ(si::CodeLine(""), "");
  EXPECT_STREQ(si::kPage, "https://echovrce.com/device");
  for (const bool quest : {false, true})
    for (const auto b : {si::Browser::kNotAsked, si::Browser::kOpening, si::Browser::kOpened, si::Browser::kFailed}) {
      const std::string t = si::Note(b, quest);
      EXPECT_LT(t.size(), 65u);  // the canvas's room
      for (const char c : t) EXPECT_TRUE(c >= 32 && c < 127);
    }
  std::size_t line = 0, lines = 1;
  for (const char* p = si::kPageText; *p; ++p) {
    line = *p == '\n' ? 0 : line + 1;
    lines += *p == '\n';
    EXPECT_LT(line, 65u);
  }
  EXPECT_LE(lines, 4u);
}

TEST(SignIn, TheAddressHasTheCodeAndNothingElse) {
  EXPECT_EQ(si::PageAddress("HSHD"), "https://echovrce.com/device?code=HSHD");
  for (const char* bad : {"", "HS D", "HS&D", "HS#D", "../x", "HS\nD", "H\xC3\x89", "TOOLONGCODE"})
    EXPECT_EQ(si::PageAddress(bad), si::kPage) << bad;
}

TEST(SignIn, OneClickOpensOnePage) {
  si::ClickGuard g;
  EXPECT_TRUE(g.Take(10));
  EXPECT_FALSE(g.Take(10));
  EXPECT_FALSE(g.Take(10 + si::ClickGuard::kQuietMs - 1));
  EXPECT_TRUE(g.Take(10 + si::ClickGuard::kQuietMs));  // the player closed the page and wants it again
}

TEST(SignIn, OnlyTheFailedLoginsOwnErrorIsTaken) {
  si::FailedLoginEvent d;
  EXPECT_FALSE(d.Take(5));  // any other error
  d.LoginFailed(10);
  EXPECT_TRUE(d.Take(30));
  EXPECT_FALSE(d.Take(31));  // the next one is another error
  d.LoginFailed(100);
  EXPECT_FALSE(d.Take(100 + si::FailedLoginEvent::kWithinMs));
}

TEST(SignIn, TheCardShowsOnlyOnThePageOfALinkFailure) {
  si::Card c;
  EXPECT_FALSE(c.Visible());
  c.Page(true);  // another failure's page
  EXPECT_FALSE(c.Visible());
  c.Failed("HSHD");
  EXPECT_TRUE(c.Visible());
  EXPECT_TRUE(c.TakeWrite());
  while (c.TakeWrite()) {
  }
  c.SetBrowser(si::Browser::kOpened);
  EXPECT_TRUE(c.TakeWrite());
  EXPECT_FALSE(c.TakeWrite());
  c.Page(false);  // RETRY
  EXPECT_FALSE(c.Visible());
  EXPECT_FALSE(c.TakeWrite());
  c.Failed("HSHD");  // the same code again: what the click did still holds
  c.Page(true);
  EXPECT_TRUE(c.Visible());
  EXPECT_EQ(c.Where(), si::Browser::kOpened);
  c.Failed("");  // a ban, say
  EXPECT_FALSE(c.Visible());
  c.Failed("ACDE");
  EXPECT_EQ(c.Where(), si::Browser::kNotAsked);
}

TEST(SignIn, TheCanvasHasOneButtonAndTheTwoLines) {
  Bytes out;
  std::string why;
  ASSERT_TRUE(si::BuildCanvas(StockCard(), &out, &why)) << why;
  uc::Canvas c;
  ASSERT_TRUE(uc::Decode(out.data(), out.size(), &c, &why)) << why;
  EXPECT_TRUE(uc::Problems(c).empty());
  const auto button = c.Find(evr::Symbol64("signin_btn"));
  ASSERT_GE(button, 0);
  ASSERT_EQ(c.behaviours.size(), 2u);
  for (const auto& b : c.behaviours) EXPECT_EQ(b.element(), static_cast<std::uint32_t>(button));
  const auto code = c.Find(si::kCodeText), note = c.Find(si::kNoteText);
  ASSERT_GE(code, 0);
  ASSERT_GE(note, 0);
  // Under the button, the code first.
  EXPECT_GE(c.elements[code].offsets().y0, c.elements[button].offsets().y1);
  EXPECT_GE(c.elements[note].offsets().y0, c.elements[code].offsets().y1);
  EXPECT_LE(c.elements[note].offsets().y1, static_cast<float>(si::kHeight));
  EXPECT_NEAR(si::kMesh[0] / si::kMesh[1], static_cast<float>(si::kWidth) / si::kHeight, 0.01f);
  EXPECT_FALSE(si::BuildCanvas(Bytes(10), &out, &why));
  EXPECT_FALSE(si::BuildCanvas(uc::Encode(uc::Canvas{}), &out, &why));  // no button behaviours
}

TEST(SignIn, OnlyTheCardMoves) {
  Bytes out;
  std::string why;
  const Bytes meshes = FlatTable(80, {0x11, si::kCard, 0x22});
  ASSERT_TRUE(si::EditPointerMeshes(meshes, &out, &why)) << why;
  EXPECT_EQ((Get<std::array<float, 2>>(out, 56 + 80 + 32)), si::kMesh);
  Put(&out, 56 + 80 + 32, std::array<float, 2>{});
  EXPECT_EQ(out, meshes);
  EXPECT_FALSE(si::EditPointerMeshes(FlatTable(80, {0x11}), &out, &why));
  const Bytes transforms = FlatTable(176, {0x11, si::kCard, si::kRetry});
  ASSERT_TRUE(si::EditTransforms(transforms, &out, &why)) << why;
  EXPECT_EQ((Get<std::array<float, 3>>(out, 56 + 176 + 0x30)), si::kPosition);
  EXPECT_EQ((Get<std::array<float, 4>>(out, 56 + 176 + 0x20)), si::kRotation);
  EXPECT_FLOAT_EQ(Get<float>(out, 56 + 2 * 176 + 0x34), si::kRetryUp);  // off QUIT, which stands at the same place
  EXPECT_FALSE(si::EditTransforms(FlatTable(176, {0x11}), &out, &why));
  EXPECT_FALSE(si::EditActorData(Bytes(100), &out, &why));
  EXPECT_FALSE(si::EditScripts(Bytes(100), &out, &why));
  EXPECT_FALSE(si::EditPages(Bytes(100), &out, &why));
}

TEST(SignIn, EveryEditAppliesToTheStockMenu) {
  const struct {
    const char* env;
    const char* platform;
    std::uint64_t level;
  } kinds[] = {{"NEVR_PCVR_EXTRACTED", "Win10", si::kLevel}, {"NEVR_QUEST_TEXTURES", "Android", si::kQuestLevel}};
  int read = 0;
  for (const auto& k : kinds) {
    const char* dir = std::getenv(k.env);
    if (dir == nullptr || *dir == '\0') continue;
    for (const si::Edit& e : si::kEdits) {
      Bytes in;
      for (const char* ext : {"", ".bin"}) {
        char path[96];
        std::snprintf(path, sizeof path, "/%016llx/%016llx%s", static_cast<unsigned long long>(evr::Symbol64(k.platform, e.type)),
                      static_cast<unsigned long long>(e.canvas ? si::kCanvas : k.level), ext);
        std::ifstream f(std::string(dir) + path, std::ios::binary);
        if (f && in.empty()) in.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      }
      ASSERT_FALSE(in.empty()) << k.env << " " << e.label;
      Bytes out;
      std::string why;
      EXPECT_TRUE(e.run(in, &out, &why)) << k.env << " " << e.label << ": " << why;
      EXPECT_NE(in, out);
      if (e.type == fl::kScriptType) {
        std::vector<fl::detail::Script> a, b;
        ASSERT_TRUE(fl::detail::SplitScripts(in, &a) && fl::detail::SplitScripts(out, &b));
        ASSERT_EQ(a.size(), b.size());
        std::size_t changed = 0;
        for (std::size_t i = 0; i < a.size(); ++i) changed += a[i].flat != b[i].flat || a[i].inline_bytes != b[i].inline_bytes;
        EXPECT_EQ(changed, 2u);  // the card's button and the positioner
      }
      if (e.run == &si::EditPages) {
        namespace mp = evr_menu_page;
        std::vector<mp::Page> a, b;
        ASSERT_TRUE(mp::Decode(in, &a) && mp::Decode(out, &b));
        EXPECT_EQ(in.size(), out.size());
        for (std::size_t p = 0; p < a.size(); ++p) {
          std::vector<std::uint64_t> want;
          bool retry = false;
          for (const std::uint64_t o : a[p].owners) {
            retry = retry || o == si::kRetry;
            if (o != si::kCard) want.push_back(o);
          }
          if (retry) want.push_back(si::kCard);
          EXPECT_EQ(b[p].owners, want) << p;
        }
      }
      ++read;
    }
  }
  if (read == 0) GTEST_SKIP() << "NEVR_PCVR_EXTRACTED and NEVR_QUEST_TEXTURES not set";
}
