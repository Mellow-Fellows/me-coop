// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace mecoop::loader {

void** ImportSlot(char const* what, wchar_t const* dll, char const* api);

bool SetSlot(void** slot, void* value);

}
