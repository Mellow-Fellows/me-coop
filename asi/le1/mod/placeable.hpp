// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "common/protocol.hpp"

namespace placeable {

bool Install();
void NewWorld();
void Uninstall();

void ApplyHost(mecoop::proto::PlaceableState const& m);
void OnDrivenEnd();

}
