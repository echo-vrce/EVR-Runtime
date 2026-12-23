#include <gtest/gtest.h>

#include <cstring>
#include <random>
#include <vector>

#include "features/fullview/blocks.h"
#include "features/fullview/draw_once.h"
#include "features/fullview/fullview_quest.h"
#include "features/fullview/movers.h"
#include "features/fullview/sight.h"
#include "features/fullview/view_math.h"

using namespace evr::quest::fullview;

// Echo's own form (CVR::Projection, CombinedProjection): tangents left, right, down, up; w = -z of a view that looks along +z here.
static Matrix Eye(float l, float r, float d, float u) {
    Matrix p{};
    p.m[0] = 2 / (l + r);
    p.m[5] = 2 / (d + u);
    p.m[8] = (l - r) / (l + r);
    p.m[9] = (d - u) / (d + u);
    p.m[10] = 1;
    p.m[11] = 1;
    p.m[14] = -0.2f;
    return p;
}
static bool Sees(const Matrix& m, float x, float y, float z) {
    const float cx = x * m.m[0] + y * m.m[4] + z * m.m[8] + m.m[12], cy = x * m.m[1] + y * m.m[5] + z * m.m[9] + m.m[13],
                w = x * m.m[3] + y * m.m[7] + z * m.m[11] + m.m[15];
    return std::fabs(cx) <= w && std::fabs(cy) <= w;
}

TEST(FullView, TheWidestSideCounts) {
    const Reach r = ReachOf(Eye(1.4f, 0.8f, 1.3f, 0.95f));
    EXPECT_NEAR(r.x, 1.4f, 1e-4f);
    EXPECT_NEAR(r.y, 1.3f, 1e-4f);
}

TEST(FullView, NeverNarrowerAndNonsenseChangesNothing) {
    EXPECT_FLOAT_EQ(Factor(2.0f, 1.0f), 1);
    EXPECT_FLOAT_EQ(Factor(0, 1), 1);
    EXPECT_FLOAT_EQ(Factor(1, NAN), 1);
    EXPECT_FLOAT_EQ(Factor(INFINITY, 1), 1);
    EXPECT_NEAR(Factor(1.0f, 1.4f), 1 / 1.43f, 1e-4f);
}

TEST(FullView, WhatAnEyeSeesIsInsideTheWideView) {
    Matrix narrow = Eye(1.07f, 1.07f, 1.11f, 1.11f), wide = narrow;
    Widen(wide, Factor(1.07f, 1.4f), Factor(1.11f, 1.3f));
    int before = 0, all = 0;
    for (float z : {0.3f, 1.0f, 4.0f, 30.0f})
        for (int e : {0, 1})
            for (float u = 0; u <= 1; u += 0.05f)
                for (float v = 0; v <= 1; v += 0.05f) {
                    const float l = e ? 0.8f : 1.4f, r = e ? 1.4f : 0.8f;
                    const float x = (e ? 0.032f : -0.032f) + z * (-l + u * (l + r)), y = z * (-1.3f + v * 2.25f);
                    ++all;
                    before += Sees(narrow, x, y, z);
                    EXPECT_TRUE(Sees(wide, x, y, z)) << x << " " << y << " " << z;
                }
    EXPECT_LT(before, all * 9 / 10);  // the old view missed part of it
}

TEST(FullView, EveryPieceIsShown) {
    std::vector<unsigned char> self(0x280);
    std::vector<std::uint16_t> masks(6, 0);
    const std::uint16_t n = 5;
    void* p = masks.data();
    std::memcpy(self.data() + 0xf4, &n, 2);
    std::memcpy(self.data() + 0x150, &p, 8);
    ShowAll(self.data());
    for (int i = 0; i < 5; ++i) EXPECT_EQ(masks[i], 0xffff);
    EXPECT_EQ(masks[5], 0);
    std::uint16_t space = 0;
    std::memcpy(&space, self.data() + 0x218, 2);
    EXPECT_EQ(space, 0xffff);
}

// Two cells of 2 m side by side, 9 pieces: the first cell sees 0 to 7, the second only 8; a third cell is unknown.
static std::string Table(std::uint16_t second = 1) {
    std::string s = "EVRV";
    const auto put = [&s](const auto& v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); };
    put(std::uint32_t{1});
    for (float v : {0.f, 0.f, 0.f, 2.f}) put(v);
    for (std::uint32_t v : {3u, 1u, 1u, 9u, 2u}) put(v);
    for (int i = 0; i < 9; ++i)
        for (float v : {i * 10.f, 0.f, 0.f, i * 10.f + 2, 2.f, 2.f}) put(v);
    for (std::uint16_t v : {std::uint16_t{0}, second, std::uint16_t{0xffff}}) put(v);
    s += std::string("\xff\x00\x00\x01", 4);
    return s;
}

