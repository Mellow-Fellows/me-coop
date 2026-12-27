// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>

namespace mecoop::datagram {

constexpr size_t kMax = 1392;
constexpr size_t kSealOverhead = 24;
constexpr size_t kEnetMtu = kMax - kSealOverhead;

}
