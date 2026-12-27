// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>

namespace mecoop::unseen {

constexpr double kFreshMs = 5000;

template <int Slots>
class Body {
public:
    template <class In> bool HostUnseen(double now, In const& in) {
        if (PlayersDont(now, in)) return true;
        host_ = now;
        return false;
    }
    template <class In> bool PlayerUnseen(int slot, double now, In const& in) {
        if (slot < 1 || slot > Slots) return false;
        players_[static_cast<size_t>(slot - 1)] = now;
        return Fresh(host_, now) && PlayersDont(now, in);
    }

private:
    static bool Fresh(double at, double now) { return now - at <= kFreshMs; }
    template <class In> bool PlayersDont(double now, In const& in) const {
        bool any = false;
        for (int slot = 1; slot <= Slots; ++slot)
            if (in(slot)) {
                if (!Fresh(players_[static_cast<size_t>(slot - 1)], now)) return false;
                any = true;
            }
        return any;
    }
    static constexpr double kNever = -1e18;
    static constexpr std::array<double, Slots> Never() {
        std::array<double, Slots> a{};
        a.fill(kNever);
        return a;
    }
    double host_ = kNever;
    std::array<double, Slots> players_ = Never();
};

}
