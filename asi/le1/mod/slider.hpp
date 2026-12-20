// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace flash {
class Movie;
}

namespace slider {

void Wrap(flash::Movie const& movie);
void Unwrap(flash::Movie const& movie);
using SelectHook = void (*)(flash::Movie const& movie, int was);
void AddSelectHook(SelectHook hook);
void RemoveSelectHook(SelectHook hook);
bool InPositional();
void SetActive(flash::Movie const& movie, int index);

}
