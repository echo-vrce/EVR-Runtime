// game/switches.h: the whole default table and the rule, one named line per check (PASS / FAIL), rc = number failed.
// Built and run by tests/run_tests.sh, which also builds it against a planted bug (off no longer beats on) that must
// fail exactly one check: Decide_OffBeatsOn.
#include "game/switches.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

namespace sw = evr::quest::switches;

static int g_fail = 0;
static void Check(const char* name, bool ok, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++g_fail;
}

static const std::set<std::string> kDefaultB = {
    "resources", "createjoin", "cosmetics", "wording", "updates", "earlyquit", "social", "friends", "regions", "login",
    "invite", "cdn", "friendspanel", "changeconfig", "scriptpatches", "queue", "combat", "maps", "pipelines", "nullbuffers",
    "gameheap", "fullview", "drawset", "leandraw", "framewait", "fencepool", "uploadpools", "vkheap", "sharpmenu", "settingspage", "speed", "quit", "effects", "foveation"};
static const std::set<std::string> kStillOff = {"packages", "veilnet", "station", "profiler"};

template <class... F>
static auto Files(F... f) {
    std::set<std::string> s = {f...};
    return [s](const char* file) { return s.count(file) != 0; };
}

int main() {
    // 1. Exactly these are default B; exactly those are default A; nothing else in the table.
    std::set<std::string> b, a;
    for (const sw::Feature& f : sw::kTable) (f.defaultB ? b : a).insert(f.name);
    Check("Table_DefaultB", b == kDefaultB, std::to_string(b.size()) + " default B");
    Check("Table_StillOffDefaultA", a == kStillOff, std::to_string(a.size()) + " default A");
    Check("Table_Count", sw::kCount == 38 && b.size() + a.size() == sw::kCount, std::to_string(sw::kCount));

    // 2. File names: evr-on-<name> / evr-off-<name> for a default-B feature, no off file for the others, veilnet's observe file.
    bool names = true;
    std::string bad;
    for (const sw::Feature& f : sw::kTable) {
        const std::string n = f.name;
        const std::string on = n == "veilnet" ? "evr-observe-veilnet" : "evr-on-" + n;
        const bool offOk = f.defaultB ? (f.offFile && std::string(f.offFile) == "evr-off-" + n) : f.offFile == nullptr;
        const bool lookOk = f.defaultB ? (f.lookFile && std::string(f.lookFile) == "evr-look-" + n) : f.lookFile == nullptr;
        if (on != f.onFile || !offOk || !lookOk) names = false, bad += n + " ";
    }
    Check("Table_FileNames", names, bad);

    // 3. The rule, over the whole table.
    bool noFile = true, offOnly = true, onOnly = true, both = true, offIgnored = true, look = true;
    for (const sw::Feature& f : sw::kTable) {
        const std::string n = f.name;
        sw::Decision d = sw::DecideWith(f, Files());
        if (d.stageB != f.defaultB || d.why != (f.defaultB ? sw::Why::kDefault : sw::Why::kNoOnFile)) noFile = false;
        d = sw::DecideWith(f, Files(std::string(f.onFile)));
        if (!d.stageB || d.why != sw::Why::kOnFile) onOnly = false;
        if (f.offFile) {
            d = sw::DecideWith(f, Files(std::string(f.offFile)));
            if (d.stageB || d.why != sw::Why::kOffFile) offOnly = false;
            d = sw::DecideWith(f, Files(std::string(f.offFile), std::string(f.onFile)));
            if (d.stageB || d.why != sw::Why::kOffFile) both = false;
            d = sw::DecideWith(f, Files(std::string(f.lookFile)));
            if (d.stageB || d.why != sw::Why::kLookFile) look = false;
            d = sw::DecideWith(f, Files(std::string(f.lookFile), std::string(f.onFile)));
            if (d.stageB || d.why != sw::Why::kLookFile) look = false;
        } else {
            d = sw::DecideWith(f, Files("evr-off-" + n));  // a default-A feature has no off file: it changes nothing
            if (d.stageB || d.why != sw::Why::kNoOnFile) offIgnored = false;
        }
    }
    Check("Decide_NoFileIsDefault", noFile);
    Check("Decide_OnFileGivesB", onOnly);
    Check("Decide_OffFileGivesA", offOnly);
    Check("Decide_OffBeatsOn", both);
    Check("Decide_DefaultAHasNoOffFile", offIgnored);
    Check("Decide_LookFileGivesA", look);
    const sw::Decision u = sw::Decide("/nonexistent", "no-such-feature");
    Check("Decide_UnknownIsA", !u.stageB && u.why == sw::Why::kUnknown);

    // 4. Decide over a real folder (the access() path the runtime uses).
    char tmpl[] = "tmp/evrsw.XXXXXX";
    const char* dir = mkdtemp(tmpl);
    bool real = dir != nullptr;
    if (real) {
        const std::string root = dir;
        const std::string offF = root + "/evr-off-social", onF = root + "/evr-on-profiler";
        std::FILE* f1 = std::fopen(offF.c_str(), "w");
        std::FILE* f2 = std::fopen(onF.c_str(), "w");
        if (f1) std::fclose(f1);
        if (f2) std::fclose(f2);
        real = !sw::Decide(root, "social").stageB && sw::Decide(root, "profiler").stageB &&
               sw::Decide(root, "friends").stageB && sw::Decide(root, "cdn").stageB && !sw::Decide(root, "station").stageB;
        unlink(offF.c_str());
        unlink(onF.c_str());
        rmdir(dir);
    }
    Check("Decide_RealFolder", real);

    // 5. The texts: the start line and a feature's own line.
    const std::string s = sw::SummaryWith(Files());
    Check("Summary_NoFile",
          s.rfind("stage B: resources (default), createjoin (default), cosmetics (default), wording (default), "
                  "updates (default), earlyquit (default), social (default), friends (default), regions (default), login (default), "
                  "invite (default), cdn (default), friendspanel (default), changeconfig (default), scriptpatches (default), "
                  "queue (default), combat (default), maps (default), speed (default), pipelines (default), nullbuffers (default), "
                  "gameheap (default), fullview (default), drawset (default), leandraw (default), framewait (default), fencepool (default), uploadpools (default), vkheap (default), sharpmenu (default), settingspage (default), quit (default), foveation (default), effects (default); "
                  "stage A: packages (no on-file), veilnet (no on-file), station (no on-file), profiler (no on-file)",
                  0) == 0,
          s);
    const std::string t = sw::StageText("friends", sw::DecideWith(*sw::Find("friends"), Files("evr-off-friends"))) +
                          "|" + sw::StageText("regions", sw::Decision{true, sw::Why::kDefault}) + "|" +
                          sw::StageText("station", sw::Decision{false, sw::Why::kNoOnFile});
    Check("StageText", t == "A (evr-off-friends)|B ON (default)|A (evr-on-station absent)", t);

    std::printf("switches_test: %d failed\n", g_fail);
    return g_fail;
}
