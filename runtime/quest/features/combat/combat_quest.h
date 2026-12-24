// EchoCombat on Quest, the part PC has in runtime/src/combat/veilnet.cpp and afk_ec does not: see README.md. Off unless
// `evr-on-combat` is in the EVR folder.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::combat {

// Before veilnet::Install (it hands it the bridge). `root` = the EVR folder.
void Install(const std::string& root);
// Every frame, game thread, after veilnet::OnFrame.
void OnFrame();

// The game server being joined, in network order; false when none is known. For the lobby question (features/maps).
bool JoiningServer(uint32_t* ip, uint16_t* port);

}  // namespace evr::quest::combat
