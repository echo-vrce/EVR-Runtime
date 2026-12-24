// menu/evr_settings.h: the page "EVR-Runtime" of the game's settings menu, without the game: which options there are, what they
// are called, what the player picked and how that is kept. Quest: runtime/quest/features/settingspage.
//
// The page is data to the game: it builds its pages from a JSON file, so ours is one more entry of "pages" (PageJson). Every
// option is a "STRING ARRAY" row, a list of texts and the index of the one shown.
//
// Kept in <EVR folder>/evr-settings.json, apart from config.json (that one is the player's own and may hold private data):
//   {"resolution": "High", "refresh_rate": 90, "hands": "palms", "combat": false}
// A key that is missing was never picked, and then nothing of the game is changed. "combat" is the key config.json has too.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace evr::settings {

inline constexpr const char* kPage = "EVR-Runtime";
inline constexpr const char* kFile = "evr-settings.json";
inline constexpr std::size_t kMaxText = 63;  // the game's buffers for a row's path and name hold 64

// ---- texture resolution: the size of one eye's picture ----

inline constexpr std::array<const char*, 6> kLevels = {"Very Low", "Low", "Medium", "High", "Very High", "Ultra"};

struct Size {
    std::int32_t w = 0, h = 0;
    bool operator==(const Size& o) const { return w == o.w && h == o.h; }
};
using Sizes = std::array<Size, kLevels.size()>;
// The sizes players know from the patched APKs. "Low" is what the game picks by itself.
inline constexpr Sizes kSizesQuest3 = {{{1344, 1408}, {1680, 1760}, {2376, 2568}, {3072, 3380}, {3584, 3944}, {4096, 4506}}};
inline constexpr Sizes kSizesQuest2 = {{{1152, 1264}, {1440, 1584}, {1728, 1904}, {2016, 2224}, {2304, 2528}, {2592, 2848}}};

/// By Android's ro.product.device. nullptr: a headset without a table, and then without the option.
inline const Sizes* SizesFor(const std::string& device) {
    if (device == "eureka" || device == "panther" || device == "seacliff") return &kSizesQuest3;  // Quest 3, 3S, Pro
    if (device == "hollywood" || device == "monterey") return &kSizesQuest2;                      // Quest 2, Quest 1
    return nullptr;
}

/// The level whose width is nearest to the size in use: what the row shows until the player picks one.
inline int NearestLevel(const Sizes& t, Size now) {
    int best = 1;
    if (now.w <= 0) return best;
    for (int i = 0; i < static_cast<int>(t.size()); ++i)
        if (std::abs(t[static_cast<std::size_t>(i)].w - now.w) < std::abs(t[static_cast<std::size_t>(best)].w - now.w)) best = i;
    return best;
}

// ---- refresh rate ----

