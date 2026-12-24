#include "features/settingspage/settingspage_quest.h"

#include <dlfcn.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "crash/guard.h"
#include "features/arena/arena_quest.h"
#include "features/cdn/cdn_quest.h"
#include "features/cdn/cdn_redirect.h"
#include "features/combat/content_switch.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "hook/openxr_users.h"
#include "log/log.h"
#include "menu/evr_settings.h"
#include "platform/platform.h"

namespace evr::quest::settingspage {
namespace {

namespace S = evr::settings;
using u64 = std::uint64_t;
using u32 = std::uint32_t;
using std::memory_order_relaxed;

std::atomic<bool> g_on{false};
std::string g_file, g_device;  // written by Prepare only
std::mutex g_mutex;            // g_picks, g_can, g_page; never held over a call into the game
S::Picks g_picks;
S::Can g_can;                  // as it was when the page was made
bool g_page = false;           // the page is made
std::mutex g_fileMutex;

S::Picks Picked() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_picks;
}

void Save() {  // off the game's thread: the write waits for the storage
    try {
        std::thread([] {
            std::lock_guard<std::mutex> lock(g_fileMutex);
            if (!evr::WriteFileAtomic(g_file, S::WritePicks(Picked(), evr::ReadFile(g_file)))) log::Log("settingspage: %s could not be written", S::kFile);
        }).detach();
    } catch (const std::exception&) {
        log::Log("settingspage: not saved: no thread");
    }
}

// ---- libr15 ----

const Pin kLoadPin{"_ZNK10NRadEngine8NRadGame16CR15UISettingsCS20LoadSettingsFromJsonERNS0_18SR15UISettingsDataERKNS_5CJsonE", 0x1f8ca4c, {0xa9ba6ffc, 0xa90167fa}};
const Pin kUpdatePin{"_ZN10NRadEngine8NRadGame16CR15UISettingsCS14UpdateFromJsonENS_18SCompactPoolHandleERKNS_5CJsonE", 0x1f920e0, {0xa9ba6ffc, 0xa90167fa}};
const Pin kEmitPin{"_ZN10NRadEngine8NRadGame16CR15UISettingsCS23EmitOnUISettingsChangedENS_18SCompactPoolHandleEyy", 0x1f90c14, {0xd101c3ff, 0xf90013fa}};
const Pin kFindPin{"_ZNK10NRadEngine8NRadGame16CR15UISettingsCS17FindElementByPathENS_18SCompactPoolHandleEPKcRyS5_", 0x1f91c88, {0xa9bb6bfb, 0xa90163f9}};
const Pin kValuePin{"_ZNK10NRadEngine8NRadGame16CR15UISettingsCS19StringArrayCurValueENS_18SCompactPoolHandleEyy", 0x1f92d78, {0xa9bd5bf7, 0xa90153f5}};
const Pin kJsonNewPin{"_ZN10NRadEngine5CJsonC1Ev", 0xfa2250, {0xa9007c1f, 0xd65f03c0}};
const Pin kJsonEndPin{"_ZN10NRadEngine5CJsonD1Ev", 0xfa2258, {0xa9bf7bf3, 0xaa0003f3}};
const Pin kDecodePin{"_ZN10NRadEngine5CJson10DecodeFromEPKcy", 0xfa7e8c, {0xd10543ff, 0xa91163fc}};
const Pin kAppendPin{"_ZN10NRadEngine5CJson11AppendArrayERKS0_PKcS4_", 0xfa7620, {0xf81c0ffc, 0xa9015bf7}};
const Pin kCountPin{"_ZNK10NRadEngine5CJson5CountEPKc", 0xfa0d4c, {0xf81d0ff6, 0xa90153f5}};
const Pin kTextPin{"_ZNK10NRadEngine5CJson7TStringEPKcS2_j", 0xfa2e7c, {0xa9bc63fc, 0xa9015bf7}};
const Pin kCheckPin{"_ZN10NRadEngine7CEngine14CheckForResizeEv", 0x2ac0f9c, {0xd10143ff, 0xf9000bf8}};
const Pin kResizePin{"_ZN10NRadEngine7CEngine6ResizeEjjNS_11EWindowModeE", 0x2ac093c, {0x6dbc23e9, 0xf9000bf6}};
const Pin kSetSizePin{"_ZN10NRadEngine3CVR17SetRTSizeOverrideENS_9C2iVectorE", 0x1a739c4, {0x9000e988, 0xf901f500}};
const Pin kGetOverridePin{"_ZN10NRadEngine3CVR14RTSizeOverrideEv", 0x1a739b8, {0x9000e988, 0xf941f500}};
const Pin kGetSizePin{"_ZN10NRadEngine3CVR6RTSizeEv", 0x1a70964, {0xf000e988, 0xf941f100}};
const Pin kVrOnPin{"_ZN10NRadEngine3CVR11InitializedEv", 0x1a70b64, {0xf000e988, 0xf941fd08}};
const Pin kVrDrawsPin{"_ZN10NRadEngine3CVR19GraphicsInitializedEv", 0x1a71420, {0xd000e988, 0x394d8100}};
const Pin kVrLostPin{"_ZN10NRadEngine3CVR11DisplayLostEv", 0x1a73460, {0x9000e988, 0xb9438900}};

struct Json {  // CJson: a json_t* and its cache
    alignas(16) unsigned char bytes[64] = {};
};
struct {
    u64 (*load)(void*, void*, void*) = nullptr;
    u64 (*update)(void*, u64, void*) = nullptr;
    u64 (*emit)(void*, u64, u64, u64) = nullptr;
    u32 (*find)(const void*, u64, const char*, u64*, u64*) = nullptr;
    u64 (*value)(const void*, u64, u64, u64) = nullptr;
    void (*jsonNew)(void*) = nullptr;
    void (*jsonEnd)(void*) = nullptr;
    u32 (*decode)(void*, const char*, u64) = nullptr;
    void (*append)(void*, const void*, const char*, const char*) = nullptr;
    u64 (*count)(const void*, const char*) = nullptr;
    const char* (*text)(const void*, const char*, const char*, u32) = nullptr;
    u32 (*check)(void*) = nullptr;
    u32 (*resize)(void*, u32, u32, u32) = nullptr;
    void (*setSize)(S::Size) = nullptr;  // C2iVector: two ints in one register
    S::Size (*override)() = nullptr;
    S::Size (*size)() = nullptr;
    u32 (*vrOn)() = nullptr;
    u32 (*vrDraws)() = nullptr;
    u32 (*vrLost)() = nullptr;
} g_game;
u64 g_bias = 0;

template <class F>
bool Get(FindFn find, const Pin& pin, F* out) {
    void* p = find(pin);
    if (p == nullptr) log::Log("settingspage: %s is not where it should be", pin.symbol);
    *out = reinterpret_cast<F>(p);
    return p != nullptr;
}

/// The game calls its own function through an import slot: ours goes in there, if the game's own is still in it.
bool Swap(const Pin& pin, void* ours, void* theirs) {
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", pin.symbol, ours, &before);
    if (r.ok && before == theirs) return true;
    if (r.ok) hook::UnhookImport("libr15.so", pin.symbol);
    log::Log("settingspage: %s not hooked: %s", pin.symbol, r.ok ? "someone else has it" : r.reason.c_str());
    return false;
}

// ---- texture resolution ----
// The engine has a size of its own for tests (CVR::SetRTSizeOverride) that wins over the headset's. After a change its picture
// buffers are made again (CEngine::Resize), on the render thread where the engine looks for a new window size anyway, and not
// while textures are being uploaded.

constexpr u64 kUploadLock = 0x379b780, kUploadCount = 0x379b400;
struct Word {
    u64 at;
    u32 code;
};
constexpr Word kUploadCode[] = {{0x1888ad4, 0xf000f895}, {0x1888ad8, 0x911e02b5}, {0x1888b34, 0xf000f896}, {0x1888b38, 0xf94202c8}};
constexpr u64 kWindowW = 0x16cb8, kWindowH = 0x16cbc, kWindowMode = 0x16d38, kEngineReady = 0x16ed4;
constexpr std::int64_t kSettleMs = 700;  // the player steps through the levels: one resize, for the last

std::atomic<bool> g_resize{false};       // the picked level is not on the screen yet
std::atomic<int> g_level{-1};            // the picked level
std::atomic<std::int64_t> g_pickedAt{0};
std::atomic<const S::Sizes*> g_sizes{nullptr};
int g_built = -1;                        // the level the buffers were made for, -1: the headset's own size (render thread)

std::int64_t NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

S::Size SizeOf(int level) { return level < 0 ? S::Size{} : (*g_sizes.load())[static_cast<std::size_t>(level)]; }

void ResizeNow(void* engine) {
    if (NowMs() - g_pickedAt.load(memory_order_relaxed) < kSettleMs) return;
    const auto* e = static_cast<const unsigned char*>(engine);
    u64 uploads = 1;
    u32 lock = 1;
    if ((e[kEngineReady] & 1) == 0 || g_game.vrOn() == 0 || g_game.vrDraws() == 0 || g_game.vrLost() != 0 ||
        !guard::TryRead(g_bias + kUploadCount, &uploads, sizeof uploads) || !guard::TryRead(g_bias + kUploadLock, &lock, sizeof lock) ||
        uploads != 0 || lock != 0)
        return;  // at the next frame
    u32 w = 0, h = 0, mode = 0;
    std::memcpy(&w, e + kWindowW, 4);
    std::memcpy(&h, e + kWindowH, 4);
    std::memcpy(&mode, e + kWindowMode, 4);
    g_resize.store(false);  // before the level is read: a pick from here on asks again
    const int level = g_level.load();
    if (level == g_built) return;
    if (w == 0 || h == 0 || w > 8192 || h > 8192 || mode > 16) return log::Log("settingspage: resolution not changed now: window %u x %u, mode %u", w, h, mode);
    const S::Size size = SizeOf(level);
    g_game.setSize(size);
    const u32 error = g_game.resize(engine, w, h, mode);
    if (error == 0) {
        g_built = level;
        return log::Log("settingspage: resolution %s: %d x %d for each eye", S::kLevels[static_cast<std::size_t>(level)], size.w, size.h);
    }
    g_game.setSize(SizeOf(g_built));
    const u32 back = g_game.resize(engine, w, h, mode);
    log::Log("settingspage: the game could not make %d x %d (%u); back to the size before (%u)", size.w, size.h, error, back);
    {
        std::lock_guard<std::mutex> lock2(g_mutex);
        if (g_picks.resolution == level) g_picks.resolution = g_built;
    }
    Save();
}

u32 DCheck(void* engine) {
    const u32 r = g_game.check(engine);
    if (g_resize.load(memory_order_relaxed)) ResizeNow(engine);
    return r;
}

bool InstallResolution(FindFn find) {
    const S::Sizes* sizes = S::SizesFor(g_device);
    if (sizes == nullptr) return log::Log("settingspage: no resolution option: no sizes known for \"%s\"", g_device.c_str()), false;
    if (!Get(find, kCheckPin, &g_game.check) || !Get(find, kResizePin, &g_game.resize) || !Get(find, kSetSizePin, &g_game.setSize) ||
        !Get(find, kGetOverridePin, &g_game.override) || !Get(find, kGetSizePin, &g_game.size) || !Get(find, kVrOnPin, &g_game.vrOn) ||
        !Get(find, kVrDrawsPin, &g_game.vrDraws) || !Get(find, kVrLostPin, &g_game.vrLost))
        return false;
    for (const Word& w : kUploadCode)
        if (u32 is = 0; !guard::TryRead(g_bias + w.at, &is, 4) || is != w.code) return log::Log("settingspage: the upload code differs"), false;
    if (!(g_game.override() == S::Size{})) return log::Log("settingspage: someone else sets the resolution"), false;
    g_sizes.store(sizes);
    const int level = Picked().resolution;
    if (level < 0) return true;
    g_level.store(level);
    const bool early = g_game.vrOn() == 0;
    g_game.setSize(SizeOf(level));
    if (early && g_game.vrOn() == 0) g_built = level;  // VR starts with it
    else g_resize.store(true);
    log::Log("settingspage: resolution %s from the start%s", S::kLevels[static_cast<std::size_t>(level)], early ? "" : " (VR runs already: at the first quiet frame)");
    return true;
}

/// EchoCombat's own Texture Resolution wants this slot too, and turns itself off when it finds someone in it. So ours goes in
/// after it and calls it. Both can live: CVR::SetRTSizeOverride wins over EchoCombat's size, and without a pick it is not set.
void HookResize() {
    if (g_sizes.load() == nullptr) return;
    void* const stock = reinterpret_cast<void*>(g_game.check);
    void* before = nullptr;
    // g_game.check stays the game's own until the slot has told who was there: a frame in between calls that one
    const hook::Result r = hook::HookImport("libr15.so", kCheckPin.symbol, reinterpret_cast<void*>(&DCheck), &before);
    if (!r.ok || before == nullptr) return log::Log("settingspage: resolution picks wait for the next start: %s", r.reason.c_str());
    if (before != reinterpret_cast<void*>(&DCheck)) g_game.check = reinterpret_cast<u32 (*)(void*)>(before);
    log::Log("settingspage: resolution picks work live%s", before == stock ? "" : ", in front of EchoCombat's own");
}

// ---- refresh rate ----
// Everyone who sets the rate (the game's request for the highest one, our VrApi library, EchoCombat's per-place rates) gets
// OpenXR's function from xrGetInstanceProcAddr. They get this one instead, and with a pick every request becomes the pick.

using ProcFn = std::int32_t (*)(u64, const char*, void**);
using RequestFn = std::int32_t (*)(u64, float);
using RatesFn = std::int32_t (*)(u64, u32, u32*, float*);
using NewSessionFn = std::int32_t (*)(u64, const void*, u64*);
using EndSessionFn = std::int32_t (*)(u64);

std::atomic<ProcFn> g_proc{nullptr};
std::atomic<RequestFn> g_request{nullptr};
std::atomic<RatesFn> g_rates{nullptr};
std::atomic<NewSessionFn> g_newSession{nullptr};
std::atomic<EndSessionFn> g_endSession{nullptr};
std::atomic<u64> g_session{0};
std::atomic<float> g_rate{0.f};   // the pick, as the headset reports it; 0: whatever is asked for
std::atomic<float> g_asked{0.f};  // the last rate anyone asked for; 0 is OpenXR's "no preference"

std::vector<float> Rates() {
    const RatesFn rates = g_rates.load();
    const u64 session = g_session.load();
    u32 n = 0;
    if (rates == nullptr || g_request.load() == nullptr || session == 0 || rates(session, 0, &n, nullptr) < 0 || n == 0 || n > 64) return {};
    std::vector<float> out(n);
    if (rates(session, n, &n, out.data()) < 0) return {};
    out.resize(std::min<std::size_t>(n, out.size()));
    return out;
}

void ApplyRate(bool sayAutomatic) {
    const int hz = Picked().refreshRate;
    const float before = g_rate.load(), rate = S::RateFor(hz, Rates());
    g_rate.store(rate);
    const RequestFn request = g_request.load();
    const u64 session = g_session.load();
    if (request == nullptr || session == 0 || (rate <= 0.f && !(sayAutomatic && before > 0.f))) return;
    const std::int32_t r = request(session, rate > 0.f ? rate : g_asked.load());
    if (rate > 0.f) log::Log("settingspage: refresh rate %.0f Hz (%d)", static_cast<double>(rate), r);
    else log::Log("settingspage: refresh rate automatic again (%d)", r);
}

std::int32_t DRequest(u64 session, float rate) {
    g_asked.store(rate, memory_order_relaxed);
    const float pick = g_rate.load(memory_order_relaxed);
    return g_request.load()(session, pick > 0.f ? pick : rate);
}
std::int32_t DProc(u64 instance, const char* name, void** out) {
    const std::int32_t r = g_proc.load()(instance, name, out);
    if (r < 0 || name == nullptr || out == nullptr || *out == nullptr) return r;
    if (std::strcmp(name, "xrRequestDisplayRefreshRateFB") == 0 && *out != reinterpret_cast<void*>(&DRequest)) {
        g_request.store(reinterpret_cast<RequestFn>(*out));
        *out = reinterpret_cast<void*>(&DRequest);
    } else if (std::strcmp(name, "xrEnumerateDisplayRefreshRatesFB") == 0) {
        g_rates.store(reinterpret_cast<RatesFn>(*out));
    } else {
        arena::SeeFunction(name, out);
    }
    return r;
}
std::int32_t DNewSession(u64 instance, const void* info, u64* session) {
    const std::int32_t r = g_newSession.load()(instance, info, session);
    if (r >= 0 && session != nullptr) {
        g_session.store(*session);
        arena::SetSession(*session);
        ApplyRate(false);
    }
    return r;
}
std::int32_t DEndSession(u64 session) {
    if (g_session.load() == session) {
        g_session.store(0);
        arena::SetSession(0);
    }
    return g_endSession.load()(session);
}

// ---- hands ----
// Between the game and the VrApi library, whichever it is: the game asks for the left controller and gets the right one's.

using InputFn = std::int32_t (*)(void*, u32, void*);
using TrackingFn = std::int32_t (*)(void*, u32, double, void*);
using HapticFn = std::int32_t (*)(void*, u32, const void*);
constexpr std::size_t kButtons = 0x10, kTouches = 0x2c, kStateSize = 72;  // ovrInputStateTrackedRemote
constexpr std::size_t kOrientation = 8;                                  // ovrTracking: status, then the pose

std::atomic<int> g_hands{0};
std::atomic<InputFn> g_input{nullptr};
std::atomic<TrackingFn> g_tracking{nullptr};
std::atomic<HapticFn> g_haptic{nullptr};
bool g_handsHooked = false, g_libraryTurnsPalms = false;

bool SidesSwapped() { return g_hands.load(memory_order_relaxed) == static_cast<int>(S::Hands::kSides); }

std::int32_t DInput(void* vr, u32 device, void* state) {
    const InputFn input = g_input.load(memory_order_relaxed);
    const u32 other = S::OtherHand(device);
    if (!SidesSwapped() || other == device || state == nullptr) return input(vr, device, state);
    const std::int32_t r = input(vr, other, state);
    if (r != 0) return r;
    auto* s = static_cast<unsigned char*>(state);
    u32 buttons = 0, touches = 0;
    std::memcpy(&buttons, s + kButtons, 4);
    std::memcpy(&touches, s + kTouches, 4);
    buttons = S::MirrorButtons(buttons) & ~S::vrapi::kMenu;
    touches = S::MirrorTouches(touches);
    if (device == S::vrapi::kLeft) {  // the menu button is on one controller only, and the game looks for it on the left
        alignas(8) unsigned char own[kStateSize * 2] = {};
        u32 mine = 0;
        std::memcpy(own, s, 4);  // the controller type
        if (input(vr, device, own) == 0) std::memcpy(&mine, own + kButtons, 4);
        buttons |= mine & S::vrapi::kMenu;
    }
    std::memcpy(s + kButtons, &buttons, 4);
    std::memcpy(s + kTouches, &touches, 4);
    return r;
}
std::int32_t DTracking(void* vr, u32 device, double when, void* out) {
    const std::int32_t r = g_tracking.load(memory_order_relaxed)(vr, SidesSwapped() ? S::OtherHand(device) : device, when, out);
    if (r != 0 || out == nullptr || g_hands.load(memory_order_relaxed) != static_cast<int>(S::Hands::kPalms) || S::OtherHand(device) == device) return r;
    float q[4];
    std::memcpy(q, static_cast<unsigned char*>(out) + kOrientation, sizeof q);
    S::TurnPalm(q);
    std::memcpy(static_cast<unsigned char*>(out) + kOrientation, q, sizeof q);
    return r;
}
std::int32_t DHaptic(void* vr, u32 device, const void* buffer) {
    return g_haptic.load(memory_order_relaxed)(vr, SidesSwapped() ? S::OtherHand(device) : device, buffer);
}

S::Hands HandsNow(const S::Picks& p) { return p.hands >= 0 ? static_cast<S::Hands>(p.hands) : S::DefaultHands(g_device, g_libraryTurnsPalms); }

template <class F>
bool HookVrapiCall(FindFn find, const char* name, F ours, std::atomic<F>* theirs) {
    theirs->store(reinterpret_cast<F>(find(Pin{name, 0, {0, 0}})));  // before the slot changes: the game may be calling
    void* before = nullptr;
    if (theirs->load() == nullptr) return log::Log("settingspage: no %s", name), false;
    const hook::Result r = hook::HookImport("libr15.so", name, reinterpret_cast<void*>(ours), &before);
    if (!r.ok) return log::Log("settingspage: %s not hooked: %s", name, r.reason.c_str()), false;
    theirs->store(reinterpret_cast<F>(before));
    return true;
}

bool InstallHands(FindFn find) {
    g_hands.store(static_cast<int>(HandsNow(Picked())));
    if (HookVrapiCall(find, "vrapi_GetCurrentInputState", &DInput, &g_input) && HookVrapiCall(find, "vrapi_GetInputTrackingState", &DTracking, &g_tracking) &&
        HookVrapiCall(find, "vrapi_SetHapticVibrationBuffer", &DHaptic, &g_haptic)) {
        if (g_hands.load() != 0) log::Log("settingspage: hands: %s", S::kHandsShown[static_cast<std::size_t>(g_hands.load())]);
        return true;
    }
    g_hands.store(0);  // those that went in pass every call on
    return false;
}

// ---- the page ----

std::vector<S::Row> RowsNow() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_page) return {};
    S::Can can = g_can;
    can.handsNow = HandsNow(g_picks);
    return S::Rows(g_picks, can);
}

