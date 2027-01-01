// Nothing in view is left out: the culling view holds both eyes, and no piece waits for an occlusion test that Quest
// does not have. README.md. On by default; off with <root>/evr-off-fullview.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::fullview {

class Sight;

/// Before Install: where the bytes of the level's table (sight.h) come from; empty: there is none.
void SetSightSource(std::string (*source)());
/// The same for the pieces of combat's part of the Christmas lobby.
void SetCombatSource(std::string (*source)());
/// The same for the table of models drawn whole or not at all (movers.h).
void SetMoversSource(std::string (*source)());
/// Once, after game/'s identity check.
void Install(void* libr15, std::uint64_t bias, const std::string& root);

/// Where the first eye was and how many pieces were hidden there; -1: the table was not used since the last call.
int View(float* eye);

/// Which meshes of a CGScene (a model the table of movers.h has) cannot be seen now; their addresses go into *hidden for kSome.
enum class Unseen { kNone, kSome, kAll };
Unseen UnseenMeshes(const void* scene, std::vector<std::uint64_t>* hidden);
/// Before Install: the table of lobby-wide models (blocks.h).
void SetBlocksSource(std::string (*source)());
/// Before Install: the same two tables for the ordinary lobby with combat's part, and whether the lobby is the Christmas one.
void SetPlainSources(std::string (*movers)(), std::string (*blocks)(), bool (*isChristmas)());
struct Run;
/// The stretches of its index list to draw for this CGDrawData; 0: as it is, or not at all when *hidden.
std::size_t PlanDraw(std::uint64_t mesh, const void* drawData, std::uint32_t* first, std::uint32_t* count, Run* runs, bool* hidden);
/// A CGDrawDataSet of this mesh is about to be collected for the frame. False: none of it can be seen, leave it out.
/// Otherwise its draws are known to MeshOf when they run, later and with no word of their mesh.
bool Collect(std::uint64_t mesh, const void* set);
std::uint64_t MeshOf(const void* drawData);  // 0: not one of the table's, or not of this frame
struct Look;
class Movers;
class Blocks;
void SetBlocksForTest(const Blocks* blocks, std::vector<Look> looks, bool level);
void SetPlainForTest(const Movers* movers, const Blocks* blocks, bool (*isChristmas)());
struct Matrix;
void LookForTest(const Matrix& view, float x, float y, float z);
void SetForTest(const Movers* movers, std::vector<Look> looks, bool level);

bool HideCombatForTest(void* system, std::string (*source)(), float x, float y, float z, bool lobby, void (*place)(std::uint32_t handle, float* sphere));

/// Tests: the occlusion system's update, on a stand-in object.
void ShowAll(void* system);
/// In the table's level: shows every piece but those `seen` has not; elsewhere writes nothing.
/// `sphere` reads a piece's place: the middle and radius of its sphere or of its box. Returns how many. Not for two threads at once.
struct Probe {  // for the log: the list that fits best
    std::uint32_t listed = 0, inTable = 0, boxes = 0, found = 0;
    std::uint32_t piece = 0;  // the first one that is not where the table has it, and its sphere
    float sphere[4] = {};
};
/// Pieces that the runtime put into the level's list and the table does not know: `count` of them from number `first`.
/// Those behind them have moved up by `count`.
struct Added {
    std::uint32_t first = 0, count = 0;
};
/// For combat's part: its lobby terminal (combat_terminal.h).
void SetAddedToCombat(Added added);

std::uint32_t HidePieces(void* system, const Sight& sight, const std::vector<std::uint8_t>& seen,
                         void (*sphere)(void* frustum, std::uint32_t handle, bool box, float* out), std::uint32_t* matched, Probe* probe = nullptr, Added added = {});

}  // namespace evr::quest::fullview
