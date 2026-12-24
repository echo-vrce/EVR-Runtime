// The seam under afk_ec (link_rules.h has the rules). afk_ec replaced the game's recvfrom and sendto and calls libc's
// through two pointers of its own, side by side in libvrapi's data. Those two pointers become ours, so everything the
// game and afk_ec send or receive passes here, and no code of either is changed. They are found by what they are, not by
// an address, because libvrapi.so is rebuilt now and then: two neighbouring words in its writable data holding exactly
// libc's recvfrom and sendto. Not found, or found twice: nothing is written. (In evr-quest.apk's, md5 ef3a8330..., they
// are at +0xa83f98 and +0xa83fa0, stored once by InstallHooks at +0x857480.)
#include "features/combat/combat_quest.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <link.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <ctime>
#include <mutex>

#include "crash/guard.h"
#include "features/cdn/cdn_quest.h"
#include "features/combat/content_switch.h"
#include "features/combat/link_rules.h"
#include "features/maps/manifest_mem.h"
#include "features/maps/maps_quest.h"
#include "features/social/social_token.h"
#include "features/veilnet/veilnet_quest.h"
#include "game/switches.h"
#include "log/log.h"
#include "platform/platform.h"

namespace evr::quest::combat {
namespace {

// afk_ec's loop that takes VeilNet packets out compares the result with 16 first thing after its recvfrom:
// `cmp x0, #0x10` (evr-quest.apk's +0x85a948). Its other call, while an Echo Arena level is loaded, does not.
constexpr uint32_t kCompare16 = 0xf100401f;

using RecvFn = ssize_t (*)(int, void*, size_t, int, sockaddr*, socklen_t*);
using SendFn = ssize_t (*)(int, const void*, size_t, int, const sockaddr*, socklen_t);

std::mutex g_mu;
Link g_link;  // under g_mu
std::atomic<bool> g_outWaiting{false};
RecvFn g_recv = nullptr;  // libc's; set before the swap
SendFn g_send = nullptr;
std::atomic<bool> g_layerSeen{false};  // that loop has called: packets can be handed to it

bool g_on = false;      // Install: evr-on-combat
bool g_wanted = true;   // config.json "combat"
enum class Seam { kWaiting, kIn, kRefused };
Seam g_seam = Seam::kWaiting;  // game thread
bool g_contentKnown = false;
uint64_t g_lastLook = 0, g_lastSearch = 0;
constexpr int kTries = 150;  // one every 2 s
int g_tries = 0;
bool g_saidOver = false, g_saidStock = false;

guard::Site s_seam("combat.seam");

uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000 + static_cast<uint64_t>(ts.tv_nsec) / 1000000;
}

bool Ipv4(const sockaddr* a, socklen_t len, Addr* out) {
    if (a == nullptr || len < sizeof(sockaddr_in) || a->sa_family != AF_INET) return false;
    const auto* in = reinterpret_cast<const sockaddr_in*>(a);
    *out = {in->sin_addr.s_addr, in->sin_port};
    return true;
}

ssize_t OurSendto(int fd, const void* buf, size_t len, int flags, const sockaddr* to, socklen_t tolen) {
    Addr a;
    if (Ipv4(to, tolen, &a)) {
        Packet p;
        const uint64_t now = NowMs();
        const std::lock_guard<std::mutex> hold(g_mu);
        if (ReadPacket(buf, len, &p)) {
            const Link::Verdict v = g_link.OnLayerSend(p, a, fd, now);
            g_outWaiting.store(g_link.HasOut(), std::memory_order_relaxed);
            if (v == Link::Verdict::kDrop) return static_cast<ssize_t>(len);
        } else {
            g_link.OnGameSend(a, buf, len, now);
        }
    }
    return g_send(fd, buf, len, flags, to, tolen);
}

ssize_t OurRecvfrom(int fd, void* buf, size_t len, int flags, sockaddr* from, socklen_t* fromlen) {
    // Only in afk_ec's own loop is a VeilNet packet taken out again; its other call hands everything to the game.
    const bool layer = *static_cast<const uint32_t*>(__builtin_return_address(0)) == kCompare16;
    if (layer) g_layerSeen.store(true, std::memory_order_relaxed);
    const socklen_t room = fromlen ? *fromlen : 0;
    if (layer && !(flags & MSG_PEEK) && len >= sizeof(Packet) && from && room >= sizeof(sockaddr_in)) {
        Packet p;
        Addr a;
        const std::lock_guard<std::mutex> hold(g_mu);
        if (g_link.NextIn(fd, &p, &a)) {
            sockaddr_in in{};
            in.sin_family = AF_INET;
            in.sin_addr.s_addr = a.ip;
            in.sin_port = a.port;
            std::memcpy(buf, &p, sizeof p);
            std::memcpy(from, &in, sizeof in);
            *fromlen = sizeof in;
            return sizeof p;
        }
    }
    for (;;) {
        if (fromlen) *fromlen = room;
        const ssize_t n = g_recv(fd, buf, len, flags, from, fromlen);
        Packet p;
        Addr a;
        if ((flags & MSG_PEEK) || n != static_cast<ssize_t>(sizeof p) || len < sizeof p ||
            !ReadPacket(buf, sizeof p, &p) || !Ipv4(from, fromlen ? *fromlen : 0, &a))
            return n;
        {
            const std::lock_guard<std::mutex> hold(g_mu);
            if (g_link.OnRaw(&p, a, NowMs()) == Link::Verdict::kPass && layer) {
                std::memcpy(buf, &p, sizeof p);
                return n;
            }
        }
        // Dropped: the next one, as afk_ec's loop itself does.
    }
}

struct Search {
    uint64_t want[2];
    uint64_t at = 0;
    int found = 0, libraries = 0;
};
int SearchLibrary(dl_phdr_info* info, size_t, void* out) {
    const char* slash = info->dlpi_name ? std::strrchr(info->dlpi_name, '/') : nullptr;
    if (slash == nullptr || std::strcmp(slash, "/libvrapi.so") != 0) return 0;
    Search& s = *static_cast<Search*>(out);
    ++s.libraries;
    uint64_t roFrom = 0, roTo = 0;  // made read-only after loading: no variables there
    for (int i = 0; i < info->dlpi_phnum; ++i)
        if (info->dlpi_phdr[i].p_type == PT_GNU_RELRO) {
            roFrom = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
            roTo = roFrom + info->dlpi_phdr[i].p_memsz;
        }
    static uint64_t words[8192 + 1];
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD || !(ph.p_flags & PF_W)) continue;
        uint64_t from = (info->dlpi_addr + ph.p_vaddr + 7) & ~7ull;
        const uint64_t to = info->dlpi_addr + ph.p_vaddr + ph.p_memsz;
        if (from >= roFrom && from < roTo) from = (roTo + 4095) & ~4095ull;
        for (uint64_t n = 0; from + 16 <= to; from += (n - 1) * 8) {  // one word of overlap: a pair across two pieces
            n = (to - from) / 8 < sizeof words / 8 ? (to - from) / 8 : sizeof words / 8;
            if (!guard::Read(s_seam, from, words, n * 8)) break;
            for (uint64_t k = 0; k + 1 < n; ++k)
                if (words[k] == s.want[0] && words[k + 1] == s.want[1]) s.at = from + k * 8, ++s.found;
        }
    }
    return 0;
}

