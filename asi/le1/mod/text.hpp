// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace text {

enum class Id : uint16_t {
#define T(id, en) id,
#include "text/en.inc"
#undef T
    Count,
};

enum class Lang : uint8_t { En, Fr, De, It, Es, Pl, Ru, Ja, Count };

Lang Current();
std::string const& LauncherCode();
char const* Name(Lang lang);

std::string U(Id id, std::initializer_list<std::string_view> args = {});
std::wstring W(Id id, std::initializer_list<std::wstring_view> args = {});
std::string UIn(Lang lang, Id id, std::initializer_list<std::string_view> args = {});

void Command(std::string const& arg);

}
