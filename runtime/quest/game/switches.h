// The ONE place that decides which Quest features run at stage B (the behaviour) and which at stage A (look only).
// Header-only (no link change for any feature library or test). Every feature asks Decide(root, "<name>").
//
// Since 2026-12-21 (the owner's rulings: worn rounds run with everything on, and what strangers install is what he
// tests) nine features are at stage B BY DEFAULT: resources, createjoin, cosmetics, wording, updates, earlyquit,
// social, friends, regions. For each:
//   - `evr-look-<name>` puts it back to stage A (look only), for every one of the nine.
//   - `evr-off-<name>` too, for earlyquit, social and friends (new files). Where a feature already had that file and
//     it meant "the feature is off entirely" (resources, createjoin, cosmetics, wording, updates, regions), the
//     feature keeps that meaning: it checks the file itself before asking here, and Decide reports kOffFile.
//   - `evr-on-<name>` is still accepted and changes nothing (Why::kOnFile in the start line).
//   - off beats look beats on when several files exist.
// Since 0.11.1 the rest that players get is on by default too: invite, cdn, friendspanel, changeconfig, scriptpatches,
// queue, combat, maps, pipelines, nullbuffers, gameheap, fullview, drawset, sharpmenu, settingspage, speed, quit, effects. In 0.11.0 they still
// waited for their `evr-on-` files, which only the test headset had: a fresh install had none of them. For these,
// `evr-off-<name>` and `evr-look-<name>` both turn the feature off. A feature for players must be default on here.
// Still OFF unless their `evr-on-` file exists (no off file), none of them for players: packages (the AddPackage hook:
// it kills the Christmas lobby), veilnet (whose switch is `evr-observe-veilnet`: it only looks; `evr-on-veilnet` is
// reserved and decides nothing today), station, profiler (it measures and writes files). Test switches (`evr-test-*`,
// `evr-nohook-*`, `evr-selftest-*`) are not here.
// Parties have no row: they are on in every build (features/party).
// `evr-disable` (runtime_quest.cpp) still turns the whole runtime off before any of this is read.
#pragma once

#include <unistd.h>

#include <cstddef>
#include <cstring>
#include <string>

