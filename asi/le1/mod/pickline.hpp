// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace flash {
class Movie;
}

namespace pickline {

constexpr double kHeight = 2.0, kGap = 1.0;

bool TextSpan(flash::Movie const& m, std::string const& field, std::vector<std::string> const& chain, double* left, double* right, double* bottom);

bool Make(flash::Movie const& m, std::string const& parent, std::string const& name, int depth, uint32_t rgb, bool* made = nullptr);
void Place(flash::Movie const& m, std::string const& parent, std::string const& name, double x, double y, double width);
bool Remove(flash::Movie const& m, std::string const& parent, std::string const& name);
bool Shown(flash::Movie const& m, std::string const& parent, std::string const& name);

}