TEST(Sight, ReadsOnlyAWholeTable) {
    Sight s;
    EXPECT_TRUE(s.Read(Table()));
    EXPECT_EQ(s.Pieces(), 9u);
    std::string cut = Table();
    cut.pop_back();
    EXPECT_FALSE(s.Read(cut));
    EXPECT_EQ(s.Pieces(), 0u);
    EXPECT_FALSE(s.Read(Table(2)));  // a row that is not there
    EXPECT_FALSE(s.Read(""));
    std::string nan = Table();
    std::memset(&nan[20], 0xff, 4);
    EXPECT_FALSE(s.Read(nan));
}

TEST(Sight, NearACellsEdgeBothCount) {
    Sight s;
    ASSERT_TRUE(s.Read(Table()));
    std::vector<std::uint8_t> seen;
    EXPECT_TRUE(s.AddSeen({1, 1, 1}, &seen));
    EXPECT_EQ(seen, (std::vector<std::uint8_t>{0xff, 0}));
    EXPECT_TRUE(s.AddSeen({1.8f, 1, 1}, &seen));
    EXPECT_EQ(seen, (std::vector<std::uint8_t>{0xff, 1}));
    seen.clear();
    EXPECT_FALSE(s.AddSeen({5, 1, 1}, &seen));
    EXPECT_FALSE(s.AddSeen({-1, 1, 1}, &seen));
    EXPECT_FALSE(s.AddSeen({NAN, 1, 1}, &seen));
}

TEST(Sight, TheEyeOfAView) {
    // a turned view at (3, 1.6, -7): world to view, then the projection
    Matrix p = Eye(1.1f, 1.1f, 1.0f, 1.0f), v{}, m{};
    const float c = 0.6f, n = 0.8f, e[3] = {3, 1.6f, -7};
    const float r[3][3] = {{c, 0, n}, {0, 1, 0}, {-n, 0, c}};
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) v.m[i * 4 + k] = r[i][k], v.m[12 + k] -= e[i] * r[i][k];
    v.m[15] = 1;
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k)
            for (int j = 0; j < 4; ++j) m.m[i * 4 + k] += v.m[i * 4 + j] * p.m[j * 4 + k];
    Point at;
    ASSERT_TRUE(EyeOf(m, &at));
    EXPECT_NEAR(at.x, 3, 1e-3f);
    EXPECT_NEAR(at.y, 1.6f, 1e-3f);
    EXPECT_NEAR(at.z, -7, 1e-3f);
    EXPECT_FALSE(EyeOf(Matrix{}, &at));
}

// The game's list in another order, with one piece the table does not know and, in `wrong`, other pieces' places.
static std::vector<std::uint16_t> Hide(int wrong, std::uint32_t* hidden, std::uint16_t before = 0xffff) {
    static int moved;
    moved = wrong;
    Sight s;
    EXPECT_TRUE(s.Read(Table()));
    std::vector<unsigned char> self(0x280), entries(10 * 16);
    std::vector<std::uint16_t> masks(10, before);
    for (int i = 0; i < 10; ++i) {
        const std::uint16_t piece = std::uint16_t(9 - i);
        const std::uint32_t handle = piece;
        const std::uint16_t flags = piece % 2 ? 3 : 1;  // the odd ones are boxes
        std::memcpy(&entries[i * 16 + 2], &flags, 2);
        std::memcpy(&entries[i * 16], &piece, 2);
        std::memcpy(&entries[i * 16 + 8], &handle, 4);
    }
    const std::uint16_t n = 10;
    void *m = masks.data(), *e = entries.data(), *f = &moved;
    std::memcpy(&self[0xf4], &n, 2);
    std::memcpy(&self[0x150], &m, 8);
    std::memcpy(&self[0xf8], &e, 8);
    std::memcpy(&self[0x140], &f, 8);
    std::uint32_t matched = 0;
    Probe probe;
    *hidden = HidePieces(self.data(), s, {0xff, 0}, [](void*, std::uint32_t h, bool box, float* o) {
        EXPECT_EQ(box, h % 2 == 1);
        o[0] = h * 10.f + 1 + (int(h) < moved ? 5 : 0), o[1] = o[2] = 1, o[3] = 1.7f;
    }, &matched, &probe);
    EXPECT_EQ(probe.listed, 10u);
    EXPECT_EQ(probe.inTable, 9u);
    EXPECT_EQ(probe.boxes, 4u);
    EXPECT_EQ(probe.found, 9u - wrong);
    if (wrong != 0) EXPECT_EQ(probe.piece, wrong - 1u);  // the list runs backwards
    return masks;
}

