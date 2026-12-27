// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace names {

inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

inline std::string LowerCase(std::string name) {
    for (char& c : name) c = Lower(c);
    return name;
}
inline bool Same(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != Lower(b[i])) return false;
    return true;
}

}
