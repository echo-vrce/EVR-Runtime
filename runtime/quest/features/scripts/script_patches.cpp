#include "features/scripts/script_patches.h"

#include <dlfcn.h>
#include <elf.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "features/earlyquit/earlyquit_core.h"
#include "features/scripts/scripts_quest.h"
#include "game/switches.h"
#include "log/log.h"
#include "menu/wording.h"

namespace evr::quest::scriptpatches {
namespace {

enum class Kind { kAlways, kNotice, kQuitPage };

struct Node {
    const char* lib;
    std::uint32_t fn, words, at;  // the function's address and length, and the word to replace
    std::uint64_t hash;           // FNV-1a over the function's other words
    std::uint32_t stock, ours;
    Kind kind;
};

// The scripts of the store APK (2023). Each node's name is in the library's own symbol table.
constexpr Node kNodes[] = {
    // The tablet's HOME asks feature bit 5, on = the notice page. `csel x0,x9,x10,ne` -> `mov x0,x9`: go home.
    {"lib18000621255c6ea5.so", 0x284bc, 33, 29, 0x1695d2ceab89d5a0ULL, 0x9a8a1120, 0xaa0903e0, Kind::kNotice},  // execute_node_dfb343f6
    // The FIND MATCH bar's two "locked out" tests on bit 1; the rest return `mov w0,wzr`: false.
    {"lib17d77f27d465760b.so", 0x622a4, 98, 93, 0xb2790d4f0498670cULL, 0x12000100, 0x2a1f03e0, Kind::kAlways},  // expression_bb3fac9a_condition
    {"lib17d77f27d465760b.so", 0x62d50, 98, 93, 0xfb4c5ba56c027277ULL, 0x12000100, 0x2a1f03e0, Kind::kAlways},  // expression_bed64604_condition
    // The main menu's EARLY QUIT page.
    {"libc18bafab7b6faa62.so", 0x11ea8, 80, 76, 0x25e27ad3f540c51bULL, 0x0a100100, 0x2a1f03e0, Kind::kQuitPage},  // expression_3b982293_condition
    // The main menu's EARLY QUIT card: never shown.
    {"lib346ee5436c2e559e.so", 0xfff0, 52, 48, 0xfacf7ff4268f6a27ULL, 0x0a0d0100, 0x2a1f03e0, Kind::kAlways},  // expression_d41d4a30_shouldexecute
    {"lib346ee5436c2e559e.so", 0x10144, 52, 48, 0x80afa33b692659eaULL, 0x0a0d0100, 0x2a1f03e0, Kind::kAlways},  // expression_e3ad31c7_shouldexecute
    // FRIENDS in the main menu and in the match menu opens Meta's invite window, which does nothing any more. Both scripts
    // take the button away when "the headset is a Quest" is false, as on PC.
    {"lib991bbec05cde117f.so", 0x217f8, 39, 35, 0x7dbd98557ce5df8dULL, 0x0a0c0160, 0x2a1f03e0, Kind::kAlways},  // expression_3d9aa682_condition
    {"libbeaac7bfb1ce12bd.so", 0x2f164, 39, 35, 0xda9fa976e3547334ULL, 0x0a0c0160, 0x2a1f03e0, Kind::kAlways},  // expression_3fe3116c_condition
    // QUIT in a match: the same test skips "are you sure", because the headset's own window asked (features/quit).
    {"libbeaac7bfb1ce12bd.so", 0x304f0, 39, 35, 0x79748d0102301a47ULL, 0x0a0c0160, 0x2a1f03e0, Kind::kAlways},  // expression_8447c363_condition
    {"lib9ec2d0066a8f2b85.so", 0x20ff8, 39, 35, 0xd3a335b287c41d6dULL, 0x0a0c0160, 0x2a1f03e0, Kind::kAlways},  // expression_ad05ab88_condition
};
constexpr std::size_t kNodeCount = sizeof kNodes / sizeof kNodes[0];
// The only script with texts of evr_wording::kRewrites (all 465 were searched).
constexpr const char* kTextLib = "lib30b4ca0fb0a1ee02.so";

std::mutex g_mutex;
std::atomic<bool> g_on{false}, g_notice{false}, g_quit{false};
std::string g_path[kNodeCount];  // how the script was opened; empty = not loaded or it differs
std::uint8_t* g_base[kNodeCount] = {};

std::uint32_t Wanted(const Node& n) {
    const bool stock = (n.kind == Kind::kNotice && g_notice) || (n.kind == Kind::kQuitPage && g_quit);
    return stock ? n.stock : n.ours;
}

bool Matches(const Node& n, const std::uint8_t* base) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    std::uint32_t w = 0, at = 0;
    for (std::uint32_t i = 0; i < n.words; ++i) {
        std::memcpy(&w, base + n.fn + i * 4, 4);
        if (i == n.at) at = w;
        else h = (h ^ w) * 0x100000001b3ULL;
    }
    return h == n.hash && (at == n.stock || at == n.ours);
}

bool Write(const Node& n, std::uint8_t* base) {
    std::uint8_t* at = base + n.fn + n.at * 4;
    std::uint32_t now = 0;
    std::memcpy(&now, at, 4);
    return now == Wanted(n) || earlyquit::WriteCodeWord(at, Wanted(n));
}

/// The first segment (code and constants) of the library mapped at `base`.
std::size_t FirstSegment(const std::uint8_t* base) {
    Elf64_Ehdr eh;
    std::memcpy(&eh, base, sizeof eh);
    if (std::memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) return 0;
    for (int i = 0; i < eh.e_phnum; ++i) {
        Elf64_Phdr ph;
        std::memcpy(&ph, base + eh.e_phoff + i * sizeof ph, sizeof ph);
        if (ph.p_type == PT_LOAD) return ph.p_vaddr == 0 ? ph.p_filesz : 0;
    }
    return 0;
}

bool WriteBytes(std::uint8_t* at, const std::string& bytes) {
    const auto start = reinterpret_cast<std::uintptr_t>(at), end = start + bytes.size();
    for (std::uintptr_t a = start & ~std::uintptr_t{3}; a < end; a += 4) {
        std::uint8_t w[4];
        std::memcpy(w, reinterpret_cast<const void*>(a), 4);
        for (int i = 0; i < 4; ++i)
            if (a + i >= start && a + i < end) w[i] = static_cast<std::uint8_t>(bytes[a + i - start]);
        std::uint32_t v;
        std::memcpy(&v, w, 4);
        if (!earlyquit::WriteCodeWord(reinterpret_cast<void*>(a), v)) return false;
    }
    return true;
}

int Reword(std::uint8_t* base) {
    const std::size_t size = FirstSegment(base);
    int n = 0;
    for (const evr_wording::Rewrite& r : evr_wording::kRewrites)
        for (const std::size_t at : evr_wording::FindWhole(base, size, r.stock)) {
            const char* ours = evr_wording::InPlace(base, size, at, r);
            if (ours == nullptr) continue;
            std::string text = ours;
            if (text.size() < std::strlen(r.stock)) text.resize(std::strlen(r.stock), '\0');
            n += WriteBytes(base + at, text) ? 1 : 0;
        }
    return n;
}

void Loaded(const std::string& name, std::uint8_t* base, const char* path) {
    const Applied a = Apply(name, base);
    if (a.nodesWanted == 0 && name != kTextLib) return;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (std::size_t i = 0; i < kNodeCount; ++i)
            if (name == kNodes[i].lib) g_path[i] = g_base[i] ? path : "";
    }
    log::Log("scriptpatches: %s: %d of %d nodes, %d texts", name.c_str(), a.nodes, a.nodesWanted, a.texts);
}