TEST(Sight, OnlyAKnownUnseenPieceIsHidden) {
    std::uint32_t hidden = 0;
    const std::vector<std::uint16_t> m = Hide(0, &hidden);
    EXPECT_EQ(hidden, 1u);
    for (int i = 0; i < 10; ++i) EXPECT_EQ(m[i], i == 1 ? 0 : 0xffff) << i;  // place 1 holds piece 8
}

TEST(Sight, WhatWasHiddenBeforeIsShownInTheTablesLevelOnly) {
    std::uint32_t hidden = 0;
    std::vector<std::uint16_t> m = Hide(0, &hidden, 0);
    for (int i = 0; i < 10; ++i) EXPECT_EQ(m[i], i == 1 ? 0 : 0xffff) << i;
    m = Hide(6, &hidden, 0x55);
    for (std::uint16_t v : m) EXPECT_EQ(v, 0x55);
}

TEST(Sight, AnotherLevelIsLeftAlone) {
    std::uint32_t hidden = 1;
    const std::vector<std::uint16_t> m = Hide(6, &hidden);
    EXPECT_EQ(hidden, 0u);
    for (std::uint16_t v : m) EXPECT_EQ(v, 0xffff);
}

// Models drawn whole or not at all: two parts of model 7 at the origin (the second is seen from no cell of row 1), and model 8.
namespace {
std::string MoversTable() {
    std::string out = "EVRM";
    const auto put = [&](auto v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); };
    put(std::uint32_t{3});
    const auto row = [&](std::uint64_t model, float x, std::uint32_t mesh) { put(model), put(x), put(0.f), put(0.f), put(mesh); };
    row(7, 0, 0), row(7, 0, 1), row(8, 5, kWholeModel);
    out += "EVRV";
    put(std::uint32_t{1}), put(-10.f), put(-10.f), put(-10.f), put(10.f);
    put(std::uint32_t{2}), put(std::uint32_t{2}), put(std::uint32_t{2}), put(std::uint32_t{3}), put(std::uint32_t{2});
    for (float x : {-1.f, 3.f, 5.f}) put(x), put(-1.f), put(4.f), put(x + 1), put(1.f), put(6.f);
    for (int i = 0; i < 8; ++i) put(std::uint16_t(i == 7 ? 0xffff : i % 2));  // x below 0: row 0; above: row 1; one place unknown
    out += char(7), out += char(1);
    return out;
}
/// Looks along +z from the origin, 45 degrees to each side.
Matrix Ahead(float sign = 1) {
    Matrix m{};
    m.m[0] = m.m[5] = 1, m.m[11] = sign, m.m[15] = 0.01f;
    return m;
}
struct Scene {
    std::vector<unsigned char> self = std::vector<unsigned char>(0x400), resource = std::vector<unsigned char>(0x40), meshes = std::vector<unsigned char>(3 * 0x268);
    Scene(std::uint64_t model, float x) {
        void *r = resource.data(), *m = meshes.data();
        const std::uint64_t n = 3;
        std::memcpy(&self[0x20], &r, 8), std::memcpy(&resource[0x38], &model, 8), std::memcpy(&self[0x30], &m, 8), std::memcpy(&self[0x60], &n, 8);
        std::memcpy(&self[0x348 + 0x30], &x, 4);
    }
    std::uint64_t Mesh(int i) const { return reinterpret_cast<std::uint64_t>(meshes.data()) + std::uint64_t(i) * 0x268; }
};
Unseen Ask(const Scene& s, std::vector<Look> looks, std::vector<std::uint64_t>* hidden, bool level = true) {
    static Movers m;
    if (m.Parts() == 0) EXPECT_TRUE(m.Read(MoversTable()));
    SetForTest(&m, std::move(looks), level);
    const Unseen u = UnseenMeshes(s.self.data(), hidden);
    SetForTest(nullptr, {}, false);
    return u;
}
Look From(Point eye, Matrix view = Ahead()) {
    Movers m;
    EXPECT_TRUE(m.Read(MoversTable()));
    Look l;
    l.view = view;
    m.From(eye, &l);
    return l;
}
}  // namespace

