// The Quest wording decision (wording_logic.h) over the PC table: what SetText is handed, stage B on and off.
#include <gtest/gtest.h>

#include "features/wording/wording_logic.h"

using evr::quest::wording::TextToPass;

TEST(WordingQuest, OffPassesTheGameText) {  // no evr-on-wording: the game's own pointer, even for a table text
    const char* stock = "You have no Oculus Friends.";
    const char* ours = nullptr;
    EXPECT_EQ(TextToPass(stock, false, &ours), stock);
    EXPECT_STREQ(ours, "You have no Echo Friends.");  // the observer still learns what would change
}

TEST(WordingQuest, OnPassesOurText) {
    EXPECT_STREQ(TextToPass("You have no Oculus Friends.", true), "You have no Echo Friends.");
    EXPECT_STREQ(TextToPass("Party creation in progress.", true), "You are not in a party.");
    EXPECT_STREQ(TextToPass("Arena Ties", true), "Early Quits");
    EXPECT_STREQ(TextToPass("ARENA TIES", true), "EARLY QUITS");
}

TEST(WordingQuest, OtherTextsKeepTheirPointer) {
    const char* other = "FRIENDS";
    const char* ours = reinterpret_cast<const char*>(1);
    EXPECT_EQ(TextToPass(other, true, &ours), other);
    EXPECT_EQ(ours, nullptr);
    EXPECT_EQ(TextToPass(nullptr, true), nullptr);  // the original's own cbz x3 still sees a null
    const char* near = "You have no Oculus Friends";  // whole text only
    EXPECT_EQ(TextToPass(near, true), near);
}
