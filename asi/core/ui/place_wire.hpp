// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/ui/place.hpp"

namespace place {

template <class IO> void Fields(IO& io, Place& m) {
    io.Finite(m.stage[0], "stageX"), io.Finite(m.stage[1], "stageY");
    io.Str(m.clip, kMostPath, "clip");
    if (!m.clip.empty()) io.Finite(m.at[0], "atX"), io.Finite(m.at[1], "atY"), io.Bool(m.held, "held");
}

}
