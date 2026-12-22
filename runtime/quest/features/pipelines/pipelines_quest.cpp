#include "features/pipelines/pipelines_quest.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <thread>

#include "evr/core.h"
#include "features/pipelines/pipeline_file.h"
#include "game/switches.h"
#include "log/log.h"
#include "platform/platform.h"

namespace evr::quest::pipelines {
namespace {

namespace P = evr::pipelines;
using u64 = std::uint64_t;
using u32 = std::uint32_t;

// libr15 (build id checked by game/); read, never written.
constexpr u64 kVkTable = 0x370f360;    // -> the Vulkan functions and device facts
constexpr u64 kVkDevice = 0xb50, kVendor = 0x608, kDevice = 0x60c, kUuid = 0x714, kGetData = 0x248;
constexpr u64 kEngineCache = 0x379b2e0;  // the VkPipelineCache every pipeline is made with
constexpr u64 kFileTypes = 0x37628c0;    // -> CFileTypes; its temp folder's text at +0x1280 (GetTempDirectory)
constexpr u64 kTempDir = 0x1280;
constexpr const char* kLoad = "_ZN10NRadEngine16CGRawInterfaceVK17LoadPipelineCacheERNS_9CMemBlockER25VkPipelineCacheCreateInfo";
constexpr const char* kSave = "_ZN10NRadEngine16CGRawInterfaceVK17SavePipelineCacheEv";
constexpr u64 kSaveAt = 0x188a840;
constexpr const char* kTemp = "_ZNK10NRadEngine10CFileTypes16GetTempDirectoryEv";
constexpr u64 kTempAt = 0x11ebfc4;
constexpr u32 kTempCode[3] = {0x52825008, 0x8b080000, 0xd65f03c0};  // mov w8,#0x1280; add x0,x0,x8; ret

u64 g_bias = 0;
std::string g_marker, g_note;  // <data>/pipelines.trying, <data>/pipelines.file: the path last written
std::atomic<bool> g_good{false}, g_on{false};
std::atomic<u32> g_frames{0};

/// Whether the game's loop runs. It stops seconds before Echo takes the graphics driver down (or while the app is paused):
/// asking the driver after that crashed in vkGetPipelineCacheData (2026-12-22, when Echo was closed).
bool GameRuns() {
    const u32 before = g_frames.load(std::memory_order_relaxed);
    usleep(100000);
    return g_frames.load(std::memory_order_relaxed) != before;
}

bool ReadMem(u64 at, void* out, size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

struct Device {
    VkDevice dev = VK_NULL_HANDLE;
    VkPipelineCache cache = VK_NULL_HANDLE;
    PFN_vkGetPipelineCacheData get = nullptr;
    u32 vendor = 0, device = 0;
    std::uint8_t uuid[16] = {};
    std::string path;
};
// "" when everything is there and agrees, else what does not.
std::string Find(Device* d) {
    u64 table = 0, types = 0, slot = 0;
    char dir[257] = {};
    if (!ReadMem(g_bias + kVkTable, &table, 8) || !ReadMem(table + kVkDevice, &d->dev, 8) || d->dev == VK_NULL_HANDLE) return "no Vulkan device";
    if (!ReadMem(g_bias + kEngineCache, &d->cache, 8) || d->cache == VK_NULL_HANDLE) return "no pipeline cache";
    if (!ReadMem(table + kVendor, &d->vendor, 4) || !ReadMem(table + kDevice, &d->device, 4) || !ReadMem(table + kUuid, d->uuid, 16)) return "no device facts";
    void* lib = dlopen("libvulkan.so", RTLD_NOW);
    const auto gpa = lib ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(lib, "vkGetDeviceProcAddr")) : nullptr;
    if (gpa == nullptr || !ReadMem(table + kGetData, &slot, 8)) return "no Vulkan loader";
    d->get = reinterpret_cast<PFN_vkGetPipelineCacheData>(gpa(d->dev, "vkGetPipelineCacheData"));
    if (d->get == nullptr || (slot != reinterpret_cast<u64>(d->get) && slot != reinterpret_cast<u64>(dlsym(lib, "vkGetPipelineCacheData"))))
        return "the Vulkan table differs";
    if (!ReadMem(g_bias + kFileTypes, &types, 8) || !ReadMem(types + kTempDir, dir, 256) || dir[0] != '/' || std::strlen(dir) > 250)
        return "no temp folder";
    d->path = std::string(dir) + "/" + P::FileName(d->uuid);
    return "";
}

void Loop() {
    pthread_setname_np(pthread_self(), "evr-pipelines");
    setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 15);
    while (!g_good.load()) sleep(2);
    sleep(20);  // EchoCombat merges its own cache into this one early on; that needs the cache to itself
    while (!GameRuns()) sleep(2);
    Device d;
    const std::string why = Find(&d);
    if (!why.empty()) return log::Log("pipelines: off: %s", why.c_str());
    P::SaveRule rule;
    struct stat st {};
    if (stat(d.path.c_str(), &st) == 0 && st.st_size > static_cast<off_t>(P::kHead)) rule.saved = static_cast<size_t>(st.st_size) - P::kHead;
    log::Log("pipelines: the game's file %s", rule.saved ? ("has " + std::to_string(rule.saved / 1024) + " KB from an earlier start").c_str() : "does not exist yet");
    for (int failed = 0; failed < 3; sleep(10)) {
        if (!GameRuns()) continue;
        size_t size = 0;
        if (d.get(d.dev, d.cache, &size, nullptr) != VK_SUCCESS || !rule.Look(size)) continue;
        if (size > P::kMaxData) return log::Log("pipelines: stopped: the cache has %zu MB", size >> 20);
        std::string file(P::kHead + size + 65536, '\0');  // it may grow between the two calls
        size_t got = size + 65536;
        const VkResult r = d.get(d.dev, d.cache, &got, &file[P::kHead]);
        if (r == VK_INCOMPLETE) continue;  // it grew by more than that: at the next look
        if (r != VK_SUCCESS || !P::DataFits(reinterpret_cast<std::uint8_t*>(&file[P::kHead]), got, d.vendor, d.device, d.uuid)) {
            ++failed;
            log::Log("pipelines: not saved: result %d, %zu bytes", static_cast<int>(r), got);
            continue;
        }
        file.resize(P::kHead + got);
        P::WriteHead(reinterpret_cast<std::uint8_t*>(&file[0]), file.size());
        if (!SaveTo(d.path, file)) {
            ++failed;
            log::Log("pipelines: the file could not be written (error %d)", errno);
            continue;
        }
        evr::WriteFileAtomic(g_note, d.path);
        rule.Saved(got);
        rule.last = got;
        log::Log("pipelines: %zu KB saved for the next start", got / 1024);
    }
}

}  // namespace

