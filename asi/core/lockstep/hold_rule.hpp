// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

namespace holdrule {

struct Now {
    bool named = false;
    bool shown = false;
    bool check = false;
    bool floor = false;
};
constexpr bool Ends(Now const& n) { return n.shown && (n.named || (n.check && n.floor)); }

constexpr bool Counts(uint32_t hostsLastPass) { return hostsLastPass >= 2; }

}
