#include "features/arena/in_arena.h"
#include "features/vkheap/pool.h"
#include "features/vkheap/vkheap_quest.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

using namespace evr::quest::vkheap;

namespace {

std::atomic<int> echoTook{0}, echoGave{0};
void* EchoAlloc(void*, std::size_t size, std::size_t align, int) {
    ++echoTook;
    void* p = nullptr;
    return posix_memalign(&p, align < 16 ? 16 : align, size) == 0 ? p : nullptr;
}
void* EchoRealloc(void*, void* was, std::size_t size, std::size_t, int) { return realloc(was, size); }
void EchoFree(void*, void* p) { ++echoGave, free(p); }

class VkHeap : public ::testing::Test {
protected:
    void SetUp() override {
        ASSERT_TRUE(SetForTest({EchoAlloc, EchoRealloc, EchoFree}));
        echoTook = echoGave = 0;
    }
};

TEST(Pool, SizesAndAlignments) {
    auto pool = std::make_unique<Pool>();
    EXPECT_EQ(pool->Take(64, 8), nullptr);  // not started
    EXPECT_FALSE(pool->Owns(nullptr));
    ASSERT_TRUE(pool->Start());
    for (std::size_t align : {1, 4, 8, 16, 32, 64, 256, 1024, 4096, 16384})
        for (std::size_t size : {1, 16, 31, 33, 97, 400, 1000, 1025, 5000, 9000, 16384}) {
            void* p = pool->Take(size, align);
            ASSERT_NE(p, nullptr) << size << " " << align;
            EXPECT_EQ(reinterpret_cast<std::uintptr_t>(p) % align, 0u);
            EXPECT_EQ(reinterpret_cast<std::uintptr_t>(p) % 16, 0u);
            EXPECT_GE(pool->Size(p), size);
            EXPECT_TRUE(pool->Owns(p));
            std::memset(p, 0xee, pool->Size(p));
        }
    EXPECT_EQ(pool->Take(16385, 8), nullptr);
    EXPECT_EQ(pool->Take(64, 32768), nullptr);
}

TEST(Pool, AFullPoolSaysSoAndServesAgain) {
    auto pool = std::make_unique<Pool>();
    ASSERT_TRUE(pool->Start());
    std::vector<void*> all;
    while (void* p = pool->Take(16384, 16)) all.push_back(p);
    EXPECT_EQ(all.size(), Pool::kRoom / 16384);
    EXPECT_EQ(std::set<void*>(all.begin(), all.end()).size(), all.size());
    EXPECT_EQ(pool->Take(16384, 16), nullptr);
    EXPECT_EQ(pool->Take(32, 16), nullptr);
    for (void* p : all) pool->Give(p);
    EXPECT_NE(pool->Take(16384, 16), nullptr);
}

TEST(Pool, AThreadThatEndsLeavesItsBlocks) {
    auto pool = std::make_unique<Pool>();
    ASSERT_TRUE(pool->Start());
    for (int i = 0; i < 300; ++i) std::thread([&] {
        void* a = pool->Take(100, 8);
        void* b = pool->Take(4000, 8);
        pool->Give(a), pool->Give(b);
    }).join();
    EXPECT_LE(pool->Slabs(), 2u);
}

// Blocks made on one thread and freed on another, as the driver does; each carries its owner's pattern.
TEST_F(VkHeap, ManyThreadsNeverShareABlock) {
    struct Item { unsigned char* p; std::size_t n; unsigned char mark; };
    std::mutex lock;
    std::vector<Item> passed;
    std::atomic<int> wrong{0};
    const auto check = [&](const Item& i) {
        for (std::size_t k = 0; k < i.n; ++k)
            if (i.p[k] != i.mark) return void(++wrong);
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t) threads.emplace_back([&, t] {
        std::mt19937 rnd(t);
        std::vector<Item> mine;
        for (int i = 0; i < 60000; ++i) {
            const auto what = rnd() % 8;
            if (what < 4) {
                Item x{nullptr, 1 + rnd() % (rnd() % 16 == 0 ? 20000 : 600), static_cast<unsigned char>(rnd())};
                x.p = static_cast<unsigned char*>(Alloc(nullptr, x.n, std::size_t{8} << rnd() % 4, 1));
                std::memset(x.p, x.mark, x.n);
                mine.push_back(x);
            } else if (what == 4 && !mine.empty()) {
                Item& x = mine[rnd() % mine.size()];
                const std::size_t n = 1 + rnd() % 3000;
                x.p = static_cast<unsigned char*>(Realloc(nullptr, x.p, n, 8, 1));
                if (n < x.n) x.n = n;
                check(x);
                x.n = n, std::memset(x.p, x.mark, n);
            } else if (what == 5 && !mine.empty()) {
                std::lock_guard<std::mutex> hold(lock);
                passed.push_back(mine.back()), mine.pop_back();
            } else if (what == 6) {
                Item x{};
                {
                    std::lock_guard<std::mutex> hold(lock);
                    if (passed.empty()) continue;
                    x = passed.back(), passed.pop_back();
                }
                check(x), Free(nullptr, x.p);
            } else if (!mine.empty()) {
                std::swap(mine[rnd() % mine.size()], mine.back());
                check(mine.back()), Free(nullptr, mine.back().p), mine.pop_back();
            }
        }
        for (const Item& x : mine) check(x), Free(nullptr, x.p);
    });
    for (auto& t : threads) t.join();
    for (const Item& x : passed) check(x), Free(nullptr, x.p);
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(echoTook, echoGave);
    EXPECT_GT(echoTook, 0);  // the large ones
}

TEST_F(VkHeap, EchosBlocksStayEchos) {
    void* p = EchoAlloc(nullptr, 100, 16, 1);  // made before the hooks
    EXPECT_FALSE(OursForTest(p));
    p = Realloc(nullptr, p, 200, 16, 1);
    EXPECT_FALSE(OursForTest(p));
    Free(nullptr, p);
    EXPECT_EQ(echoGave, 1);
    void* large = Alloc(nullptr, 1 << 20, 16, 1);
    EXPECT_FALSE(OursForTest(large));
    Free(nullptr, large);
    Alloc(nullptr, 0, 16, 1);  // Echo's own answer
    EXPECT_EQ(echoTook, 3);
    Free(nullptr, nullptr);
    EXPECT_EQ(echoGave, 3);
}

TEST_F(VkHeap, ReallocKeepsWhatIsThere) {
    auto* p = static_cast<char*>(Realloc(nullptr, nullptr, 40, 8, 1));
    ASSERT_TRUE(OursForTest(p));
    std::memcpy(p, "forty bytes of text", 20);
    p = static_cast<char*>(Realloc(nullptr, p, 50000, 8, 1));  // out of the pool
    EXPECT_FALSE(OursForTest(p));
    EXPECT_STREQ(p, "forty bytes of text");
    Free(nullptr, p);
    p = static_cast<char*>(Alloc(nullptr, 64, 8, 1));
    EXPECT_EQ(Realloc(nullptr, p, 0, 8, 1), nullptr);
}

TEST_F(VkHeap, EchoArenaIsStock) {
    void* before = Alloc(nullptr, 64, 8, 1);
    evr::quest::arena::g_inArena = true;
    void* p = Alloc(nullptr, 64, 8, 1);
    EXPECT_FALSE(OursForTest(p));
    Free(nullptr, before);  // finds its way back all the same
    EXPECT_EQ(echoGave, 0);
    Free(nullptr, p);
    EXPECT_EQ(echoGave, 1);
    evr::quest::arena::g_inArena = false;
}

TEST_F(VkHeap, Speed) {
    const auto run = [] {
        void* p[16];
        const auto a = std::chrono::steady_clock::now();
        for (int i = 0; i < 100000; ++i) {
            for (int k = 0; k < 16; ++k) p[k] = Alloc(nullptr, 64 + k * 40, 8, 1);
            for (void* x : p) Free(nullptr, x);
        }
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / 1.6e6;
    };
    std::printf("a block taken and given back: %.0f ns\n", run());
}

}  // namespace
