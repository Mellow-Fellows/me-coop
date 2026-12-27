// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace tickrule {

struct HostTicks {
    float before = 0;
    float last = 0;
    bool moved = false;

    void Begin(float start) { before = last = start, moved = false; }
    void Unit(float control) { before = last, last = control, moved = true; }
    void Jump(float to) { before = last, last = to, moved = true; }
};

struct Replay {
    bool before = false, last = false;
};
constexpr Replay ForMover(HostTicks const& t, bool looks, bool gap) {
    if (!looks || (gap && !t.moved)) return {false, true};
    return {t.moved, t.moved};
}

}
