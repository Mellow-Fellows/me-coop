// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/ui/text.hpp"

namespace text {

enum class GameId : uint16_t {
#define T(id, en) id,
#include "text/en.inc"
#undef T
    Count,
};

std::string U(GameId id, std::initializer_list<std::string_view> args = {});
std::wstring W(GameId id, std::initializer_list<std::wstring_view> args = {});

}
