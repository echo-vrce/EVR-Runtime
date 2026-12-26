#include "features/arena/in_arena.h"
#include "features/drawset/drawset_quest.h"

#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <random>
#include <thread>
#include <vector>

using namespace evr::quest::drawset;

namespace {

// Stand-ins that do what Echo's functions do: a cache by masked key, references that own their tables.
struct Set {
    unsigned char bytes[0x40];
    std::uint32_t Users() const { std::uint32_t v; std::memcpy(&v, bytes + 0x1c, 4); return v; }
    std::uint64_t Free() const { std::uint64_t v; std::memcpy(&v, bytes + 0x30, 8); return v; }
    std::uint64_t Used() const { std::uint64_t v; std::memcpy(&v, bytes + 0x28, 8); return v; }
    void Use(std::uint64_t f) { std::memcpy(bytes + 0x28, &f, 8); }  // RenderPS does, with the frame's number
};
struct Ref {
    void* set;
    std::uint32_t* first;
    std::uint64_t a[5], firstCount;
    std::uint32_t* second;
    std::uint64_t b[5], secondCount, hash;
};
static_assert(sizeof(Ref) == 0x80);

std::uint64_t frame;
int asked, blocks;
std::uint32_t skew;  // makes the stand-in's offsets differ from ours
bool fails;
std::map<std::vector<std::uint64_t>, Set*> cache;
std::vector<Set*> dropped;

void Count(void* set, int by) {
    auto* s = static_cast<Set*>(set);
    const std::uint32_t n = s->Users() + by;
    std::memcpy(s->bytes + 0x1c, &n, 4);
    const std::uint64_t free = n == 0;
    std::memcpy(s->bytes + 0x30, &free, 8);
}
void StockMake(void* at, void*) { std::memset(at, 0, sizeof(Ref)); }
void StockDrop(void* at) {
    auto* r = static_cast<Ref*>(at);
    blocks -= (r->first != nullptr) + (r->second != nullptr);
    delete[] r->first, delete[] r->second;
    if (r->set != nullptr) Count(r->set, -1);
}
void StockGet(void* c, void* layout, const Input* in, std::size_t n, void* at) {
    ++asked;
    auto* r = static_cast<Ref*>(at);
    std::vector<std::uint64_t> key{reinterpret_cast<std::uint64_t>(c), reinterpret_cast<std::uint64_t>(layout)};
    r->first = new std::uint32_t[8], r->second = new std::uint32_t[8], blocks += 2;
    for (std::size_t i = 0; i < n; ++i) {
        Input x = in[i];
        if (static_cast<std::uint32_t>(x.type) == 8) {
            r->first[r->firstCount++] = (x.resource ? static_cast<std::uint32_t>(x.offset) : 0) + skew;
            r->second[r->secondCount++] = x.resource ? static_cast<std::uint32_t>(x.offset2) : 0;
            if (x.resource == 0) x = {};
            x.offset = x.offset2 = 0;
        }
        for (std::uint64_t w : {x.handle, x.offset, x.offset2, x.type, x.more, x.resource, x.last}) key.push_back(w);
    }
    if (fails) return;
    Set*& s = cache[key];
    if (s == nullptr) s = new Set{}, s->Use(~0ull);
    r->set = s, Count(s, 1);
}
const std::uint64_t* Frame() { return &frame; }
// The end of a frame: sets nobody holds go after six frames without a draw (CGStateCache::InvalidateDescriptorSets).
void NextFrame() {
    ++frame;
    for (auto it = cache.begin(); it != cache.end();) {
        Set* s = it->second;
        if (s->Free() != 1 || (s->Used() != ~0ull && frame - s->Used() < 6)) { ++it; continue; }
        s->Use(~0ull);  // its place stays readable, as in the game's pool
        dropped.push_back(s), it = cache.erase(it);
    }
}

class DrawSet : public ::testing::Test {
protected:
    void SetUp() override {
        for (auto& c : cache) delete c.second;
        for (Set* s : dropped) delete s;
        cache.clear(), dropped.clear();
        frame = 1, asked = blocks = 0, skew = 0, fails = false;
        SetForTest({StockMake, StockDrop, StockGet, Frame});
    }
    // What a draw gets bound: the set, then the offsets of the frame's half.
    static std::vector<std::uint64_t> Bound(const Ref& r) {
        std::vector<std::uint64_t> v{reinterpret_cast<std::uint64_t>(r.set)};
        if (r.set == nullptr) return v;
        v.insert(v.end(), r.first, r.first + r.firstCount), v.push_back(~0ull);
        v.insert(v.end(), r.second, r.second + r.secondCount);
        return v;
    }
    static std::vector<std::uint64_t> Ours(const Input* in, void* layout = nullptr) {
        Ref r;
        std::memset(&r, 0xcd, sizeof r);  // the stack as it was
        Make(&r), Get(nullptr, layout, in, 8, &r);
        if (r.set != nullptr) {
            EXPECT_EQ(static_cast<Set*>(r.set)->Users(), 1u);
            static_cast<Set*>(r.set)->Use(frame);
        }
        auto v = Bound(r);
        Drop(&r);
        return v;
    }
    static std::vector<std::uint64_t> Stock(const Input* in, void* layout = nullptr) {
        Ref r;
        StockMake(&r, nullptr), StockGet(nullptr, layout, in, 8, &r);
        if (r.set != nullptr) static_cast<Set*>(r.set)->Use(frame);
        auto v = Bound(r);
        StockDrop(&r);
        return v;
    }
};

TEST_F(DrawSet, EchoArenaIsStock) {
    Input in[8] = {};
    in[0] = {1, 256, 512, 8, 0, 9, 0};
    Ours(in);
    const Counts before = CountsForTest();
    evr::quest::arena::g_inArena = true;
    const int had = asked;
    const auto stock = Stock(in);
    EXPECT_EQ(Ours(in), stock);
    EXPECT_EQ(Ours(in), stock);
    EXPECT_EQ(asked, had + 3);  // the game itself is asked for every draw
    EXPECT_EQ(CountsForTest().draws, before.draws);
    Ref r;  // a draw under way when the arena is left
    Make(&r);
    evr::quest::arena::g_inArena = false;
    Get(nullptr, nullptr, in, 8, &r);
    EXPECT_EQ(Bound(r), stock);
    Drop(&r);
    EXPECT_EQ(CountsForTest().draws, before.draws);
}

TEST_F(DrawSet, TheSameInputsAreAskedForOnce) {
    Input in[8] = {};
    in[0] = {1, 256, 512, 8, 0, 9, 0}, in[1] = {2, 0, 0, 1, 0, 7, 0};
    const auto a = Ours(in);
    EXPECT_EQ(a[1], 256u);
    EXPECT_EQ(a[3], 512u);
    in[0].offset = 1024, in[0].offset2 = 2048;  // the next draw's place in the same buffer
    const auto b = Ours(in);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(blocks, 0);
    EXPECT_EQ(b[0], a[0]);
    EXPECT_EQ(b[1], 1024u);
    EXPECT_EQ(b[3], 2048u);
    EXPECT_EQ(CountsForTest().draws, 2u);
    EXPECT_EQ(CountsForTest().reused, 1u);
    for (auto& c : cache) EXPECT_TRUE(c.second->Users() == 0 && c.second->Free() == 1);  // Echo may drop it later
}

TEST_F(DrawSet, ALayoutOrAnotherThreadAsksAgain) {
    Input in[8] = {};
    int layout = 0;
    Ours(in), Ours(in, &layout);
    EXPECT_EQ(asked, 2);
    std::thread([&] { Ours(in); }).join();
    EXPECT_EQ(asked, 3);
}

TEST_F(DrawSet, ASetIsKnownForThreeFramesWithoutADraw) {
    Input in[8] = {};
    Ours(in);
    for (int i = 0; i < 20; ++i) ++frame, Ours(in);  // drawn every frame: never asked for again
    EXPECT_EQ(asked, 1);
    frame += kKeep, Ours(in);
    EXPECT_EQ(asked, 1);
    frame += kKeep + 1, Ours(in);
    EXPECT_EQ(asked, 2);
}

TEST_F(DrawSet, ASetEchoDroppedIsNotUsed) {
    Input in[8] = {};
    Ours(in);
    static_cast<Set*>(cache.begin()->second)->Use(~0ull);  // as a new set has it: the place was given to another
    ++frame, Ours(in);
    EXPECT_EQ(asked, 2);
}

TEST_F(DrawSet, HundredsOfKindsOfDrawsAreKnownInTheNextFrame) {
    const auto draw = [](std::uint64_t i) {
        Input in[8] = {};
        in[0] = {1 + i % 40, 0, 0, 1, 0, 100 + i, 0}, in[1] = {2, 256 * i, 512 * i, 8, 0, 9, 0};
        EXPECT_EQ(Ours(in), Stock(in));
    };
    for (std::uint64_t i = 0; i < 400; ++i) draw(i);
    const auto before = CountsForTest().reused;
    ++frame;
    for (std::uint64_t i = 0; i < 400; ++i) draw(i);
    EXPECT_GT(CountsForTest().reused - before, 340u);  // the rest share a place with two others
}

TEST_F(DrawSet, EveryDrawIsBoundAsEchoBindsIt) {
    std::mt19937 rnd(7);
    Input in[8] = {};
    for (int i = 0; i < 50000; ++i) {
        for (int changes = rnd() % 3; changes > 0; --changes) {
            const std::uint64_t type = rnd() % 3 == 0 ? 1 : 8;
            in[rnd() % 8] = {rnd() % 2, (rnd() % 3) * 256, (rnd() % 3) * 256, type, rnd() % 2, rnd() % 3, 0};
        }
        if (rnd() % 100 == 0) NextFrame();  // under 900 of them: the counts start again there
        ASSERT_EQ(Ours(in), Stock(in)) << i;
    }
    EXPECT_EQ(CountsForTest().wrong, 0u);
    EXPECT_GT(CountsForTest().reused, 10000u);
    EXPECT_GT(dropped.size(), 100u);  // so sets did go while their keys were known
    EXPECT_EQ(blocks, 0);
}

TEST_F(DrawSet, EchosOffsetsWinWhereTheyDiffer) {
    Input in[8] = {};
    in[3] = {1, 256, 512, 8, 0, 9, 0};
    skew = 4;
    EXPECT_EQ(Ours(in), Stock(in));
    EXPECT_EQ(Ours(in), Stock(in));  // and nothing was kept
    EXPECT_EQ(CountsForTest().wrong, 2u);
}

TEST_F(DrawSet, WithoutASetTheDrawGoesOnWithoutOne) {
    Input in[8] = {};
    fails = true;
    EXPECT_EQ(Ours(in), std::vector<std::uint64_t>{0});
    fails = false;
    EXPECT_NE(Ours(in)[0], 0u);
    EXPECT_EQ(blocks, 0);
}

TEST_F(DrawSet, AReferenceEchoMadeStaysEchos) {
    Input in[8] = {};
    Ref r;
    StockMake(&r, nullptr), Get(nullptr, nullptr, in, 8, &r);
    EXPECT_EQ(blocks, 2);
    Drop(&r);
    EXPECT_EQ(blocks, 0);
    EXPECT_EQ(CountsForTest().draws, 0u);
}

}  // namespace
