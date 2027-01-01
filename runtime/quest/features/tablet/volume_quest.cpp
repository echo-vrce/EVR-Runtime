#include "features/tablet/volume_quest.h"

#include <dlfcn.h>
#include <time.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "evr/events.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/uitext/uitext_quest.h"
#include "hook/import_hook.h"
#include "log/log.h"
#include "social/social.h"
#include "tablet/clip.h"
#include "tablet/moderator_page.h"
#include "tablet/moderator_panel.h"
#include "tablet/moderator_site.h"
#include "platform/platform.h"
#include "tablet/volume_page.h"
#include "tablet/volume_panel.h"

namespace evr::quest::tablet {
namespace {

using std::uint32_t;
using std::uint64_t;
using evr_volume::Canvas;
using evr_volume::g_platform;

struct Pin {
    const char* symbol;
    uint64_t vaddr;
    uint32_t code[2];
};
#define BUTTONS "_ZN10NRadEngine8NRadGame20CR15ButtonInteractCS"
#define CANVAS "_ZN10NRadEngine11CCanvasUICS"
// READ in libr15.so 2026-12-30.
constexpr Pin kUpdate{BUTTONS "6UpdateEv", 0x1d93978, {0x6db63bef, 0x6d0133ed}};
constexpr Pin kEnable{BUTTONS "15EnableComponentENS_18SCompactPoolHandleENS_24EComponentEnableCategoryE", 0x1d96298, {0xf81d0ff6, 0xa90153f5}};
constexpr Pin kDisable{BUTTONS "16DisableComponentENS_18SCompactPoolHandleENS_24EComponentEnableCategoryE", 0x1d96354, {0xa9bd5bf7, 0xa90153f5}};
constexpr Pin kShow{CANVAS "13ShowUIElementENS_18SCompactPoolHandleENS_9CSymbol64Ej", 0x1391298, {0xd10083ff, 0xa9017bf3}};
constexpr Pin kElement{"_ZNK10NRadEngine11CCanvasUICS15FindPrimitiveIDENS_18SCompactPoolHandleENS_9CSymbol64ERPKNS_17CUICanvasInstanceE", 0x138fb10,
                       {0xd10183ff, 0xf90013f8}};
constexpr Pin kName{"_ZNK10NRadEngine8NRadGame11CR15NetGame8UserNameENS0_13SR15NetUserIdE", 0x1263a50, {0xf27c2c3f, 0x54000201}};

constexpr Pin kAlpha{"_ZN10NRadEngine17CUICanvasInstance14SetCanvasAlphaEf", 0x1a65bcc, {0xbd435801, 0x52a6a008}};

constexpr Pin kPlace{"_ZNK10NRadEngine12CTransformCS26ComputeLocalToWorldTransfQENS_18SCompactPoolHandleE", 0x16f6ef0, {0xd10103ff, 0xa9037bf3}};

struct alignas(16) Place {  // CTransfQ: over 16 bytes, so it comes back through x8 as the game's does
    float v[16];
};
Place (*g_place)(const void*, uint64_t) = nullptr;
uint32_t (*g_show)(void*, uint64_t, uint64_t, uint32_t) = nullptr;
void (*g_enable)(void*, uint64_t, uint64_t) = nullptr;
void (*g_disable)(void*, uint64_t, uint64_t) = nullptr;
uint32_t (*g_element)(const void*, uint64_t, uint64_t, const void**) = nullptr;
const char* (*g_name)(void*, uint64_t) = nullptr;
// These stay for good: detached threads read them.
std::string* g_file = nullptr;
std::string* g_moderatorFile = nullptr;

template <class Fn>
bool Take(void* lib, uint64_t bias, const Pin& pin, Fn* fn) {
    void* const at = lib != nullptr ? dlsym(lib, pin.symbol) : nullptr;
    if (at == nullptr || reinterpret_cast<uint64_t>(at) != bias + pin.vaddr || std::memcmp(at, pin.code, sizeof pin.code) != 0) {
        log::Log("volume: off: libr15+0x%llx is not what it should be", static_cast<unsigned long long>(pin.vaddr));
        return false;
    }
    *fn = reinterpret_cast<Fn>(at);
    return true;
}

const char* UserName(void* netGame, uint32_t user) {
    const char* const name = g_name(netGame, user);
    return name != nullptr && std::strcmp(name, "[INVALID]") != 0 ? name : nullptr;
}

template <std::string** kFile>
void Save(const std::string& text) {
    static std::atomic<unsigned> newest{0};
    const unsigned turn = ++newest;
    std::thread([text, turn] {
        static std::mutex one;
        std::lock_guard<std::mutex> lock(one);
        if (turn != newest.load()) return;  // a later press writes it all
        if (!evr::WriteFileAtomic(**kFile, text)) log::Log("volume: %s was not saved", (*kFile)->c_str());
    }).detach();
}

void StartModerator(void* lib, uint64_t bias, const std::string& root) {
    auto& p = evr_moderator::g_platform;
    if (!Take(lib, bias, kAlpha, &p.alpha)) return;
    g_moderatorFile = new std::string(root + "/evr-moderator.txt");
    p.log = [](const char* line) { log::Log("%s", line); };
    p.utc = [] { return static_cast<int64_t>(time(nullptr)); };
    p.send = [](const evr_moderator::Call& call) {
        std::thread([call] {
            // Never destroyed: a call may still run when the game ends.
            static evr_moderator::Site& site = *new evr_moderator::Site({&evr_moderator::CallAtlas, &evr_social::Token,
                [] { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); },
                evr_moderator::g_platform.utc, &evr_moderator::CutClip, &evr_moderator::ReplaySite});
            evr_moderator::OnReply(call.number, site.Ask(call));
            site.Follow();
        }).detach();
    };
    p.read = [] { return evr::ReadFile(*g_moderatorFile); };
    p.save = &Save<&g_moderatorFile>;
    if (!evr_moderator::Start()) return;
    if (Take(lib, bias, kPlace, &g_place))
        evr_clip::Start([](const void* transforms, uint32_t handle, float out[8]) {
            const Place at = g_place(transforms, handle);
            std::memcpy(out, at.v, 8 * sizeof(float));
        });
    evr::RegisterResourceTransform(evr::Symbol64("CR15ButtonInteractCR"), evr_volume::kTableLevel, &evr_moderator::ServeTable, nullptr,
                                   "tablet moderator buttons");
    evr::RegisterResourceTransform(evr::Symbol64("CUICanvasResource"), evr_moderator::kRootCanvas, &evr_moderator::ServePage, nullptr,
                                   "tablet moderator tab");
    evr::OnComponentEvent(&evr_moderator::OnEvent);
}

}  // namespace

