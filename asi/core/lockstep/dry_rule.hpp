// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace dryrule {

constexpr bool Before(bool flag, bool starts) { return flag && !starts; }

constexpr bool Says(bool before, bool after) { return before != after; }

}