/// What the headset reports -> whole rates, sorted, each once. The row is "Automatic" and these.
inline std::vector<int> WholeRates(const std::vector<float>& reported) {
    std::vector<int> out;
    for (const float r : reported)
        if (r >= 30.f && r <= 240.f) out.push_back(static_cast<int>(std::lround(r)));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// The reported rate for a pick, 0 when this headset has no such rate (or nothing is picked): then nobody is overruled.
inline float RateFor(int hz, const std::vector<float>& reported) {
    if (hz > 0)
        for (const float r : reported)
            if (std::lround(r) == hz) return r;
    return 0.f;
}

// ---- hands ----
// Two faults go by the name "flipped hands". The palms: the hands are turned over, 180 degrees about the forearm, because the
// runtime took the wrong kind of controller. The sides: the left controller moves the right hand.

enum class Hands { kAsTheyAre = 0, kPalms = 1, kSides = 2 };
inline constexpr std::array<const char*, 3> kHandsShown = {"Off", "Turn Palms Over", "Swap Left And Right"};
inline constexpr std::array<const char*, 3> kHandsKept = {"off", "palms", "sides"};

/// EchoCombat's libvrapi.so turns the hands over on every Meta headset but a Quest 2 (its table knows "hollywood" only). A
/// Quest 1 has the same generation of controllers as a Quest 2, so there it is turned back unless the player says otherwise.
inline Hands DefaultHands(const std::string& device, bool libraryTurnsPalms) {
    return device == "monterey" && libraryTurnsPalms ? Hands::kPalms : Hands::kAsTheyAre;
}

namespace vrapi {  // the bits and ids of VrApi that say which hand (quest/vrapi/shim/vrapi_layouts.h)
inline constexpr std::uint32_t kLeft = 0x20000002, kRight = 0x20000003;
inline constexpr std::uint32_t kA = 0x1, kB = 0x2, kRThumb = 0x4, kX = 0x100, kY = 0x200, kLThumb = 0x400, kMenu = 0x00100000;
inline constexpr std::uint32_t kTouchA = 0x1, kTouchB = 0x2, kTouchX = 0x4, kTouchY = 0x8, kTouchLThumb = 0x400,
                               kTouchRThumb = 0x800, kTouchLRest = 0x1000;
}  // namespace vrapi

inline std::uint32_t OtherHand(std::uint32_t device) {
    return device == vrapi::kLeft ? vrapi::kRight : device == vrapi::kRight ? vrapi::kLeft : device;
}

namespace detail {
struct Pair {
    std::uint32_t a, b;
};
template <std::size_t N>
std::uint32_t Exchange(std::uint32_t bits, const Pair (&pairs)[N]) {
    std::uint32_t out = bits;
    for (const Pair& p : pairs) {
        out &= ~(p.a | p.b);
        if (bits & p.a) out |= p.b;
        if (bits & p.b) out |= p.a;
    }
    return out;
}
}  // namespace detail

/// One controller's buttons as the other hand has them: X/Y <-> A/B, the sticks. The menu button is not a hand's: SwapMenu.
inline std::uint32_t MirrorButtons(std::uint32_t b) {
    using namespace vrapi;
    return detail::Exchange(b, {{kA, kX}, {kB, kY}, {kRThumb, kLThumb}});
}
/// The game knows a thumb rest on the left only.
inline std::uint32_t MirrorTouches(std::uint32_t t) {
    using namespace vrapi;
    return detail::Exchange(t, {{kTouchA, kTouchX}, {kTouchB, kTouchY}, {kTouchRThumb, kTouchLThumb}}) & ~kTouchLRest;
}

/// A hand's orientation (x, y, z, w) turned over: 180 degrees about its own forearm axis (z). Twice is where it was.
inline void TurnPalm(float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    q[0] = y, q[1] = -x, q[2] = w, q[3] = -z;
}

// ---- what the player picked ----

struct Picks {
    int resolution = -1;        // index into kLevels; -1: never picked
    int refreshRate = 0;        // Hz; 0: automatic
    int hands = -1;             // Hands; -1: never picked
    bool removeCombat = false;  // the lobby's Combat section only; Combat can still be played
    bool removeEffects = false; // every particle effect EchoCombat adds, everywhere
    bool operator==(const Picks& o) const {
        return resolution == o.resolution && refreshRate == o.refreshRate && hands == o.hands && removeCombat == o.removeCombat &&
               removeEffects == o.removeEffects;
    }
};

inline Picks ParsePicks(const std::string& text) {
    Picks p;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object()) return p;
    const auto index = [&j](const char* key, const auto& names) {
        const auto it = j.find(key);
        if (it != j.end() && it->is_string())
            for (std::size_t i = 0; i < names.size(); ++i)
                if (it->template get_ref<const std::string&>() == names[i]) return static_cast<int>(i);
        return -1;
    };
    p.resolution = index("resolution", kLevels);
    p.hands = index("hands", kHandsKept);
    if (const auto it = j.find("refresh_rate"); it != j.end() && it->is_number_integer()) {
        const std::int64_t hz = it->get<std::int64_t>();
        if (hz >= 30 && hz <= 240) p.refreshRate = static_cast<int>(hz);
    }
    if (const auto it = j.find("combat"); it != j.end() && it->is_boolean()) p.removeCombat = !it->get<bool>();
    if (const auto it = j.find("combat_effects"); it != j.end() && it->is_boolean()) p.removeEffects = !it->get<bool>();
    return p;
}

