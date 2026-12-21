// The invite / join-code feature's platform-free logic, ported from runtime/src/menu/invite_pc.cpp (its file-local
// functions, same rules) so the Quest glue (invite_quest.cpp) is thin and this is tested without the game.
// Result and Kind are the PC's own types: runtime/src/menu/invite.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "evr/core.h"
#include "menu/invite.h"

namespace evr::quest::invite {

constexpr std::size_t kMaxLine = 4096;  // invite_pc.cpp kMaxLine

/// What a click metric asks for (invite_pc.cpp OnMetric). Only lines with "panel_type":"deep_linking" count.
struct Click {
    enum Kind { kNone, kCreate, kJoinCreated, kRegenerate, kJoinCode, kJoinNoCode } kind = kNone;
    std::string region, expires, code;  // create: region + expires; join code: code
};
Click ParseClick(const std::string& line);
const char* ClickName(Click::Kind k);  // for logs: the kind only, never the line

/// "3 HOURS" -> 10800; 0 (Atlas's default, 24 h) when it does not read (invite_pc.cpp ExpirySeconds).
long long ExpirySeconds(const std::string& s);

/// "e4fc4864-c557-4de4-a471-ffe0eddabb55[.node]" -> 16 bytes, Data1..3 little-endian, Data4 in order (the PC's layout;
/// the Quest SUuid is assumed to share it: README, "What waits").
bool ParseGuid(const std::string& id, std::uint8_t out[16]);

/// The wizard's region label against invite/regions' rows (invite_pc.cpp RegionCode, minus the call).
std::string RegionCode(const std::string& label, bool regionsOk, const std::string& regionsBody);
bool RegionNeedsLookup(const std::string& label);  // false for "", "default", "auto", "<notset>"

/// invite_pc.cpp 0.10.4 request bodies: invite/regions {"experience":"social"} and invite/create {"experience",
/// "region","expires_s"}, each with "group_id" only when a guild is picked ("" = the main /set-lobby guild).
std::string RegionsBody(const std::string& guild);
std::string CreateBody(const std::string& code, long long seconds, const std::string& guild);

/// Atlas's answers (invite_pc.cpp Create / Resolve), from the reply.
evr_invite::Result ReadCreate(bool ok, const std::string& body, const std::string& error);
evr_invite::Result ReadResolve(const std::string& code, bool ok, const std::string& body, const std::string& error);

/// One Atlas RPC: POST <base>/v2/rpc/<id>?unwrap with Bearer <token> (the PC's evr_social::CallRpc shape). With no
/// address or no token it sends NOTHING and returns error "no_address" / "no_token".
struct Rpc {
    bool ok = false;
    long status = 0;
    std::string body, error;
    bool sent = false;
};
using HttpFn = std::function<evr::HttpReply(const char*, const std::string&, const std::string&, const std::string&,
                                            std::size_t)>;
Rpc CallRpc(const std::string& base, const std::string& token, const std::string& id, const std::string& json,
            const HttpFn& http);

/// The address file's first line, trimmed, http(s):// with a host, no trailing '/', printable ASCII; "" otherwise.
std::string ParseServiceAddress(const std::string& fileContents);

/// The lobby id staged on the CR15Game where CR15Game::BeginMultiplayer(settings) (libr15 0x1201d88) reads it
/// (README, "Join by lobby id"): offsets from the CR15Game.
namespace route {
constexpr std::size_t kUserFlags = 0x8518;  // byte & 0xF, with the word at 0x8520: the lobby-user route
constexpr std::size_t kUserWord = 0x8520;
constexpr std::size_t kGroupId = 0x8528;    // 16 bytes, != nil: the lobby-group route
constexpr std::size_t kLobbyId = 0x8538;    // 16 bytes, != nil: BeginMultiplayerWithLobbyId(this+0x8538, team)
constexpr std::size_t kTeam = 0x8558;       // u16 (the function reads [x22+0x48], x22 = this+0x8510)
constexpr std::size_t kEnd = kTeam + 2;
}  // namespace route
enum class Stage { kStaged, kUserPending, kGroupPending, kLobbyPending };
const char* StageName(Stage s);
/// Writes the lobby id and team 0xFFFF when no other route is pending; `nil` is the game's own empty SUuid.
Stage StageLobby(std::uint8_t* game, const std::uint8_t nil[16], const std::uint8_t lobby[16]);

}  // namespace evr::quest::invite
