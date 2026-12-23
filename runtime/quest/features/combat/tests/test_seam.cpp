// combat_quest.cpp on arm64 with stand-ins: a block of memory laid out like libvrapi.so (its two
// socket pointers in writable data, its receive loop's call), real sockets on 127.0.0.1, the real detours. A static program: the dynamic loader's
// functions are the test's own. Run on a device, or with qemu-aarch64. Exit code = number of failed checks.
#include <arpa/inet.h>
#include <dlfcn.h>
#include <link.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "crash/guard.h"
#include "features/combat/combat_quest.h"
#include "features/combat/link_rules.h"
#include "features/maps/manifest_mem.h"
#include "features/maps/maps_quest.h"
#include "features/social/social_token.h"
#include "features/veilnet/veilnet_quest.h"
#include "platform/platform.h"

using namespace evr::quest;
using combat::Make;
using combat::Packet;

static int g_fail = 0;
static void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_fail;
}

// ---- stand-ins ----
static unsigned char* g_lib = nullptr;  // "libvrapi.so"
static bool g_libLoaded = false, g_content = true, g_snowOnly = false;
static std::string g_config;
static const veilnet::Bridge* g_bridge = nullptr;
static uint64_t g_imp = 0, g_type = 0, g_level = 0;
static std::string g_sentOver;

extern "C" ssize_t t_recvfrom(int fd, void* b, size_t n, int f, sockaddr* a, socklen_t* l) { return recvfrom(fd, b, n, f, a, l); }
extern "C" ssize_t t_sendto(int fd, const void* b, size_t n, int f, const sockaddr* a, socklen_t l) { return sendto(fd, b, n, f, a, l); }
extern "C" void* dlopen(const char*, int) { return g_lib; }
extern "C" void* dlsym(void*, const char* name) {
    if (!std::strcmp(name, "recvfrom")) return reinterpret_cast<void*>(&t_recvfrom);
    if (!std::strcmp(name, "sendto")) return reinterpret_cast<void*>(&t_sendto);
    return nullptr;
}
// The log goes to the console.
extern "C" int __android_log_write(int, const char*, const char* m) { return std::printf("  log: %s\n", m); }
extern "C" int __android_log_print(int, const char*, const char* f, ...) {
    va_list a;
    va_start(a, f);
    std::printf("  log: ");
    std::vprintf(f, a);
    va_end(a);
    return std::printf("\n");
}
// The loaded libraries: libvrapi.so with the segments the real one has.
extern "C" int dl_iterate_phdr(int (*cb)(dl_phdr_info*, size_t, void*), void* data) {
    static ElfW(Phdr) ph[4];
    const auto seg = [](ElfW(Phdr)& p, uint32_t type, uint32_t flags, uint64_t at, uint64_t size) {
        p = {};
        p.p_type = type, p.p_flags = flags, p.p_vaddr = at, p.p_memsz = size;
    };
    seg(ph[0], PT_LOAD, PF_R | PF_X, 0x8056f0, 0x1c92a0);
    seg(ph[1], PT_LOAD, PF_R | PF_W, 0x9d2990, 0x1b670);
    seg(ph[2], PT_LOAD, PF_R | PF_W, 0x9f1308, 0xa85000 - 0x9f1308);
    seg(ph[3], PT_GNU_RELRO, PF_R, 0x9d2990, 0x1b670);
    dl_phdr_info i{};
    i.dlpi_addr = reinterpret_cast<uint64_t>(g_lib);
    i.dlpi_name = g_libLoaded ? "/data/app/x/lib/arm64/libvrapi.so" : "/data/app/x/lib/arm64/libother.so";
    i.dlpi_phdr = ph;
    i.dlpi_phnum = 4;
    return cb(&i, sizeof i, data);
}
namespace evr {
std::string ReadFile(const std::string& path) { return path == "/cfg/config.json" ? g_config : ""; }
}  // namespace evr
namespace evr::quest::social {
std::string GameConfigPathFromRoot(const std::string&) { return "/none"; }
}  // namespace evr::quest::social
namespace evr::quest::maps {
Presence InManifest(uint64_t, uint64_t) { return g_content ? Presence::kYes : Presence::kNo; }
int LobbyToReport() { return 1; }
}  // namespace evr::quest::maps
namespace evr::quest::cdn {
bool CombatForSnowOnly() { return g_snowOnly; }
}  // namespace evr::quest::cdn
namespace evr::quest::veilnet {
void SetBridge(const Bridge* b) { g_bridge = b; }
bool Current(uint64_t* i, uint64_t* t, uint64_t* l) { return *i = g_imp, *t = g_type, *l = g_level, true; }
void Flush() {
    if (!g_bridge->waiting()) return;
    unsigned char p[32][16];
    for (int i = 0, n = g_bridge->take(p, 32); i < n; ++i) g_sentOver += static_cast<char>(p[i][4]);
}
}  // namespace evr::quest::veilnet

