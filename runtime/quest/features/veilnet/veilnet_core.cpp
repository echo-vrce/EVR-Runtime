// VeilNet stage A, the platform-free part (veilnet_core.h).
#include "features/veilnet/veilnet_core.h"

#include <cstdio>

namespace evr::quest::veilnet {

using ull = unsigned long long;

namespace {
// READ runtime/src/combat/veilnet.cpp:569-572 (echo_combat, echo_combat_private, echo_combat_public_ai,
// echo_combat_private_ai). MatchIsCombat in the Quest game knows three more (VN1 sec. 5); the line shows both.
constexpr uint64_t kPcTypes[] = {0x3d5c3976578a321aULL, 0x33bbf6842df97a3fULL, 0x4311cb2c132e9299ULL,
                                 0x61fc299f53160641ULL};
// PC LEVEL_SYM (READ veilnet.cpp:612-613): dyson, combustion, fission, gauss (values VN1 sec. 5).
constexpr uint64_t kPcLevels[] = {0x43e2da7914642604ULL, 0x42670f2bed45703cULL, 0xdf5ca7b7dfa383d4ULL,
                                  0x43e2da7a0c623a19ULL};
const char* YN(bool b) { return b ? "yes" : "no"; }
}  // namespace

bool PcCombatType(uint64_t type) {
    for (uint64_t t : kPcTypes)
        if (t == type) return true;
    return false;
}

bool PcCombatLevel(uint64_t level) {
    for (uint64_t l : kPcLevels)
        if (l == level) return true;
    return false;
}

bool NetSnap::operator==(const NetSnap& o) const {
    return ng == o.ng && handle == o.handle && imp == o.imp && lock == o.lock && gatesCalled == o.gatesCalled &&
           server == o.server && type == o.type && level == o.level && isCombat == o.isCombat;
}

const char* DestClass(uint64_t dest, uint64_t server) {
    if (dest == server) return "server";
    if (dest == kPeerAllPeers) return "all";
    return "other";
}

std::string NetGameLine(int n, const NetSnap& s) {
    char b[320];
    if (!s.gatesCalled) {
        std::snprintf(b, sizeof b, "veilnet netgame #%d ng=%s handle=%s imp=%s lock=%s gates=not-called", n, YN(s.ng),
                      YN(s.handle), YN(s.imp), YN(s.lock));
        return b;
    }
    const bool pc = PcCombatType(s.type) && PcCombatLevel(s.level);
    std::snprintf(b, sizeof b,
                  "veilnet netgame #%d ng=%s handle=%s imp=%s lock=%s server=0x%016llx type=0x%016llx "
                  "level=0x%016llx combat=%s (MatchIsCombat=%d pc_type=%s pc_level=%s)",
                  n, YN(s.ng), YN(s.handle), YN(s.imp), YN(s.lock), static_cast<ull>(s.server),
                  static_cast<ull>(s.type), static_cast<ull>(s.level), YN(s.isCombat == 1 && pc), s.isCombat,
                  YN(PcCombatType(s.type)), YN(PcCombatLevel(s.level)));
    return b;
}

std::string DeliverTypeLine(int k, uint64_t type, uint64_t size, bool fromServer, bool fromSelf) {
    char b[200];
    std::snprintf(b, sizeof b, "veilnet deliver type #%d type=0x%016llx size=%llu from_server=%s from_self=%s%s", k,
                  static_cast<ull>(type), static_cast<ull>(size), YN(fromServer), YN(fromSelf),
                  type == kVeilNetType ? " (VEILNET)" : "");
    return b;
}

std::string SendLine(int n, uint64_t type, uint32_t mode, uint64_t size, const char* dest, uint64_t channel,
                     uint64_t key, float weight) {
    char b[240];
    std::snprintf(b, sizeof b,
                  "veilnet send #%d type=0x%016llx mode=%u size=%llu dest=%s channel=0x%016llx key=0x%016llx "
                  "weight=%.3f%s",
                  n, static_cast<ull>(type), mode, static_cast<ull>(size), dest, static_cast<ull>(channel),
                  static_cast<ull>(key), static_cast<double>(weight), type == kVeilNetType ? " (VEILNET)" : "");
    return b;
}

std::string OursLine(int n, const char* dir, uint64_t size, const unsigned char* head, int headLen) {
    char hex[40] = {0};
    if (headLen > 16) headLen = 16;
    for (int i = 0; i < headLen; ++i) std::snprintf(hex + 2 * i, 3, "%02x", head[i]);
    char b[160];
    std::snprintf(b, sizeof b, "veilnet OURS %s #%d size=%llu head=%s", dir, n, static_cast<ull>(size),
                  headLen > 0 ? hex : (head ? "(empty)" : "(unread)"));
    return b;
}

std::string SummaryLine(const char* dir, uint64_t calls, int distinct, bool distinctCapped, uint64_t ours,
                        uint64_t otherInstance) {
    char b[200];
    std::snprintf(b, sizeof b, "veilnet %s summary calls=%llu distinct=%d%s ours=%llu other_instance=%llu", dir,
                  static_cast<ull>(calls), distinct, distinctCapped ? "+" : "", static_cast<ull>(ours),
                  static_cast<ull>(otherInstance));
    return b;
}

std::string HashCheckLine(uint64_t value) {
    char b[200];
    std::snprintf(b, sizeof b, "veilnet hashcheck SR15NetBotRPC::TypeId=0x%016llx want 0xd29e69cbb5e9f53a: %s",
                  static_cast<ull>(value), value == 0xd29e69cbb5e9f53aULL ? "MATCH" : "DIFFERS");
    return b;
}

int Distinct::Add(uint64_t v) {
    if (full_.load(std::memory_order_relaxed)) return -1;
    // Lock-free scan of what is published (a value is written before n_ is raised with release); the mutex only for
    // a value not seen yet (rare: once per new type).
    const int seen = n_.load(std::memory_order_acquire);
    for (int i = 0; i < seen; ++i)
        if (v_[i] == v) return -1;
    std::lock_guard<std::mutex> lk(mu_);
    const int n = n_.load(std::memory_order_relaxed);
    for (int i = seen; i < n; ++i)
        if (v_[i] == v) return -1;
    if (n >= kDistinctCap) return full_.store(true), -1;
    v_[n] = v;
    n_.store(n + 1, std::memory_order_release);
    return n;
}

void Distinct::ResetForTest() {
    std::lock_guard<std::mutex> lk(mu_);
    n_.store(0);
    full_.store(false);
}

}  // namespace evr::quest::veilnet