void AddPage(void* json) {
    const u64 n = g_game.count(json, "pages");
    if (n < 2 || n > 64) return log::Log("settingspage: a settings file with %llu pages: not the menu's", static_cast<unsigned long long>(n));
    std::vector<std::string> names;
    for (u64 i = 0; i < n; ++i) {
        const char* name = g_game.text(json, ("pages[" + std::to_string(i) + "]|name").c_str(), "", 0);
        names.push_back(name == nullptr ? "" : name);
    }
    if (!S::IsMenu(names)) return log::Log("settingspage: a settings file with %llu pages, the first \"%s\": not the menu's", static_cast<unsigned long long>(n), names[0].c_str());
    if (std::vector<S::Row> have = RowsNow(); have.empty()) {
        S::Can can;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            can = g_can;
        }
        if (can.sizes != nullptr) can.now = g_game.size();
        can.rates = Rates();
        std::lock_guard<std::mutex> lock(g_mutex);
        g_can = can;
        g_page = true;
    }
    const std::vector<S::Row> rows = RowsNow();
    if (rows.empty()) return log::Log("settingspage: no page: nothing on it would work here");
    const std::string text = S::PageJson(rows);
    Json ours;
    g_game.jsonNew(&ours);
    g_game.decode(&ours, text.c_str(), text.size());
    if (g_game.count(&ours, "pages") == 1) g_game.append(json, &ours, "pages", "pages");
    g_game.jsonEnd(&ours);
    std::string list;
    for (const S::Row& r : rows) list += std::string(list.empty() ? "" : ", ") + r.name + " = " + r.values[static_cast<std::size_t>(r.shown)];
    log::Log("settingspage: page %s: %s", g_game.count(json, "pages") == n + 1 ? "added" : "NOT added", list.c_str());
}

