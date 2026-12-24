// settingspage_quest.cpp with a stand-in game: a settings component laid out as CR15UISettingsCS keeps its rows, its functions,
// an engine, two controllers, OpenXR. The import slots are a map: HookImport is the test's own.
#include <dlfcn.h>
#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <vector>

#include "features/arena/arena_quest.h"
#include "features/cdn/cdn_quest.h"
#include "features/cdn/cdn_redirect.h"
#include "features/settingspage/settingspage_quest.h"
#include "features/social/social_token.h"
#include "hook/import_hook.h"
#include "hook/openxr_users.h"
#include "menu/evr_settings.h"
#include "platform/platform.h"

using namespace evr::quest;
using Json = nlohmann::json;
using u64 = std::uint64_t;
using u32 = std::uint32_t;

// ---- stand-ins for the rest of the runtime ----
namespace {
std::mutex g_filesMutex;
std::map<std::string, std::string> g_files;
std::map<std::string, void*> g_slots, g_stock;
std::map<std::string, bool> g_content;
std::string g_empty, g_root;
bool g_hidden = false;
std::vector<std::string> g_seen;
std::uint64_t g_arenaSession = 0;
}  // namespace
namespace evr {
std::string ReadFile(const std::string& p) {
    std::lock_guard<std::mutex> l(g_filesMutex);
    return g_files[p];
}
bool WriteFileAtomic(const std::string& p, const std::string& b) {
    std::lock_guard<std::mutex> l(g_filesMutex);
    g_files[p] = b;
    return true;
}
namespace quest::social {
std::string GameConfigPathFromRoot(const std::string&) { return "/none"; }
}  // namespace quest::social
namespace quest::cdn {
void UseContent(const char* id, bool use) { g_content[id] = use; }
void ServeEmpty(const char* name) { g_empty = name; }
void HideEffects() { g_hidden = true; }
}  // namespace quest::cdn
namespace quest::arena {
bool WantsOpenXr() { return false; }
void SeeFunction(const char* name, void**) { g_seen.push_back(name); }
void SetSession(std::uint64_t s) { g_arenaSession = s; }
}  // namespace quest::arena
namespace quest::hook {
Result HookImport(const char*, const char* symbol, void* to, void** before) {
    if (g_stock.count(symbol) == 0) return {false, "no such slot"};
    void*& slot = g_slots.emplace(symbol, g_stock[symbol]).first->second;
    *before = slot;
    slot = to;
    return {true, ""};
}
Result UnhookImport(const char*, const char* symbol) { return g_slots.erase(symbol), Result{true, ""}; }
}  // namespace quest::hook
}  // namespace evr

