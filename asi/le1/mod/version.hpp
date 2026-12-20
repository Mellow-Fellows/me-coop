// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace mecoop {

inline constexpr char kModVersion[] = MECOOP_MOD_VERSION;

char const* BuildIdText();
unsigned long long BuildIdNumber();

}