/// Puts what is picked into our rows of one settings component. The game keeps the parsed page and gives every menu a copy of it,
/// with the values from when it was read.
void ShowPicks(void* self, u64 handle) {
    for (const S::Row& row : RowsNow()) {
        u64 page = 0, index = 0;
        if (g_game.find(self, handle, row.path, &page, &index) == 0) continue;
        const u64 is = g_game.value(self, handle, page, index), want = static_cast<u64>(row.shown);
        if (is == want) continue;
        // as StringArrayCurValue walks it
        u64 map = 0, pool = 0, pages = 0, list = 0, element = 0, now = 0;
        std::uint16_t slot = 0;
        char path[64] = {};
        const u64 at = reinterpret_cast<u64>(self);
        const bool there = guard::TryRead(at + 0xd0, &map, 8) && guard::TryRead(map + (handle & 0xffff) * 4, &slot, 2) && guard::TryRead(at + 0x100, &pool, 8) &&
                           guard::TryRead(pool + slot * u64{0x78} + 0x18, &pages, 8) && guard::TryRead(pages + (page << 7), &list, 8) &&
                           guard::TryRead(list + index * 8, &element, 8) && guard::TryRead(element + 8, path, sizeof path) &&
                           guard::TryRead(element + 0xd8, &now, 8) && std::strncmp(path, row.path, sizeof path) == 0 && now == is;
        if (there) std::memcpy(reinterpret_cast<void*>(element + 0xd8), &want, 8);
        static std::atomic<bool> said{false};
        if ((!there || g_game.value(self, handle, page, index) != want) && !said.exchange(true)) log::Log("settingspage: the menu shows an old value for %s", row.name);
    }
}