TEST(Movers, ReadsOnlyAWholeTable) {
    Movers m;
    const std::string t = MoversTable();
    EXPECT_TRUE(m.Read(t));
    EXPECT_EQ(m.Parts(), 3u);
    for (std::size_t n = 0; n < t.size(); ++n) EXPECT_FALSE(m.Read(t.substr(0, n))) << n;
    EXPECT_EQ(m.Parts(), 0u);
}

TEST(Movers, InViewIsNeverTooStrict) {
    const float ahead[6] = {-1, -1, 4, 1, 1, 6}, behind[6] = {-1, -1, -6, 1, 1, -4}, side[6] = {20, -1, 4, 22, 1, 6}, around[6] = {-50, -50, -50, 50, 50, 50},
                edge[6] = {5, -1, 4, 9, 1, 6};
    EXPECT_TRUE(InView(Ahead(), ahead));
    EXPECT_FALSE(InView(Ahead(), behind));
    EXPECT_FALSE(InView(Ahead(), side));
    EXPECT_TRUE(InView(Ahead(), around));
    EXPECT_TRUE(InView(Ahead(), edge));
}

TEST(Movers, LeavesOutTheMeshesNoLookSees) {
    std::vector<std::uint64_t> hidden;
    const Scene lights(7, 0), other(9, 0), moved(7, 1), whole(8, 5);
    EXPECT_EQ(Ask(lights, {From({-5, -5, -5})}, &hidden), Unseen::kNone);
    EXPECT_EQ(Ask(lights, {From({5, -5, -5})}, &hidden), Unseen::kSome);  // mesh 1 stands behind a wall there
    ASSERT_EQ(hidden.size(), 1u);
    EXPECT_EQ(hidden[0], lights.Mesh(1));
    EXPECT_EQ(Ask(lights, {From({5, -5, -5}), From({-5, -5, -5})}, &hidden), Unseen::kNone);  // the other view sees it
    EXPECT_EQ(Ask(lights, {From({-5, -5, -5}, Ahead(-1))}, &hidden), Unseen::kSome);        // both behind the player
    EXPECT_EQ(hidden.size(), 2u);                                                         // the third mesh is not in the table: drawn
    EXPECT_EQ(Ask(whole, {From({5, -5, -5})}, &hidden), Unseen::kAll);
    EXPECT_EQ(Ask(whole, {From({-5, -5, -5})}, &hidden), Unseen::kNone);
}

TEST(Movers, WhatIsNotKnownIsDrawn) {
    std::vector<std::uint64_t> hidden;
    const Scene lights(7, 0), other(9, 0), moved(7, 1);
    EXPECT_EQ(Ask(lights, {}, &hidden), Unseen::kNone);                              // no view yet
    EXPECT_EQ(Ask(lights, {From({500, 0, 0})}, &hidden), Unseen::kNone);               // a place the table does not know
    EXPECT_EQ(Ask(lights, {From({5, 5, 5})}, &hidden), Unseen::kNone);
    EXPECT_EQ(Ask(lights, {From({5, -5, -5})}, &hidden, false), Unseen::kNone);        // another level
    EXPECT_EQ(Ask(other, {From({5, -5, -5})}, &hidden), Unseen::kNone);                // another model
    EXPECT_EQ(Ask(moved, {From({5, -5, -5})}, &hidden), Unseen::kNone);                // it stands elsewhere
    Scene broken(7, 0);
    std::memset(&broken.self[0x20], 0, 8);
    EXPECT_EQ(Ask(broken, {From({5, -5, -5})}, &hidden), Unseen::kNone);
}

TEST(Movers, KnowsThePlacesOfItsModels) {
    Movers m;
    ASSERT_TRUE(m.Read(MoversTable()));
    const float a[3] = {0, 0, 0}, b[3] = {5, 0, 0}, c[3] = {2, 0, 0};
    EXPECT_TRUE(m.AnyAt(a));
    EXPECT_TRUE(m.AnyAt(b));
    EXPECT_FALSE(m.AnyAt(c));
}

