// The game's own config.json at start: the default one is written when there is none; one that exists, whatever is in it
// (an earlier version's default too), is the player's and is never touched. The PC's is crates/evr-loader/src/game_config.rs.
#pragma once

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <string>

#include "features/login/login_core.h"
#include "platform/platform.h"

namespace evr::quest::login {

struct GameConfigFile {
    const char* state = "has no known place";  // for the log: never the contents
    std::string text;
};

/// `path`: the config, "" when unknown. `folder`: made first, the config's own folder or one inside it. `write`: a
/// missing file may be written.
inline GameConfigFile EnsureGameConfig(const std::string& path, const std::string& folder, bool write) {
    GameConfigFile r;
    if (path.empty()) return r;
    if (access(path.c_str(), F_OK) != 0) {
        if (errno != ENOENT) return r.state = "cannot be looked at, left alone", r;
        if (!write) return r.state = "missing", r;
        if (!evr::MakeDirs(folder) || !evr::WriteFileAtomic(path, DefaultGameConfig()))
            return r.state = "missing, and the default one could NOT be written", r;
        r.state = "missing: the default one was written (g.echovrce.com, no account)";
        r.text = evr::ReadFile(path);
        return r;
    }
    r.text = evr::ReadFile(path);
    const bool empty = std::all_of(r.text.begin(), r.text.end(), [](unsigned char c) { return std::isspace(c) != 0; });
    r.state = empty                       ? "is EMPTY or unreadable: left as it is; delete it to get the default one"
              : !ReadConfig(r.text).parsed ? "is NOT VALID JSON: left as it is; delete it to get the default one"
                                           : "is the player's own";
    return r;
}

}  // namespace evr::quest::login