namespace {

// ---- the game's menu ----
struct Element {
    u64 vtable;
    char path[0x88];
    u64 id, type, pad[7], index;
};
static_assert(offsetof(Element, index) == 0xd8);
struct Page {
    Element** rows;
    u64 pad[5], count, pad2[9];
};
static_assert(sizeof(Page) == 128);
struct Component {  // one CR15UISettingsCS with one component in slot 3
    unsigned char bytes[0x200] = {};
    std::uint16_t map[64] = {};
    unsigned char pool[0x78 * 4] = {};
    std::vector<Page> pages;
    std::vector<std::vector<Element*>> rows;
    std::vector<std::size_t> sizes;
    explicit Component(const Json& j) {
        for (const auto& p : j["pages"]) {
            rows.emplace_back();
            for (const auto& r : p.value("rows", Json::array())) {
                auto* e = new Element{};
                std::strncpy(e->path, r["path"].get<std::string>().c_str(), 63);
                e->index = r.value("idx", 0);
                rows.back().push_back(e);
            }
        }
        for (auto& r : rows) pages.push_back(Page{r.data(), {}, r.size(), {}});
        map[2 * 5] = 3;  // handle 5
        const void* m = map;
        const void* po = pool;
        const void* pa = pages.data();
        std::memcpy(bytes + 0xd0, &m, 8);
        std::memcpy(bytes + 0x100, &po, 8);
        std::memcpy(pool + 3 * 0x78 + 0x18, &pa, 8);
    }
    u64& Value(const char* path) {
        for (auto& p : rows)
            for (Element* e : p)
                if (std::strcmp(e->path, path) == 0) return e->index;
        static u64 none;
        ADD_FAILURE() << path;
        return none = ~0ull;
    }
};
Component* g_component = nullptr;
int g_loads = 0, g_updates = 0, g_emits = 0;
constexpr u64 kHandle = 0x70005;

u64 Load(void*, void* data, void* json) { return ++g_loads, *static_cast<Json*>(data) = **static_cast<Json**>(json), 77; }
u64 Update(void*, u64, void*) { return ++g_updates; }
u64 Emit(void*, u64, u64, u64) { return ++g_emits; }
u32 Find(const void*, u64 handle, const char* path, u64* page, u64* index) {
    EXPECT_EQ(handle, kHandle);
    for (std::size_t p = 0; p < g_component->rows.size(); ++p)
        for (std::size_t i = 0; i < g_component->rows[p].size(); ++i)
            if (std::strcmp(g_component->rows[p][i]->path, path) == 0) return *page = p, *index = i, 1;
    return 0;
}
u64 Value(const void*, u64, u64 page, u64 index) { return g_component->rows[page][index]->index; }
void JsonNew(void* j) { *static_cast<Json**>(j) = nullptr; }
void JsonEnd(void* j) { delete *static_cast<Json**>(j); }
u32 Decode(void* j, const char* text, u64 n) { return *static_cast<Json**>(j) = new Json(Json::parse(std::string(text, n))), 0; }
void Append(void* to, const void* from, const char* a, const char* b) {
    for (const auto& x : (**static_cast<Json* const*>(from))[b]) (**static_cast<Json**>(to))[a].push_back(x);
}
u64 Count(const void* j, const char* key) { return (**static_cast<Json* const*>(j))[key].size(); }
const char* Text(const void* j, const char* path, const char* none, u32) {
    static std::string s;
    const Json& pages = (**static_cast<Json* const*>(j))["pages"];
    // as CJson::PopulateCache: an index is "[0]" right after the name; any other form finds nothing
    unsigned i = 0;
    int end = 0;
    if (std::sscanf(path, "pages[%u]|name%n", &i, &end) != 1 || end == 0 || path[end] != 0 || i >= pages.size()) return none;
    s = pages[i].value("name", none);
    return s.c_str();
}

// ---- the engine: a block of memory as libr15's data ----
unsigned char* g_lib = nullptr;
std::vector<unsigned char> g_engine(0x17000, 0);
u32 g_vrOn = 0, g_draws = 1, g_lost = 0, g_error = 0;
int g_checks = 0;
std::vector<std::pair<int, int>> g_resizes;
evr::settings::Size* Override() { return reinterpret_cast<evr::settings::Size*>(g_lib + 0x37a33e8); }
u32 CheckForResize(void*) { return ++g_checks, 5; }
u32 Resize(void*, u32 w, u32 h, u32 mode) {
    EXPECT_TRUE(w == 100 && h == 50 && mode == 1);
    g_resizes.push_back({Override()->w, Override()->h});
    return g_resizes.size() == 1 ? g_error : 0;
}
void SetSize(evr::settings::Size s) { *Override() = s; }
evr::settings::Size GetOverride() { return *Override(); }
evr::settings::Size GetSize() { return {1680, 1760}; }
u32 VrOn() { return g_vrOn; }
u32 Draws() { return g_draws; }
u32 Lost() { return g_lost; }

// ---- the controllers ----
std::vector<u32> g_buzzed;
std::int32_t Input(void*, u32 device, void* out) {
    auto* s = static_cast<unsigned char*>(out);
    const bool left = device == 0x20000002;
    const u32 buttons = left ? 0x100 | 0x00100000 : 0x2 | 0x4, touches = left ? 0x1000 | 0x4 : 0x800;
    const float stick = left ? -1.f : 1.f;
    std::memset(s, 0, 72);
    std::memcpy(s + 0x10, &buttons, 4), std::memcpy(s + 0x2c, &touches, 4), std::memcpy(s + 0x34, &stick, 4);
    return device == 9 ? -1 : 0;
}
std::int32_t Track(void*, u32 device, double when, void* out) {
    EXPECT_EQ(when, 1.5);
    const float q[7] = {0, 0, 0, 1, device == 0x20000002 ? -1.f : 1.f, 0, 0};
    std::memcpy(static_cast<unsigned char*>(out) + 8, q, sizeof q);
    return 0;
}
std::int32_t Buzz(void*, u32 device, const void*) { return g_buzzed.push_back(device), 0; }

const std::map<std::string, void*>& Functions() {
    static const std::map<std::string, void*> all = {
        {"LoadSettingsFromJson", (void*)&Load}, {"UpdateFromJson", (void*)&Update}, {"EmitOnUISettingsChanged", (void*)&Emit}, {"FindElementByPath", (void*)&Find},
        {"StringArrayCurValue", (void*)&Value}, {"CJsonC1Ev", (void*)&JsonNew}, {"CJsonD1Ev", (void*)&JsonEnd}, {"DecodeFrom", (void*)&Decode},
        {"AppendArray", (void*)&Append}, {"CountEPKc", (void*)&Count}, {"TString", (void*)&Text}, {"CheckForResize", (void*)&CheckForResize},
        {"CEngine6Resize", (void*)&Resize}, {"17SetRTSizeOverride", (void*)&SetSize}, {"14RTSizeOverride", (void*)&GetOverride}, {"CVR6RTSize", (void*)&GetSize},
        {"CVR11Initialized", (void*)&VrOn}, {"GraphicsInitialized", (void*)&Draws}, {"DisplayLost", (void*)&Lost},
        {"vrapi_GetCurrentInputState", (void*)&Input}, {"vrapi_GetInputTrackingState", (void*)&Track}, {"vrapi_SetHapticVibrationBuffer", (void*)&Buzz}};
    return all;
}
std::string g_missing;
void* FindPin(const settingspage::Pin& pin) {
    for (const auto& [part, f] : Functions())
        if (std::strstr(pin.symbol, part.c_str()) != nullptr) {
            if (!g_missing.empty() && part == g_missing) return nullptr;
            if (g_stock.count(pin.symbol) == 0) g_stock[pin.symbol] = f;
            return f;
        }
    ADD_FAILURE() << pin.symbol;
    return nullptr;
}
template <class F>
F Slot(const char* part, F) {  // what the game reaches through its import slot now
    for (const auto& [name, f] : g_slots)
        if (name.find(part) != std::string::npos) return reinterpret_cast<F>(f);
    return reinterpret_cast<F>(Functions().at(part));
}

Json Menu() {
    return Json{{"pages", {{{"name", "ECHO COMBAT"}}, {{"name", "GAMEPLAY (1/2)"}, {"rows", {{{"path", "game|HUD"}, {"idx", 1}}}}}, {{"name", "AUDIO"}}}}};
}
Json Loaded(Json j) {
    Json* p = &j;
    Json data;
    EXPECT_EQ(Slot("LoadSettingsFromJson", &Load)(nullptr, &data, &p), 77u);
    return data;
}
std::string Saved() { return evr::ReadFile(g_root + "/evr-settings.json"); }
bool SavedHas(const std::string& what) {
    for (int i = 0; i < 200; ++i, usleep(5000))
        if (Saved().find(what) != std::string::npos) return true;
    return false;
}
void Set(const char* path, u64 to) {  // the player presses an arrow
    u64 page = 0, index = 0;
    ASSERT_EQ(Find(nullptr, kHandle, path, &page, &index), 1u);
    g_component->Value(path) = to;
    Slot("EmitOnUISettingsChanged", &Emit)(g_component->bytes, kHandle, page, index);
}

// ---- OpenXR ----
std::vector<float> g_requests;
std::vector<float> g_supported = {72.f, 90.f, 120.f};
std::int32_t XrRequest(u64 session, float rate) { return g_requests.push_back(session == 42 ? rate : -1.f), 0; }
std::int32_t XrRates(u64, u32 room, u32* n, float* out) {
    *n = static_cast<u32>(g_supported.size());
    if (room >= *n) std::copy(g_supported.begin(), g_supported.end(), out);
    return 0;
}
std::int32_t XrProc(u64, const char* name, void** out) {
    *out = std::strcmp(name, "xrRequestDisplayRefreshRateFB") == 0      ? reinterpret_cast<void*>(&XrRequest)
           : std::strcmp(name, "xrEnumerateDisplayRefreshRatesFB") == 0 ? reinterpret_cast<void*>(&XrRates)
                                                                       : nullptr;
    return *out == nullptr ? -7 : 0;
}
std::int32_t XrNew(u64, const void*, u64* s) { return *s = 42, 0; }
std::int32_t XrEnd(u64) { return 0; }
decltype(&XrRequest) StartXr() {  // as a VrApi library does
    for (const char* s : {"xrGetInstanceProcAddr", "xrCreateSession", "xrDestroySession"})
        g_stock[s] = s[2] == 'G' ? (void*)&XrProc : s[2] == 'C' ? (void*)&XrNew : (void*)&XrEnd;
    settingspage::HookVrapiWith((void*)&XrProc, (void*)&XrNew, (void*)&XrEnd, {"/x/libvrapi.so"});
    const auto proc = reinterpret_cast<decltype(&XrProc)>(g_slots.at("xrGetInstanceProcAddr"));
    void *rates = nullptr, *request = nullptr, *other = nullptr;
    EXPECT_EQ(proc(1, "xrEnumerateDisplayRefreshRatesFB", &rates), 0);
    EXPECT_EQ(proc(1, "xrRequestDisplayRefreshRateFB", &request), 0);
    EXPECT_EQ(proc(1, "xrSomethingElse", &other), -7);
    u64 session = 0;
    EXPECT_EQ(reinterpret_cast<decltype(&XrNew)>(g_slots.at("xrCreateSession"))(1, nullptr, &session), 0);
    return reinterpret_cast<decltype(&XrRequest)>(request);
}

// One process is one start of the game: the feature keeps its state. So each test forks.
template <class F>
void Start(const char* picks, F&& body, const char* device = "eureka", bool on = true) {
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        char dir[] = "/tmp/evrsp-XXXXXX", dir2[] = "/data/local/tmp/evrsp-XXXXXX";
        const char* root = mkdtemp(access("/data/local/tmp", W_OK) == 0 ? dir2 : dir);
        if (root == nullptr) _exit(2);
        g_root = root;
        for (const char* f : {"/evr-on-settingspage", "/evr-on-cdn"})
            if (on) std::fclose(std::fopen((g_root + f).c_str(), "w"));
        if (!on) std::fclose(std::fopen((g_root + "/evr-off-settingspage").c_str(), "w"));
        g_files[g_root + "/evr-settings.json"] = picks;
        g_lib = static_cast<unsigned char*>(std::calloc(1, 0x37b0000));
        const std::pair<u64, u32> code[] = {{0x1888ad4, 0xf000f895}, {0x1888ad8, 0x911e02b5}, {0x1888b34, 0xf000f896}, {0x1888b38, 0xf94202c8}};
        for (const auto& [at, w] : code) std::memcpy(g_lib + at, &w, 4);
        const u32 window[] = {100, 50}, mode = 1;
        std::memcpy(&g_engine[0x16cb8], window, 8), std::memcpy(&g_engine[0x16d38], &mode, 4);
        g_engine[0x16ed4] = 1;
        settingspage::SetDeviceForTests(device);
        settingspage::Prepare(g_root);
        body();
        for (const char* f : {"/evr-on-settingspage", "/evr-on-cdn", "/evr-off-settingspage", ""}) std::remove((g_root + f).c_str());
        std::fflush(nullptr);
        _exit(testing::Test::HasFailure() ? 1 : 0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << status;
}
void Install() {
    settingspage::InstallWith(&FindPin, reinterpret_cast<u64>(g_lib));
    settingspage::StartIsGood();
}
void Frame() { EXPECT_EQ(Slot("CheckForResize", &CheckForResize)(g_engine.data()), 5u); }

}  // namespace

TEST(SettingsPage, OffByItsSwitch) {
    Start(R"({"hands":"sides"})", [] {
        Install();
        EXPECT_TRUE(g_slots.empty());
        EXPECT_EQ(Loaded(Menu())["pages"].size(), 3u);
    }, "eureka", false);
}

TEST(SettingsPage, AddsThePageToTheMenuOnly) {
    Start("", [] {
        Install();
        const Json with = Loaded(Menu());
        ASSERT_EQ(with["pages"].size(), 4u);
        EXPECT_EQ(with["pages"][3]["name"], "EVR-Runtime");
        EXPECT_EQ(with["pages"][3]["rows"].size(), 4u);  // no OpenXR here: no refresh rate
        EXPECT_EQ(Loaded(Json{{"pages", {{{"name", "SOCIAL"}}}}})["pages"].size(), 1u);
        EXPECT_EQ(Loaded(with)["pages"].size(), 4u);
        EXPECT_EQ(*Override(), evr::settings::Size{});  // nothing picked: nothing changed
        EXPECT_EQ(g_empty, "");
    });
}

TEST(SettingsPage, PicksWorkAreSavedAndShownAgain) {
    Start("", [] {
        Install();
        Component menu(Loaded(Menu()));
        g_component = &menu;
        g_vrOn = 1;
        EXPECT_EQ(Slot("UpdateFromJson", &Update)(menu.bytes, kHandle, nullptr), 1u);
        EXPECT_EQ(menu.Value("evr|resolution"), 1u);
        Set("evr|hands", 2);
        EXPECT_TRUE(SavedHas("\"sides\""));
        Set("evr|removecombat", 1);
        EXPECT_TRUE(SavedHas("\"combat\": false"));
        EXPECT_EQ(g_content.at("combat.lobby"), false);
        Set("evr|removecombat", 0);
        EXPECT_EQ(g_content.at("combat.lobby"), true);
        Set("evr|removeeffects", 1);
        EXPECT_TRUE(SavedHas("\"combat_effects\": false"));
        EXPECT_FALSE(g_hidden);  // from the next start
        Set("game|HUD", 0);  // the game's own settings are none of our business
        Component again(Loaded(Menu()));
        for (auto& p : again.rows) for (Element* e : p) if (e->path[0] == 'e') e->index = 0;  // the game's copy of the first reading
        g_component = &again;
        Slot("UpdateFromJson", &Update)(again.bytes, kHandle, nullptr);
        EXPECT_EQ(again.Value("evr|hands"), 2u);
        EXPECT_EQ(again.Value("evr|resolution"), 1u);
        again.Value("evr|hands") = 0;  // "reset"
        Slot("EmitOnUISettingsChanged", &Emit)(again.bytes, kHandle, ~0ull, ~0ull);
        EXPECT_EQ(again.Value("evr|hands"), 2u);
        EXPECT_TRUE(SavedHas("\"sides\""));
    });
}

TEST(SettingsPage, CombatEffectsAreHiddenBeforeTheLibraryLooks) {
    Start(R"({"combat_effects":false})", [] { EXPECT_TRUE(g_hidden); });
    Start(R"({"combat":false})", [] { EXPECT_FALSE(g_hidden); });
}

TEST(SettingsPage, ResolutionChangesOnceWhenQuiet) {
    Start("", [] {
        Install();
        Component menu(Loaded(Menu()));
        g_component = &menu;
        g_vrOn = 1;
        Frame();
        EXPECT_TRUE(g_resizes.empty());
        Set("evr|resolution", 2);
        Set("evr|resolution", 3);
        EXPECT_EQ(g_empty, "eyecap.off");
        Frame();
        EXPECT_TRUE(g_resizes.empty());  // the player may go on
        usleep(750000);
        const u32 busy = 1;
        std::memcpy(g_lib + 0x379b400, &busy, 4);
        Frame();
        g_lost = 1;
        const u32 idle = 0;
        std::memcpy(g_lib + 0x379b400, &idle, 4);
        Frame();
        EXPECT_TRUE(g_resizes.empty());
        g_lost = 0;
        Frame(), Frame(), Frame();
        EXPECT_EQ(g_resizes, (std::vector<std::pair<int, int>>{{3072, 3380}}));
        EXPECT_TRUE(SavedHas("\"High\""));
    });
}

TEST(SettingsPage, EchoCombatsOwnResolutionStaysAndIsCalled) {
    Start("", [] {
        settingspage::InstallWith(&FindPin, reinterpret_cast<u64>(g_lib));
        for (const auto& [name, at] : g_slots) EXPECT_EQ(name.find("CheckForResize"), std::string::npos);  // free for EchoCombat
        static int theirs;
        static u32 (*const check)(void*) = [](void* e) { return ++theirs, CheckForResize(e); };
        for (const auto& [name, at] : g_stock)
            if (name.find("CheckForResize") != std::string::npos) g_slots[name] = reinterpret_cast<void*>(check);
        settingspage::StartIsGood();
        Component menu(Loaded(Menu()));
        g_component = &menu;
        ASSERT_EQ(menu.rows.back().size(), 4u);
        g_vrOn = 1;
        Frame();
        EXPECT_EQ(theirs, 1);
        EXPECT_TRUE(g_resizes.empty());
        Set("evr|resolution", 3);
        usleep(750000);
        Frame();
        EXPECT_EQ(theirs, 2);
        EXPECT_EQ(g_resizes, (std::vector<std::pair<int, int>>{{3072, 3380}}));
    });
}

TEST(SettingsPage, ResolutionTheGameCannotMake) {
    Start("", [] {
        Install();
        Component menu(Loaded(Menu()));
        g_component = &menu;
        g_vrOn = 1, g_error = 9;
        Set("evr|resolution", 5);
        EXPECT_TRUE(SavedHas("Ultra"));
        usleep(750000);
        Frame(), Frame();
        EXPECT_EQ(g_resizes, (std::vector<std::pair<int, int>>{{4096, 4506}, {0, 0}}));
        for (int i = 0; i < 200 && Saved().find("Ultra") != std::string::npos; ++i) usleep(5000);
        EXPECT_EQ(Saved().find("Ultra"), std::string::npos);  // the next start does not try it again
    });
}

TEST(SettingsPage, SavedResolutionBeforeAndAfterVrStarts) {
    Start(R"({"resolution":"Medium"})", [] {
        Install();
        EXPECT_EQ(Override()->w, 2376);
        g_vrOn = 1;
        Frame();
        EXPECT_TRUE(g_resizes.empty());  // VR started with it
        EXPECT_EQ(g_empty, "eyecap.off");
    });
    Start(R"({"resolution":"Medium"})", [] {
        g_vrOn = 1;
        Install();
        Frame(), Frame();
        EXPECT_EQ(g_resizes, (std::vector<std::pair<int, int>>{{2376, 2568}}));
    });
}

TEST(SettingsPage, Hands) {
    const auto stick = [](u32 device) {
        unsigned char s[72] = {};
        Slot("vrapi_GetCurrentInputState", &Input)(nullptr, device, s);
        float x;
        u32 buttons, touches;
        std::memcpy(&x, s + 0x34, 4), std::memcpy(&buttons, s + 0x10, 4), std::memcpy(&touches, s + 0x2c, 4);
        return std::make_tuple(x, buttons, touches);
    };
    const auto pose = [](u32 device) {
        unsigned char t[104] = {};
        Slot("vrapi_GetInputTrackingState", &Track)(nullptr, device, 1.5, t);
        float p[7];
        std::memcpy(p, t + 8, sizeof p);
        return std::make_pair(p[4], p[2]);  // x, and z of the orientation
    };
    constexpr u32 kLeft = 0x20000002, kRight = 0x20000003;
    Start("", [&] {
        Install();
        EXPECT_EQ(stick(kLeft), std::make_tuple(-1.f, 0x100100u, 0x1004u));
        EXPECT_EQ(pose(kLeft), std::make_pair(-1.f, 0.f));
    });
    Start(R"({"hands":"sides"})", [&] {
        Install();
        EXPECT_EQ(stick(kLeft), std::make_tuple(1.f, 0x200u | 0x400u | 0x100000u, 0x400u));  // Y, its stick, and the menu button stays
        EXPECT_EQ(stick(kRight), std::make_tuple(-1.f, 0x1u, 0x1u));
        EXPECT_EQ(pose(kLeft), std::make_pair(1.f, 0.f));
        Slot("vrapi_SetHapticVibrationBuffer", &Buzz)(nullptr, kLeft, nullptr);
        EXPECT_EQ(g_buzzed, std::vector<u32>{kRight});
        EXPECT_EQ(Slot("vrapi_GetCurrentInputState", &Input)(nullptr, 9, g_engine.data()), -1);
    });
    Start(R"({"hands":"palms"})", [&] {
        Install();
        EXPECT_EQ(stick(kLeft), std::make_tuple(-1.f, 0x100100u, 0x1004u));
        EXPECT_EQ(pose(kLeft), std::make_pair(-1.f, 1.f));
        EXPECT_EQ(pose(kRight), std::make_pair(1.f, 1.f));
    });
}

TEST(SettingsPage, RefreshRateHasOneOwner) {
    Start("", [] {
        const auto request = StartXr();
        Install();
        EXPECT_TRUE(g_requests.empty());
        request(42, 120.f);  // the game's own
        EXPECT_EQ(g_requests, (std::vector<float>{120.f}));
        const Json page = Loaded(Menu())["pages"][3];
        ASSERT_EQ(page["rows"].size(), 5u);
        EXPECT_EQ(page["rows"][1]["values"].dump(), R"(["Automatic","72 Hz","90 Hz","120 Hz"])");
        Component menu(Loaded(Menu()));
        g_component = &menu;
        Set("evr|refreshrate", 2);
        request(42, 72.f);  // EchoCombat asks for another one: it gets the pick
        EXPECT_EQ(g_requests, (std::vector<float>{120.f, 90.f, 90.f}));
        Set("evr|refreshrate", 0);  // automatic: what was asked for last
        request(42, 120.f);
        EXPECT_EQ(g_requests, (std::vector<float>{120.f, 90.f, 90.f, 72.f, 120.f}));
        Set("evr|refreshrate", 1);
        EXPECT_TRUE(SavedHas("72"));
        reinterpret_cast<decltype(&XrEnd)>(g_slots.at("xrDestroySession"))(42);
        g_requests.clear();
        Set("evr|refreshrate", 3);  // no session: nothing to ask, but kept
        EXPECT_TRUE(g_requests.empty());
        EXPECT_TRUE(SavedHas("120"));
    });
    Start(R"({"refresh_rate":90})", [] {
        const auto request = StartXr();
        request(42, 120.f);
        EXPECT_EQ(g_requests, (std::vector<float>{90.f, 90.f}));
    });
    Start(R"({"refresh_rate":80})", [] {  // from another headset
        const auto request = StartXr();
        request(42, 120.f);
        EXPECT_EQ(g_requests, (std::vector<float>{120.f}));
    });
}

TEST(SettingsPage, Quest1WithEchoCombatsLibrary) {
    for (const char* device : {"monterey", "hollywood"})
        Start("", [device] {
            g_files["/x/libvrapi.so"] = "...debug.echoquestcombat.handrot...";
            StartXr();
            Install();
            unsigned char t[104] = {};
            Slot("vrapi_GetInputTrackingState", &Track)(nullptr, 0x20000002, 1.5, t);
            float z;
            std::memcpy(&z, t + 16, 4);
            EXPECT_EQ(z, device[0] == 'm' ? 1.f : 0.f);
        }, device);
}

TEST(SettingsPage, SomethingMissing) {
    Start("", [] {
        g_missing = "CheckForResize";
        Install();
        EXPECT_EQ(Loaded(Menu())["pages"][3]["rows"].size(), 3u);
    });
    Start("", [] {
        g_missing = "TString";
        Install();
        EXPECT_EQ(Loaded(Menu())["pages"].size(), 3u);
    });
    Start("", [] {
        Install();
        EXPECT_EQ(Loaded(Menu())["pages"][3]["rows"].size(), 3u);
    }, "some-headset");
}
