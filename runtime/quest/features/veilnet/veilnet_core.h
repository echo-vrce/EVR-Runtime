// VeilNet stage A, the platform-free part: the constants of the PC feature, the bounded tables and the line text.
// No game memory, no hooks, no clock here (veilnet_quest.cpp owns those), so every line can be tested as text.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace evr::quest::veilnet {

// PC runtime/src/combat/veilnet.cpp:964-967 (VEILNET_MSG, PEER_SELF, PEER_ALL_PEERS); Quest values MEASURED by VN1
// (sec. 4: SPeer sentinels set by the static initializer at 0x00f72868; sec. 6: the type reproduced with the game's
// own CMatSym::Hash). The project's symbol.h does NOT give this type: keep the constant.
constexpr uint64_t kVeilNetType = 0x034856d16f0cb56aULL;
constexpr uint64_t kPeerSelf = 0xfffffffffffffffcULL;
constexpr uint64_t kPeerAllPeers = 0xfffffffffffffffdULL;

// Bounds (VS1 brief item 2).
constexpr int kFirstDistinctDelivered = 24;  // distinct types logged on the delivery side
constexpr int kFirstSends = 24;              // calls logged on the send side
constexpr int kOursLines = 40;               // lines for our type, both directions together, per session
constexpr int kNetGameLines = 64;            // netgame change lines per session
constexpr int kDistinctCap = 256;            // distinct types counted for the summaries (counted, not logged)
constexpr uint64_t kSummaryEveryNs = 60ull * 1000 * 1000 * 1000;

// PC's combat gate (READ veilnet.cpp:568-573 types, :612-613 levels; values VN1 sec. 5).
bool PcCombatType(uint64_t type);
bool PcCombatLevel(uint64_t level);

// One look at the netgame (OnFrame, at most once a second).
struct NetSnap {
    bool ng = false, handle = false, imp = false, lock = false;  // non-zero yes/no
    bool gatesCalled = false;  // false: a gate's first loads were unreadable, the four values below are unknown
    uint64_t server = 0, type = 0, level = 0;
    int isCombat = -1;  // MatchIsCombat(ng): 0/1, -1 unknown
    bool operator==(const NetSnap& o) const;
    bool operator!=(const NetSnap& o) const { return !(*this == o); }
};

// "dest" of a send as the brief asks for it: server / all / other.
const char* DestClass(uint64_t dest, uint64_t server);

// The texts (without the "[EVR] " the log adds). Each is one line.
std::string NetGameLine(int n, const NetSnap& s);
std::string DeliverTypeLine(int k, uint64_t type, uint64_t size, bool fromServer, bool fromSelf);
std::string SendLine(int n, uint64_t type, uint32_t mode, uint64_t size, const char* dest, uint64_t channel,
                     uint64_t key, float weight);
std::string OursLine(int n, const char* dir, uint64_t size, const unsigned char* head, int headLen);
std::string SummaryLine(const char* dir, uint64_t calls, int distinct, bool distinctCapped, uint64_t ours,
                        uint64_t otherInstance);
std::string HashCheckLine(uint64_t value);

// First-N distinct values (thread-safe; a mutex only until the table is full, then one relaxed load).
class Distinct {
public:
    // Index of a NEW value (0-based), -1 when seen before or when the table is full.
    int Add(uint64_t v);
    int Count() const { return n_.load(std::memory_order_relaxed); }
    bool Full() const { return full_.load(std::memory_order_relaxed); }
    void ResetForTest();

private:
    std::mutex mu_;
    uint64_t v_[kDistinctCap] = {};
    std::atomic<int> n_{0};
    std::atomic<bool> full_{false};
};

// A per-session line budget: Take() is true for the first `max` calls, then false for ever.
class Budget {
public:
    explicit constexpr Budget(int max) : max_(max) {}
    bool Take(int* n) {  // *n = 1-based line number
        if (used_.load(std::memory_order_relaxed) >= max_) return false;  // spent: no more increments (no overflow)
        const int k = used_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n) *n = k;
        return k <= max_;
    }
    void ResetForTest() { used_.store(0); }

private:
    const int max_;
    std::atomic<int> used_{0};
};

}  // namespace evr::quest::veilnet
