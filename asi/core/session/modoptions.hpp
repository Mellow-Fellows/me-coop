// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <string_view>

#include "core/session/modoptions_rule.hpp"

namespace modoptions {

void Add(Option const& personal);

int Value(std::string_view key);
bool Set(std::string_view key, int value);

void MapLoads();
void WorldComes(Place place, std::string_view career = {});
void MapFailed();
void CareerMade(std::string_view career);

void Command(std::string const& args);

}
