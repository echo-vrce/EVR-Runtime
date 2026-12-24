#include <gtest/gtest.h>
#include <sys/mman.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "features/earlyquit/earlyquit_quest.h"
#include "features/queue/queue_quest.h"

namespace q = evr::quest::queue;

namespace {
void* g_netGame = nullptr;
float g_stored = 0;
int g_seconds = -1;
std::int32_t g_party = 0;
volatile int g_sink = 0;
}  // namespace
namespace evr::quest::earlyquit {
void* NetGame() { return g_netGame; }
}  // namespace evr::quest::earlyquit

// Bodies long enough for either patch form.
extern "C" __attribute__((noinline, optnone)) float StandInAverage(void*) {
    for (int i = 0; i < 4; ++i) g_sink = g_sink + i;
    return g_stored;
}
extern "C" __attribute__((noinline, optnone)) void StandInPartyInt(const char* key, void* out, void*) {
    for (int i = 0; i < 4; ++i) g_sink = g_sink + key[0];
    std::memcpy(static_cast<char*>(out) + 4, &g_party, 4);
}
extern "C" __attribute__((noinline, optnone)) void* StandInSwitch(void* queues, std::uint64_t type) {
    for (int i = 0; i < 4; ++i) g_sink = g_sink + static_cast<int>(type);
    return queues;
}
static int StandInEstimate(void*) { return g_seconds; }

TEST(Queue, OffWithoutTheSwitchOrAServer) {
    EXPECT_EQ(q::Address("https://graph.oculus.com"), nullptr);
    EXPECT_EQ(q::TokenStandIn(), 0u);
    q::Install(nullptr, 0, "/nowhere", "");  // on by default, but no server
    EXPECT_EQ(q::TokenStandIn(), 0u);
    const std::string off = std::string(testing::TempDir()) + "evr-off-queue";
    std::fclose(std::fopen(off.c_str(), "w"));
    q::Install(nullptr, 0, off.substr(0, off.rfind('/')), "https://h");
    std::remove(off.c_str());
    EXPECT_EQ(q::TokenStandIn(), 0u);
}

TEST(Queue, TheBarsTimesAndTheAddress) {
    auto* code = static_cast<std::uint32_t*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    code[0] = code[2] = 0x71000d1f;
    code[1] = 0x54000261;
    code[3] = 0x54000001;  // another branch: left alone
    static const char url[] = "https://graph.oculus.com";
    q::Targets t;
    t.average = reinterpret_cast<void*>(&StandInAverage);
    t.partyInt = reinterpret_cast<void*>(&StandInPartyInt);
    t.estimate = &StandInEstimate;
    t.stateTests[0] = code + 1;
    t.stateTests[1] = code + 3;
    t.url = url;
    t.switchTo = reinterpret_cast<void*>(&StandInSwitch);
    EXPECT_EQ(q::InstallAt(t, "https://atlas.example"), 5);
    EXPECT_EQ(code[1], 0xd503201fu);
    EXPECT_EQ(code[3], 0x54000001u);

    EXPECT_STREQ(q::Address(url), "https://atlas.example");
    EXPECT_EQ(q::Address(std::string(url).c_str()), nullptr);  // the same text from elsewhere is not the queue's
    std::uint64_t token = 1;
    ASSERT_NE(q::TokenStandIn(), 0u);
    std::memcpy(&token, reinterpret_cast<const char*>(q::TokenStandIn()) + 0x30, 8);
    EXPECT_EQ(token, 0u);

    float (*volatile average)(void*) = &StandInAverage;  // volatile: through the hook, with every argument
    void (*volatile partyInt)(const char*, void*, void*) = &StandInPartyInt;
    std::uint64_t lobby[0x900 / 8] = {}, net[0x80 / 8] = {};
    net[0x40 / 8] = reinterpret_cast<std::uint64_t>(lobby);
    EXPECT_EQ(average(net), 0.0f);  // no queue: -1
    g_seconds = 42;
    EXPECT_EQ(average(net), 42.0f);
    g_stored = 7;
    EXPECT_EQ(average(net), 7.0f);  // the game's own number wins

    const char start[0x40] = "mm|starttime", other[0x40] = "mm|starttime2";
    std::int32_t out[2] = {1, 0};
    partyInt(start, out, nullptr);
    EXPECT_EQ(out[1], 0);  // no search running
    lobby[0x8e8 / 8] = 1766300000;
    partyInt(start, out, nullptr);  // the net game is known from the average
    EXPECT_EQ(out[1], 1766300000);
    partyInt(other, out, nullptr);
    EXPECT_EQ(out[1], 0);
    g_party = 5;
    partyInt(start, out, nullptr);
    EXPECT_EQ(out[1], 5);  // the party's own value wins
    EXPECT_EQ(out[0], 1);

    std::uint64_t queue[0x100 / 8] = {}, queues[0x100 / 8] = {}, types[1] = {77}, list[1] = {reinterpret_cast<std::uint64_t>(queue)};
    queues[0x50 / 8] = reinterpret_cast<std::uint64_t>(types), queues[0x58 / 8] = 1, queues[0x68 / 8] = reinterpret_cast<std::uint64_t>(list);
    queues[0x80 / 8] = list[0];
    const std::int32_t was[2] = {1, 1}, unknown = -1;
    std::memcpy(reinterpret_cast<char*>(queue) + 0x58, was, 8);
    void* (*volatile switchTo)(void*, std::uint64_t) = &StandInSwitch;
    EXPECT_EQ(switchTo(queues, 77), queues);
    EXPECT_EQ(std::memcmp(reinterpret_cast<char*>(queue) + 0x5c, &unknown, 4), 0);
}
