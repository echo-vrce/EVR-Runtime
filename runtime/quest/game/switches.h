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
// Still OFF unless their `evr-on-` file exists (no off file): invite, party, cdn, packages (the AddPackage hook: it
// kills the Christmas lobby), veilnet (whose switch is `evr-observe-veilnet`: it only looks; `evr-on-veilnet` is
// reserved and decides nothing today). Test switches (`evr-test-*`, `evr-nohook-*`, `evr-selftest-*`) are not here.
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
    {"invite", false, "evr-on-invite", nullptr, nullptr},
    {"party", false, "evr-on-party", nullptr, nullptr},
    {"cdn", false, "evr-on-cdn", nullptr, nullptr},
    {"packages", false, "evr-on-packages", nullptr, nullptr},
    {"veilnet", false, "evr-observe-veilnet", nullptr, nullptr},
    {"station", false, "evr-on-station", nullptr, nullptr},  // lane ST1: stage B on its file; evr-observe-station = look only, evr-off-station wins (in the feature)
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
