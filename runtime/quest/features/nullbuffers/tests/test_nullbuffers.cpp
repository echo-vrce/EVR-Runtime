// The empty-slot fix on a real Vulkan device, in a process without the game: a stand-in for the game's Vulkan table with
// the driver's functions in it, the draw layout, and a spy where Echo's vkUpdateDescriptorSets is.
#include <gtest/gtest.h>

#include <dlfcn.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

#include "features/nullbuffers/nullbuffers_quest.h"
#include "features/nullbuffers/set_store.h"

namespace N = evr::quest::nullbuffers;
using u64 = std::uint64_t;

static std::vector<VkWriteDescriptorSet> g_writes;
static std::vector<VkDescriptorBufferInfo> g_infos;
static PFN_vkUpdateDescriptorSets g_real;
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR void VKAPI_CALL SpyUpdate(
    VkDevice d, uint32_t n, const VkWriteDescriptorSet* w, uint32_t c, const VkCopyDescriptorSet* k) {
    for (uint32_t i = 0; i < n; ++i) g_writes.push_back(w[i]), g_infos.push_back(*w[i].pBufferInfo);
    g_real(d, n, w, c, k);
}

// The two places in libr15's data the feature reads, at their distance from each other.
static std::vector<VkDescriptorSet> g_freed;
static PFN_vkFreeDescriptorSets g_realFree;
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL SpyFree(
    VkDevice d, VkDescriptorPool p, uint32_t n, const VkDescriptorSet* s) {
    g_freed.insert(g_freed.end(), s, s + n);
    return g_realFree(d, p, n, s);
}

static u64 g_table[0xb58 / 8];
static std::vector<std::uint8_t> g_lib(0x379b2f0 - 0x370f360 + 8);
static u64 Bias() { return reinterpret_cast<u64>(g_lib.data()) - 0x370f360; }

TEST(SetStore, KeepsOnlyItsOwnAndHandsThemOutOnce) {
    N::SetStore s;
    std::vector<u64> rest;
    s.Made(1), s.Made(2), s.Made(3);
    const u64 back[] = {1, 9, 0, 2, 1};  // 9: not ours; 1 twice: the second time it is not with the game
    s.Give(back, 5, &rest);
    EXPECT_EQ(rest, (std::vector<u64>{9, 1}));
    EXPECT_EQ(s.Kept(), 2u);
    u64 out[3]{};
    EXPECT_FALSE(s.Take(out, 3));
    EXPECT_FALSE(s.Take(out, 0));
    EXPECT_EQ(s.Kept(), 2u);
    ASSERT_TRUE(s.Take(out, 2));
    EXPECT_EQ(out[0], 2u);
    EXPECT_EQ(out[1], 1u);
    rest.clear();
    s.Give(out, 1, &rest);  // and back again
    EXPECT_TRUE(rest.empty());
    EXPECT_EQ(s.Drop(), (std::vector<u64>{2}));
    EXPECT_EQ(s.Kept(), 0u);
    s.Give(out, 1, &rest);  // dropped: the driver's from now on
    EXPECT_EQ(rest, (std::vector<u64>{2}));
    const u64 arena[] = {3, 8};  // freed in Echo Arena, by the driver
    s.Forget(arena, 2);
    rest.clear();
    s.Give(arena, 1, &rest);
    EXPECT_EQ(rest, (std::vector<u64>{3}));
    EXPECT_EQ(s.Kept(), 0u);
}

TEST(NullBuffers, NothingWithoutADevice) {
    EXPECT_EQ(N::HookNow(Bias()), "no Vulkan device");
    EXPECT_EQ(N::Filled(), 0u);
}

