// See panel_quest.h. The second half defines runtime/src/friends/friends_panel_platform.h for the Quest.
#include "features/friends/panel_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "evr/events.h"
#include "evr/resources.h"
#include "features/friends/astc_encode.h"
#include "features/friends/friends_pins.h"
#include "features/resources/resources_core.h"
#include "features/uitext/uitext_quest.h"
#include "friends/friends_edits.h"
#include "friends/friends_package.h"
#include "friends/friends_panel_platform.h"
#include "friends/menu_friends_avatars.h"
#include "friends/menu_friends_pack.h"
#include "friends/menu_friends_profile.h"
#include "game/switches.h"
#include "log/log.h"
#include "platform/platform.h"
#include "social/social.h"

namespace evr::quest::friends {
namespace {

using ull = unsigned long long;
namespace P = evr::quest::friends::pins;

constexpr std::uint64_t kPanelActor = 0x9E0BF5FE92ABA570ULL;  // the main menu's SEASON INFO actor
constexpr std::uint64_t kCanvasCheckMs = 500, kPicturesMs = 100;
constexpr std::size_t kValidSlot = 0x1d0;  // CCanvasUICS's "is this handle one of yours", asked before every use in the
                                           // game (CR15DynLoadTextureBehaviorNode::Enter, libr15+0x1fa5bb8)

PanelTargets g_game;
std::atomic<bool> g_ready{false};
bool (*g_mounted)() = nullptr;

// Game loop only.
std::uint64_t g_nextCheck = 0, g_nextPictures = 0;
uitext::CanvasRef g_panel;
std::uint64_t g_menu = 0;  // counts the menus seen

bool SafeRead(std::uint64_t address, void* out, std::size_t n) {
    if (address < 0x1000) return false;
    iovec l{out, n}, r{reinterpret_cast<void*>(address), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

/// The whole panel or nothing: decided when the menu's first table is read, the same for all seven.
bool Mounted() {
    static const bool mounted = [] {
        const bool ok = g_mounted != nullptr && g_mounted();
        log::Log(ok ? "friends panel: its pictures are in the game's data; the menu gets the panel"
                    : "friends panel: its pictures are not in the game's data (they come with the CDN packs): the stock menu stays");
        if (ok) nevr_menu_friends_pack::MarkPackageAdded();
        return ok;
    }();
    return mounted;
}

bool ServeEdit(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
    return Mounted() && nevr_friends_edits::Serve(original, size, out, outSize, user);
}

/// One avatar slot. The picture is encoded on the thread that reads the texture, not on the game loop.
struct Slot {
    std::mutex mutex;
    std::vector<std::uint8_t> rgba, blocks;
};
std::mutex g_slotsMutex;
std::map<std::uint64_t, std::unique_ptr<Slot>>& Slots() {  // never destroyed: the game's readers hold its entries
    static auto* m = new std::map<std::uint64_t, std::unique_ptr<Slot>>;
    return *m;
}

bool ServeSlot(const void*, std::uint64_t size, const void** out, std::uint64_t* outSize, void* user) {
    static thread_local std::vector<std::uint8_t> bytes;  // valid until this thread's next picture: copied at once
    auto* s = static_cast<Slot*>(user);
    std::lock_guard<std::mutex> lock(s->mutex);
    if (s->blocks.empty()) s->blocks = astc::Encode(s->rgba, nevr_friends_platform::kPictureSide);
    if (s->blocks.empty() || s->blocks.size() != size) return false;  // the placeholder has the same size and format
    bytes = s->blocks;
    *out = bytes.data();
    *outSize = bytes.size();
    return true;
}

void* Resolve(void* libr15, std::uint64_t bias, int id) {
    const auto& pin = P::kPins[id];
    void* p = dlsym(libr15, pin.mangled);
    std::uint32_t w[4] = {};
    if (p != nullptr && reinterpret_cast<std::uint64_t>(p) == bias + pin.vaddr && SafeRead(bias + pin.vaddr, w, sizeof w) &&
        std::memcmp(w, P::kFirstWords[id], sizeof w) == 0)
        return p;
    log::Log("friends panel: %s at libr15+0x%llx is not what it should be", pin.label, static_cast<ull>(pin.vaddr));
    return nullptr;
}

}  // namespace

void InstallPanelAt(const PanelTargets& t) {
    g_game = t;
    g_ready = t.elementId != nullptr && t.findBehavior != nullptr && t.apply != nullptr;
}

bool InstallPanel(const std::string& root, void* libr15, std::uint64_t bias, bool (*mounted)()) {
    const switches::Decision sw = switches::Decide(root, "friendspanel");
    if (!sw.stageB) {
        log::Log("friends panel: %s", switches::StageText("friendspanel", sw).c_str());
        return false;
    }
    PanelTargets t;
    t.elementId = reinterpret_cast<decltype(t.elementId)>(Resolve(libr15, bias, P::kCanvasElementId));
    t.findBehavior = reinterpret_cast<decltype(t.findBehavior)>(Resolve(libr15, bias, P::kCanvasFindBehavior));
    t.apply = reinterpret_cast<decltype(t.apply)>(Resolve(libr15, bias, P::kLoadAndApplyTexture));
    InstallPanelAt(t);
    if (!g_ready) return log::Log("friends panel: off, the stock menu stays"), false;
    g_mounted = mounted;
    evr::OnComponentEvent(&OnComponentEvent);
    static auto* edits = new nevr_friends_edits::Edits(nevr_friends_level::kQuestLevel);
    int n = 0;
    for (auto& e : edits->list) n += evr::RegisterResourceTransform(e.type, e.name, &ServeEdit, &e, e.label) ? 1 : 0;
    log::Log("friends panel: %s; %d of %zu menu edits registered", switches::StageText("friendspanel", sw).c_str(), n,
             edits->list.size());
    return n == static_cast<int>(edits->list.size());
}

void OnPanelFrame() {
    if (!g_ready.load(std::memory_order_acquire) || !nevr_menu_friends_pack::PackageAdded()) return;
    const std::uint64_t now = nevr_friends_platform::NowMs();
    if (now >= g_nextCheck) {
        g_nextCheck = now + kCanvasCheckMs;
        const uitext::CanvasRef c = uitext::FindCanvas(kPanelActor);
        if (c.canvas != nullptr && (c.canvas != g_panel.canvas || c.pool != g_panel.pool)) {
            // The menu was loaded (again, after a match): its texts are the canvas's own once more.
            ++g_menu;
            nevr_menu_friends_pack::ForgetShown();
            nevr_menu_friends_profile::ForgetShown();
        }
        g_panel = c;
    }
    if (g_panel.canvas == nullptr) return;  // no menu: nothing to write, nothing to look up
    nevr_menu_friends_pack::OnFrame();
    if (now < g_nextPictures) return;
    g_nextPictures = now + kPicturesMs;
    nevr_menu_friends_avatars::OnFrame();
}

void OnComponentEvent(std::uint64_t space, std::uint64_t event) { nevr_menu_friends_pack::OnComponentEvent(space, event); }

}  // namespace evr::quest::friends

namespace nevr_friends_platform {

using namespace evr::quest::friends;

void Log(Level level, const char* format, ...) {
    char line[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    evr::Log(level == Level::Warning ? evr::LogLevel::Warning : evr::LogLevel::Info, "%s", line);
}

std::uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000 + static_cast<std::uint64_t>(ts.tv_nsec) / 1000000;
}

bool Read(std::uint64_t address, void* out, std::size_t length) { return SafeRead(address, out, length); }

bool RewriteWord(std::uint64_t address, std::uint64_t value) {
    iovec l{&value, sizeof value}, r{reinterpret_cast<void*>(address), sizeof value};
    return address >= 0x1000 && process_vm_writev(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(sizeof value);
}

HttpReply Http(const char* method, const std::string& url, const std::string& bearer, const std::string& payload) {
    evr::HttpReply r = evr::Http(method, url, bearer, payload, 4u << 20);
    return {r.ok, r.status, std::move(r.body)};
}

std::string ServiceBase() { return evr_social::ServiceBase(); }
std::string Token() { return evr_social::Token(); }

Picture FindPicture(std::uint64_t actor, std::uint64_t element) {
    if (!g_ready.load()) return {};
    const evr::quest::uitext::CanvasRef c = evr::quest::uitext::FindCanvas(actor);
    std::uint64_t vtable = 0;
    std::uint32_t (*valid)(void*, std::uint32_t) = nullptr;
    if (c.canvas == nullptr || !SafeRead(reinterpret_cast<std::uint64_t>(c.canvas), &vtable, sizeof vtable) ||
        !SafeRead(vtable + kValidSlot, &valid, sizeof valid) || valid == nullptr || valid(c.canvas, c.pool) == 0)
        return {};
    const std::uint32_t primitive = g_game.elementId(c.canvas, c.pool, element);
    if (primitive == ~0u) return {};
    // SUIBehaviorID, by reference: the canvas's handle, the element, 0, the behaviour's type (friends_canvas.h).
    struct {
        std::uint32_t pool, primitive;
        std::uint64_t zero, type;
    } id{c.pool, primitive, 0, nevr_friends_canvas::kDynLoadTexture};
    void* behaviour = g_game.findBehavior(c.canvas, id.type, &id);
    // LoadAndApplyTexture goes through the customization system the behaviour got at its Initialize.
    std::uint64_t system = 0;
    if (behaviour == nullptr || !SafeRead(reinterpret_cast<std::uint64_t>(behaviour) + P::kBehaviourCustomization, &system, 8) ||
        system == 0)
        return {};
    return {behaviour, (static_cast<std::uint64_t>(c.pool) << 32 | primitive) ^ reinterpret_cast<std::uint64_t>(behaviour), g_menu};
}

void ApplyTexture(void* behaviour, std::uint64_t texture) {
    if (g_ready.load() && behaviour != nullptr) g_game.apply(behaviour, texture);
}

void ServePicture(std::uint64_t name, const std::vector<std::uint8_t>& rgba, const std::string& label) {
    std::lock_guard<std::mutex> lock(g_slotsMutex);
    std::unique_ptr<Slot>& slot = Slots()[name];
    const bool fresh = slot == nullptr;
    if (fresh) slot = std::make_unique<Slot>();
    {
        std::lock_guard<std::mutex> own(slot->mutex);
        slot->rgba = rgba;
        slot->blocks.clear();
    }
    if (fresh && !evr::quest::resources::RegisterQuestTransform(nevr_friends_package::kAndroid.payload_type, name, 1,
                                                                &ServeSlot, slot.get(), label.c_str())) {
        Log(Level::Warning, "[NEVR.MENU] %s: the registry refused it", label.c_str());
        slot.reset();
    }
}

bool PicturesReady() { return g_ready.load(); }

}  // namespace nevr_friends_platform