// One draw of mesh 9 in four blocks of 300, 600, 300 and 900 indices from index 30; block 3 is seen from no cell above x 0.
namespace {
std::string BlocksTable(std::uint32_t lastSize = 900, float area = 9) {
    std::string out = "EVRB";
    const auto put = [&](auto v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); };
    put(std::uint32_t{1}), put(std::uint32_t{4}), put(std::uint64_t{9});
    for (std::uint32_t v : {30u, 2100u, 0u, 4u}) put(v);
    for (std::uint32_t v : {300u, 600u, 300u, lastSize}) put(v), put(area);
    out += "EVRV";
    put(std::uint32_t{1}), put(-10.f), put(-10.f), put(-10.f), put(10.f);
    put(std::uint32_t{2}), put(std::uint32_t{2}), put(std::uint32_t{2}), put(std::uint32_t{4}), put(std::uint32_t{2});
    for (float z : {5.f, -6.f, 7.f, 8.f}) put(-1.f), put(-1.f), put(z), put(1.f), put(1.f), put(z + 1);  // block 1 is behind
    for (int i = 0; i < 8; ++i) put(std::uint16_t(i == 7 ? 0xffff : i % 2));
    out += char(15), out += char(7);
    return out;
}
Look Watch(const Blocks& b, Point eye, bool known = true, Matrix view = Ahead()) {
    Look l;
    l.view = view;
    b.See(view, eye, known, &l.blocks);
    return l;
}
std::vector<unsigned char> DrawData(std::uint32_t first, std::uint32_t count) {
    std::vector<unsigned char> d(0x700);
    d[0x301] = 2;
    std::memcpy(&d[0x548], &first, 4), std::memcpy(&d[0x544], &count, 4);
    return d;
}
}  // namespace

TEST(Blocks, ReadsOnlyAWholeTable) {
    Blocks b;
    const std::string t = BlocksTable();
    EXPECT_TRUE(b.Read(t));
    for (std::size_t n = 0; n < t.size(); ++n) EXPECT_FALSE(b.Read(t.substr(0, n))) << n;
    EXPECT_FALSE(b.Read(BlocksTable(901)));  // the blocks are not the draw
}

TEST(Blocks, DrawsTheStretchesInSight) {
    Blocks b;
    ASSERT_TRUE(b.Read(BlocksTable()));
    struct Run r[kMostRuns];
    const auto* d = b.Find(9, 30, 2100);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(b.Find(9, 30, 2099), nullptr);
    EXPECT_EQ(b.Find(8, 30, 2100), nullptr);
    EXPECT_FALSE(b.Has(8));
    ASSERT_EQ(b.Runs(*d, Watch(b, {-5, -5, -5}).blocks, r), 2u);  // without block 1
    EXPECT_EQ(r[0].first, 30u); EXPECT_EQ(r[0].count, 300u);
    EXPECT_EQ(r[1].first, 930u); EXPECT_EQ(r[1].count, 1200u);
    ASSERT_EQ(b.Runs(*d, Watch(b, {5, -5, -5}).blocks, r), 2u);  // and block 3 behind a wall
    EXPECT_EQ(r[1].count, 300u);
    ASSERT_EQ(b.Runs(*d, Watch(b, {5, -5, -5}, false).blocks, r), 2u);  // a place nobody knows: only the view counts
    EXPECT_EQ(r[1].count, 1200u);
    EXPECT_EQ(b.Runs(*d, {}, r), 1u);
    EXPECT_EQ(r[0].count, 2100u);
}

TEST(Blocks, ManyStretchesStillHoldAllThatIsSeen) {
    std::string out = "EVRB";
    const auto put = [&](auto v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); };
    constexpr std::uint32_t n = 64;
    put(std::uint32_t{1}), put(n), put(std::uint64_t{9}), put(0u), put(n * 600), put(0u), put(n);
    for (std::uint32_t i = 0; i < n; ++i) put(600u), put(1.f);
    out += "EVRV";
    put(std::uint32_t{1}), put(0.f), put(0.f), put(0.f), put(1.f), put(1u), put(1u), put(1u), put(n), put(0u);
    out.append(n * 24, '\0'), put(std::uint16_t{0xffff});
    Blocks b;
    ASSERT_TRUE(b.Read(out));
    struct Run r[kMostRuns];
    std::vector<std::uint8_t> seen(n / 8, 0x55);
    const std::size_t k = b.Runs(*b.Find(9, 0, n * 600), seen, r);
    ASSERT_EQ(k, kMostRuns);
    for (std::uint32_t i = 0; i < n; i += 2) {
        bool in = false;
        for (std::size_t q = 0; q < k; ++q) in |= r[q].first <= i * 600 && r[q].first + r[q].count >= (i + 1) * 600;
        EXPECT_TRUE(in) << i;
    }
}