// Until afk_ec has filled its two pointers; then once.
void TrySeam() {
    void* libc = dlopen("libc.so", RTLD_NOW | RTLD_NOLOAD);
    void* r = libc ? dlsym(libc, "recvfrom") : nullptr;
    void* t = libc ? dlsym(libc, "sendto") : nullptr;
    if (r == nullptr || t == nullptr) return;
    Search s{{reinterpret_cast<uint64_t>(r), reinterpret_cast<uint64_t>(t)}};
    dl_iterate_phdr(&SearchLibrary, &s);
    if (s.found == 0) {
        if (++g_tries < kTries) return;
        g_seam = Seam::kRefused;
        return log::Log("combat: afk_ec's socket functions were not found (%d libvrapi.so): no VeilNet from here", s.libraries);
    }
    g_seam = Seam::kRefused;
    if (s.found != 1) return log::Log("combat: afk_ec's socket functions are not certain (%d places): VeilNet stays its own", s.found);
    g_recv = reinterpret_cast<RecvFn>(r);
    g_send = reinterpret_cast<SendFn>(t);
    auto* words = reinterpret_cast<uint64_t*>(s.at);
    uint64_t want = s.want[0];
    if (!__atomic_compare_exchange_n(&words[0], &want, reinterpret_cast<uint64_t>(&OurRecvfrom), false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE))
        return log::Log("combat: afk_ec's recvfrom changed under us: VeilNet stays afk_ec's own");
    want = s.want[1];
    if (!__atomic_compare_exchange_n(&words[1], &want, reinterpret_cast<uint64_t>(&OurSendto), false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&words[0], s.want[0], __ATOMIC_RELEASE);
        return log::Log("combat: afk_ec's sendto changed under us: VeilNet stays afk_ec's own");
    }
    g_seam = Seam::kIn;
    log::Log("combat: between afk_ec and the network (recvfrom and sendto are ours)");
}