TEST(NullBuffers, EverySlotOfADrawSetGetsZeros) {
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    VkInstance inst{};
    if (vkCreateInstance(&ic, nullptr, &inst) != VK_SUCCESS) GTEST_SKIP() << "no Vulkan here";
    VkPhysicalDevice pd{};
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    ASSERT_EQ(n, 1u);
    float one = 1;
    VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one};
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount = 1, dc.pQueueCreateInfos = &qc;
    VkDevice dev{};
    ASSERT_EQ(vkCreateDevice(pd, &dc, nullptr, &dev), VK_SUCCESS);
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler{};
    ASSERT_EQ(vkCreateSampler(dev, &sc, nullptr, &sampler), VK_SUCCESS);
    std::vector<VkDescriptorSetLayoutBinding> b;  // as CGRawInterface::Initialize makes it
    for (uint32_t i = 0; i < 24; ++i)
        b.push_back({i, i < 8 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_SAMPLER, 1,
                     VK_SHADER_STAGE_ALL, i < 8 ? nullptr : &sampler});
    VkDescriptorSetLayoutCreateInfo lc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 24, b.data()};
    VkDescriptorSetLayout draw{}, other{};
    ASSERT_EQ(vkCreateDescriptorSetLayout(dev, &lc, nullptr, &draw), VK_SUCCESS);
    lc.bindingCount = 3;
    ASSERT_EQ(vkCreateDescriptorSetLayout(dev, &lc, nullptr, &other), VK_SUCCESS);
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 512}, {VK_DESCRIPTOR_TYPE_SAMPLER, 512}};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 16, 2, ps};
    VkDescriptorPool pool{};
    ASSERT_EQ(vkCreateDescriptorPool(dev, &pc, nullptr, &pool), VK_SUCCESS);

    void* vk = dlopen("libvulkan.so", RTLD_NOW);
    const auto put = [&](u64 at, const char* name) { g_table[at / 8] = reinterpret_cast<u64>(dlsym(vk, name)); };
    put(0x178, "vkResetFences"), put(0x180, "vkGetFenceStatus"), put(0x2b8, "vkAllocateDescriptorSets");
    g_real = reinterpret_cast<PFN_vkUpdateDescriptorSets>(dlsym(vk, "vkUpdateDescriptorSets"));
    g_table[0x2c8 / 8] = reinterpret_cast<u64>(&SpyUpdate);
    g_realFree = reinterpret_cast<PFN_vkFreeDescriptorSets>(dlsym(vk, "vkFreeDescriptorSets"));
    g_table[0xb50 / 8] = reinterpret_cast<u64>(dev);
    *reinterpret_cast<u64*>(g_lib.data()) = reinterpret_cast<u64>(g_table);
    const u64 stock = g_table[0x2b8 / 8];
    EXPECT_EQ(N::HookNow(Bias()), "no draw layout");
    *reinterpret_cast<VkDescriptorSetLayout*>(g_lib.data() + 0x379b2e8 - 0x370f360) = draw;
    EXPECT_EQ(N::HookNow(Bias()), "no descriptor pool");
    *reinterpret_cast<VkDescriptorPool*>(g_lib.data() + 0x379b2f0 - 0x370f360) = pool;
    EXPECT_EQ(N::HookNow(Bias()), "the table differs at vkGetPipelineCacheData");
    EXPECT_EQ(g_table[0x2b8 / 8], stock);
    put(0x248, "vkGetPipelineCacheData");
    EXPECT_EQ(N::HookNow(Bias()), "no free function");
    EXPECT_EQ(g_table[0x2b8 / 8], stock);
    g_table[0x2c0 / 8] = reinterpret_cast<u64>(&SpyFree);
    ASSERT_EQ(N::HookNow(Bias()), "");
    ASSERT_NE(g_table[0x2b8 / 8], stock);

    const auto allocate = reinterpret_cast<PFN_vkAllocateDescriptorSets>(g_table[0x2b8 / 8]);
    VkDescriptorSetLayout both[2] = {other, draw};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 2, both};
    VkDescriptorSet sets[2]{};
    ASSERT_EQ(allocate(dev, &ai, sets), VK_SUCCESS);
    ASSERT_EQ(g_writes.size(), 8u) << "only the draw set, all its buffers";
    EXPECT_EQ(N::Filled(), 1u);
    for (uint32_t i = 0; i < 8; ++i) {
        EXPECT_EQ(g_writes[i].dstSet, sets[1]);
        EXPECT_EQ(g_writes[i].dstBinding, i);
        EXPECT_EQ(g_writes[i].descriptorType, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
        EXPECT_NE(g_infos[i].buffer, VkBuffer{});
        EXPECT_EQ(g_infos[i].offset, 0u);
        EXPECT_GE(g_infos[i].range, 16384u);
    }
    const VkDescriptorSet first[2] = {sets[0], sets[1]};
    // A full pool: Echo's own answer comes through (it frees sets and asks again).
    VkResult r = VK_SUCCESS;
    ai.descriptorSetCount = 1, ai.pSetLayouts = &both[1];
    int made = 0;
    while (r == VK_SUCCESS && ++made < 1000) r = allocate(dev, &ai, sets);
    printf("a full pool answers %d after %d sets\n", r, made);
    EXPECT_NE(r, VK_SUCCESS);
    EXPECT_EQ(N::Filled(), static_cast<u64>(made));  // the first one, and all but the refused one here

    // Freed sets: the other layout's really is, the draw ones come back with zeros in them again.
    const auto release = reinterpret_cast<PFN_vkFreeDescriptorSets>(g_table[0x2c0 / 8]);
    ASSERT_NE(release, &SpyFree);
    std::vector<VkDescriptorSet> mine;
    for (size_t i = 0; i < g_writes.size(); i += 8) mine.push_back(g_writes[i].dstSet);
    ASSERT_GE(mine.size(), 3u);
    const VkDescriptorSet back[3] = {first[0], mine[0], mine[1]};
    EXPECT_EQ(release(dev, pool, 3, back), VK_SUCCESS);
    EXPECT_EQ(g_freed, (std::vector<VkDescriptorSet>{first[0]}));
    g_writes.clear();
    VkDescriptorSetLayout twice[2] = {draw, draw};
    ai.descriptorSetCount = 2, ai.pSetLayouts = twice;
    ASSERT_EQ(allocate(dev, &ai, sets), VK_SUCCESS);
    EXPECT_EQ(sets[0], mine[1]);
    EXPECT_EQ(sets[1], mine[0]);
    EXPECT_EQ(N::Reused(), 2u);
    EXPECT_EQ(g_writes.size(), 16u);
    // Full of kept sets, and another layout is asked for: the kept ones are freed and it gets its set.
    ai.descriptorSetCount = 1, ai.pSetLayouts = &other;
    while (allocate(dev, &ai, sets) == VK_SUCCESS) {}
    g_freed.clear();
    EXPECT_EQ(release(dev, pool, uint32_t(mine.size()), mine.data()), VK_SUCCESS);
    EXPECT_TRUE(g_freed.empty());
    EXPECT_EQ(allocate(dev, &ai, sets), VK_SUCCESS);
    EXPECT_EQ(g_freed.size(), mine.size());
}
