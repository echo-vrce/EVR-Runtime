// The rules between VeilNet and afk_ec (the EchoCombat layer inside libvrapi.so). Pure logic: no sockets, no game
// memory, no clock, so it is tested on any host (tests/test_link.cpp). combat_quest.cpp owns the hooks and the lock.
//
// afk_ec plays VeilNet's client over raw UDP, as PC did up to 2026-12-19. It keeps doing the game side (tokens, RULES,
// lists, pause, map switch); this class sits between it and the network and gives it what PC has had since
// (runtime/src/combat/veilnet.cpp Handle, HookedDeliver, the hello loop, UpdateGearLists):
//   * VeilNet over the game's own connection, while the server answers there. Raw packets are then neither sent nor taken.
//   * A raw packet counts only when it comes from the game server being played on.
//   * SERIES-10 ONLY and LOADOUTS only in Combat.
//   * A server without EchoCombat gets stock lists: afk_ec is told LOADOUTS CLASSIC, as PC sets it itself.
// What afk_ec must be told is handed to it as if it had arrived on the game's socket (Inject).
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <deque>

#include "maps/lobby_ask_rules.h"

namespace evr::quest::combat {

struct Packet {
    uint32_t magic = 0x4c564345;  // "ECVL"
    uint8_t type = 0;
    uint8_t pad[3] = {};
    uint32_t id = 0;
    uint32_t magic2 = 0x4c494556;  // "VEIL"
};
static_assert(sizeof(Packet) == 16, "VeilNet packets are 16 bytes");

inline Packet Make(char type, uint32_t id) {
    Packet p;
    p.type = static_cast<uint8_t>(type);
    p.id = id;
    return p;
}

inline bool ReadPacket(const void* data, uint64_t size, Packet* out) {
    if (data == nullptr || size != sizeof(Packet)) return false;
    Packet p;
    std::memcpy(&p, data, sizeof p);
    if (p.magic != 0x4c564345 || p.magic2 != 0x4c494556) return false;
    *out = p;
    return true;
}

// Both in network order, as in sockaddr_in.
struct Addr {
    uint32_t ip = 0;
    uint16_t port = 0;
    bool operator==(const Addr& o) const { return ip == o.ip && port == o.port; }
    bool operator!=(const Addr& o) const { return !(*this == o); }
    explicit operator bool() const { return ip != 0 && port != 0; }
    uint64_t Key() const { return static_cast<uint64_t>(ip) << 16 | port; }
};

// What the client's session is. kUnknown: no lobby, or it could not be read.
enum class Session : uint8_t { kUnknown, kOther, kCombatElsewhere, kCombatMatch };

// PC's InCombatLevel (veilnet.cpp): a Combat mode AND one of the four maps. The Quest game loads the maps under their
// "_lowspec" names, so both spellings count.
inline Session SessionOf(uint64_t type, uint64_t level) {
    constexpr uint64_t kTypes[] = {0x3d5c3976578a321aULL, 0x33bbf6842df97a3fULL, 0x4311cb2c132e9299ULL,
                                   0x61fc299f53160641ULL};
    constexpr uint64_t kLevels[] = {
        0x43e2da7914642604ULL, 0x42670f2bed45703cULL, 0xdf5ca7b7dfa383d4ULL, 0x43e2da7a0c623a19ULL,   // mpl_combat_*
        0xa61e1d106ed92f27ULL, 0xd4de07c5c5826b6bULL, 0xcc011548ad1b0d39ULL, 0x64bd721fd4a497efULL};  // *_lowspec
    if (type == 0 || type == ~0ULL) return Session::kUnknown;
    bool combat = false, map = false;
    for (uint64_t t : kTypes) combat |= t == type;
    for (uint64_t l : kLevels) map |= l == level;
    return !combat ? Session::kOther : map ? Session::kCombatMatch : Session::kCombatElsewhere;
}

// The 'G' word: LOADOUTS bits 0-1, SERIES-10 ONLY bit 2, then PAUSE, payload, rates (which only the server's match sets).
constexpr uint32_t kLoadoutBits = 3, kSeries10Bit = 4, kLoadoutsClassic = 1;
inline uint32_t GateRules(uint32_t g, Session s) {
    if (s != Session::kCombatMatch) g &= ~kSeries10Bit;     // PC: fails closed
    if (s == Session::kOther) g &= ~kLoadoutBits;           // a session known not to be Combat
    return g;
}

class Link {
  public:
    static constexpr uint64_t kAnswerMs = 6000;     // PC SERVER_TIMEOUT
    static constexpr uint64_t kHelloMs = 2000;
    static constexpr uint64_t kStockAfterMs = 10000;  // PC UpdateGearLists: no answer this long = no EchoCombat there
    static constexpr uint64_t kTalkMs = 10000;        // the game still talks to its server
    static constexpr int kGameTries = 5, kGameRetryEvery = 15;
    static constexpr std::size_t kQueue = 32;

