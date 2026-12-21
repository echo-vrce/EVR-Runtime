// The GUILD row's state and rules on Quest (guild_row_quest.h). No libr15 dependency: the canvas calls come in as
// function pointers (guild_row_hooks.cpp sets the game's, the tests set stand-ins). Port of regions_pc.cpp:313-442.
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "features/regions/guild_hint.h"
#include "features/regions/guild_row_quest.h"
#include "features/regions/regions_logic.h"
#include "features/regions/regions_quest.h"
#include "log/log.h"
#include "menu/guild_row.h"

namespace evr::quest::regions {
namespace {

namespace gr = evr_guild_row;
using evr::quest::log::Log;
using ull = unsigned long long;
static_assert(sizeof(kStockHintText) == sizeof(gr::kStockHint), "hint text equals guild_row.h kStockHint");
static_assert(sizeof(kGuildHintText) == sizeof(gr::kHint), "hint text equals guild_row.h kHint");

std::atomic<CanvasNameFn> g_name{nullptr};
std::atomic<CanvasSetTextFn> g_setText{nullptr};
std::atomic<bool> g_guildRow{false};      // stage B: the game hid the AI row (no AI in this type): it is the GUILD row
std::atomic<int> g_guildPick{0};          // the GUILD row's pick: an index into the guild list (main first)
std::atomic<int> g_picked{-1};            // the row's value index the game looked up last (logged only)
std::atomic<int> g_regionKey{-1};         // the SERVER REGION value the game looked up last (kRegionKeys index)
std::atomic<void*> g_rowCanvas{nullptr};  // the row's canvas, as the game last showed or hid it
std::atomic<bool> g_rowTextDirty{false};  // the frame pass writes the GUILD texts again
std::atomic<bool> g_hovered[2];           // the arrows' hover sprites
std::atomic<unsigned> g_seenKeys{0};      // stage A: bit per wizard key logged (11 regions, 5 values, label, tooltip)
std::atomic<int> g_enableLogs{0};
std::atomic<int> g_armedLogged{0};

bool IsRowId(std::uint32_t id) {
    return id == gr::kPickerElement || id == gr::kRowElements[0] || id == gr::kRowElements[1] ||
           id == gr::kRowElements[2] || id == gr::kLeftArrowHover || id == gr::kRightArrowHover;
}

std::uint64_t NameOf(void* canvas) {
    const CanvasNameFn f = g_name.load();
    return (f != nullptr && canvas != nullptr) ? f(canvas) : 0;
}

// regions_pc.cpp IsRowElement: element 21 on the picker canvas, 49/53/57 on the row canvas.
bool IsRowElement(std::uint64_t name, std::uint32_t id) {
    if (id == gr::kPickerElement) return name == gr::kPickerCanvas;
    for (const std::uint32_t e : gr::kRowElements)
        if (e == id) return name == gr::kRowCanvas;
    return false;
}

}  // namespace

std::uint64_t FilterEnable(std::uint64_t canvasWord, std::uint64_t idWord, std::uint64_t onWord) {
    const auto id = static_cast<std::uint32_t>(idWord);
    if (!IsRowId(id) || StageNow() == 0) return onWord;  // every other element: untouched, nothing read
    void* canvas = reinterpret_cast<void*>(canvasWord);
    const bool on = static_cast<std::uint32_t>(onWord) != 0;
    const std::uint64_t name = NameOf(canvas);
    if (g_enableLogs.fetch_add(1) < 24)
        Log("regions: row Enable canvas=0x%llx name=0x%016llx id=%u on=%u%s", (ull)canvasWord, (ull)name, id, on ? 1 : 0,
            IsRowElement(name, id) ? " (row element)" : "");
    if (StageNow() < 2 || !RowArmed()) {  // stage A, or stage B without its address / token: look only
        if (g_guildRow.exchange(false)) SetHintActive(false);
        return onWord;
    }
    if (g_armedLogged.exchange(1) == 0) Log("regions: GUILD row armed (switch, address and token present)");
    // regions_pc.cpp:393-408: an arrow's hover sprite shown again while it is shown is a click.
    if ((id == gr::kLeftArrowHover || id == gr::kRightArrowHover) && g_guildRow.load() && canvas == g_rowCanvas.load()) {
        const int side = id == gr::kRightArrowHover ? 1 : 0;
        const bool was = g_hovered[side].exchange(on);
        if (on && was) {
            const int n = static_cast<int>(GuildsNow().size());
            const int next = gr::Step(g_guildPick.load(), side == 1 ? 1 : -1, n);
            if (next != g_guildPick.exchange(next)) WakeWorker();
            g_rowTextDirty.store(true);
        }
    }
    if (!IsRowElement(name, id)) return onWord;
    // regions_pc.cpp:409-418: the game hides the AI row for a type with no AI: it stays shown, as the GUILD row.
    const bool guildRow = !on;
    if (id != gr::kPickerElement) g_rowCanvas.store(canvas);
    if (g_guildRow.exchange(guildRow) != guildRow) {
        Log("regions: wizard row: %s", guildRow ? "GUILD" : "AI DIFFICULTY");
        SetHintActive(guildRow);
        WakeWorker();
    }
    if (guildRow) g_rowTextDirty.store(true);
    return 1;
}

void OnLookup(std::uint64_t table, std::uint64_t id) {
    if (table != gr::kWizardTable) return;
    int bit = -1;
    for (std::size_t k = 0; k < evr_regions::kRegionCount; ++k)
        if (evr_regions::kRegionKeys[k] == id) {
            g_regionKey.store(static_cast<int>(k));
            bit = static_cast<int>(k);
        }
    const int value = gr::ValueIndex(id);
    if (value >= 0) {
        g_picked.store(value);
        bit = 11 + value;
    }
    if (id == gr::kRowLabelKey) bit = 16;
    if (id == gr::kTooltipKey) bit = 17;
    if (bit >= 0 && (g_seenKeys.fetch_or(1u << bit) & (1u << bit)) == 0)
        Log("regions: LocLookup wizard key 0x%016llx (%s %d)", (ull)id,
            bit < 11 ? "region" : bit < 16 ? "value" : "row", bit < 11 ? bit : bit < 16 ? bit - 11 : bit - 16);
}

// regions_pc.cpp WriteRowTexts: the GUILD row's label and value (the game writes them only for a type with AI).
void OnRowFrame() {
    if (!g_guildRow.load() || !g_rowTextDirty.exchange(false)) return;
    const CanvasSetTextFn set = g_setText.load();
    void* canvas = g_rowCanvas.load();
    if (set == nullptr || canvas == nullptr) return;
    const std::vector<evr_guild_row::Guild> guilds = GuildsNow();
    const evr_guild_row::Guild* g = gr::Pick(guilds, g_guildPick.load());
    const std::string name = g != nullptr ? gr::Shown(g->name) : std::string(gr::kNoGuild);
    // Quest's SetText copies the text into the element (F4 1c), so no pointer has to outlive the call.
    const bool ok = set(canvas, gr::kLabelElement, gr::kRowLabel) != 0 && set(canvas, gr::kValueElement, name.c_str()) != 0;
    if (g == nullptr)
        Log("regions: GUILD row shows %s%s", gr::kNoGuild, ok ? "" : " (write failed)");
    else
        Log("regions: GUILD row shows guild %d of %zu%s", g_guildPick.load() % static_cast<int>(guilds.size()) + 1,
            guilds.size(), ok ? "" : " (write failed)");
}

std::string ChosenGuild() {
    if (!g_guildRow.load()) return std::string();
    const std::vector<evr_guild_row::Guild> guilds = GuildsNow();  // empty until Atlas's list arrived
    const evr_guild_row::Guild* g = gr::Pick(guilds, g_guildPick.load());
    return g != nullptr ? g->id : std::string();
}

std::string CodeForShownRegion() {
    const int key = g_regionKey.load();
    const std::vector<std::string> written = WrittenNow();
    if (key < 0 || written.empty()) return std::string();
    return CodeForLabel(written[static_cast<std::size_t>(key) % written.size()]);
}

std::uint64_t CanvasAssetId(void* canvas) {
    if (canvas == nullptr) return 0;
    const auto* c = static_cast<const unsigned char*>(canvas);
    const auto* res = *reinterpret_cast<const unsigned char* const*>(c + kCanvasResourceOffset);
    if (res == nullptr) return 0;
    return *reinterpret_cast<const std::uint64_t*>(res + kResourceNameOffset);
}

void SetCanvasCallsForTest(CanvasNameFn name, CanvasSetTextFn setText) {
    g_name.store(name);
    g_setText.store(setText);
}
void SetCanvasCalls(CanvasNameFn name, CanvasSetTextFn setText) { SetCanvasCallsForTest(name, setText); }

void ResetRowForTests() {
    g_guildRow = false;
    g_guildPick = 0;
    g_picked = -1;
    g_regionKey = -1;
    g_rowCanvas = nullptr;
    g_rowTextDirty = false;
    g_hovered[0] = false;
    g_hovered[1] = false;
    g_seenKeys = 0;
    g_enableLogs = 0;
    g_armedLogged = 0;
    SetHintActive(false);
}
int RowPickForTest() { return g_guildPick.load(); }
bool RowIsGuildForTest() { return g_guildRow.load(); }

}  // namespace evr::quest::regions