void Apply(S::Option option, const S::Picks& p) {
    switch (option) {
        case S::Option::kResolution:
            cdn::ServeEmpty("eyecap.off");
            g_level.store(p.resolution);
            g_pickedAt.store(NowMs());
            g_resize.store(true);
            break;
        case S::Option::kRefreshRate: ApplyRate(true); break;
        case S::Option::kHands: g_hands.store(p.hands); break;
        case S::Option::kRemoveCombat: cdn::UseContent(cdn::kCombatLobby, !p.removeCombat); break;
        case S::Option::kRemoveEffects: break;  // read at the next start, by Prepare
    }
}

void Changed(void* self, u64 handle, u64 page, u64 index) {
    for (const S::Row& row : RowsNow()) {
        u64 p = 0, i = 0;
        if (g_game.find(self, handle, row.path, &p, &i) == 0 || p != page || i != index) continue;
        const u64 value = g_game.value(self, handle, p, i);
        S::Picks picks;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (value == static_cast<u64>(row.shown) || !S::Pick(row, value, &g_picks)) return;
            picks = g_picks;
        }
        log::Log("settingspage: %s = %s", row.name, row.values[value].c_str());
        Apply(row.option, picks);
        return Save();
    }
}

template <class F>
void Safely(F&& f) {  // out of memory in here must not end the game
    try {
        f();
    } catch (const std::exception&) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) log::Log("settingspage: out of memory");
    }
}