    enum class Verdict { kPass, kDrop };

    // Off = no EchoCombat in this game ("combat": false, or its content is not installed): nothing of it leaves the
    // game and nothing of it comes in, so servers see a stock client.
    void SetMuted(bool m) { muted_ = m; }
    bool Muted() const { return muted_; }
    void SetStockLists(bool on) { stockAllowed_ = on; }

    // The game's broadcaster (0: none). Another one is another server: nothing learnt from the last one counts.
    void SetConnection(uint64_t imp) {
        if (imp == imp_) return;
        imp_ = imp;
        gameAnswer_ = 0;
        gameTries_ = 0;
        nextHello_ = 0;
        out_.clear();
        in_.clear();
        haveRules_ = false;
        told_ = ~0u;
        stock_ = false;
    }
    void SetSession(Session s) { session_ = s; }

    // Anything the game itself sent from an IPv4 socket.
    void OnGameSend(Addr to, const void* data, uint64_t size, uint64_t now) {
        if (size == 0 || evr_maps::IsServerPing(data, size)) return;
        joins_.OnSend(to.Key(), now);
        if (to == server_) talked_ = now;
    }
    Addr Joining(uint64_t now) const {
        const uint64_t k = joins_.Joining(now);
        return {static_cast<uint32_t>(k >> 16), static_cast<uint16_t>(k)};
    }

    // afk_ec wants to send `p` to the server it plays on, from socket `fd`. kPass: raw, as it asked.
    Verdict OnLayerSend(const Packet& p, Addr to, int fd, uint64_t now) {
        if (to != server_) {
            server_ = to;
            since_ = now;
            rawAnswer_ = 0;
            stock_ = false;
            told_ = ~0u;
            if (gameAnswer_ == 0) haveRules_ = false;
        }
        fd_ = fd;
        talked_ = now;  // afk_ec only sends while the game itself does
        if (muted_) return Verdict::kDrop;
        if (OverGame(now)) {
            if (p.type != 'H') Queue(p, now);  // the hellos over the game are Tick's
            return Verdict::kDrop;
        }
        return stock_ ? Verdict::kDrop : Verdict::kPass;
    }

    // A raw VeilNet packet arrived on the game's socket. kPass: afk_ec gets *p (which may have changed).
    Verdict OnRaw(Packet* p, Addr from, uint64_t now) {
        if (muted_) return Verdict::kDrop;
        if (OverGame(now) || !FromServer(from, now)) {
            ++refused_;
            return Verdict::kDrop;
        }
        return Take(p, now, &rawAnswer_) ? Verdict::kPass : Verdict::kDrop;
    }

    // One came over the game's connection from the server itself (the caller checked connection and sender).
    void OnDelivered(Packet p, uint64_t now) {
        if (muted_) return;
        if (Take(&p, now, &gameAnswer_)) Inject(p);
    }

