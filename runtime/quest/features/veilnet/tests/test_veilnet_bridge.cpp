// VeilNet stage B on the stand-ins of test_veilnet_standin.cpp's assembly (the game's own first 16 bytes, the real hook
// engine): messages from the server go to the bridge and never to the game, packets waiting go out through the game's
// Send under its lock. A static program without gtest. Exit code = number of failed checks.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "crash/guard.h"
#include "features/veilnet/veilnet_core.h"
#include "features/veilnet/veilnet_pins.h"
#include "features/veilnet/veilnet_quest.h"
#include "hook/hook.h"

namespace vn = evr::quest::veilnet;
namespace P = evr::quest::veilnet::pins;
extern "C" void vs_standin_deliver();
extern "C" void vs_standin_send();

static int g_fail = 0;
static void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_fail;
}
extern "C" int __android_log_write(int, const char*, const char* m) { return std::printf("  log: %s\n", m); }
extern "C" int __android_log_print(int, const char*, const char* f, ...) {
    va_list a;
    va_start(a, f);
    std::printf("  log: ");
    std::vprintf(f, a);
    va_end(a);
    return std::printf("\n");
}
extern "C" void* dlsym(void*, const char*) { return nullptr; }  // Install (unused here) looks functions up
static uint64_t U(const void* p) { return reinterpret_cast<uint64_t>(p); }

static uint32_t g_lock = 0;
static int g_gameGot = 0, g_sent = 0, g_lockHeldInSend = 0;
static uint64_t g_sentDest = 0, g_sentHandle = 0, g_sentSize = 0;
static char g_sentType = 0;
static std::string g_delivered;
static std::vector<char> g_wait;

extern "C" uint64_t vs_deliver_body(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) { return ++g_gameGot, 0x77; }
extern "C" uint64_t vs_send_body(uint64_t h, uint64_t type, int mode, uint64_t data, uint64_t size, uint64_t extra, uint64_t,
                                 uint64_t dest, uint64_t channel, uint64_t key, float weight) {
    ++g_sent;
    g_lockHeldInSend += g_lock == 1;
    g_sentHandle = h, g_sentDest = dest, g_sentSize = size;
    g_sentType = reinterpret_cast<const char*>(data)[4];
    if (type != vn::kVeilNetType || mode != 0 || extra != 0 || channel != ~0ull || key != ~0ull || weight != 1.0f) g_sentSize = 0;
    return 0;
}
static __attribute__((noinline)) uint64_t GServer(const uint8_t*) { return 7; }
static __attribute__((noinline)) uint64_t GType(const uint8_t*) { return 0x33bbf6842df97a3fULL; }
static __attribute__((noinline)) uint64_t GLevel(const uint8_t*) { return 0xcc011548ad1b0d39ULL; }
static __attribute__((noinline)) uint64_t GCombat(const uint8_t*) { return 1; }

static const vn::Bridge kBridge = {
    [](const unsigned char* p) { g_delivered += static_cast<char>(p[4]); },
    [] { return !g_wait.empty(); },
    [](unsigned char (*out)[16], int max) {
        int n = 0;
        for (; n < max && n < static_cast<int>(g_wait.size()); ++n) std::memset(out[n], g_wait[n], 16);
        g_wait.erase(g_wait.begin(), g_wait.begin() + n);
        return n;
    }};
using DeliverCall = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, const void*, uint64_t);
static DeliverCall volatile g_deliver = reinterpret_cast<DeliverCall>(&vs_standin_deliver);