bool InstallVolume(void* lib, uint64_t bias, const std::string& root, bool voices) {
    auto& p = g_platform;
    p.log = [](const char* line) { log::Log("%s", line); };
    void* update = nullptr;
    if (!Take(lib, bias, kUpdate, &update) || !Take(lib, bias, kEnable, &g_enable) || !Take(lib, bias, kDisable, &g_disable) ||
        !Take(lib, bias, kShow, &g_show) || !Take(lib, bias, kName, &g_name) ||
        !Take(lib, bias, kElement, &g_element))
        return false;
    g_file = new std::string(root + "/evr-voice-volume.txt");
    p.update = reinterpret_cast<void (*)(void*)>(update);  // until the hook has its own
    p.enable = [](void* buttons, uint32_t handle, uint32_t why) { g_enable(buttons, handle, why); };
    p.disable = [](void* buttons, uint32_t handle, uint32_t why) { g_disable(buttons, handle, why); };
    p.canvas = [](void* space, uint64_t actor) {
        const uitext::CanvasRef c = uitext::FindCanvasIn(space, actor);
        return Canvas{c.canvas, c.pool};
    };
    p.element = [](const Canvas& at, uint64_t name, uint32_t* number) {
        const void* in = nullptr;
        *number = g_element(at.system, at.handle, name, &in);
        return *number != ~0u ? in : nullptr;
    };
    p.show = [](const Canvas& at, uint64_t element, bool on) { g_show(at.system, at.handle, element, on ? 1 : 0); };
    p.text = [](const Canvas& at, uint64_t element, const char* text) { uitext::SetCanvasText({at.system, at.handle}, element, text); };
    p.now = [] {
        timespec t{};
        clock_gettime(CLOCK_MONOTONIC, &t);
        return static_cast<uint64_t>(t.tv_sec) * 1000 + static_cast<uint64_t>(t.tv_nsec) / 1000000;
    };
    p.userName = &UserName;
    p.read = [] { return evr::ReadFile(*g_file); };
    p.save = &Save<&g_file>;
    p.also = &evr_moderator::OnUpdate;
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", kUpdate.symbol, reinterpret_cast<void*>(&evr_volume::OnUpdate), &before);
    if (!r.ok) return log::Log("volume: off: %s", r.reason.c_str()), false;
    p.update = reinterpret_cast<void (*)(void*)>(before);
    evr::RegisterResourceTransform(evr::Symbol64("CR15ButtonInteractCR"), evr_volume::kTableLevel, &evr_volume::ServeTable, nullptr,
                                   "tablet volume buttons");
    evr::RegisterResourceTransform(evr::Symbol64("CUICanvasResource"), evr_volume::kPageCanvas, &evr_volume::ServePage, nullptr,
                                   "tablet volume page");
    evr::OnComponentEvent(&evr_volume::OnEvent);
    StartModerator(lib, bias, root);
    return evr_volume::Start(voices);
}

}  // namespace evr::quest::tablet
