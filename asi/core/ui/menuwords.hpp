// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace menuwords {

enum class Say {
    HostPaused,
    Everyone,
    EveryonePlaying,
};
inline Say For(bool weWatch, int playing, int watching) {
    if (!watching) return Say::Everyone;
    return weWatch && playing <= 1 ? Say::HostPaused : Say::EveryonePlaying;
}

}
