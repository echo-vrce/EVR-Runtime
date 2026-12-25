#include <gtest/gtest.h>

#include <string>

#include "platform/private_dir.h"

static std::string For(unsigned uid) {
    char b[200];
    EvrPrivateDirFor(b, sizeof b, "com.readyatdawn.r15", uid);
    return b;
}

TEST(PrivateDir, EveryAccountHasItsOwn) {
    EXPECT_EQ(For(10194), "/data/data/com.readyatdawn.r15");
    EXPECT_EQ(For(1010194), "/data/user/10/com.readyatdawn.r15");
    EXPECT_EQ(For(1110001), "/data/user/11/com.readyatdawn.r15");
}