namespace evr::quest::switches {

struct Feature {
    const char* name;
    bool defaultB;        // stage B with no file at all
    const char* onFile;   // turns stage B on (or, for a default-B feature, says so and changes nothing)
    const char* offFile;  // nullptr: the feature has no off file (its default is already stage A)
    const char* lookFile; // stage A for a default-B feature; nullptr for the default-A ones
};

inline constexpr Feature kTable[] = {
    {"resources", true, "evr-on-resources", "evr-off-resources", "evr-look-resources"},
    {"createjoin", true, "evr-on-createjoin", "evr-off-createjoin", "evr-look-createjoin"},
    {"cosmetics", true, "evr-on-cosmetics", "evr-off-cosmetics", "evr-look-cosmetics"},
    {"wording", true, "evr-on-wording", "evr-off-wording", "evr-look-wording"},
    {"updates", true, "evr-on-updates", "evr-off-updates", "evr-look-updates"},
    {"earlyquit", true, "evr-on-earlyquit", "evr-off-earlyquit", "evr-look-earlyquit"},
    {"social", true, "evr-on-social", "evr-off-social", "evr-look-social"},
    {"friends", true, "evr-on-friends", "evr-off-friends", "evr-look-friends"},
    {"regions", true, "evr-on-regions", "evr-off-regions", "evr-look-regions"},
    {"login", true, "evr-on-login", "evr-off-login", "evr-look-login"},
    {"invite", true, "evr-on-invite", "evr-off-invite", "evr-look-invite"},
    {"cdn", true, "evr-on-cdn", "evr-off-cdn", "evr-look-cdn"},
    {"friendspanel", true, "evr-on-friendspanel", "evr-off-friendspanel", "evr-look-friendspanel"},  // features/friends/panel_quest: needs cdn too
    {"changeconfig", true, "evr-on-changeconfig", "evr-off-changeconfig", "evr-look-changeconfig"},  // features/configswitch: CHANGE CONFIG
    {"scriptpatches", true, "evr-on-scriptpatches", "evr-off-scriptpatches", "evr-look-scriptpatches"},  // features/scripts/script_patches, card text colour
    {"queue", true, "evr-on-queue", "evr-off-queue", "evr-look-queue"},                // features/queue: the FIND MATCH bar's times
    {"packages", false, "evr-on-packages", nullptr, nullptr},
    {"veilnet", false, "evr-observe-veilnet", nullptr, nullptr},
    {"combat", true, "evr-on-combat", "evr-off-combat", "evr-look-combat"},  // features/combat: VeilNet over the game, stock lists
    {"maps", true, "evr-on-maps", "evr-off-maps", "evr-look-maps"},      // features/maps: the Christmas lobby
    {"speed", true, "evr-on-speed", "evr-off-speed", "evr-look-speed"},  // features/cdn: EchoCombat's CPU and GPU boost
    {"station", false, "evr-on-station", nullptr, nullptr},  // lane ST1: stage B on its file; evr-observe-station = look only, evr-off-station wins (in the feature)
    {"profiler", false, "evr-on-profiler", nullptr, nullptr},    // features/profiler: names the cause of every slow frame
    {"pipelines", true, "evr-on-pipelines", "evr-off-pipelines", "evr-look-pipelines"},  // features/pipelines: keeps the compiled shader pipelines
    {"nullbuffers", true, "evr-on-nullbuffers", "evr-off-nullbuffers", "evr-look-nullbuffers"},  // features/nullbuffers: zeros in the slots a draw leaves empty
    {"gameheap", true, "evr-on-gameheap", "evr-off-gameheap", "evr-look-gameheap"},  // features/gameheap: room in the game's own memory pool
    {"fullview", true, "evr-on-fullview", "evr-off-fullview", "evr-look-fullview"},  // features/fullview: models that vanish in view
    {"drawset", true, "evr-on-drawset", "evr-off-drawset", "evr-look-drawset"},  // features/drawset: less work for each draw
    {"leandraw", true, "evr-on-leandraw", "evr-off-leandraw", "evr-look-leandraw"},  // features/leandraw: no unused tables for each draw
    {"framewait", true, "evr-on-framewait", "evr-off-framewait", "evr-look-framewait"},  // features/framewait: a slow frame does not wait on top
    {"fencepool", true, "evr-on-fencepool", "evr-off-fencepool", "evr-look-fencepool"},  // features/fencepool: no two uploads get the same fence
    {"uploadpools", true, "evr-on-uploadpools", "evr-off-uploadpools", "evr-look-uploadpools"},  // features/uploadpools: two uploads at once do not spoil each other's commands
    {"vkheap", true, "evr-on-vkheap", "evr-off-vkheap", "evr-look-vkheap"},  // features/vkheap: the graphics driver's memory without a lock
    {"sharpmenu", true, "evr-on-sharpmenu", "evr-off-sharpmenu", "evr-look-sharpmenu"},  // features/sharpmenu: the headset sharpens the menu's image
    {"settingspage", true, "evr-on-settingspage", "evr-off-settingspage", "evr-look-settingspage"},  // features/settingspage: the page EVR-Runtime in the settings menu
    {"quit", true, "evr-on-quit", "evr-off-quit", "evr-look-quit"},  // features/quit: the menu's QUIT closes the game
    {"foveation", true, "evr-on-foveation", "evr-off-foveation", "evr-look-foveation"},  // features/foveation: Echo's own, in Echo Arena only
    {"effects", true, "evr-on-effects", "evr-off-effects", "evr-look-effects"},  // features/effects: no particle effect without its actor
};
inline constexpr std::size_t kCount = sizeof(kTable) / sizeof(kTable[0]);

enum class Why { kDefault, kOnFile, kOffFile, kLookFile, kNoOnFile, kUnknown };

struct Decision {
    bool stageB;
    Why why;
};

inline const Feature* Find(const char* name) {
    for (const Feature& f : kTable)
        if (std::strcmp(f.name, name) == 0) return &f;
    return nullptr;
}

// Pure rule: `exists(fileName)` says whether a file of that name is in the EVR folder.
template <class Exists>
Decision DecideWith(const Feature& f, Exists&& exists) {
    if (f.offFile && exists(f.offFile)) return {false, Why::kOffFile};
    if (f.lookFile && exists(f.lookFile)) return {false, Why::kLookFile};
    if (exists(f.onFile)) return {true, Why::kOnFile};
    return f.defaultB ? Decision{true, Why::kDefault} : Decision{false, Why::kNoOnFile};
}

inline bool FileIn(const std::string& root, const char* file) {
    return access((root + "/" + file).c_str(), F_OK) == 0;
}

// An unknown name is stage A (kUnknown): a typo never turns anything on.
inline Decision Decide(const std::string& root, const char* name) {
    const Feature* f = Find(name);
    if (!f) return {false, Why::kUnknown};
    return DecideWith(*f, [&root](const char* file) { return FileIn(root, file); });
}

inline const char* WhyText(Why w) {
    switch (w) {
        case Why::kDefault: return "default";
        case Why::kOnFile: return "on-file";
        case Why::kOffFile: return "off-file";
        case Why::kLookFile: return "look-file";
        case Why::kNoOnFile: return "no on-file";
        default: return "unknown";
    }
}

// A feature's own log text: "B ON (default)", "B ON (evr-on-x)", "A (evr-off-x)", "A (evr-look-x)",
// "A (evr-on-x absent)".
inline std::string StageText(const char* name, const Decision& d) {
    const Feature* f = Find(name);
    if (!f || d.why == Why::kUnknown) return "A (unknown feature)";
    switch (d.why) {
        case Why::kDefault: return "B ON (default)";
        case Why::kOnFile: return std::string("B ON (") + f->onFile + ")";
        case Why::kOffFile: return std::string("A (") + f->offFile + ")";
        case Why::kLookFile: return std::string("A (") + f->lookFile + ")";
        default: return std::string("A (") + f->onFile + " absent)";
    }
}

// The start line's text: "stage B: resources (default), ...; stage A: invite (no on-file), ...".
template <class Exists>
std::string SummaryWith(Exists&& exists) {
    std::string b, a;
    for (const Feature& f : kTable) {
        const Decision d = DecideWith(f, exists);
        std::string& s = d.stageB ? b : a;
        if (!s.empty()) s += ", ";
        s += std::string(f.name) + " (" + WhyText(d.why) + ")";
    }
    return "stage B: " + (b.empty() ? std::string("none") : b) + "; stage A: " + (a.empty() ? std::string("none") : a);
}

inline std::string Summary(const std::string& root) {
    return SummaryWith([&root](const char* file) { return FileIn(root, file); });
}

}  // namespace evr::quest::switches
