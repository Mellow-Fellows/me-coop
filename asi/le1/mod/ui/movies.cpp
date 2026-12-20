// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "movies.hpp"

namespace ui {

unsigned char const kOverlay[] = {
#include "overlay.inc"
};
size_t const kOverlaySize = sizeof kOverlay;

#include "Mark_draw.inc"

}
