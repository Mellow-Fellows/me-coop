// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace menukey {

bool Install();
struct Press {
    bool menu = false;
    bool b = false;
};
Press TakePress();
bool Down();
void Uninstall();

}
