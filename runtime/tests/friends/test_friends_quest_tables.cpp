// The FRIENDS panel's seven edits on the Quest's own menu tables, with the other menu edits after them in the order the
// Quest runtime registers them (UPDATES card, card places). The tables are game data, not in the repository:
// EVR_QUEST_MENU_TABLES names a folder of <resource>.<class>.bin (runtime/quest/tests/make_tables.py).
#include <gtest/gtest.h>

#include <cstdarg>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "friends/friends_edits.h"
#include "menu/menu_page.h"
#include "menu/menu_slots.h"
#include "updates/updates_level.h"

namespace evr_logs {
bool Offered() { return true; }  // friends_edits.h asks; logs/logs.cpp is not in this program
}  // namespace evr_logs

namespace {

namespace fe = nevr_friends_edits;
namespace fl = nevr_friends_level;
using fe::Bytes;

Bytes Table(const std::string& file) {
  const char* dir = std::getenv("EVR_QUEST_MENU_TABLES");
  if (dir == nullptr || *dir == '\0') return {};
  std::ifstream in(std::string(dir) + "/" + file + ".bin", std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), {});
}

const char* const kFiles[7] = {"ui_mnu_season_info.CUICanvasResource",       "menu_popup_panel_image_social.CUICanvasResource",
                               "mnu_master_lowspec.CR15PointerMeshCR",       "mnu_master_lowspec.CTransformCR",
                               "mnu_master_lowspec.CActorDataResource",      "mnu_master_lowspec.CR15UIPage2ElementCR",
                               "mnu_master_lowspec.CScriptCR"};

TEST(FriendsQuestTables, EveryEditAppliesToTheQuestMenu) {
  if (Table(kFiles[0]).empty()) GTEST_SKIP() << "EVR_QUEST_MENU_TABLES not set";
  fe::Edits edits(fl::kQuestLevel);
  for (std::size_t i = 0; i < edits.list.size(); ++i) {
    const Bytes in = Table(kFiles[i]);
    ASSERT_FALSE(in.empty()) << kFiles[i];
    Bytes out;
    std::string why;
    EXPECT_TRUE(edits.list[i].apply(in, &out, &why)) << edits.list[i].label << ": " << why;
    EXPECT_GT(out.size(), 0u);
    EXPECT_NE(out, in);
  }
}

TEST(FriendsQuestTables, TheOtherMenuEditsStillApplyAfterThem) {
  if (Table(kFiles[0]).empty()) GTEST_SKIP() << "EVR_QUEST_MENU_TABLES not set";
  Bytes out, next;
  std::string why;
  ASSERT_TRUE(fl::EditPointerMeshes(Table(kFiles[2]), &out, &why)) << why;
  EXPECT_TRUE(evr_updates_level::EditPointerMeshes(out, &next, &why)) << why;
  ASSERT_TRUE(fl::EditTransforms(Table(kFiles[3]), &out, &why)) << why;
  EXPECT_TRUE(evr_updates_level::EditTransforms(out, &next, &why)) << why;
  why.clear();
  const Bytes swapped = evr_menu_slots::SwapPoses(next, 0xa3d3ef315cb999dbULL, 0x097b785350a61c5fULL, &why);
  EXPECT_TRUE(why.empty()) << why;
  evr_menu_slots::SwapPoses(swapped, 0xd763e348e835f249ULL, 0xff5375e5a4dee29dULL, &why);
  EXPECT_TRUE(why.empty()) << why;
  ASSERT_TRUE(fl::EditActorData(Table(kFiles[4]), &out, &why)) << why;
  EXPECT_TRUE(evr_updates_level::EditActorData(out, &next, &why)) << why;
}

}  // namespace
