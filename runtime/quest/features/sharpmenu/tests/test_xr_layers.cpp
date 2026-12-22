// The sharpening setting on a frame's layers (xr_layers.h): added to projections only, the caller's data untouched.
#include <gtest/gtest.h>

#include <cstring>

#include "features/sharpmenu/xr_layers.h"

using namespace evr::sharpmenu;

struct Quad {
    std::int32_t type = 36;
    const void* next = nullptr;
};

TEST(XrLayers, ProjectionsOnly) {
    Quad quad;
    int views = 0, depth = 0;
    const Base extra{77, nullptr};
    Projection a{kProjection, nullptr, 1, 9, 2, &views}, b{kProjection, &extra, 3, 8, 2, &depth};
    const Base* layers[3] = {reinterpret_cast<Base*>(&a), reinterpret_cast<Base*>(&quad), reinterpret_cast<Base*>(&b)};
    const FrameEnd in{kFrameEnd, nullptr, 123, 1, 3, layers};
    const Projection wasA = a, wasB = b;
    SharpFrame s;
    const FrameEnd* out = s.Build(&in);
    ASSERT_NE(out, &in);
    EXPECT_EQ(out->displayTime, 123);
    EXPECT_EQ(out->layerCount, 3u);
    EXPECT_EQ(out->layers[1], layers[1]);
    for (int i : {0, 2}) {
        const auto* p = reinterpret_cast<const Projection*>(out->layers[i]);
        const auto* set = static_cast<const LayerSettings*>(p->next);
        EXPECT_EQ(set->type, kLayerSettings);
        EXPECT_EQ(set->flags, kQualitySharpening);
        EXPECT_EQ(set->next, i == 0 ? nullptr : &extra);
        EXPECT_EQ(p->views, i == 0 ? &views : &depth);
    }
    EXPECT_EQ(std::memcmp(&a, &wasA, sizeof a), 0);
    EXPECT_EQ(std::memcmp(&b, &wasB, sizeof b), 0);
    EXPECT_EQ(in.layers, layers);
}
TEST(XrLayers, OtherFramesPassUnchanged) {
    SharpFrame s;
    EXPECT_EQ(s.Build(nullptr), nullptr);
    FrameEnd f{kFrameEnd, nullptr, 0, 1, 0, nullptr};
    EXPECT_EQ(s.Build(&f), &f);  // no layers
    Quad quad;
    const Base* one[1] = {reinterpret_cast<Base*>(&quad)};
    f.layerCount = 1, f.layers = one;
    EXPECT_EQ(s.Build(&f), &f);  // no projection
    LayerSettings own{kLayerSettings, nullptr, 2};
    Projection p{kProjection, &own, 0, 0, 2, nullptr};
    one[0] = reinterpret_cast<Base*>(&p);
    EXPECT_EQ(s.Build(&f), &f);  // it brings its own setting
    f.layerCount = kMaxLayers + 1;
    EXPECT_EQ(s.Build(&f), &f);
    f.layerCount = 1, f.type = 5;
    EXPECT_EQ(s.Build(&f), &f);
}