// EchoCombat's content is in the game's package set: its combat wing of the lobby has a level info of its own.
// (The Christmas pack changes that wing too, but brings no level info for it.)
void LookForContent() {
    constexpr uint64_t kLevelInfo = 0x30f7fde530f8cea0ULL, kCombatWing = 0xc4e45d08acbbf6e1ULL;
    const maps::Presence p = maps::InManifest(kLevelInfo, kCombatWing);
    if (p == maps::Presence::kUnknown) return;
    g_contentKnown = true;
    const bool there = p == maps::Presence::kYes && !cdn::CombatForSnowOnly();
    {
        const std::lock_guard<std::mutex> hold(g_mu);
        g_link.SetMuted(!g_wanted || !there);
    }
    log::Log("combat: %s", !g_wanted ? "off (config.json \"combat\": false): servers see a stock client"
                           : there   ? "EchoCombat's content is installed"
                                     : "EchoCombat's content is not installed: servers see a stock client");
}

void Deliver(const unsigned char* packet) {
    Packet p;
    if (!ReadPacket(packet, sizeof p, &p)) return;
    const std::lock_guard<std::mutex> hold(g_mu);
    g_link.OnDelivered(p, NowMs());
}
bool Waiting() { return g_outWaiting.load(std::memory_order_relaxed); }
int Take(unsigned char (*packets)[16], int max) {
    const std::lock_guard<std::mutex> hold(g_mu);
    int n = 0;
    for (const Packet& p : g_link.TakeOut())
        if (n < max) std::memcpy(packets[n++], &p, sizeof p);
    g_outWaiting.store(false, std::memory_order_relaxed);
    return n;
}
constexpr veilnet::Bridge kBridge{&Deliver, &Waiting, &Take};

}  // namespace

void Install(const std::string& root) {
    if (!switches::Decide(root, "combat").stageB)
        return log::Log("combat off (evr-off-combat or evr-look-combat): afk_ec alone, as before");
    g_wanted = Wanted(root, "combat");
    {
        const std::lock_guard<std::mutex> hold(g_mu);
        g_link.SetMuted(!g_wanted);
        g_link.SetStockLists(access((root + "/evr-off-stocklists").c_str(), F_OK) != 0);
    }
    g_on = true;
    veilnet::SetBridge(&kBridge);
    log::Log("combat on");
}

void OnFrame() {
    if (!g_on) return;
    const uint64_t now = NowMs();
    if (now - g_lastLook >= 500) {
        g_lastLook = now;
        if (g_seam == Seam::kWaiting && now - g_lastSearch >= 2000) {
            g_lastSearch = now;
            TrySeam();
        }
        if (!g_contentKnown) LookForContent();
        uint64_t imp = 0, type = 0, level = 0;
        if (veilnet::Current(&imp, &type, &level)) {
            const std::lock_guard<std::mutex> hold(g_mu);
            g_link.SetConnection(imp);
            g_link.SetSession(SessionOf(type, level));
        }
    }
    // Nobody to hand the answers to yet (or an Echo Arena level is loaded, where EchoCombat stays quiet).
    if (g_seam != Seam::kIn || !g_layerSeen.exchange(false, std::memory_order_relaxed)) return;
    bool over, stock;
    {
        const std::lock_guard<std::mutex> hold(g_mu);
        g_link.Tick(now, maps::LobbyToReport());
        g_outWaiting.store(g_link.HasOut(), std::memory_order_relaxed);
        over = g_link.OverGame(now);
        stock = g_link.Stock();
    }
    if (over != g_saidOver) {
        g_saidOver = over;
        log::Log(over ? "combat: the server answers over the game connection: VeilNet goes that way (no raw packets)"
                      : "combat: no answer over the game connection any more: raw packets again");
    }
    if (stock != g_saidStock) {
        g_saidStock = stock;
        log::Log(stock ? "combat: this server has no EchoCombat: stock equipment only" : "combat: EchoCombat's equipment again");
    }
    veilnet::Flush();
}

bool JoiningServer(uint32_t* ip, uint16_t* port) {
    if (g_seam != Seam::kIn || !g_wanted) return false;
    const std::lock_guard<std::mutex> hold(g_mu);
    const Addr a = g_link.Joining(NowMs());
    *ip = a.ip;
    *port = a.port;
    return static_cast<bool>(a);
}

}  // namespace evr::quest::combat
