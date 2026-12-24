// The edits on the store APK's own scripts (TABLES: lib<16 hex>.so of nine scripts), on copies and once through dlopen.
#include <dlfcn.h>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "features/scripts/script_patches.h"
#include "features/scripts/scripts_quest.h"

namespace sp = evr::quest::scriptpatches;
namespace sc = evr::quest::scripts;

namespace {

const std::string kTablet = "lib18000621255c6ea5.so", kBar = "lib17d77f27d465760b.so", kMenu = "libc18bafab7b6faa62.so",
                  kCard = "lib346ee5436c2e559e.so", kFriends = "lib30b4ca0fb0a1ee02.so";

std::string Dir() {
    const char* d = std::getenv("EVR_U1_LEVELS");
    return d ? d : "";
}
std::string File(const std::string& name) {
    std::ifstream f(Dir() + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

struct Copy {
    std::string stock;
    std::uint8_t* at;
    explicit Copy(const std::string& name) : stock(File(name)) {
        at = static_cast<std::uint8_t*>(mmap(nullptr, stock.size() + 1, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        std::memcpy(at, stock.data(), stock.size());
    }
    ~Copy() { munmap(at, stock.size() + 1); }
    std::uint32_t Word(std::size_t a) const {
        std::uint32_t w;
        std::memcpy(&w, at + a, 4);
        return w;
    }
    std::vector<std::size_t> Changed() const {  // word addresses
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i + 4 <= stock.size(); i += 4)
            if (std::memcmp(at + i, stock.data() + i, 4) != 0) out.push_back(i);
        return out;
    }
};
using Words = std::vector<std::size_t>;

class ScriptPatches : public testing::Test {
protected:
    void SetUp() override {
        ASSERT_FALSE(File(kTablet).empty()) << "TABLES has no scripts";
        sp::ResetForTests();
    }
};

}  // namespace

TEST_F(ScriptPatches, OnlyTheNodesChange) {
    const struct { std::string name; Words at; } want[] = {
        {kTablet, {0x28530}}, {kBar, {0x62418, 0x62ec4}}, {kMenu, {0x11fd8}}, {kCard, {0x100b0, 0x10204}},
        {"lib991bbec05cde117f.so", {0x21884}}, {"libbeaac7bfb1ce12bd.so", {0x2f1f0, 0x3057c}}, {"lib9ec2d0066a8f2b85.so", {0x21084}}};
    for (const auto& w : want) {
        Copy c(w.name);
        for (int again = 0; again < 2; ++again) {
            const sp::Applied a = sp::Apply(w.name, c.at);
            EXPECT_EQ(a.nodes, static_cast<int>(w.at.size())) << w.name;
            EXPECT_EQ(a.nodesWanted, a.nodes);
            EXPECT_EQ(c.Changed(), w.at) << w.name;
        }
        EXPECT_EQ(c.Word(w.at[0]), w.name == kTablet ? 0xaa0903e0u : 0x2a1f03e0u);
    }
}

TEST_F(ScriptPatches, ADifferentScriptStaysStock) {
    Copy c(kTablet);
    c.at[0x284c4] ^= 1;  // another word of the node
    const std::string before(reinterpret_cast<char*>(c.at), c.stock.size());
    EXPECT_EQ(sp::Apply(kTablet, c.at).nodes, 0);
    EXPECT_EQ(std::memcmp(before.data(), c.at, before.size()), 0);
    std::vector<std::uint8_t> junk(4096, 7);
    EXPECT_EQ(sp::Apply(kTablet, junk.data()).nodes, 0);
    EXPECT_EQ(sp::Apply("lib0123456789abcdef.so", junk.data()).nodesWanted, 0);
}

TEST_F(ScriptPatches, TheTextsAreReplacedInPlace) {
    Copy c(kFriends);
    EXPECT_EQ(sp::Apply(kFriends, c.at).texts, 3);
    EXPECT_STREQ(reinterpret_cast<char*>(c.at + 0x7257a), "You have no Echo Friends.");
    EXPECT_STREQ(reinterpret_cast<char*>(c.at + 0x72927), "You are not in a party.");
    EXPECT_STREQ(reinterpret_cast<char*>(c.at + 0x726fb), "Early Quit");  // no room for "Early Quits"
    EXPECT_EQ(std::memcmp(c.at + 0x726fb + 11, c.stock.data() + 0x726fb + 11, 64), 0);  // the text after it
    EXPECT_EQ(sp::Apply(kFriends, c.at).texts, 0);
}

// As in the game: the engine's dlopen, then the notice comes and goes.
TEST_F(ScriptPatches, ALoadedScriptFollowsTheNotice) {
    char root[] = "/data/local/tmp/evr_quest_tests/tmp/spXXXXXX";
    ASSERT_NE(mkdtemp(root), nullptr);
    const std::string off = std::string(root) + "/evr-off-scriptpatches";
    std::ofstream(off) << "";
    sp::Install(root);
    EXPECT_FALSE(sp::On());
    std::remove(off.c_str());  // on by default
    sp::Install(root);
    ASSERT_TRUE(sp::On());
    void* h = sc::OpenForTests((Dir() + "/" + kTablet).c_str(), RTLD_NOW);
    ASSERT_NE(h, nullptr) << dlerror();
    std::uint8_t* base = sc::BaseOf(h);
    ASSERT_NE(base, nullptr);
    const auto word = [&] {
        std::uint32_t w;
        std::memcpy(&w, base + 0x28530, 4);
        return w;
    };
    EXPECT_EQ(word(), 0xaa0903e0u);
    sp::SetQuitReported(true);  // another script's
    EXPECT_EQ(word(), 0xaa0903e0u);
    sp::SetNoticePending(true);
    EXPECT_EQ(word(), 0x9a8a1120u);
    sp::SetNoticePending(false);
    EXPECT_EQ(word(), 0xaa0903e0u);
    dlclose(h);
    sp::SetNoticePending(true);  // unloaded: nothing is written
    h = sc::OpenForTests((Dir() + "/" + kTablet).c_str(), RTLD_NOW);
    base = sc::BaseOf(h);
    EXPECT_EQ(word(), 0x9a8a1120u);  // loaded while a notice waits
    dlclose(h);
}