/// The file's new text. What another version of the runtime keeps in it stays.
inline std::string WritePicks(const Picks& p, const std::string& before) {
    nlohmann::json j = nlohmann::json::parse(before, nullptr, false);
    if (!j.is_object()) j = nlohmann::json::object();
    for (const char* key : {"resolution", "refresh_rate", "hands", "combat", "combat_effects"}) j.erase(key);
    if (p.resolution >= 0 && p.resolution < static_cast<int>(kLevels.size())) j["resolution"] = kLevels[static_cast<std::size_t>(p.resolution)];
    if (p.refreshRate > 0) j["refresh_rate"] = p.refreshRate;
    if (p.hands >= 0 && p.hands < static_cast<int>(kHandsKept.size())) j["hands"] = kHandsKept[static_cast<std::size_t>(p.hands)];
    if (p.removeCombat) j["combat"] = false;
    if (p.removeEffects) j["combat_effects"] = false;
    return j.dump(1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

// ---- the page ----

enum class Option { kResolution, kRefreshRate, kHands, kRemoveCombat, kRemoveEffects };

struct Row {
    Option option;
    const char* path;  // the row's name inside the game
    const char* name;  // as shown
    std::vector<std::string> values;
    int shown = 0;
};

/// What this headset can do now. An option that cannot work here has no row.
struct Can {
    const Sizes* sizes = nullptr;  // nullptr: no resolution row
    Size now;                      // the size in use
    std::vector<float> rates;      // as reported; fewer than two: no refresh rate row
    bool hands = false;
    Hands handsNow = Hands::kAsTheyAre;
    bool combat = false;           // there is content to leave out, and config.json does not already do so
};

inline std::vector<Row> Rows(const Picks& p, const Can& can) {
    std::vector<Row> rows;
    if (can.sizes != nullptr)
        rows.push_back({Option::kResolution, "evr|resolution", "Texture Resolution", {kLevels.begin(), kLevels.end()},
                        p.resolution >= 0 ? p.resolution : NearestLevel(*can.sizes, can.now)});
    if (const std::vector<int> rates = WholeRates(can.rates); rates.size() >= 2) {
        Row r{Option::kRefreshRate, "evr|refreshrate", "Refresh Rate", {"Automatic"}, 0};
        for (const int hz : rates) {
            if (hz == p.refreshRate) r.shown = static_cast<int>(r.values.size());
            r.values.push_back(std::to_string(hz) + " Hz");
        }
        rows.push_back(std::move(r));
    }
    if (can.hands)
        rows.push_back({Option::kHands, "evr|hands", "Flip Hands", {kHandsShown.begin(), kHandsShown.end()}, static_cast<int>(can.handsNow)});
    if (can.combat)
        rows.push_back({Option::kRemoveCombat, "evr|removecombat", "Remove Lobby Combat (Requires Restart)", {"Off", "On"}, p.removeCombat ? 1 : 0});
    if (can.combat)
        rows.push_back({Option::kRemoveEffects, "evr|removeeffects", "Remove Combat Particle Effects (Requires Restart)", {"Off", "On"}, p.removeEffects ? 1 : 0});
    return rows;
}

/// The player set `row` to its value `index`. False: no such value.
inline bool Pick(const Row& row, std::uint64_t index, Picks* p) {
    if (index >= row.values.size()) return false;
    const int i = static_cast<int>(index);
    switch (row.option) {
        case Option::kResolution: p->resolution = i; break;
        case Option::kRefreshRate: p->refreshRate = i == 0 ? 0 : std::atoi(row.values[index].c_str()); break;
        case Option::kHands: p->hands = i; break;
        case Option::kRemoveCombat: p->removeCombat = i == 1; break;
        case Option::kRemoveEffects: p->removeEffects = i == 1; break;
    }
    return true;
}

/// {"pages":[{"name":...,"rows":[...]}]} as in the game's menu_settings.json.
inline std::string PageJson(const std::vector<Row>& rows) {
    nlohmann::json list = nlohmann::json::array();
    for (const Row& r : rows)
        list.push_back({{"path", r.path}, {"name", r.name}, {"type", "STRING ARRAY"}, {"idx", r.shown}, {"values", r.values}, {"wrap", true}});
    return nlohmann::json{{"pages", {{{"name", kPage}, {"rows", std::move(list)}}}}}.dump();
}

/// Which of the game's settings files this is, by its pages' names: only the menu's gets the page, and only once.
inline bool IsMenu(const std::vector<std::string>& pages) {
    bool gameplay = false, audio = false;
    for (const std::string& p : pages) {
        if (p == kPage) return false;
        gameplay = gameplay || p.rfind("GAMEPLAY", 0) == 0;
        audio = audio || p == "AUDIO";
    }
    return gameplay && audio;
}

}  // namespace evr::settings
