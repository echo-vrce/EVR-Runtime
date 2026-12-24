// Equipment station, the pure part (no game memory): the "ours from his" rule for the three cell counts, the mirror
// build, the sane range, the pin compare, the bounded line budget and the line texts. station_quest.cpp does the reads
// and the one pointer write.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::station {

constexpr int kLookLines = 48;    // "station look" lines per session (one per change)
constexpr int kChangeLines = 16;  // stage B: "station n" lines per session (one per change of the n values)
constexpr uint8_t kMaxSaneN = 32;  // his n outside 0..32: not his station counts; do nothing
constexpr size_t kPageSize = 0x1000;

// Stage B's redraw (lane ST2): the station places its cells only when it lays out (at load, and on the session event
// Ducky's afk_ec raises >= 400 ms after it changes one of his cells). Our pointer lands up to a second after the lib
// loads, so the layout made at load used his n. After each (re)arm we nudge ONE of his cells for one of his 250 ms
// passes; he writes it back and raises the redraw himself, which then reads our page. Bounded per session.
constexpr int kMaxPokes = 8;
constexpr uint64_t kPokeTimeoutMs = 3000;  // not rewritten by then: we put his byte back ourselves
constexpr int kLibLines = 8;               // "station lib reloaded / unloaded / found again" lines per session

// Which of his three cells to nudge and to what: the first column whose n is above 0, nudged to n - 1 (a value his
// rewrite always differs from). -1 = no column above 0 (nothing to hide, no redraw wanted).
int PickPoke(const uint8_t his[3], uint8_t* val);

// His n (Ducky's afk_ec: list count + 1 = items + the "next slot" lock) -> ours (items only, PC's VeilNet rule since
// 2026-12-20): n - 1, never below 0; his 0 (not published) stays 0.
uint8_t OursFromHis(uint8_t n);

// All three of his n within 0..kMaxSaneN.
bool SaneCounts(const uint8_t his[3]);

// ours = his page byte for byte, except the three cells at kCellsInPage, which hold OursFromHis. Both kPageSize bytes.
void BuildMirror(const uint8_t* his, uint8_t* ours);

// The pins: the node's first 16 bytes and the 72-byte cells window must both be byte-equal.
bool PinsMatch(const uint8_t head[16], const uint8_t window[72]);

enum class PgState { kNull = 0, kEcPage = 1, kOther = 2, kUnreadable = 3, kOurs = 4 };

struct Snap {
    PgState pg = PgState::kNull;
    bool page = false;           // re33_ec_page resolved and its bytes read
    uint8_t cells[3] = {0, 0, 0};
    uint8_t layout[6] = {0, 0, 0, 0, 0, 0};
    bool operator==(const Snap& o) const;
    bool operator!=(const Snap& o) const { return !(*this == o); }
};

// "station look #n: pg=ec_page cells=9/8/8 (items+lock) items-only=8/7/7 layout y=0/0/0 centre=0/0/0"
std::string LookLine(int n, const Snap& s);

// "station armed: page pointer 0x... -> 0x... (ours); n his 9/8/8, ours 8/7/7"
std::string ArmedLine(uint64_t before, uint64_t after, const uint8_t his[3]);
// "station n #k: his 9/8/8, ours 8/7/7"
std::string ChangeLine(int k, const uint8_t his[3]);

class Budget {
public:
    explicit Budget(int max) : max_(max) {}
    bool Take(int* n);  // true and n = 1.. while lines are left
    void ResetForTest() { used_.store(0); }

private:
    int max_;
    std::atomic<int> used_{0};
};

}  // namespace evr::quest::station
