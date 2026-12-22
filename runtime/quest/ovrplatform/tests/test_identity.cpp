// The headset's id (../identity.c) over real folders.
#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../identity.h"

namespace {

struct Identity : ::testing::Test {
    std::string root, shared, own;
    void SetUp() override {
        const char* tmp = getenv("TMPDIR");
        root = std::string(tmp ? tmp : "/data/local/tmp") + "/evridXXXXXX";
        ASSERT_NE(mkdtemp(root.data()), nullptr);
        shared = root + "/shared/files/EVR";
        own = root + "/own";
    }
    void TearDown() override {
        for (const char* f : {"/ovr_user.txt", "/ovr_user_generated.txt", "/ovr_user_generated.txt.new"}) {
            unlink((shared + f).c_str());
            unlink((own + f).c_str());
        }
        rmdir(shared.c_str());
        rmdir((root + "/shared/files").c_str());
        rmdir((root + "/shared").c_str());
        rmdir(own.c_str());
        rmdir(root.c_str());
    }
    static void Write(const std::string& path, const std::string& text) {
        std::FILE* f = std::fopen(path.c_str(), "w");
        ASSERT_NE(f, nullptr);
        std::fputs(text.c_str(), f);
        std::fclose(f);
    }
    EvrIdentity Resolve() {
        EvrIdentity who;
        EvrIdentityResolve(shared.c_str(), own.c_str(), &who);
        return who;
    }
};

TEST_F(Identity, NewIdHasSixteenDigitsAndStays) {
    const EvrIdentity a = Resolve();
    EXPECT_EQ(a.source, kEvrIdNew);
    EXPECT_GE(a.id, 1000000000000000ull);
    EXPECT_LT(a.id, 10000000000000000ull);
    EXPECT_TRUE(a.savedShared && a.savedOwn);
    const EvrIdentity b = Resolve();
    EXPECT_EQ(b.source, kEvrIdShared);
    EXPECT_EQ(b.id, a.id);
    EXPECT_STREQ(b.name, a.name);
}

TEST_F(Identity, EitherCopyBringsTheOtherBack) {
    const EvrIdentity a = Resolve();
    unlink((shared + "/ovr_user_generated.txt").c_str());  // shared storage cleared
    EvrIdentity b = Resolve();
    EXPECT_EQ(b.source, kEvrIdOwn);
    EXPECT_EQ(b.id, a.id);
    unlink((own + "/ovr_user_generated.txt").c_str());  // reinstalled, the installer kept the shared file
    b = Resolve();
    EXPECT_EQ(b.source, kEvrIdShared);
    EXPECT_EQ(b.id, a.id);
    EXPECT_EQ(access((own + "/ovr_user_generated.txt").c_str(), F_OK), 0);
}

TEST_F(Identity, SharedCopyWinsOverAnotherId) {
    const EvrIdentity a = Resolve();
    Write(own + "/ovr_user_generated.txt", "id=1111111111111111\nname=OTHER\n");
    EXPECT_EQ(Resolve().id, a.id);
    unlink((shared + "/ovr_user_generated.txt").c_str());
    EXPECT_EQ(Resolve().id, a.id);
}

TEST_F(Identity, OverrideKeepsTheGeneratedId) {
    const EvrIdentity a = Resolve();
    Write(shared + "/ovr_user.txt", "id=OVR-ORG-42\r\nname=Ali\x01" "ce\r\n");
    const EvrIdentity b = Resolve();
    EXPECT_EQ(b.source, kEvrIdOverride);
    EXPECT_EQ(b.id, 42u);
    EXPECT_STREQ(b.name, "Alice");
    unlink((shared + "/ovr_user.txt").c_str());
    EXPECT_EQ(Resolve().id, a.id);
}

TEST_F(Identity, UnreadableFilesCountAsAbsent) {
    const EvrIdentity a = Resolve();
    for (const char* bad : {"", "id=0\n", "id=-5\n", "id=12x\n", "id=99999999999999999999999\n", "name=X\n"}) {
        Write(shared + "/ovr_user.txt", bad);
        EXPECT_EQ(Resolve().id, a.id) << bad;
        Write(shared + "/ovr_user_generated.txt", bad);
        EXPECT_EQ(Resolve().id, a.id) << bad;  // from the app's own copy
    }
}

TEST_F(Identity, NoFolderToWriteStillGivesAnId) {
    EvrIdentity who;
    EvrIdentityResolve("/proc/none/x", "/proc/none/y", &who);
    EXPECT_NE(who.id, 0u);
    EXPECT_FALSE(who.savedShared || who.savedOwn);
}

}  // namespace
