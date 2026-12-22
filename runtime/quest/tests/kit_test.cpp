// game/event_write.h, game/libr15_builds.h, features/scripts. Run on an arm64 Android device: kit_test <folder with
// lib0123456789abcdef.so>. Exit code = number of failed checks.
#include <dlfcn.h>
#include <sys/mman.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "features/scripts/scripts_quest.h"
#include "game/event_write.h"
#include "game/libr15_builds.h"

using namespace evr::quest;

static int g_fail = 0;
static void Check(const char* name, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++g_fail;
}
static std::string g_at;
static int g_asked = 0;
static std::size_t Find(const char* name, unsigned char* buf, std::size_t cap) {
    ++g_asked;
    if (std::strcmp(name, "lib0123456789abcdef.so") != 0 || g_at.empty()) return 0;
    if (g_at.size() < cap) std::memcpy(buf, g_at.c_str(), g_at.size() + 1);
    return g_at.size();
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    uint64_t event[4] = {1, 2, 3, 4};
    Check("Event_Written", game::WriteEventWord(reinterpret_cast<uint64_t>(event), 1, 9) && event[0] == 9 && event[1] == 2);
    Check("Event_SameWord_Untouched", game::WriteEventWord(0, 5, 5));
    void* ro = mmap(nullptr, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Check("Event_ReadOnly_NoCrash", !game::WriteEventWord(reinterpret_cast<uint64_t>(ro), 0, 1));
    Check("Event_NotMapped_NoCrash", !game::WriteEventWord(0, 0, 1));

    Check("Build_Known", game::FindLibr15("2b58d424ad2be76fb2cc1b9a50004a77") != nullptr);
    Check("Build_Unknown", game::FindLibr15("") == nullptr && game::FindLibr15("2b58d424ad2be76fb2cc1b9a50004a78") == nullptr);

    using scripts::ScriptName;
    Check("Name_Script", ScriptName("/data/app/x/lib/arm64/lib0123456789abcdef.so") == "lib0123456789abcdef.so" &&
                             ScriptName("lib0123456789abcdef.so") == "lib0123456789abcdef.so");
    Check("Name_Other", ScriptName("libpnsovr.so").empty() && ScriptName(nullptr).empty() && ScriptName("").empty() &&
                            ScriptName("lib0123456789ABCDEF.so").empty() && ScriptName("lib0123456789abcdef.so/x").empty());

    scripts::SetFindForTests(&Find);
    Check("Other_NotAsked", scripts::OpenForTests("libc.so", RTLD_NOW) != nullptr && g_asked == 0);
    Check("Script_Nowhere_StockFails", scripts::OpenForTests("/none/lib0123456789abcdef.so", RTLD_NOW) == nullptr && g_asked == 1);
    g_at = "/none/lib0123456789abcdef.so";
    Check("Script_Damaged_Stock", scripts::OpenForTests((dir + "/lib0123456789abcdef.so").c_str(), RTLD_NOW) != nullptr);
    g_at = dir + "/lib0123456789abcdef.so";
    void* h = scripts::OpenForTests("/none/lib0123456789abcdef.so", RTLD_NOW);
    const auto f = h ? reinterpret_cast<int (*)()>(dlsym(h, "script_answer")) : nullptr;
    Check("Script_FromOutside", f && f() == 42);
    scripts::Refuse();
    const int asked = g_asked;
    scripts::OpenForTests("/none/lib0123456789abcdef.so", RTLD_NOW);
    Check("Refused_NotAsked", g_asked == asked);
    std::printf("%d failed\n", g_fail);
    return g_fail;
}
