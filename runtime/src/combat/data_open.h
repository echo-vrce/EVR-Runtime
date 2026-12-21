// combat/data_open.h: whether the game has opened its data already, judged from this process's own open files.
// (Opening the files exclusively also fails while ANOTHER game has them open, e.g. the previous one still closing: that
// switched EchoCombat off for a whole session.)
#pragma once

#include <string>
#include <vector>

namespace echocombat_data_open {

/// `path` in the spelling the comparison uses: backslashes, no \\?\ prefix, lower case (ASCII).
inline std::wstring Spelling(std::wstring path) {
    for (wchar_t &c : path) {
        if (c == L'/') c = L'\\';
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    if (path.compare(0, 4, L"\\\\?\\") == 0 && path.compare(0, 8, L"\\\\?\\unc\\") != 0) path.erase(0, 4);
    return path;
}

/// Whether any of the files this process has open (`open`, as GetFinalPathNameByHandle gives them) is one of `data`.
inline bool AnyIsData(const std::vector<std::wstring> &open, const std::vector<std::wstring> &data) {
    for (const std::wstring &o : open)
        for (const std::wstring &d : data)
            if (Spelling(o) == Spelling(d)) return true;
    return false;
}

}  // namespace echocombat_data_open
