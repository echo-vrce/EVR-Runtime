// The libr15.so builds this runtime works with: ONE list, for game.cpp, features/resources and the APK kit's check
// (quest/kit/). They are one engine build (the build id below) with the same code at the same addresses; what differs is
// data and code the pins do not touch. Another md5: the runtime logs it and installs nothing.
#pragma once

#include <string>

namespace evr::quest::game {

struct Libr15Build {
    const char* md5;
    const char* what;
};
constexpr Libr15Build kLibr15Builds[] = {
    {"56e443c07bf78aae3aa2a454f71f5387", "the installer's build (quest/kit/make_table.py)"},
    {"2b58d424ad2be76fb2cc1b9a50004a77", "the test build (com.readyatdawn.afk)"},
};
constexpr const char* kLibr15BuildId = "b243509c08ce677aeb95fa348016949b3fc45230";

inline const Libr15Build* FindLibr15(const std::string& md5) {
    for (const Libr15Build& b : kLibr15Builds)
        if (md5 == b.md5) return &b;
    return nullptr;
}

}  // namespace evr::quest::game
