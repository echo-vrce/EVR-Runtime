// The packets against the Rust server's own code: `proto emit | <server side> | proto check`. emit prints one packet a
// line (hex); the server side feeds each to veilnet.rs (lobby_answer for 'X', VeilNet::handle for the rest) and prints
// every answer the same way; check reads them as this game would.
#include <cstdio>
#include <iostream>
#include <string>

#include "features/combat/link_rules.h"

using namespace evr::quest::combat;
constexpr uint32_t kToken = 0xa1b2c3d4;

static void Print(const void* p) {
    for (int i = 0; i < 16; ++i) std::printf("%02x", static_cast<const unsigned char*>(p)[i]);
    std::printf("\n");
}
int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "emit") {
        const auto ask = evr_maps::MakeAsk(kToken, evr_maps::kWantChristmas);
        Print(ask.data());
        // As the link sends them: a frame's hello, then a use of afk_ec's (twice), then the podium's SERIES-10 ONLY.
        Link l;
        const Addr to{1, 1};
        l.SetConnection(1);
        l.OnLayerSend(Make('H', 0), to, 3, 1000);
        l.Tick(1000, -1);
        l.OnDelivered(Make('A', 0), 1000);
        l.OnLayerSend(Make('V', 0x01020304), to, 3, 1001);
        l.OnLayerSend(Make('V', 0x01020304), to, 3, 1001);
        l.OnLayerSend(Make('C', 0x81), to, 3, 1002);
        l.OnLayerSend(Make('H', 0), to, 3, 1003);
        l.Tick(3000, -1);
        for (const Packet& p : l.TakeOut()) Print(&p);
        return 0;
    }
    int granted = 0;
    std::string types;
    Link l;
    l.SetConnection(1);
    l.SetSession(SessionOf(0x33bbf6842df97a3fULL, 0xcc011548ad1b0d39ULL));
    l.OnLayerSend(Make('H', 0), {1, 1}, 3, 1000);
    for (std::string line; std::getline(std::cin, line);) {
        unsigned char b[16];
        if (line.size() < 32) continue;
        for (int i = 0; i < 16; ++i) b[i] = static_cast<unsigned char>(std::stoi(line.substr(2 * i, 2), nullptr, 16));
        if (const auto grant = evr_maps::ReadAnswer(b, 16, kToken)) {
            granted = *grant;
            continue;
        }
        Packet p;
        if (ReadPacket(b, 16, &p)) l.OnDelivered(p, 1000);
    }
    Packet p;
    Addr from;
    uint32_t rules = 0;
    while (l.NextIn(3, &p, &from)) {
        types += static_cast<char>(p.type);
        if (p.type == 'G') rules = p.id;
    }
    std::printf("lobby granted: %d; to afk_ec: %s; SERIES-10 ONLY %s\n", granted, types.c_str(), rules & kSeries10Bit ? "on" : "off");
    return granted == evr_maps::kWantChristmas && types.rfind("ARG", 0) == 0 && (rules & kSeries10Bit) && l.OverGame(1000) ? 0 : 1;
}
