// Equipment station, the pure part (station_core.h).
#include "features/station/station_core.h"

#include <cstdio>
#include <cstring>

#include "features/station/station_pins.h"

namespace evr::quest::station {

uint8_t OursFromHis(uint8_t n) { return n > 0 ? static_cast<uint8_t>(n - 1) : 0; }

int PickPoke(const uint8_t his[3], uint8_t* val) {
    for (int k = 0; k < 3; ++k) {
        if (his[k] > 0) {
            *val = static_cast<uint8_t>(his[k] - 1);
            return k;
        }
    }
    return -1;
}

bool SaneCounts(const uint8_t his[3]) { return his[0] <= kMaxSaneN && his[1] <= kMaxSaneN && his[2] <= kMaxSaneN; }

void BuildMirror(const uint8_t* his, uint8_t* ours) {
    std::memcpy(ours, his, kPageSize);
    for (uint32_t k = 0; k < 3; ++k) ours[pins::kCellsInPage + k] = OursFromHis(his[pins::kCellsInPage + k]);
}

bool PinsMatch(const uint8_t head[16], const uint8_t window[72]) {
    return std::memcmp(head, pins::kNodeHead, sizeof pins::kNodeHead) == 0 &&
           std::memcmp(window, pins::kWindow, sizeof pins::kWindow) == 0;
}

bool Snap::operator==(const Snap& o) const {
    return pg == o.pg && page == o.page && std::memcmp(cells, o.cells, sizeof cells) == 0 &&
           std::memcmp(layout, o.layout, sizeof layout) == 0;
}

namespace {
const char* PgName(PgState p) {
    switch (p) {
        case PgState::kNull: return "null";
        case PgState::kEcPage: return "ec_page";
        case PgState::kOther: return "other";
        case PgState::kUnreadable: return "unreadable";
        case PgState::kOurs: return "ours";
    }
    return "?";
}
}  // namespace

std::string LookLine(int n, const Snap& s) {
    char b[240];
    if (!s.page) {
        std::snprintf(b, sizeof b, "station look #%d: pg=%s page=unresolved", n, PgName(s.pg));
        return b;
    }
    std::snprintf(b, sizeof b,
                  "station look #%d: pg=%s cells=%u/%u/%u (items+lock) items-only=%u/%u/%u layout "
                  "y=%d/%d/%d centre=%d/%d/%d",
                  n, PgName(s.pg), s.cells[0], s.cells[1], s.cells[2], OursFromHis(s.cells[0]),
                  OursFromHis(s.cells[1]), OursFromHis(s.cells[2]), static_cast<int8_t>(s.layout[0]),
                  static_cast<int8_t>(s.layout[1]), static_cast<int8_t>(s.layout[2]),
                  static_cast<int8_t>(s.layout[3]), static_cast<int8_t>(s.layout[4]),
                  static_cast<int8_t>(s.layout[5]));
    return b;
}

std::string ArmedLine(uint64_t before, uint64_t after, const uint8_t his[3]) {
    char b[200];
    std::snprintf(b, sizeof b, "station armed: page pointer 0x%llx -> 0x%llx (ours); n his %u/%u/%u, ours %u/%u/%u",
                  static_cast<unsigned long long>(before), static_cast<unsigned long long>(after), his[0], his[1],
                  his[2], OursFromHis(his[0]), OursFromHis(his[1]), OursFromHis(his[2]));
    return b;
}

std::string ChangeLine(int k, const uint8_t his[3]) {
    char b[120];
    std::snprintf(b, sizeof b, "station n #%d: his %u/%u/%u, ours %u/%u/%u", k, his[0], his[1], his[2],
                  OursFromHis(his[0]), OursFromHis(his[1]), OursFromHis(his[2]));
    return b;
}

bool Budget::Take(int* n) {
    const int k = used_.fetch_add(1) + 1;
    if (k > max_) {
        used_.store(max_ + 1);
        return false;
    }
    *n = k;
    return true;
}

}  // namespace evr::quest::station
