// The VrApi library that really runs on OpenXR. The APK's libvrapi.so may only pass calls on to libevr_vrapi.so or to a content
// pack's libvrapi.so, so there can be two in the process: whoever hooks OpenXR imports tries each and keeps the one that has them.
#pragma once

#include <link.h>

#include <cstring>
#include <string>
#include <vector>

namespace evr::quest::hook {

inline std::vector<std::string> VrapiLibraries() {
    std::vector<std::string> libs;
    dl_iterate_phdr(
        [](dl_phdr_info* i, size_t, void* out) {
            const char* last = i->dlpi_name == nullptr ? nullptr : std::strrchr(i->dlpi_name, '/');
            if (last != nullptr && (std::strcmp(last, "/libvrapi.so") == 0 || std::strcmp(last, "/libevr_vrapi.so") == 0))
                static_cast<std::vector<std::string>*>(out)->push_back(i->dlpi_name);
            return 0;
        },
        &libs);
    return libs;
}

}  // namespace evr::quest::hook
