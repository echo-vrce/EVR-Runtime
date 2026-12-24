// config.json "combat" and "maps", as on PC (runtime/src/runtime_main.cpp CombatSetting / MapsSetting): on unless the
// file says false. Two files may say it: the EVR folder's own config.json, then the game's (<media>/<pkg>/config.json,
// which social reads too); one `false` is enough. Nothing of either file is ever logged.
//
// "combat": false in the player's own file (evr-settings.json, the page EVR-Runtime, features/settingspage) is another thing:
// "Remove Lobby Combat". The lobby's Combat section is left out, for frames; Combat itself stays, so the terminals queue for it.
//
// For whoever mounts content (features/cdn): mount the combat pack only when Wanted(root, "combat"), the Christmas pack
// only when Wanted(root, "maps").
#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "features/social/social_token.h"
#include "game/switches.h"
#include "menu/evr_settings.h"
#include "platform/platform.h"

namespace evr::quest::combat {

// Pure: true unless `text` is JSON whose `key` is false.
inline bool SettingOn(const std::string& text, const char* key) {
    if (text.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object()) return true;
    const auto it = j.find(key);
    return it == j.end() || !it->is_boolean() || it->get<bool>();
}

inline bool Wanted(const std::string& root, const char* key) {
    return SettingOn(evr::ReadFile(root + "/config.json"), key) &&
           SettingOn(evr::ReadFile(social::GameConfigPathFromRoot(root)), key);
}

/// Whether the player wants the lobby's Combat section.
inline bool LobbyWanted(const std::string& root) {
    return !switches::Decide(root, "settingspage").stageB || SettingOn(evr::ReadFile(root + "/" + settings::kFile), "combat");
}

}  // namespace evr::quest::combat
