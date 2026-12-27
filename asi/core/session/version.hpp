// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string_view>

namespace mecoop {

inline constexpr char kModVersion[] = MECOOP_MOD_VERSION;

constexpr bool IsPreRelease(std::string_view version) {
    return version.substr(0, version.find('+')).find('-') != std::string_view::npos;
}
static_assert(IsPreRelease("1.0.2-dev") && IsPreRelease("1.0.2-test.1") && IsPreRelease("1.0.2-test.1+build"));
static_assert(!IsPreRelease("1.0.2") && !IsPreRelease("1.0.2+build-7") && !IsPreRelease(""));

char const* BuildIdText();
unsigned long long BuildIdNumber();

}