TEST(Blocks, ADrawIsPlannedOnlyWhenEverythingIsKnown) {
    static Blocks b;
    ASSERT_TRUE(b.Read(BlocksTable()));
    std::uint32_t first = 0, count = 0;
    struct Run r[kMostRuns];
    bool hidden = true;
    const auto d = DrawData(30, 2100);
    const auto plan = [&](std::vector<Look> looks, bool level, std::uint64_t mesh = 9) {
        SetBlocksForTest(&b, std::move(looks), level);
        return PlanDraw(mesh, d.data(), &first, &count, r, &hidden);
    };
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5})}, true), 2u);
    EXPECT_FALSE(hidden);
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5}), Watch(b, {-5, -5, -5}, true, Ahead(-1))}, true), 1u);  // the other view sees block 1
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5}, true, Ahead(-1))}, true), 1u);
    EXPECT_EQ(r[0].first, 330u); EXPECT_EQ(r[0].count, 600u);
    EXPECT_EQ(plan({}, true), 0u); EXPECT_FALSE(hidden);
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5})}, false), 0u); EXPECT_FALSE(hidden);
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5})}, true, 8), 0u); EXPECT_FALSE(hidden);
    Matrix away{};
    away.m[0] = away.m[5] = 1, away.m[8] = 9, away.m[11] = 1, away.m[15] = 0.01f;  // sees only what is far to one side
    EXPECT_EQ(plan({Watch(b, {-5, -5, -5}, true, away)}, true), 0u);
    EXPECT_TRUE(hidden);
    SetBlocksForTest(nullptr, {}, false);
}

TEST(Blocks, ADrawKeepsItsMeshUntilItRuns) {
    static Blocks b;
    ASSERT_TRUE(b.Read(BlocksTable()));
    auto set = DrawData(30, 2100);
    set.resize(0x778);
    std::vector<unsigned char> extras(2 * 0x700);
    const void* at = extras.data();
    const std::uint64_t two = 2;
    std::memcpy(&set[0x708], &at, 8), std::memcpy(&set[0x710], &two, 8);
    set[0x721] = 1, set[0x72c] = 0x10;  // the second one draws the depth first
    Matrix away{};
    away.m[0] = away.m[5] = 1, away.m[8] = 9, away.m[11] = 1, away.m[15] = 0.01f;
    SetBlocksForTest(&b, {Watch(b, {-5, -5, -5}, true, away)}, true);
    EXPECT_FALSE(Collect(9, set.data()));  // nothing in view: not even collected
    EXPECT_EQ(MeshOf(set.data()), 0u);
    SetBlocksForTest(&b, {Watch(b, {-5, -5, -5})}, true);
    EXPECT_TRUE(Collect(8, set.data()));  // not the table's
    EXPECT_EQ(MeshOf(set.data()), 0u);
    EXPECT_TRUE(Collect(9, set.data()));
    EXPECT_EQ(MeshOf(set.data()), 9u);
    EXPECT_EQ(MeshOf(extras.data() + 0x700), 9u);
    EXPECT_EQ(MeshOf(extras.data()), 0u);  // a shadow's, say: whole
    SetBlocksForTest(nullptr, {}, false);
}

TEST(Movers, TheOrdinaryLobbyIsKnownByItsHologram) {
    static Movers m;
    static Blocks b;
    static bool christmas;
    ASSERT_TRUE(m.Read(MoversTable()) && b.Read(BlocksTable()));
    christmas = false;
    SetPlainForTest(&m, &b, [] { return christmas; });
    const Scene hologram(8, 5), other(9, 5);
    const auto d = DrawData(30, 2100);
    const auto plan = [&] {
        std::uint32_t first = 0, count = 0;
        struct Run r[kMostRuns];
        bool hidden = false;
        return PlanDraw(9, d.data(), &first, &count, r, &hidden);
    };
    std::vector<std::uint64_t> hidden;
    LookForTest(Ahead(-1), -5, -5, -5);
    EXPECT_EQ(UnseenMeshes(other.self.data(), &hidden), Unseen::kNone);
    LookForTest(Ahead(-1), -5, -5, -5);  // nothing has said yet which lobby this is: no look is kept
    EXPECT_EQ(UnseenMeshes(hologram.self.data(), &hidden), Unseen::kNone);
    EXPECT_EQ(plan(), 0u);
    LookForTest(Ahead(-1), -5, -5, -5);
    EXPECT_EQ(UnseenMeshes(hologram.self.data(), &hidden), Unseen::kAll);  // it stands behind the player
    EXPECT_EQ(plan(), 1u);
    christmas = true;  // other walls: none of it counts
    EXPECT_EQ(UnseenMeshes(hologram.self.data(), &hidden), Unseen::kNone);
    EXPECT_EQ(plan(), 0u);
    SetPlainForTest(nullptr, nullptr, nullptr);
}

