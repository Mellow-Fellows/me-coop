// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "LESDK/Headers.hpp"

namespace mecoop {

inline SFXName MakeName(char const* text, int number = 0, bool split = false) {
    return text && *text ? SFXName(text, number, split) : SFXName("None", 0);
}
inline SFXName MakeName(std::string const& text, int number = 0, bool split = false) {
    return MakeName(text.c_str(), number, split);
}

}