u64 DLoad(void* self, void* data, void* json) {
    Safely([&] { AddPage(json); });
    return g_game.load(self, data, json);
}
u64 DUpdate(void* self, u64 handle, void* json) {
    Safely([&] { ShowPicks(self, handle); });
    return g_game.update(self, handle, json);
}
u64 DEmit(void* self, u64 handle, u64 page, u64 index) {
    const bool reset = page == ~u64{0};  // "reset" puts the page's first values back; ours stay what the player picked
    if (reset) Safely([&] { ShowPicks(self, handle); });
    const u64 r = g_game.emit(self, handle, page, index);
    if (!reset) Safely([&] { Changed(self, handle, page, index); });
    return r;
}

bool InstallPage(FindFn find) {
    return Get(find, kLoadPin, &g_game.load) && Get(find, kUpdatePin, &g_game.update) && Get(find, kEmitPin, &g_game.emit) && Get(find, kFindPin, &g_game.find) &&
           Get(find, kValuePin, &g_game.value) && Get(find, kJsonNewPin, &g_game.jsonNew) && Get(find, kJsonEndPin, &g_game.jsonEnd) &&
           Get(find, kDecodePin, &g_game.decode) && Get(find, kAppendPin, &g_game.append) && Get(find, kCountPin, &g_game.count) &&
           Get(find, kTextPin, &g_game.text) && Swap(kEmitPin, reinterpret_cast<void*>(&DEmit), reinterpret_cast<void*>(g_game.emit)) &&
           Swap(kUpdatePin, reinterpret_cast<void*>(&DUpdate), reinterpret_cast<void*>(g_game.update)) &&
           Swap(kLoadPin, reinterpret_cast<void*>(&DLoad), reinterpret_cast<void*>(g_game.load));  // last: no page without the other two
}

