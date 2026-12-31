#include "features/voice/voice_quest.h"

#include <dlfcn.h>

#include <cstddef>

#include "hook/import_hook.h"
#include "log/log.h"
#include "tablet/volume_panel.h"
#include "voice/receiver.h"

namespace evr::quest::voice {
namespace {

using std::uint32_t;
using std::uint64_t;

struct Target {
    const char* label;
    const char* symbol;
    uint64_t vaddr;
    uint32_t code[2];
    void* hook;
    void** original;
};

#define RECEIVER "_ZN10NRadEngine8NRadGame21CR15NetVoipReceiverCS"
// MEASURED in libr15.so (md5 2b58d424...). VoipInput, VoipDecoded and ReceiveVoip are called through the import table,
// UpdateDecodeInstance's address is taken from it for the job queue.
const Target kTargets[] = {
    {"VoipInput", RECEIVER "9VoipInputEPvyy", 0x21c3d28, {0xf81a0ffc, 0xa9016bfb},
     reinterpret_cast<void*>(&evr_voice::OnInput), reinterpret_cast<void**>(&evr_voice::g_game.input)},
    {"VoipDecoded", RECEIVER "11VoipDecodedERNS0_21SR15NetVoipReceiverCIERKNS_10CArrayViewIsLy0EEE", 0x21c3718, {0xd10303ff, 0x6d0523e9},
     reinterpret_cast<void*>(&evr_voice::OnDecoded), reinterpret_cast<void**>(&evr_voice::g_game.decoded)},
    {"UpdateDecodeInstance", RECEIVER "20UpdateDecodeInstanceEjj", 0x21c5030, {0xd10303ff, 0x6d0523e9},
     reinterpret_cast<void*>(&evr_voice::OnDecode), reinterpret_cast<void**>(&evr_voice::g_game.decode)},
    {"ReceiveVoip", RECEIVER "11ReceiveVoipENS_18SCompactPoolHandleERKNS0_20SR15NetUserVoipEventEPKvj", 0x21c3238, {0xd10203ff, 0xfd000be8},
     reinterpret_cast<void*>(&evr_voice::OnReceive), reinterpret_cast<void**>(&evr_voice::g_game.receive)},
};
constexpr std::size_t kCount = sizeof(kTargets) / sizeof(kTargets[0]);

}  // namespace

bool Install(void* lib, uint64_t bias) {
    for (const Target& t : kTargets) {
        void* at = lib != nullptr ? dlsym(lib, t.symbol) : nullptr;
        const uint32_t* code = static_cast<const uint32_t*>(at);
        if (at == nullptr || reinterpret_cast<uint64_t>(at) != bias + t.vaddr || code[0] != t.code[0] || code[1] != t.code[1]) {
            log::Log("voice: off: %s: the game's code differs", t.label);
            return false;
        }
        *t.original = at;  // before the first hook: a call may come at once
    }
    for (std::size_t i = 0; i < kCount; ++i) {
        void* before = nullptr;
        const hook::Result r = hook::HookImport("libr15.so", kTargets[i].symbol, kTargets[i].hook, &before);
        if (r.ok) {
            *kTargets[i].original = before;
            continue;
        }
        log::Log("voice: off: %s: %s", kTargets[i].label, r.reason.c_str());
        while (i-- > 0) hook::UnhookImport("libr15.so", kTargets[i].symbol);
        return false;
    }
    evr_voice::SetLevels(&evr_volume::PercentOf);
    evr_voice::Start([](const char* line) { log::Log("%s", line); });
    log::Log("voice: on: lost packets and slow frames no longer cut voices");
    return true;
}

}  // namespace evr::quest::voice
