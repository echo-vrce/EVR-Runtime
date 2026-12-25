#include "features/nullbuffers/nullbuffers_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "features/arena/in_arena.h"
#include "features/nullbuffers/set_store.h"
#include "game/switches.h"
#include "log/log.h"

namespace evr::quest::nullbuffers {
namespace {

using u64 = std::uint64_t;
using u32 = std::uint32_t;

// libr15 (build id checked by game/).
constexpr u64 kVkTable = 0x370f360;     // -> the engine's Vulkan functions, the VkDevice at +0xb50
constexpr u64 kVkDevice = 0xb50, kAllocate = 0x2b8, kFree = 0x2c0, kUpdate = 0x2c8;
constexpr u64 kDrawLayout = 0x379b2e8;  // the one VkDescriptorSetLayout draws use (CGRawInterface::Initialize 0x1883380)
constexpr u64 kSetPool = 0x379b2f0;     // the one VkDescriptorPool its sets come from
constexpr u32 kSlots = 8;               // its bindings 0 to 7: UNIFORM_BUFFER_DYNAMIC; 8 to 23 are fixed samplers
constexpr u64 kSkip = 0x182f6c0;        // GetDescriptorSet: cbz x13 -> the next input, nothing written
constexpr u32 kSkipCode = 0xb4ffff2d;
// Every Adreno in a Quest allows 65536 in one uniform buffer; the range is checked against the device.
constexpr VkDeviceSize kZeros = 65536;

struct Slot {
    u64 at;
    const char* name;
};
constexpr Slot kProof[] = {{0x178, "vkResetFences"}, {0x180, "vkGetFenceStatus"}, {0x248, "vkGetPipelineCacheData"}};

u64 g_bias = 0;
bool g_on = false;
std::atomic<u64> g_filled{0}, g_reused{0};
PFN_vkAllocateDescriptorSets g_allocate = nullptr;
PFN_vkFreeDescriptorSets g_free = nullptr;
PFN_vkUpdateDescriptorSets g_update = nullptr;
VkDescriptorSetLayout g_layout = VK_NULL_HANDLE;
VkDescriptorBufferInfo g_zeros{};
VkDescriptorPool g_pool = VK_NULL_HANDLE;
std::mutex g_lock;  // g_store, and the driver calls on g_pool
SetStore g_store;

bool ReadMem(u64 at, void* out, size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
bool WriteMem(u64 at, const void* in, size_t n) {
    iovec l{const_cast<void*>(in), n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_writev(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

void ZeroSlots(VkDevice dev, VkDescriptorSet set) {
    VkWriteDescriptorSet w[kSlots];
    for (u32 s = 0; s < kSlots; ++s)
        w[s] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, s, 0, 1,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &g_zeros, nullptr};
    g_update(dev, kSlots, w, 0, nullptr);  // Echo writes the inputs it has right after this
    g_filled.fetch_add(1, std::memory_order_relaxed);
}

static_assert(sizeof(VkDescriptorSet) == sizeof(u64));
VkResult FreeAll(VkDevice dev, const std::vector<u64>& sets) {
    return sets.empty() ? VK_SUCCESS : g_free(dev, g_pool, u32(sets.size()), reinterpret_cast<const VkDescriptorSet*>(sets.data()));
}

VkResult VKAPI_CALL Allocate(VkDevice dev, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* sets) {
    if (info == nullptr || info->pSetLayouts == nullptr || info->descriptorPool != g_pool) return g_allocate(dev, info, sets);
    const u32 n = info->descriptorSetCount;
    const bool stock = arena::Here();
    bool draw = info->pNext == nullptr;
    for (u32 i = 0; i < n; ++i) draw = draw && info->pSetLayouts[i] == g_layout;
    VkResult r = VK_SUCCESS;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!stock && draw && g_store.Take(reinterpret_cast<u64*>(sets), n)) {
            g_reused.fetch_add(n, std::memory_order_relaxed);
        } else {
            r = g_allocate(dev, info, sets);
            if (r != VK_SUCCESS && g_store.Kept() != 0) {  // the pool is full, but of sets nobody uses
                FreeAll(dev, g_store.Drop());
                r = g_allocate(dev, info, sets);
            }
            if (r == VK_SUCCESS)
                for (u32 i = 0; i < n; ++i)
                    if (info->pSetLayouts[i] == g_layout) g_store.Made(reinterpret_cast<u64>(sets[i]));
        }
    }
    if (r != VK_SUCCESS || stock) return r;
    for (u32 i = 0; i < n; ++i)
        if (info->pSetLayouts[i] == g_layout) ZeroSlots(dev, sets[i]);
    return r;
}

/// Echo frees a set 6 frames after its last use (InvalidateDescriptorSets), so a kept one may be written at once.
VkResult VKAPI_CALL Free(VkDevice dev, VkDescriptorPool pool, u32 n, const VkDescriptorSet* sets) {
    if (pool != g_pool || sets == nullptr) return g_free(dev, pool, n, sets);
    static std::vector<u64> rest;  // under the lock
    std::lock_guard<std::mutex> hold(g_lock);
    if (arena::Here()) {
        g_store.Forget(reinterpret_cast<const u64*>(sets), n);
        return g_free(dev, pool, n, sets);
    }
    rest.clear();
    g_store.Give(reinterpret_cast<const u64*>(sets), n, &rest);
    return FreeAll(dev, rest);
}

// The memory types and the uniform buffer limit, from an instance of our own: Echo's is not at a known place.
bool Facts(void* lib, VkPhysicalDeviceMemoryProperties* mem, u32* maxRange) {
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(dlsym(lib, "vkCreateInstance"));
    const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(dlsym(lib, "vkDestroyInstance"));
    const auto list = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(dlsym(lib, "vkEnumeratePhysicalDevices"));
    const auto memory = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(dlsym(lib, "vkGetPhysicalDeviceMemoryProperties"));
    const auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(lib, "vkGetPhysicalDeviceProperties"));
    if (!create || !destroy || !list || !memory || !props) return false;
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    VkInstance inst = VK_NULL_HANDLE;
    if (create(&ci, nullptr, &inst) != VK_SUCCESS) return false;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    u32 n = 1;
    const VkResult r = list(inst, &n, &pd);
    const bool ok = (r == VK_SUCCESS || r == VK_INCOMPLETE) && n == 1;
    if (ok) {
        VkPhysicalDeviceProperties p{};
        props(pd, &p);
        memory(pd, mem);
        *maxRange = p.limits.maxUniformBufferRange;
    }
    destroy(inst, nullptr);
    return ok;
}

std::string MakeZeros(void* lib, PFN_vkGetDeviceProcAddr get, VkDevice dev) {
    VkPhysicalDeviceMemoryProperties mem{};
    u32 range = 0;
    if (!Facts(lib, &mem, &range)) return "no Vulkan facts";
    const auto createBuffer = reinterpret_cast<PFN_vkCreateBuffer>(get(dev, "vkCreateBuffer"));
    const auto destroyBuffer = reinterpret_cast<PFN_vkDestroyBuffer>(get(dev, "vkDestroyBuffer"));
    const auto needs = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(get(dev, "vkGetBufferMemoryRequirements"));
    const auto allocate = reinterpret_cast<PFN_vkAllocateMemory>(get(dev, "vkAllocateMemory"));
    const auto release = reinterpret_cast<PFN_vkFreeMemory>(get(dev, "vkFreeMemory"));
    const auto map = reinterpret_cast<PFN_vkMapMemory>(get(dev, "vkMapMemory"));
    const auto unmap = reinterpret_cast<PFN_vkUnmapMemory>(get(dev, "vkUnmapMemory"));
    const auto bind = reinterpret_cast<PFN_vkBindBufferMemory>(get(dev, "vkBindBufferMemory"));
    if (!createBuffer || !destroyBuffer || !needs || !allocate || !release || !map || !unmap || !bind) return "no Vulkan functions";
    VkBufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    ci.size = kZeros;
    ci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    if (createBuffer(dev, &ci, nullptr, &buffer) != VK_SUCCESS) return "no buffer";
    VkMemoryRequirements need{};
    needs(dev, buffer, &need);
    constexpr VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    u32 type = 0;
    while (type < mem.memoryTypeCount && ((need.memoryTypeBits >> type & 1) == 0 || (mem.memoryTypes[type].propertyFlags & want) != want)) ++type;
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = need.size;
    ai.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* p = nullptr;
    if (type == mem.memoryTypeCount || allocate(dev, &ai, nullptr, &memory) != VK_SUCCESS) {
        destroyBuffer(dev, buffer, nullptr);
        return "no memory";
    }
    if (map(dev, memory, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS || p == nullptr) {
        destroyBuffer(dev, buffer, nullptr);
        release(dev, memory, nullptr);
        return "memory not mapped";
    }
    std::memset(p, 0, static_cast<size_t>(need.size));
    unmap(dev, memory);
    if (bind(dev, buffer, memory, 0) != VK_SUCCESS) {
        destroyBuffer(dev, buffer, nullptr);
        release(dev, memory, nullptr);
        return "memory not bound";
    }
    g_zeros = {buffer, 0, range < kZeros ? range : kZeros};  // kept until the game ends
    return "";
}

}  // namespace

std::uint64_t Filled() { return g_filled.load(); }
std::uint64_t Reused() { return g_reused.load(); }

std::string HookNow(std::uint64_t bias) {
    u64 table = 0, have = 0, release = 0, update = 0;
    VkDevice dev = VK_NULL_HANDLE;
    if (!ReadMem(bias + kVkTable, &table, 8) || !ReadMem(table + kVkDevice, &dev, 8) || dev == VK_NULL_HANDLE) return "no Vulkan device";
    if (!ReadMem(bias + kDrawLayout, &g_layout, 8) || g_layout == VK_NULL_HANDLE) return "no draw layout";
    if (!ReadMem(bias + kSetPool, &g_pool, 8) || g_pool == VK_NULL_HANDLE) return "no descriptor pool";
    void* lib = dlopen("libvulkan.so", RTLD_NOW);
    const auto get = lib ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(lib, "vkGetDeviceProcAddr")) : nullptr;
    if (get == nullptr) return "no Vulkan loader";
    for (const Slot& s : kProof) {
        u64 v = 0;
        if (!ReadMem(table + s.at, &v, 8) || v == 0 || (v != reinterpret_cast<u64>(dlsym(lib, s.name)) && v != reinterpret_cast<u64>(get(dev, s.name))))
            return std::string("the table differs at ") + s.name;
    }
    Dl_info info{};
    // The driver's function, or another library's hook on it: code of a loaded library either way.
    if (!ReadMem(table + kAllocate, &have, 8) || have == 0 || dladdr(reinterpret_cast<void*>(have), &info) == 0) return "no allocate function";
    if (!ReadMem(table + kFree, &release, 8) || release == 0 || dladdr(reinterpret_cast<void*>(release), &info) == 0) return "no free function";
    if (!ReadMem(table + kUpdate, &update, 8) || update == 0 || dladdr(reinterpret_cast<void*>(update), &info) == 0) return "no update function";
    if (const std::string why = MakeZeros(lib, get, dev); !why.empty()) return why;
    g_allocate = reinterpret_cast<PFN_vkAllocateDescriptorSets>(have);
    g_free = reinterpret_cast<PFN_vkFreeDescriptorSets>(release);
    g_update = reinterpret_cast<PFN_vkUpdateDescriptorSets>(update);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    // The free first: with it alone nothing is kept, as only Allocate says which sets are ours.
    const u64 free = reinterpret_cast<u64>(&Free), ours = reinterpret_cast<u64>(&Allocate);
    if (!WriteMem(table + kFree, &free, 8)) return "the table cannot be written";
    if (WriteMem(table + kAllocate, &ours, 8)) return "";
    WriteMem(table + kFree, &release, 8);
    return "the table cannot be written";
}

void StartIsGood() {
    if (!g_on) return;
    std::thread([] {
        pthread_setname_np(pthread_self(), "evr-nullbuf");
        const std::string why = HookNow(g_bias);
        if (!why.empty()) return log::Log("nullbuffers: off: %s", why.c_str());
        log::Log("nullbuffers: on, %llu bytes of zeros in every empty slot", static_cast<unsigned long long>(g_zeros.range));
        for (u64 last = 0, before = 0;;) {  // how many new sets a second: the profiler's report can be read against it
            sleep(60);
            const u64 n = g_filled.load(), again = g_reused.load();
            if (n != last) log::Log("nullbuffers: %llu new sets in the last minute, %llu of them used again",
                                    static_cast<unsigned long long>(n - last), static_cast<unsigned long long>(again - before));
            last = n, before = again;
        }
    }).detach();
}

void Install(void*, std::uint64_t bias, const std::string& root) {
    if (!switches::Decide(root, "nullbuffers").stageB) return log::Log("nullbuffers: off (evr-off-nullbuffers or evr-look-nullbuffers)");
    u32 code = 0;
    if (!ReadMem(bias + kSkip, &code, 4) || code != kSkipCode) return log::Log("nullbuffers: off: the game's code differs");
    g_bias = bias;
    g_on = true;
    log::Log("nullbuffers: waits for a good start");
}

}  // namespace evr::quest::nullbuffers