void Rewrite(Kind kind) {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (std::size_t i = 0; i < kNodeCount; ++i) {
        if (kNodes[i].kind != kind || g_path[i].empty()) continue;
        void* h = dlopen(g_path[i].c_str(), RTLD_NOW | RTLD_NOLOAD);  // held open while we write; null = unloaded
        if (h == nullptr) {
            g_path[i].clear();
            continue;
        }
        if (scripts::BaseOf(h) == g_base[i] && Matches(kNodes[i], g_base[i])) Write(kNodes[i], g_base[i]);
        dlclose(h);
    }
}

}  // namespace

Applied Apply(const std::string& name, std::uint8_t* base) {
    Applied out;
    if (base == nullptr) return out;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (std::size_t i = 0; i < kNodeCount; ++i) {
        const Node& n = kNodes[i];
        if (name != n.lib) continue;
        ++out.nodesWanted;
        g_base[i] = nullptr;
        if (n.fn + n.words * 4 > FirstSegment(base) || !Matches(n, base) || !Write(n, base)) continue;
        g_base[i] = base;
        ++out.nodes;
    }
    if (name == kTextLib) out.texts = Reword(base);
    return out;
}

void Install(const std::string& root) {
    const switches::Decision sw = switches::Decide(root, "scriptpatches");
    g_on = sw.stageB;
    log::Log("scriptpatches: stage %s", switches::StageText("scriptpatches", sw).c_str());
    if (sw.stageB) scripts::OnLoaded(&Loaded);
}

bool On() { return g_on; }

void SetNoticePending(bool pending) {
    if (g_notice.exchange(pending) != pending) Rewrite(Kind::kNotice);
}
void SetQuitReported(bool reported) {
    if (g_quit.exchange(reported) != reported) Rewrite(Kind::kQuitPage);
}

void ResetForTests() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_on = g_notice = g_quit = false;
    for (std::size_t i = 0; i < kNodeCount; ++i) g_path[i].clear(), g_base[i] = nullptr;
}

}  // namespace evr::quest::scriptpatches