TEST(Blocks, AFewPixelsAreLeftOut) {
    // 10 pixels of 0.75 mm at 1 m: 5.6 mm2 there; block 0 is 10 m from the eye, block 2 12 m, block 3 13 m.
    const auto n = [](float area) {
        Blocks b;
        EXPECT_TRUE(b.Read(BlocksTable(900, area)));
        struct Run r[kMostRuns];
        return b.Runs(*b.Find(9, 30, 2100), Watch(b, {-5, -5, -5}).blocks, r);
    };
    EXPECT_EQ(n(5.625e-6f * 200), 2u);
    EXPECT_EQ(n(5.625e-6f * 20), 0u);
}

namespace once {
// Stand-ins for the game: a pool of depth states, a mesh with its name, a set with one depth draw.
DepthState states[16];
std::uint32_t used;
alignas(8) unsigned char pool[0x100];
const void* poolAt = pool;
alignas(8) unsigned char settings[0x70];
std::uint32_t mainState, depthState;  // what the two draws were made with
unsigned char *setNow, *initNow;
int result;

const DepthState* State(std::uint32_t i) { return &states[i]; }
std::uint32_t Add(const DepthState& s) { return states[used] = s, used++; }
int InitDraw(void* draw, const void* init) {
    std::uint32_t s;
    std::memcpy(&s, static_cast<const unsigned char*>(init) + 0x3cc, 4);
    (draw == setNow ? mainState : depthState) = s;
    return 0;
}
int InitSet(void* set, const void* init, const void*) {
    static unsigned char extra[0x700];
    auto* s = static_cast<unsigned char*>(set);
    s[0x72c] = 0x31, s[0x72d] = 0x18;
    OnInitDraw(extra, init);
    OnInitDraw(set, init);
    return result;
}
int InitMesh(void*, const void*) { return OnInitSet(setNow, initNow, settings); }

struct Game {
    std::vector<unsigned char> set = std::vector<unsigned char>(0x778), init = std::vector<unsigned char>(0x3d8);
    std::uint64_t name;
    const void* mesh[1] = {&name};
    alignas(8) unsigned char shaders[16] = {}, material[0x78] = {}, data[0x20] = {};
    explicit Game(std::uint64_t model = 0x2a164eab3ceec39f, std::uint16_t type = 1, std::uint32_t state = 6, bool all = false) : name(model) {
        std::memset(settings, 0, sizeof settings);
        const void *a = shaders, *b = material, *c = data;
        std::memcpy(&init[0x388], &a, 8), std::memcpy(shaders + 8, &b, 8), std::memcpy(material + 0x70, &c, 8);
        std::memcpy(data + 0x1a, &type, 2), std::memcpy(&init[0x3cc], &state, 4);
        setNow = set.data(), initNow = init.data(), result = 0;
        used = 7;
        states[6] = {1, 0, 2, 1, {0, 0, 0, 2, 0, 0, 0, 2}, 0xffff}, states[2] = {1, 1, 1, 0, {}, 0};
        const std::uint32_t size = 16;
        const std::uint64_t free = 1;
        std::memcpy(pool + 0x84, &size, 4), std::memcpy(pool + 0x30, &free, 8);
        SetDrawOnceForTest({State, Add, &poolAt, InitMesh, InitSet, InitDraw}, all);
    }
    void Make() { OnInitMesh(mesh, nullptr); }
    int Flags() const { return set[0x72c] | set[0x72d] << 8; }
    bool Untouched() const { return Flags() == 0x1831 && mainState == depthState && used == 7; }
};
}  // namespace once

TEST(DrawOnce, TheHologramWritesItsOwnDepth) {
    once::Game g;
    g.Make();
    EXPECT_EQ(g.Flags(), 0x1801);  // only the two bits of the depth draws
    EXPECT_EQ(once::depthState, 6u);
    ASSERT_EQ(once::mainState, 7u);
    DepthState want = once::states[6];
    want.write = 1, want.compare = 3;
    EXPECT_EQ(std::memcmp(&once::states[7], &want, sizeof want), 0);  // the stencil part stays
    g.Make();
    EXPECT_EQ(once::used, 8u);  // one state for all of its draws
    std::uint32_t left;
    std::memcpy(&left, &g.init[0x3cc], 4);
    EXPECT_EQ(left, 6u);  // the game's own is not written to
}

