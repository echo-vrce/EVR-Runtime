// The equipment station on Quest, stages A and B (station_quest.h).
#include "features/station/station_quest.h"

#include <dlfcn.h>
#include <link.h>
#include <unistd.h>

#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "crash/guard.h"
#include "features/station/station_core.h"
#include "features/station/station_pins.h"
#include "game/switches.h"
#include "log/log.h"

namespace evr::quest::station {
namespace {

namespace P = evr::quest::station::pins;

std::atomic<LineSink> g_sink{nullptr};
void Emit(const char* s) {
    if (LineSink k = g_sink.load()) k(s);
    else log::Log("%s", s);
}
void Emit(const std::string& s) { Emit(s.c_str()); }

std::atomic<bool> g_on{false};
std::atomic<bool> g_stageB{false};
std::atomic<bool> g_every{false};
std::atomic<bool> g_testTargets{false};
uint64_t g_testBase = 0, g_testPage = 0;

// Our page: the station reads it on worker threads, byte by byte (ldarb); we store changed bytes one at a time.
alignas(4096) uint8_t g_shadow[kPageSize];

// The game thread only (OnFrame).
uint64_t g_lastLook = 0;
uint64_t g_base = 0;      // the station lib's load address once found
int g_searches = 0;
bool g_gaveUp = false;
int g_pins = 0;           // 0 unchecked, 1 ok, -1 mismatch (stop for good)
uint64_t g_page = 0;      // &re33_ec_page (0 = not resolved yet)
Snap g_last;
bool g_lastValid = false;
Budget g_lines(kLookLines), g_changes(kChangeLines);
bool g_armed = false, g_down = false;
uint64_t g_orig = 0;      // the cached pointer before we armed
uint8_t g_lastHis[3] = {0, 0, 0};
bool g_saidPage = false, g_saidRange = false, g_saidWrite = false;
// The redraw poke (station_core.h, kMaxPokes): one of his cells nudged for one of his passes.
bool g_pokeWanted = false, g_pokePending = false, g_saidPokeCap = false;
int g_pokeK = -1, g_pokes = 0, g_finds = 0;
uint8_t g_pokeOrig = 0, g_pokeVal = 0;
uint64_t g_pokeAt = 0;
uint64_t g_nowForTest = 0;
Budget g_libLines(kLibLines);

constexpr int kMaxSearches = 900;  // 15 minutes of once-a-second lookups, then one line and stop

guard::Site s_pin("station.pins");
guard::Site s_pg("station.pg");
guard::Site s_page("station.page");

uint64_t NowNs() {
    if (g_nowForTest != 0) return g_nowForTest;
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

int FindLib(dl_phdr_info* info, size_t, void* out) {
    const char* n = info->dlpi_name;
    if (n == nullptr) return 0;
    const char* slash = std::strrchr(n, '/');
    const char* base = slash ? slash + 1 : n;
    if (std::strcmp(base, P::kLibName) != 0) return 0;
    *static_cast<uint64_t*>(out) = static_cast<uint64_t>(info->dlpi_addr);
    return 1;
}

uint64_t LocateLib() {
    if (g_testTargets.load()) return g_testBase;
    uint64_t at = 0;
    dl_iterate_phdr(&FindLib, &at);
    return at;
}

uint64_t LocatePage() {
    if (g_testTargets.load()) return g_testPage;
    return reinterpret_cast<uint64_t>(dlsym(RTLD_DEFAULT, P::kEcPageSymbol));
}

// [addr, addr + n) inside one mapping of /proc/self/maps whose permissions include 'w'.
bool Writable(uint64_t addr, uint64_t n) {
    addr &= ~0ull >> 8;  // a heap pointer has a tag in its top byte, the list has not
    FILE* f = std::fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    bool ok = false;
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long lo = 0, hi = 0;
        char perms[8] = {0};
        if (std::sscanf(line, "%llx-%llx %7s", &lo, &hi, perms) != 3) continue;
        if (addr >= lo && addr + n <= hi) {
            ok = perms[1] == 'w';
            break;
        }
    }
    std::fclose(f);
    return ok;
}

// The one write: an aligned 8-byte release store, only into a writable mapping, read back through the guard.
bool GuardedStore64(uint64_t addr, uint64_t v) {
    if ((addr & 7) != 0 || !Writable(addr, 8)) return false;
    __atomic_store_n(reinterpret_cast<uint64_t*>(addr), v, __ATOMIC_RELEASE);
    uint64_t back = 0;
    return guard::Read(s_pg, addr, &back, sizeof back) && back == v;
}

// One byte of HIS page, compare-and-swap: written only if it still holds `expect` (his own 250 ms rewrite wins a race),
// only into a writable mapping, after a guarded read.
bool GuardedCas8(uint64_t addr, uint8_t expect, uint8_t want) {
    uint8_t now = 0;
    if (!guard::Read(s_page, addr, &now, 1) || now != expect || !Writable(addr, 1)) return false;
    uint8_t e = expect;
    return __atomic_compare_exchange_n(reinterpret_cast<uint8_t*>(addr), &e, want, false, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
}

// A pending poke ends without his answer: his byte goes back to his value if it still holds ours.
void PutBackPoke(const char* why) {
    if (!g_pokePending) return;
    g_pokePending = false;
    const bool back = GuardedCas8(g_page + P::kCellsInPage + static_cast<uint64_t>(g_pokeK), g_pokeVal, g_pokeOrig);
    char b[200];
    std::snprintf(b, sizeof b, "station redraw poke ended (%s): his cell %d %s %u", why, g_pokeK,
                  back ? "put back to" : "already rewritten, not", g_pokeOrig);
    Emit(b);
}

// After a (re)arm: nudge one of his cells so his own rewrite raises the station redraw. `cells` = his n as we use them.
void TryPoke(const uint8_t* cells) {
    g_pokeWanted = false;
    uint8_t val = 0;
    const int k = PickPoke(cells, &val);
    if (k < 0) return;  // every column 0: nothing is hidden, no redraw wanted
    if (g_pokes >= kMaxPokes) {
        if (!g_saidPokeCap) {
            g_saidPokeCap = true;
            Emit("station: redraw pokes used up for this session: no more (said once)");
        }
        return;
    }
    ++g_pokes;
    char b[220];
    if (!GuardedCas8(g_page + P::kCellsInPage + static_cast<uint64_t>(k), cells[k], val)) {
        std::snprintf(b, sizeof b, "station redraw poke #%d not placed (his cell %d changed or not writable): his own "
                      "change raises the redraw", g_pokes, k);
        Emit(b);
        return;
    }
    g_pokePending = true;
    g_pokeK = k;
    g_pokeOrig = cells[k];
    g_pokeVal = val;
    g_pokeAt = NowNs();
    std::snprintf(b, sizeof b, "station redraw poke #%d: his cell %d %u -> %u until his next pass (he writes it back "
                  "and tells the stations to redraw)", g_pokes, k, g_pokeOrig, val);
    Emit(b);
}

// The station lib was unloaded or loaded again at another address: the old copy's memory is not touched (it may be
// gone); a pending poke is ended; the pins are checked again on the new copy before anything is written there.
void LibMoved(uint64_t now) {
    PutBackPoke("station lib moved");
    int n = 0;
    if (g_libLines.Take(&n)) {
        char b[220];
        std::snprintf(b, sizeof b, "station lib %s: 0x%llx -> 0x%llx; %s", now ? "loaded again elsewhere" : "unloaded",
                      static_cast<unsigned long long>(g_base), static_cast<unsigned long long>(now),
                      now ? "pins checked again before any write" : "looking for it again, nothing written");
        Emit(b);
    }
    g_base = now;
    g_armed = false;
    g_orig = 0;
    g_pokeWanted = false;
    if (g_pins == 1) g_pins = 0;
    if (now == 0) g_searches = 0;
}

bool PinsOkNow() {
    uint8_t head[16] = {0}, window[72] = {0};
    return guard::Read(s_pin, g_base + P::kNodeVaddr, head, sizeof head) &&
           guard::Read(s_pin, g_base + P::kWindowVaddr, window, sizeof window) && PinsMatch(head, window);
}

void CheckPins() {
    if (PinsOkNow()) {
        g_pins = 1;
        Emit("station pins 2/2 ok (execute_node_34396d3 head + its cells window at lib+0xfde0)");
        return;
    }
    g_pins = -1;
    Emit("station pins DIFFER or unreadable: not the 2.0.6 lift we read; looking at nothing more, writing nothing");
}

uint64_t Ours() { return reinterpret_cast<uint64_t>(&g_shadow[0]); }

// Stand down for good: put the original pointer back if it is still ours.
void StandDown(const char* why) {
    if (g_down) return;
    g_down = true;
    PutBackPoke("standing down");
    char b[220];
    if (g_armed) {
        uint64_t cur = 0;
        const bool readable = guard::Read(s_pg, g_base + P::kPgVaddr, &cur, sizeof cur);
        const bool restored = readable && cur == Ours() && GuardedStore64(g_base + P::kPgVaddr, g_orig);
        std::snprintf(b, sizeof b, "station stands down (%s): page pointer %s 0x%llx", why,
                      restored ? "restored to" : "NOT restored, it holds", static_cast<unsigned long long>(
                                                                               restored ? g_orig : cur));
        g_armed = false;
    } else {
        std::snprintf(b, sizeof b, "station stands down (%s): nothing was written", why);
    }
    Emit(b);
}

// Stage B, every pass once the pins matched: refresh the mirror from his page, then (re)point the cached pointer.
void MirrorPass() {
    if (g_down) return;
    if (g_page == 0) g_page = LocatePage();
    static uint8_t his[kPageSize];
    if (g_page == 0 || !guard::Read(s_page, g_page, his, sizeof his)) {
        if (g_armed) return StandDown("his page unreadable");
        if (!g_saidPage) {
            g_saidPage = true;
            Emit("station: his page (re33_ec_page) not resolved or unreadable: not arming (said once)");
        }
        return;
    }
    uint8_t* const cells = his + P::kCellsInPage;
    if (g_pokePending) {
        if (cells[g_pokeK] == g_pokeVal) {
            if (NowNs() - g_pokeAt >= kPokeTimeoutMs * 1000000ull) {
                g_pokeWanted = false;
                PutBackPoke("not rewritten within 3 s");
            }
            cells[g_pokeK] = g_pokeOrig;  // frozen: the station keeps seeing ours from his real n
        } else {
            g_pokePending = false;
            char b[200];
            std::snprintf(b, sizeof b, "station redraw asked: Ducky's afk_ec rewrote his cell %d after %llu ms (his "
                          "redraw follows >= 400 ms later)", g_pokeK,
                          static_cast<unsigned long long>((NowNs() - g_pokeAt) / 1000000ull));
            Emit(b);
        }
    }
    const uint8_t* n = cells;
    if (!SaneCounts(n)) {
        if (g_armed) return StandDown("his n outside 0..32");
        if (!g_saidRange) {
            g_saidRange = true;
            char b[160];
            std::snprintf(b, sizeof b, "station: his n %u/%u/%u outside 0..32: not arming (said once)", n[0], n[1],
                          n[2]);
            Emit(b);
        }
        return;
    }
    static uint8_t want[kPageSize];
    BuildMirror(his, want);
    for (size_t i = 0; i < kPageSize; ++i) {
        if (__atomic_load_n(&g_shadow[i], __ATOMIC_RELAXED) != want[i])
            __atomic_store_n(&g_shadow[i], want[i], __ATOMIC_RELEASE);
    }
    uint64_t cur = 0;
    if (!guard::Read(s_pg, g_base + P::kPgVaddr, &cur, sizeof cur)) {
        if (g_armed) {
            const uint64_t at = LocateLib();  // unloaded between two lookups: not a reason to stop for good
            if (at != g_base) return LibMoved(at);
            return StandDown("page pointer unreadable");
        }
        return;
    }
    if (!g_armed) {
        if (cur != 0 && cur != g_page) {  // neither unresolved nor his page: not the state we read
            return StandDown("page pointer holds an unknown value");
        }
        if (!GuardedStore64(g_base + P::kPgVaddr, Ours())) {
            if (!g_saidWrite) {
                g_saidWrite = true;
                Emit("station: page pointer not writable: not arming (said once)");
            }
            return;
        }
        g_armed = true;
        g_orig = cur;
        g_pokeWanted = true;  // the layout made at load used his n: ask for one redraw on the next pass
        std::memcpy(g_lastHis, n, 3);
        Emit(ArmedLine(cur, Ours(), n));
        return;
    }
    if (cur != Ours()) {
        // The lib's own first dlsym can land after our store (it then writes his page), or a fresh copy of the lib was
        // loaded at the same address (its pointer is null again): point it back, and ask for a redraw again.
        if ((cur == g_page || cur == 0) && GuardedStore64(g_base + P::kPgVaddr, Ours())) {
            if (g_orig == 0) g_orig = cur;
            g_pokeWanted = true;
        } else {
            return StandDown("page pointer changed by someone else");
        }
    }
    if (std::memcmp(g_lastHis, n, 3) != 0) {
        std::memcpy(g_lastHis, n, 3);
        int k = 0;
        if (g_changes.Take(&k)) Emit(ChangeLine(k, n));
    }
    if (g_pokeWanted && !g_pokePending) TryPoke(n);
}

void Look() {
    Snap s;
    uint64_t pg = 0;
    if (!guard::Read(s_pg, g_base + P::kPgVaddr, &pg, sizeof pg)) s.pg = PgState::kUnreadable;
    if (g_page == 0) g_page = LocatePage();
    if (s.pg != PgState::kUnreadable) {
        s.pg = pg == 0                       ? PgState::kNull
               : (g_page != 0 && pg == g_page) ? PgState::kEcPage
               : pg == Ours()                  ? PgState::kOurs
                                               : PgState::kOther;
    }
    if (g_page != 0 && guard::Read(s_page, g_page + P::kCellsInPage, s.cells, sizeof s.cells) &&
        guard::Read(s_page, g_page + P::kLayoutInPage, s.layout, sizeof s.layout)) {
        s.page = true;
    }
    if (g_lastValid && s == g_last) return;
    g_last = s;
    g_lastValid = true;
    int n = 0;
    if (g_lines.Take(&n)) Emit(LookLine(n, s));
}

}  // namespace

void Install(const std::string& root) {
    const bool wantB = evr::quest::switches::Decide(root, "station").stageB;  // evr-on-station, default off
    const bool off = FileExists(root + "/" + kOffFile);
    const bool look = FileExists(root + "/" + kSwitchFile);
    const bool b = wantB && !off;
    if (!b && !look) {
        Emit(off ? "station off (evr-off-station present): no lookup, no read, no write"
                 : "station off (no evr-on-station, no evr-observe-station): no lookup, no read, no write");
        return;
    }
    g_stageB.store(b);
    g_on.store(true, std::memory_order_release);
    if (b) {
        Emit("station installed stage=B (evr-on-station): once the lib is loaded and both pins match, the station's "
             "page pointer goes to our mirror of Ducky's page with the three cells at his n - 1, then one redraw is "
             "asked of his afk_ec");
    } else {
        Emit(off ? "station installed stage=A (evr-observe-station; evr-off-station beats evr-on-station): look only"
                 : "station installed stage=A (evr-observe-station): look only, writes nothing, hooks nothing");
    }
}

void OnFrame() {
    if (!g_on.load(std::memory_order_acquire)) return;
    bool slow = true;
    if (!g_every.load(std::memory_order_relaxed)) {
        const uint64_t now = NowNs();
        slow = now - g_lastLook >= 1000000000ull;
        if (slow) g_lastLook = now;
    }
    if (g_pins < 0 || g_gaveUp) return;
    if (g_base == 0) {
        if (!slow) return;
        g_base = LocateLib();
        if (g_base == 0) {
            if (++g_searches >= kMaxSearches) {
                g_gaveUp = true;
                Emit("station lib not loaded after 900 looks: stopping the lookup, writing nothing");
            }
            return;
        }
        int line = 0;
        if (g_finds++ == 0 || g_libLines.Take(&line)) {
            char b[160];
            std::snprintf(b, sizeof b, "station lib found after %d look(s)", g_searches + 1);
            Emit(b);
        }
    } else if (slow) {
        // Once a second: is the lib still the copy we found (a level change may unload it or load it elsewhere)?
        const uint64_t at = LocateLib();
        if (at != g_base) {
            LibMoved(at);
            if (g_base == 0) return;
        }
    }
    if (g_pins == 0) CheckPins();
    if (g_pins != 1) return;
    if (g_stageB.load(std::memory_order_relaxed) && !g_down) {
        if (slow && !PinsOkNow()) {
            g_pins = -1;
            return StandDown("a pin stopped matching");
        }
        MirrorPass();
    }
    if (slow) Look();
}

void SetLineSinkForTest(LineSink s) { g_sink.store(s); }
void SetEveryCallForTest(bool on) { g_every.store(on); }
void SetTargetsForTest(uint64_t libBase, uint64_t ecPage) {
    g_testBase = libBase;
    g_testPage = ecPage;
    g_testTargets.store(true);
}
void EnableForTest(bool stageB) {
    g_stageB.store(stageB);
    g_on.store(true);
}
void SetNowForTest(uint64_t ns) { g_nowForTest = ns; }
bool PokePendingForTest() { return g_pokePending; }
bool PinsCheckedOkForTest() { return g_pins == 1; }
bool ArmedForTest() { return g_armed; }
const uint8_t* ShadowForTest() { return g_shadow; }
void ResetForTest() {
    g_on.store(false);
    g_stageB.store(false);
    g_lastLook = 0;
    g_base = 0;
    g_searches = 0;
    g_gaveUp = false;
    g_pins = 0;
    g_page = 0;
    g_lastValid = false;
    g_lines.ResetForTest();
    g_changes.ResetForTest();
    g_armed = false;
    g_down = false;
    g_orig = 0;
    std::memset(g_lastHis, 0, sizeof g_lastHis);
    g_saidPage = g_saidRange = g_saidWrite = false;
    g_pokeWanted = g_pokePending = g_saidPokeCap = false;
    g_pokeK = -1;
    g_pokes = g_finds = 0;
    g_pokeOrig = g_pokeVal = 0;
    g_pokeAt = 0;
    g_nowForTest = 0;
    g_libLines.ResetForTest();
    std::memset(g_shadow, 0, sizeof g_shadow);
    guard::ResetSiteForTest(s_pin);
    guard::ResetSiteForTest(s_pg);
    guard::ResetSiteForTest(s_page);
}

}  // namespace evr::quest::station