void* g_libr15 = nullptr;
void* InLibr15(const Pin& pin) {
    void* p = dlsym(g_libr15, pin.symbol);
    if (pin.at == 0 || p == nullptr) return p;  // an import: of whichever VrApi library
    u32 code[2] = {};
    return reinterpret_cast<u64>(p) == g_bias + pin.at && guard::TryRead(g_bias + pin.at, code, sizeof code) && std::memcmp(code, pin.code, sizeof code) == 0 ? p : nullptr;
}

}  // namespace

void SetDeviceForTests(const char* device) { g_device = device; }

void Prepare(const std::string& root) {
    if (!switches::Decide(root, "settingspage").stageB) return log::Log("settingspage: off (evr-off-settingspage or evr-look-settingspage)");
    if (g_device.empty()) {
        char device[PROP_VALUE_MAX] = "";
        __system_property_get("ro.product.device", device);
        g_device = device;
    }
    g_file = root + "/" + S::kFile;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_picks = S::ParsePicks(evr::ReadFile(g_file));
        g_can.combat = switches::Decide(root, "cdn").stageB && combat::Wanted(root, "combat");
    }
    const S::Picks p = Picked();
    if (p.resolution >= 0) cdn::ServeEmpty("eyecap.off");  // EchoCombat would draw smaller again what is larger than stock
    if (p.removeEffects) cdn::HideEffects();
    log::Log("settingspage: on; %s, resolution %s, refresh rate %s, lobby combat %s, combat's particle effects %s", g_device.c_str(), p.resolution < 0 ? "not picked" : S::kLevels[static_cast<std::size_t>(p.resolution)],
             p.refreshRate == 0 ? "automatic" : std::to_string(p.refreshRate).c_str(), p.removeCombat ? "removed" : "kept", p.removeEffects ? "removed" : "kept");
    g_on.store(true);
}