bool SaveTo(const std::string& path, const std::string& file) { return evr::WriteFileAtomic(path, file); }

void OnFrame() { g_frames.fetch_add(1, std::memory_order_relaxed); }

void StartIsGood() {
    if (!g_on.load()) return;
    std::thread([] {
        unlink(g_marker.c_str());
        g_good.store(true);
    }).detach();
}

void Install(void* libr15, std::uint64_t bias, const std::string& root) {
    g_marker = evr::DataDir() + "/pipelines.trying", g_note = evr::DataDir() + "/pipelines.file";
    const std::string file = evr::ReadFile(g_note);
    if (!switches::Decide(root, "pipelines").stageB) {
        // Switched off again: the file goes too, so the game starts as it always did.
        if (!file.empty()) unlink(file.c_str()), unlink(g_note.c_str());
        unlink(g_marker.c_str());
        return log::Log("pipelines: off (evr-off-pipelines or evr-look-pipelines)");
    }
    u32 code[3] = {};
    if (reinterpret_cast<u64>(dlsym(libr15, kSave)) != bias + kSaveAt || dlsym(libr15, kLoad) == nullptr ||
        reinterpret_cast<u64>(dlsym(libr15, kTemp)) != bias + kTempAt || !ReadMem(bias + kTempAt, code, sizeof code) ||
        std::memcmp(code, kTempCode, sizeof code) != 0)
        return log::Log("pipelines: off: the game's functions are not where they should be");
    g_bias = bias;
    // The last start read the file and never got to 600 passes: the file may be why.
    if (!file.empty() && access(g_marker.c_str(), F_OK) == 0) {
        unlink(file.c_str());
        unlink(g_note.c_str());
        log::Log("pipelines: the last start did not get far: its file is deleted");
    }
    evr::WriteFileAtomic(g_marker, "1");
    g_on.store(true);
    std::thread(Loop).detach();
    log::Log("pipelines: on");
}

}  // namespace evr::quest::pipelines
