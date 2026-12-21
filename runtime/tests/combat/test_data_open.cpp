#include "combat/data_open.h"

#include <gtest/gtest.h>

using echocombat_data_open::AnyIsData;

TEST(EchoCombatDataOpen, MatchesTheGamesDataInAnySpelling) {
    const std::vector<std::wstring> data{L"h:\\evr\\_data\\5932408047\\rad15\\win10\\packages\\48037dc70b0ecab2_0"};
    EXPECT_TRUE(AnyIsData({L"\\\\?\\H:\\EVR\\_data\\5932408047\\rad15\\win10\\packages\\48037DC70B0ECAB2_0"}, data));
    EXPECT_TRUE(AnyIsData({L"C:\\Windows\\x.dll", L"H:/EVR/_data/5932408047/rad15/win10/packages/48037dc70b0ecab2_0"}, data));
}

TEST(EchoCombatDataOpen, OtherFilesAreNotTheData) {
    const std::vector<std::wstring> data{L"h:\\evr\\_data\\5932408047\\rad15\\win10\\packages\\48037dc70b0ecab2_0"};
    EXPECT_FALSE(AnyIsData({}, data));
    EXPECT_FALSE(AnyIsData({L"\\\\?\\H:\\EVR\\_data\\5932408047\\rad15\\win10\\packages\\48037dc70b0ecab2_1"}, data));
    EXPECT_FALSE(AnyIsData({L"\\\\?\\UNC\\H:\\EVR\\_data\\5932408047\\rad15\\win10\\packages\\48037dc70b0ecab2_0"}, data));
}
