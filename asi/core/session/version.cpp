// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/version.hpp"

#include "build_id.hpp"

namespace mecoop {

char const* BuildIdText() {
    return MECOOP_BUILD_ID;
}

unsigned long long BuildIdNumber() {
    return MECOOP_BUILD_NUMBER;
}

}
