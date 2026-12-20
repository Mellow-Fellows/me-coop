// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace counters {

constexpr unsigned kKept = 16;
constexpr unsigned kText = 320;
constexpr unsigned kKeyRoom = 480;

void Add(std::string_view name, std::string_view key = {});
[[gnu::format(printf, 3, 4)]] void Add(std::string_view name, std::string_view key, char const* fmt, ...);

void Command(std::string const& filter);
void Events(std::string const& filter);
void DumpAtDivergence();

}
