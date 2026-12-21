// The package side on Quest (packages_quest.h): observer by default, the PC API kept.
#include "features/resources/packages_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "evr/packages.h"
#include "features/resources/resources_pins.h"
#include "log/log.h"

namespace evr::quest::resources::packages {
namespace {

using ull = unsigned long long;
using AddPackageFn = uint32_t (*)(void* manager, uint64_t set, const char* root);

std::mutex g_mutex;
PkgTarget g_t;
bool g_init = false;
std::vector<evr::PackageMountFn> g_before, g_after;
std::atomic<bool> g_beforeRan{false}, g_afterRan{false};
std::atomic<uint64_t> g_seen{0};

void* Manager() {
    void* m = nullptr;
    if (g_t.manager_global) m = __atomic_load_n(g_t.manager_global, __ATOMIC_ACQUIRE);
    return m;
}

void Run(std::vector<evr::PackageMountFn> fns, void* manager, const char* when) {
    for (evr::PackageMountFn fn : fns) fn(manager, when);
}

bool Register(std::vector<evr::PackageMountFn>* list, evr::PackageMountFn fn, const char* which) {
    std::unique_lock<std::mutex> lock(g_mutex);
    if (!g_init) {
        log::Log("pkg: %s registered before Init: kept", which);
        list->push_back(fn);
        return true;
    }
    void* m = Manager();
    if (m != nullptr && g_t.active) {
        lock.unlock();
        fn(m, "manager_exists");
        return true;
    }
    list->push_back(fn);
    if (!g_t.active) log::Log("pkg: %s registered; it will not run (observer: no evr-on-packages)", which);
    return true;
}

}  // namespace

bool Init(void* libr15, uint64_t bias, const std::string& root) {
    dlerror();
    void* a = libr15 ? dlsym(libr15, kAddPackage.mangled) : nullptr;
    if (!a || reinterpret_cast<uint64_t>(a) != bias + kAddPackage.vaddr) {
        log::Log("pkg: AddPackage did not resolve to libr15+0x%llx: package side off", static_cast<ull>(kAddPackage.vaddr));
        return false;
    }
    PkgTarget t;
    t.libr15_bias = bias;
    t.manager_global = reinterpret_cast<void* const*>(bias + kManagerGlobalVaddr);
    t.last_stock_ret = bias + kLastStockAddPackageRet;
    t.add_package = a;
    t.active = access((root + "/evr-on-packages").c_str(), F_OK) == 0;
    InitForTarget(t);
    return true;
}

void InitForTarget(const PkgTarget& t) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_t = t;
    g_init = true;
    log::Log("pkg: %s; manager global now 0x%llx", t.active ? "ACTIVE (evr-on-packages)" : "observer",
             static_cast<ull>(reinterpret_cast<uint64_t>(Manager())));
}

void Before(void* manager, uint64_t set, const char* root) {
    (void)set, (void)root;
    if (g_beforeRan.exchange(true)) return;
    std::vector<evr::PackageMountFn> fns;
    bool active;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        fns = g_before;
        active = g_t.active;
    }
    if (active) Run(fns, manager, "before_stock_sets");
    else if (!fns.empty()) log::Log("pkg: %zu before-callbacks not run (observer)", fns.size());
}

void After(void* manager, uint64_t set, const char* root, uint64_t return_address, uint32_t result) {
    PkgTarget t;
    std::vector<evr::PackageMountFn> fns;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        t = g_t;
        fns = g_after;
    }
    const bool last = return_address == t.last_stock_ret && t.last_stock_ret != 0;
    const uint64_t n = ++g_seen;
    if (n <= 8 || last) {
        void* g = Manager();
        log::Log("pkg: AddPackage #%llu manager=0x%llx global=0x%llx (%s) set=0x%016llx root=%s ret=libr15+0x%llx "
                 "last_stock=%d result=%u",
                 static_cast<ull>(n), static_cast<ull>(reinterpret_cast<uint64_t>(manager)),
                 static_cast<ull>(reinterpret_cast<uint64_t>(g)), g == manager ? "equal" : "DIFFERENT",
                 static_cast<ull>(set), root ? "non-null" : "null",
                 static_cast<ull>(return_address - t.libr15_bias), last ? 1 : 0, result);
    }
    if (!last || result != 0 || g_afterRan.exchange(true)) return;
    if (t.active) Run(fns, manager, "after_stock_sets");
    else log::Log("pkg: last stock set added; %zu after-callbacks not run (observer)", fns.size());
}

void ResetForTest() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_t = PkgTarget{};
    g_init = false;
    g_before.clear();
    g_after.clear();
    g_beforeRan = g_afterRan = false;
    g_seen = 0;
}

}  // namespace evr::quest::resources::packages

// ---- the PC API (runtime/include/evr/packages.h) ----
namespace evr {

bool OnStockPackagesAdded(PackageMountFn fn) {
    return quest::resources::packages::Register(&quest::resources::packages::g_after, fn, "after-callback");
}
bool OnBeforeStockPackages(PackageMountFn fn) {
    return quest::resources::packages::Register(&quest::resources::packages::g_before, fn, "before-callback");
}

std::uint32_t AddPackage(void* manager, std::uint64_t set, const char* dataRoot) {
    using namespace quest::resources::packages;
    PkgTarget t;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        t = g_t;
    }
    if (!t.active || t.add_package == nullptr) {
        quest::log::Log("pkg: AddPackage(set=0x%016llx) refused: observer (no evr-on-packages)", (unsigned long long)set);
        return 0xFFFFFFFFu;
    }
    if (dataRoot != nullptr) {  // FOUND-F2 sec. 5: only root = 0 is what the stock calls pass; a non-null root is untested
        quest::log::Log("pkg: AddPackage(set=0x%016llx) refused: non-null root (its meaning on Quest is open)",
                        (unsigned long long)set);
        return 0xFFFFFFFFu;
    }
    return reinterpret_cast<AddPackageFn>(t.add_package)(manager, set, nullptr);
}

}  // namespace evr
