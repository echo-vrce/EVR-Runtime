// The profiler in a process without the game: a stand-in Vulkan table, frames with known causes, the files it writes, and
// what it costs a frame. Runs on a device or an emulator.
#include <gtest/gtest.h>

#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "features/profiler/profiler_quest.h"
#include "features/profiler/sampler.h"
#include "features/profiler/stopwatch.h"
#include "log/log.h"
#include "platform/platform.h"

namespace P = evr::quest::profiler;

static void Spin(int us) {
    const std::uint64_t end = P::Now() + static_cast<std::uint64_t>(us) * 1000;
    while (P::Now() < end) {
    }
}
extern "C" __attribute__((visibility("default"))) int StandinPipelines(void*, void*, unsigned, void*, void*, void*) {
    Spin(30000);
    return 0;
}
extern "C" __attribute__((visibility("default"))) int StandinOther(void*, void*, unsigned, void*, void*, void*) { return 5; }

static std::string g_dir;
static std::uint64_t g_table[0xb58 / 8];
static std::uint64_t g_tableAt = 0;

/// A device of the real driver: what goes through the hooks must still be what the driver expects.
static VkDevice RealDevice(void* vk) {
#define VK(f) const auto f##_ = reinterpret_cast<PFN_##f>(dlsym(vk, #f))
    VK(vkCreateInstance);
    VK(vkEnumeratePhysicalDevices);
    VK(vkCreateDevice);
#undef VK
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    VkInstance inst = VK_NULL_HANDLE;
    if (vkCreateInstance_(&ici, nullptr, &inst) != VK_SUCCESS) return VK_NULL_HANDLE;
    std::uint32_t n = 1;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices_(inst, &n, &pd);
    if (pd == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    const float one = 1;
    VkDeviceQueueCreateInfo q{};
    q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, q.queueCount = 1, q.pQueuePriorities = &one;
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, dci.queueCreateInfoCount = 1, dci.pQueueCreateInfos = &q;
    VkDevice dev = VK_NULL_HANDLE;
    return vkCreateDevice_(pd, &dci, nullptr, &dev) == VK_SUCCESS ? dev : VK_NULL_HANDLE;
}
template <class F>
static F Slot(std::size_t at) { return reinterpret_cast<F>(g_table[at / 8]); }

static void Frame(int features = 15) {
    P::BeginPass(nullptr);
    for (int i = 0; i < features - 1; ++i) P::Lap(i);
    P::EndFeatures();
}

TEST(ProfilerStandin, OffMeansNothing) {
    P::Install(nullptr, 0, g_dir);
    EXPECT_FALSE(P::g_on.load());
    Frame();
    struct stat st {};
    EXPECT_NE(stat((g_dir + "/profiler").c_str(), &st), 0);
}

TEST(ProfilerStandin, NamesTheCauseAndCostsLittle) {
    fclose(fopen((g_dir + "/evr-on-profiler").c_str(), "w"));
    void* vk = dlopen("libvulkan.so", RTLD_NOW);
    std::uint64_t wait = 0;
    const VkDevice dev = vk != nullptr ? RealDevice(vk) : VK_NULL_HANDLE;
    if (dev == VK_NULL_HANDLE) vk = nullptr, printf("NO VULKAN DEVICE: its part is not tested\n");
    if (vk != nullptr) {
        for (auto& f : g_table) f = reinterpret_cast<std::uint64_t>(&StandinOther);
        g_table[0x178 / 8] = reinterpret_cast<std::uint64_t>(dlsym(vk, "vkResetFences"));
        g_table[0x180 / 8] = reinterpret_cast<std::uint64_t>(dlsym(vk, "vkGetFenceStatus"));
        g_table[0x248 / 8] = reinterpret_cast<std::uint64_t>(dlsym(vk, "vkGetPipelineCacheData"));
        g_table[0x258 / 8] = reinterpret_cast<std::uint64_t>(&StandinPipelines);
        // Where CGS::Initialize puts them. 0x260 is the compute pipelines': another function there must be left alone.
        const struct {
            std::size_t at;
            const char* name;
        } real[] = {{0x100, "vkAllocateMemory"}, {0x108, "vkFreeMemory"},   {0x1e0, "vkCreateBuffer"},  {0x1e8, "vkDestroyBuffer"},
                    {0x200, "vkCreateImage"},    {0x208, "vkDestroyImage"}, {0x260, "vkDeviceWaitIdle"}};
        const auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(vk, "vkGetDeviceProcAddr"));
        for (const auto& f : real) g_table[f.at / 8] = reinterpret_cast<std::uint64_t>(get(dev, f.name));
        g_table[0xb50 / 8] = reinterpret_cast<std::uint64_t>(dev);
        wait = g_table[0x260 / 8];
    }
    g_tableAt = reinterpret_cast<std::uint64_t>(g_table);
    P::Install(dlopen(nullptr, RTLD_NOW), reinterpret_cast<std::uint64_t>(&g_tableAt) - 0x370f360, g_dir);
    ASSERT_TRUE(P::g_on.load());
    evr::quest::log::Log("a line with name=\"Somebody\" and 203.0.113.9");
    // The cost first: passes with nothing in them.
    for (int i = 0; i < 3000; ++i) Frame();
    const std::uint64_t t = P::Now();
    for (int i = 0; i < 20000; ++i) Frame();
    const double us = static_cast<double>(P::Now() - t) / 1000 / 20000;
    printf("cost: %.2f us a frame here (BeginPass and 14 laps)\n", us);
    EXPECT_LT(us, 200);
    sleep(3);  // the ring empties, Vulkan is hooked
    using Fn = int (*)(void*, void*, unsigned, void*, void*, void*);
    if (vk != nullptr) {
        EXPECT_NE(g_table[0x258 / 8], reinterpret_cast<std::uint64_t>(&StandinPipelines)) << "the table was not hooked";
        EXPECT_EQ(reinterpret_cast<Fn>(g_table[0x188 / 8])(nullptr, nullptr, 0, nullptr, nullptr, nullptr), 5);
        EXPECT_EQ(g_table[0x260 / 8], wait) << "a slot with another function was hooked";
        VkMemoryAllocateInfo mi{};
        mi.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, mi.allocationSize = 80u << 20;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        EXPECT_EQ(Slot<PFN_vkAllocateMemory>(0x100)(dev, &mi, nullptr, &mem), VK_SUCCESS);
        EXPECT_NE(mem, VkDeviceMemory{});
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, bi.size = 2u << 20, bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        VkBuffer buffer = VK_NULL_HANDLE;
        EXPECT_EQ(Slot<PFN_vkCreateBuffer>(0x1e0)(dev, &bi, nullptr, &buffer), VK_SUCCESS);
        VkImageCreateInfo ii{};
        ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, ii.imageType = VK_IMAGE_TYPE_2D, ii.format = VK_FORMAT_R8G8B8A8_UNORM;
        ii.extent = {512, 512, 1}, ii.mipLevels = 10, ii.arrayLayers = 1, ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkImage image = VK_NULL_HANDLE;
        EXPECT_EQ(Slot<PFN_vkCreateImage>(0x200)(dev, &ii, nullptr, &image), VK_SUCCESS);
        sleep(3);
        Slot<PFN_vkDestroyImage>(0x208)(dev, image, nullptr);
        Slot<PFN_vkDestroyBuffer>(0x1e8)(dev, buffer, nullptr);
        Slot<PFN_vkFreeMemory>(0x108)(dev, mem, nullptr);
    }
    for (int i = 0; i < 600; ++i) {
        Frame();
        if (vk != nullptr && i % 40 == 39) reinterpret_cast<Fn>(g_table[0x258 / 8])(nullptr, nullptr, 2, nullptr, nullptr, nullptr);
        else usleep(11000);
    }
    Frame();  // a pass is recorded when the next one begins
    sleep(11);
    const std::string s = evr::ReadFile(g_dir + "/profiler/summary.txt"), f = evr::ReadFile(g_dir + "/profiler/frames.log"),
                      r = evr::ReadFile(g_dir + "/profiler/runtime.log");
    printf("%s\n", s.c_str());
    if (vk != nullptr) {
        EXPECT_NE(f.find("cause=shader-compile"), std::string::npos);
        EXPECT_NE(s.find("shader pipelines made: 30"), std::string::npos);
        EXPECT_NE(f.find("G 83.9 MB in 1: memory of type 0"), std::string::npos);
        EXPECT_NE(f.find("G 2.1 MB in 1: buffers of 1 to 16 MB, usage 10"), std::string::npos);
        EXPECT_NE(f.find("in 1: images 512x512x1, 1 layers, 10 mips, format 37"), std::string::npos);
        EXPECT_NE(r.find("a picture the game draws, 512x512, 1 layers:"), std::string::npos);
        EXPECT_NE(f.find("since the menu: memory 0 MB; images and buffers 0 MB"), std::string::npos) << "not forgotten when freed";
    }
    EXPECT_NE(f.find("H format=1"), std::string::npos);
    EXPECT_NE(f.find("what=no-frame-for-2s"), std::string::npos);
    EXPECT_NE(r.find("a line with"), std::string::npos);
    EXPECT_EQ(r.find("Somebody"), std::string::npos);
    EXPECT_EQ(r.find("203.0"), std::string::npos);
}