int main() {
    evr::quest::guard::Configure(false, 3);  // qemu-user has no process_vm_readv; every address here is ours
    static uint8_t game[0x8600], ng[0x2e00];
    static uint64_t impObj[8], bcast[4] = {U(impObj)}, flags = 0, typeId = 0;
    static void* vt[16] = {};
    static void** lobby[1] = {vt};
    for (void*& v : vt) v = reinterpret_cast<void*>(&GType);
    const auto put = [](uint8_t* b, size_t at, uint64_t v) { std::memcpy(b + at, &v, 8); };
    put(game, P::kNetGameInGame, U(ng));
    put(ng, P::kHandleInNetGame, U(bcast));
    put(ng, P::kLockInNetGame, U(&g_lock));
    put(ng, P::kFlagsPtrInNetGame, U(&flags));
    put(ng, P::kLobbyInNetGame, U(lobby));

    vn::Targets t;
    void* const fn[6] = {reinterpret_cast<void*>(&vs_standin_deliver), reinterpret_cast<void*>(&vs_standin_send),
                         reinterpret_cast<void*>(&GServer), reinterpret_cast<void*>(&GType), reinterpret_cast<void*>(&GLevel),
                         reinterpret_cast<void*>(&GCombat)};
    uint32_t want[6][4];
    for (int i = 0; i < 6; ++i) t.fn[i] = fn[i], std::memcpy(want[i], fn[i], 16);
    vn::SetLineSinkForTest([](const char* l) { std::printf("  log: %s\n", l); });
    vn::SetBridge(&kBridge);
    const vn::InstallResult r = vn::InstallAt(t, want, U(&typeId) - P::kBotRpcTypeIdVaddr, "/nowhere");
    evr::quest::hook::Info inf;
    Check("OnlyDeliveryIsHooked", r.pinsOk && r.hooks == 1 && !evr::quest::hook::GetInfo(fn[P::kBcastSend], &inf));

    unsigned char p[16] = {'E', 'C', 'V', 'L', 'A', 0, 0, 0, 0, 0, 0, 0, 'V', 'E', 'I', 'L'};
    g_wait = {'S'};
    vn::Flush();
    Check("NothingSentBeforeAConnection", g_sent == 0 && g_wait.size() == 1);
    vn::SetEveryCallForTest(true);
    vn::OnFrame(game);
    uint64_t imp = 0, type = 0, level = 0;
    Check("Current", vn::Current(&imp, &type, &level) && imp == U(impObj) && type == GType(nullptr) && level == GLevel(nullptr));

    g_deliver(U(impObj), vn::kVeilNetType, 0, 7, p, 16);
    Check("FromTheServer_ToTheBridgeOnly", g_delivered == "A" && g_gameGot == 0);
    g_deliver(U(impObj), vn::kVeilNetType, 0, 8, p, 16);
    g_deliver(U(impObj), vn::kVeilNetType, 0, vn::kPeerSelf, p, 16);
    g_deliver(U(impObj) + 8, vn::kVeilNetType, 0, 7, p, 16);
    g_deliver(U(impObj), vn::kVeilNetType, 0, 7, p, 15);
    Check("FromOthers_Dropped", g_delivered == "A" && g_gameGot == 0);

    g_lock = 1;
    vn::Flush();
    Check("LockHeld_Waits", g_sent == 0 && g_lock == 1 && g_wait.size() == 1);
    g_lock = 0;
    Check("GameMessage_PassesAndFlushes", g_deliver(U(impObj), 0x42, 0, 7, p, 16) == 0x77 && g_gameGot == 1 && g_sent == 1 &&
                                              g_wait.empty());
    Check("Sent_UnderTheLockToTheServer", g_lockHeldInSend == 1 && g_lock == 0 && g_sentDest == 7 && g_sentHandle == U(bcast) &&
                                              g_sentSize == 16 && g_sentType == 'S');
    g_wait = {'V'};
    static uint64_t other[4] = {U(impObj) + 8};
    put(ng, P::kHandleInNetGame, U(other));
    vn::Flush();
    Check("ConnectionReplaced_Waits", g_sent == 1 && g_wait.size() == 1);
    put(ng, P::kHandleInNetGame, U(bcast));
    vn::Flush();
    Check("Back_Sent", g_sent == 2);
    std::printf("%d failed\n", g_fail);
    return g_fail;
}
