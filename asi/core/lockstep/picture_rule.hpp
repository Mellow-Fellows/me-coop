// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <vector>

namespace picturerule {

inline double FirstKey(double from, double to, std::vector<float> const& keys, double length) {
    double first = -1;
    for (float key : keys) {
        double at = key;
        if (length > 0) {
            double loops = static_cast<double>(static_cast<long long>(from / length));
            at += loops * length;
            if (at <= from) at += length;
        }
        if (at > from && at <= to && (first < 0 || at < first)) first = at;
    }
    return first;
}

inline double StopBefore(double from, double own, double to, double stopped, std::vector<float> const& keys, double length) {
    if (to <= own) return -1;
    double const first = to - own >= own - from ? from : own;
    return FirstKey(first > stopped ? first : stopped, to, keys, length);
}

inline bool MovesActor(int rootMotionMode) {
    return rootMotionMode != 2;
}

template <class Place>
struct Stand {
    Place at{};
    unsigned long long looked = 0;

    bool Placed(Place const& now, unsigned long long passes, bool byAnimation) {
        bool const moved = byAnimation && looked == passes && !(at == now);
        at = now, looked = passes;
        return moved;
    }
};

inline double Owed(double earlier, double from, double to, double placed, double rate, double frame, bool keyPassed) {
    bool const put = placed > from;
    double const start = put ? (placed < to ? placed : to) : from;
    return (keyPassed || put ? 0 : earlier) + (to - start) / rate - frame;
}

inline double Scale(double owed, double frame) {
    if (!(frame > 0)) return 1;
    double const seconds = frame + owed;
    return seconds > 0 ? seconds / frame : 0;
}

}
