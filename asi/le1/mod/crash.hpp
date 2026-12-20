// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace crash {

void Install(void (*extra)(), void (*tell)() = nullptr);
void Uninstall();
void NoteGameThread();

}