// The call as RecvfromWrap makes it: the last instruction before +0x85a944 has x20 = the pointer, x26 non-zero; the
// code there calls it and returns to +0x85a948.
asm(R"(
    .globl seam_pre, seam_pre_end, seam_post, seam_post_end
seam_pre:
    stp x29, x30, [sp, #-48]!
    stp x19, x20, [sp, #16]
    stp x25, x26, [sp, #32]
    mov x20, x6
    mov x26, #1
seam_pre_end:
seam_post:
    ldp x25, x26, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
seam_post_end:
)");
extern "C" const char seam_pre[], seam_pre_end[], seam_post[], seam_post_end[];

using RecvFn = ssize_t (*)(int, void*, size_t, int, sockaddr*, socklen_t*);
using SendFn = ssize_t (*)(int, const void*, size_t, int, const sockaddr*, socklen_t);
using LayerFn = ssize_t (*)(int, void*, size_t, int, sockaddr*, socklen_t*, RecvFn);

static void Words(uint64_t at, std::initializer_list<uint32_t> w) {
    for (uint32_t v : w) std::memcpy(g_lib + at, &v, 4), at += 4;
}
static void MakeLib() {
    g_lib = static_cast<unsigned char*>(mmap(nullptr, 0xa85000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Words(0x85a944, {0xd63f0280, 0xf100401f, 0x1a9913e8, 0xb4002a5a});
    std::memcpy(g_lib + 0x85a944 - (seam_pre_end - seam_pre), seam_pre, seam_pre_end - seam_pre);
    std::memcpy(g_lib + 0x85a954, seam_post, seam_post_end - seam_post);
    __builtin___clear_cache(reinterpret_cast<char*>(g_lib + 0x857000), reinterpret_cast<char*>(g_lib + 0x85b000));
    mprotect(g_lib + 0x857000, 0x4000, PROT_READ | PROT_EXEC);
}
static void*& Word(int i) { return *reinterpret_cast<void**>(g_lib + 0xa83f98 + 8 * i); }
static ssize_t Layer(int fd, void* b, size_t n, int f, sockaddr* a, socklen_t* l) {
    const auto fn = reinterpret_cast<LayerFn>(g_lib + 0x85a944 - (seam_pre_end - seam_pre));
    return fn(fd, b, n, f, a, l, reinterpret_cast<RecvFn>(Word(0)));
}
static ssize_t Send(int fd, const void* b, size_t n, const sockaddr_in& to) {
    return reinterpret_cast<SendFn>(Word(1))(fd, b, n, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}
static int Udp(sockaddr_in* at) {
    const int s = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    *at = {};
    at->sin_family = AF_INET;
    at->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t l = sizeof *at;
    bind(s, reinterpret_cast<sockaddr*>(at), l);
    getsockname(s, reinterpret_cast<sockaddr*>(at), &l);
    return s;
}
static std::string Got(int fd) {  // the types of the VeilNet packets waiting on a plain socket, '.' for others
    std::string s;
    unsigned char b[100];
    pollfd p{fd, POLLIN, 0};
    poll(&p, 1, 50);
    for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0;) s += n == 16 ? static_cast<char>(b[4]) : '.';
    return s;
}
static int g_poll = -1;  // the socket afk_ec's loop polls every frame, once there is one
// What afk_ec's loop (or, `layer` false, any other caller) receives: types, '.' for the game's own.
static std::string In(int fd, bool layer, sockaddr_in* from = nullptr) {
    std::string s;
    unsigned char b[100];
    pollfd p{fd, POLLIN, 0};
    poll(&p, 1, g_poll < 0 ? 50 : 1);
    for (;;) {
        sockaddr_in a{};
        socklen_t l = sizeof a;
        const ssize_t n = layer ? Layer(fd, b, sizeof b, 0, reinterpret_cast<sockaddr*>(&a), &l)
                                : reinterpret_cast<RecvFn>(Word(0))(fd, b, sizeof b, 0, reinterpret_cast<sockaddr*>(&a), &l);
        if (n <= 0) return s;
        s += n == 16 && !std::memcmp(b, "ECVL", 4) ? static_cast<char>(b[4]) : '.';
        if (from) *from = a;
    }
}
static void Frames(int ms) {
    for (int t = 0; t < ms; t += 20) {
        usleep(20000);
        if (g_poll >= 0) In(g_poll, true);
        combat::OnFrame();
    }
}

int main(int argc, char** argv) {
    guard::Configure(false, 3);  // qemu-user has no process_vm_readv; every address here is ours
    const std::string root = argc > 1 ? argv[1] : "/cfg";  // a folder holding evr-on-combat
    const std::string mode = argc > 2 ? argv[2] : "";
    MakeLib();
    if (mode == "nocontent") g_content = false;
    if (mode == "snow") g_snowOnly = true;  // the content is there, its scripts are not
    combat::Install(root);
    if (mode == "off") {
        Check("Off_NoBridge", g_bridge == nullptr);
        return g_fail;
    }
    Check("On_BridgeSet", g_bridge != nullptr);
    void* const libc[2] = {reinterpret_cast<void*>(&t_recvfrom), reinterpret_cast<void*>(&t_sendto)};
    Frames(2500);
    Check("Waits_NoLibrary", Word(0) == nullptr);
    g_libLoaded = true;
    Word(0) = libc[0];
    Frames(2500);
    Check("Waits_HalfInstalled", Word(0) == libc[0] && Word(1) == nullptr);
    Word(1) = libc[1];
    if (mode == "twice") {
        reinterpret_cast<void**>(g_lib + 0x9f2000)[0] = libc[0], reinterpret_cast<void**>(g_lib + 0x9f2000)[1] = libc[1];
        Frames(2500);
        Check("Twice_NothingWritten", Word(0) == libc[0] && Word(1) == libc[1]);
        return g_fail;
    }
    Frames(2500);
    Check("Seam_In", Word(0) != libc[0] && Word(1) != libc[1]);

    sockaddr_in server{}, game{}, stranger{};
    const int s = Udp(&server), g = Udp(&game), x = Udp(&stranger);
    const char data[40] = "the game's own packet";
    const Packet hello = Make('H', 0);
    const auto from = [&](int fd, char type) {
        const Packet p = Make(type, 1);
        sendto(fd, &p, sizeof p, 0, reinterpret_cast<sockaddr*>(&game), sizeof game);
    };
    Check("Game_SendsPass", Send(g, data, sizeof data, server) == sizeof data && Got(s) == ".");
    if (mode == "nocontent" || mode == "snow") {
        Check("NoContent_HelloSwallowed", Send(g, &hello, 16, server) == 16 && Got(s).empty());
        from(s, 'A');
        Check("NoContent_NothingIn", In(g, true).empty());
        return g_fail;
    }
    Check("Layer_HelloRaw", Send(g, &hello, 16, server) == 16 && Got(s) == "H");
    uint32_t ip = 0;
    uint16_t port = 0;
    Check("Joining_IsTheServer", combat::JoiningServer(&ip, &port) && ip == server.sin_addr.s_addr && port == server.sin_port);
    from(s, 'A'), from(x, 'V'), from(s, 'V'), from(s, 'Y');
    sendto(s, data, sizeof data, 0, reinterpret_cast<sockaddr*>(&game), sizeof game);
    Check("Layer_OnlyFromTheServer", In(g, true) == "AV.");
    from(s, 'V');
    sendto(s, data, sizeof data, 0, reinterpret_cast<sockaddr*>(&game), sizeof game);
    Check("Arena_NoVeilNetReachesTheGame", In(g, false) == ".");

    Frames(100);  // the lobby's last look is used up; from here an Echo Arena level is loaded
    g_imp = 77, g_type = 0x33bbf6842df97a3fULL, g_level = 0xcc011548ad1b0d39ULL;
    Frames(700);
    Check("Arena_NoHello", g_sentOver.empty());
    g_poll = g;
    Frames(700);
    Check("Hello_OverTheGame", g_sentOver.substr(0, 2) == "SH");
    g_sentOver.clear();
    In(g, true);
    const Packet a = Make('A', 0);
    g_bridge->deliver(reinterpret_cast<const unsigned char*>(&a));
    Check("Arena_NothingHandedToTheGame", In(g, false).empty());
    sockaddr_in seen{};
    Check("Answer_HandedToTheLayer", In(g, true, &seen) == "A" && seen.sin_port == server.sin_port &&
                                         seen.sin_addr.s_addr == server.sin_addr.s_addr);
    const Packet token = Make('T', 0x1234);
    Check("Token_NotRaw", Send(g, &token, 16, server) == 16 && Got(s).empty());
    Frames(200);
    Check("Token_OverTheGame", g_sentOver.find('T') != std::string::npos);
    from(s, 'K');
    Check("Raw_NotTakenAnyMore", In(g, true).empty());
    sendto(s, data, sizeof data, 0, reinterpret_cast<sockaddr*>(&game), sizeof game);
    Check("Game_StillReceives", In(g, true) == ".");
    std::printf("%d failed\n", g_fail);
    return g_fail;
}