    // Once a frame on the game thread. `lobby`: what to report about the lobby (maps), -1 nothing.
    void Tick(uint64_t now, int lobby) {
        if (muted_) {  // the lobby is not EchoCombat's: the server must still know which one this game loaded
            if (lobby >= 0 && imp_ != 0 && now >= nextHello_) {
                nextHello_ = now + kHelloMs;
                if (gameTries_ < kGameTries || gameTries_ % kGameRetryEvery == 0)
                    Queue(Make('S', static_cast<uint32_t>(lobby)), now);
                ++gameTries_;
            }
            return;
        }
        const bool up = OverGame(now);
        if (now >= nextHello_) {
            nextHello_ = now + kHelloMs;
            if (imp_ != 0) {
                if (up || gameTries_ < kGameTries || gameTries_ % kGameRetryEvery == 0) {
                    if (lobby >= 0) Queue(Make('S', static_cast<uint32_t>(lobby)), now);
                    Queue(Make('H', 0), now);
                }
                gameTries_ = up ? 0 : gameTries_ + 1;
            }
            const bool talking = server_ && now - talked_ < kTalkMs;
            const bool answered = up || (rawAnswer_ != 0 && now - rawAnswer_ < kAnswerMs);
            const bool stock = stockAllowed_ && talking && !answered && now - since_ >= kStockAfterMs;
            if (stock) {
                Inject(Make('A', 0));  // or afk_ec puts LOADOUTS back to ALL every 250 ms
                Inject(Make('G', kLoadoutsClassic));
                haveRules_ = false;
                told_ = ~0u;
            }
            stock_ = stock;
        }
        // The session changed under the rules last heard: afk_ec hears them again as they count now.
        if (haveRules_ && !stock_ && told_ != ~0u && GateRules(rules_, session_) != told_) {
            told_ = GateRules(rules_, session_);
            Inject(Make('G', told_));
        }
    }

    // For afk_ec's next recvfrom on `fd`: a packet and the address it must seem to come from.
    bool NextIn(int fd, Packet* p, Addr* from) {
        if (in_.empty() || !server_ || fd != fd_) return false;
        *p = in_.front();
        in_.pop_front();
        *from = server_;
        return true;
    }
    // For the broadcaster.
    bool HasOut() const { return !out_.empty(); }
    std::deque<Packet> TakeOut() {
        std::deque<Packet> o;
        o.swap(out_);
        return o;
    }

    bool OverGame(uint64_t now) const { return gameAnswer_ != 0 && now - gameAnswer_ < kAnswerMs; }
    bool Stock() const { return stock_; }
    uint64_t Refused() const { return refused_; }
    Addr Server() const { return server_; }

  private:
    bool FromServer(Addr a, uint64_t now) const {
        if (!a) return false;
        return (a == server_ && now - talked_ < kTalkMs) || a == Joining(now);
    }
    // The types afk_ec consumes. Any other would go on to the game, which knows none of them.
    bool Take(Packet* p, uint64_t now, uint64_t* answered) {
        if (p->type == 0 || std::strchr("AGKLOPRTV", p->type) == nullptr) return false;
        if (p->type == 'A') {
            *answered = now == 0 ? 1 : now;
            stock_ = false;
        } else if (p->type == 'G') {
            rules_ = p->id;
            haveRules_ = true;
            p->id = told_ = GateRules(p->id, session_);
        }
        return true;
    }
    void Queue(const Packet& p, uint64_t now) {
        // afk_ec sends everything twice against loss; the game's connection loses nothing.
        if (p.type == lastOut_.type && p.id == lastOut_.id && now - lastOutAt_ < 100) return;
        lastOut_ = p;
        lastOutAt_ = now;
        if (out_.size() < kQueue) out_.push_back(p);
    }
    void Inject(const Packet& p) {
        if (in_.size() < kQueue) in_.push_back(p);
    }

    evr_maps::JoinTracker joins_;
    bool muted_ = false, stockAllowed_ = true, stock_ = false, haveRules_ = false;
    Session session_ = Session::kUnknown;
    uint64_t imp_ = 0, gameAnswer_ = 0, rawAnswer_ = 0, nextHello_ = 0, since_ = 0, talked_ = 0, refused_ = 0;
    int gameTries_ = 0, fd_ = -1;
    Addr server_;
    uint32_t rules_ = 0, told_ = ~0u;
    std::deque<Packet> out_, in_;
    Packet lastOut_{};
    uint64_t lastOutAt_ = 0;
};

}  // namespace evr::quest::combat