void HookVrapi() {
    if (!g_on.load() && !arena::WantsOpenXr()) return;
    void* xr = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    if (xr == nullptr) return log::Log("settingspage: no refresh rates: no OpenXR loader in this process");
    HookVrapiWith(dlsym(xr, "xrGetInstanceProcAddr"), dlsym(xr, "xrCreateSession"), dlsym(xr, "xrDestroySession"), hook::VrapiLibraries());
}

void HookVrapiWith(void* proc, void* newSession, void* endSession, const std::vector<std::string>& libraries) {
    g_proc.store(reinterpret_cast<ProcFn>(proc));
    g_newSession.store(reinterpret_cast<NewSessionFn>(newSession));
    g_endSession.store(reinterpret_cast<EndSessionFn>(endSession));
    if (proc == nullptr || newSession == nullptr || endSession == nullptr) return log::Log("settingspage: no refresh rates: the OpenXR loader lacks a function");
    for (const std::string& lib : libraries) {
        void* before = nullptr;
        if (!hook::HookImport(lib.c_str(), "xrDestroySession", reinterpret_cast<void*>(&DEndSession), &before).ok ||
            !hook::HookImport(lib.c_str(), "xrCreateSession", reinterpret_cast<void*>(&DNewSession), &before).ok ||
            !hook::HookImport(lib.c_str(), "xrGetInstanceProcAddr", reinterpret_cast<void*>(&DProc), &before).ok)
            continue;  // what went in passes the calls on
        log::Log("settingspage: refresh rate requests of %s go through here", lib.substr(lib.rfind('/') + 1).c_str());
        // 10 MB to read, so only where the answer matters: S::DefaultHands
        if (g_device == "monterey" && Picked().hands < 0) g_libraryTurnsPalms = evr::ReadFile(lib).find("debug.echoquestcombat.handrot") != std::string::npos;
    }
}

void InstallWith(FindFn find, std::uint64_t bias) {
    if (!g_on.load()) return;
    g_bias = bias;
    const bool resolution = InstallResolution(find);
    g_handsHooked = InstallHands(find);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_can.sizes = resolution ? g_sizes.load() : nullptr;
        g_can.hands = g_handsHooked;
    }
    const bool page = InstallPage(find);
    log::Log("settingspage: page %s, resolution %s, hands %s", page ? "ready" : "OFF", resolution ? "ready" : "off", g_handsHooked ? "ready" : "off");
}

void StartIsGood() {
    if (g_on.load()) HookResize();
}

void Install(void* libr15, std::uint64_t bias) {
    g_libr15 = libr15;
    InstallWith(&InLibr15, bias);
}

}  // namespace evr::quest::settingspage