TEST(DrawOnce, EveryMapsHologramAndTheLightsToo) {
    for (std::uint64_t model : {0x202e31502c508f31u, 0xc00f28d90b8f1ebdu, 0x7c89003d12df93d7u, 0x7f0e0bee8f7fbb1du}) {
        once::Game g(model);
        g.Make();
        EXPECT_EQ(g.Flags(), 0x1801) << std::hex << model;
        EXPECT_EQ(once::mainState, 7u);
    }
}

TEST(DrawOnce, StatesThatTakeTurnsDoNotFillTheGamesPool) {
    once::Game g;
    const auto make = [&](std::uint32_t state) {
        std::memcpy(&g.init[0x3cc], &state, 4);
        g.Make();
        return once::mainState;
    };
    for (std::uint32_t s = 1; s <= 5; ++s) once::states[s] = once::states[6], once::states[s].masks = s;
    EXPECT_EQ(make(6), 7u);
    EXPECT_EQ(make(5), 8u);
    for (int i = 0; i < 20; ++i) { EXPECT_EQ(make(5), 8u); EXPECT_EQ(make(6), 7u); }
    EXPECT_EQ(once::used, 9u);
    EXPECT_EQ(make(4), 9u);
    EXPECT_EQ(make(3), 10u);
    EXPECT_EQ(make(2), 2u);  // more kinds than we keep: that one stays drawn twice
    EXPECT_EQ(g.Flags(), 0x1831);
    EXPECT_EQ(once::used, 11u);
}

TEST(DrawOnce, EverythingElseKeepsItsDepthDraw) {
    { once::Game g(5); g.Make(); EXPECT_TRUE(g.Untouched()); }                            // another model
    { once::Game g(0x2a164eab3ceec39f, 10); g.Make(); EXPECT_TRUE(g.Untouched()); }       // holes
    { once::Game g(0x2a164eab3ceec39f, 1, 2); g.Make(); EXPECT_TRUE(g.Untouched()); }     // writes its depth already
    { once::Game g(0x2a164eab3ceec39f, 1, ~0u); g.Make(); EXPECT_TRUE(g.Untouched()); }   // no state
    {
        once::Game g;  // no room for a state
        std::memset(once::pool + 0x30, 0, 8);
        g.Make();
        EXPECT_TRUE(g.Untouched());
    }
    {
        once::Game g;  // the game could not make the set
        once::result = 1;
        g.Make();
        EXPECT_EQ(g.Flags(), 0x1831);
    }
}

TEST(DrawOnce, EverySolidModelWhenAsked) {
    for (std::uint16_t type : {0, 1}) {
        once::Game g(5, type, 6, true);
        g.Make();
        EXPECT_EQ(g.Flags(), 0x1801);
        EXPECT_EQ(once::mainState, 7u);
    }
    for (std::uint16_t type : {2, 5, 10, 13, 14}) {
        once::Game g(5, type, 6, true);
        g.Make();
        EXPECT_TRUE(g.Untouched()) << type;
    }
    for (int at : {0x8, 0x10, 0x18, 0x20, 0x29, 0x2f, 0x68}) {  // its own depth shaders, no depth draw, a second one, an outline
        once::Game g(5, 1, 6, true);
        once::settings[at] = 1;
        g.Make();
        EXPECT_TRUE(g.Untouched()) << at;
    }
    once::Game g(5, 1, 6, true);  // a set that no mesh makes (particles)
    OnInitSet(once::setNow, once::initNow, once::settings);
    EXPECT_TRUE(g.Untouched());
}

// A pixel under many draws, with equal depths among them: the same one is seen either way.
TEST(DrawOnce, ThePictureIsTheSame) {
    std::mt19937 r(1);
    for (int round = 0; round < 20000; ++round) {
        int depth[8], behind = int(r() % 6);  // what else stands there already
        for (int& d : depth) d = int(r() % 5);
        int first = behind, before = -1, now = behind, after = -1;
        for (int d : depth) first = d < first ? d : first;  // the depth draws
        for (int i = 0; i < 8; ++i) if (depth[i] == first) before = i;
        for (int i = 0; i < 8; ++i) if (depth[i] <= now) now = depth[i], after = i;
        ASSERT_EQ(before, after);
        ASSERT_EQ(first, now);
    }
    SetDrawOnceForTest({});
}
