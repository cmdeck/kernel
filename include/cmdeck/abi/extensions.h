#pragma once

#include "cmdeck/abi/prelude.h"
#include "keel/string.h"

namespace cmdeck {

inline constexpr StringRef kExtKernelModule = ".kmod";
inline constexpr StringRef kExtApp          = ".app";
inline constexpr StringRef kExtScript       = ".nk";

[[nodiscard]] constexpr char ascii_lower_ext(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? as<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] constexpr bool has_extension_icase(StringRef path, StringRef ext) noexcept {
    if (ext.empty() || path.size() < ext.size()) {
        return false;
    }
    const usize start = path.size() - ext.size();
    for (usize i = 0u; i < ext.size(); ++i) {
        if (ascii_lower_ext(path[start + i]) != ascii_lower_ext(ext[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool is_kmod_path(StringRef path) noexcept {
    return has_extension_icase(path, kExtKernelModule);
}

[[nodiscard]] constexpr bool is_app_path(StringRef path) noexcept {
    return has_extension_icase(path, kExtApp);
}

[[nodiscard]] constexpr bool is_nk_script_path(StringRef path) noexcept {
    return has_extension_icase(path, kExtScript);
}

} // namespace cmdeck