#if defined(__aarch64__)
// These two run last: the timer goes on until the process ends.
extern "C" __attribute__((noinline)) int SampledSpin(int us) {
    Spin(us);
    return us;
}
TEST(ProfilerStandin, SamplesSayWhereTheThreadWorks) {
    // The test above started it on this thread. Its file has this thread's work and nothing of its sleep.
    const auto file = [] { return evr::ReadFile(g_dir + "/profiler/samples.log"); };
    usleep(1500000);
    const std::size_t before = file().size();
    usleep(2000000);
    const std::size_t asleep = file().size();
    EXPECT_LE(asleep - before, 1600u);  // two samples at most
    SampledSpin(1000000);
    usleep(1500000);
    const std::string s = file();
    using X = P::Sampler::Sample;
    int n = 0, own = 0;
    for (std::size_t i = 0; i + P::Sampler::kHead <= s.size();) {
        X x;
        std::memcpy(static_cast<void*>(&x), s.data() + i, P::Sampler::kHead);
        ASSERT_EQ(x.magic, 0x31535645u) << i;
        ASSERT_LE(x.count, P::Sampler::kWords);
        i += P::Sampler::kHead + x.count * 8;
        if (i > asleep) ++n, own += x.stack == 1 && x.pc != 0;
    }
    printf("samples in one second of work: %d\n", n);
    EXPECT_GE(n, 80);
    EXPECT_LE(n, 260);
    EXPECT_EQ(own, n);
    EXPECT_NE(evr::ReadFile(g_dir + "/profiler/maps.txt").find("libc.so"), std::string::npos);
}
TEST(ProfilerStandin, ASleepIsNotCutShort) {
    for (int i = 0; i < 40; ++i) {
        SampledSpin(12000);
        errno = 0;
        EXPECT_EQ(usleep(3000), 0) << errno;
    }
}
#endif

// The folder before the first test; the process ends at once after the last one, because the profiler's threads never end.
class Ends : public testing::EmptyTestEventListener {
    void OnTestProgramEnd(const testing::UnitTest& t) override {
        // Every FILE of the process: hangs if a profiler thread waits inside one.
        fflush(nullptr);
        _exit(t.Passed() ? 0 : 1);
    }
};
static const bool g_ready = [] {
    const char* t = std::getenv("TMPDIR");
    g_dir = std::string(t ? t : "/data/local/tmp") + "/evrprofq.XXXXXX";
    if (mkdtemp(&g_dir[0]) == nullptr) _exit(2);
    evr::SetDataDir(g_dir);
    testing::UnitTest::GetInstance()->listeners().Append(new Ends);
    return true;
}();
