// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

namespace rendezvous {

struct Mark {
    uint32_t opening = 0;
    uint32_t step = 0;
    bool last = false;
    bool operator==(Mark const& o) const { return opening == o.opening && step == o.step; }
};

class Copy {
public:
    void Took(uint32_t opening, uint32_t step) {
        Mark const m{opening, step};
        if (m_ran == m) return void(m_ran = {});
        m_hold = m;
    }
    bool Holds() const { return m_hold.step != 0; }
    static bool Waits(Mark const& m, uint32_t opening, uint32_t steps) {
        if (!m.step || !opening || m.opening < opening) return false;
        return m.opening > opening || steps + 1 < m.step;
    }
    void Ran(Mark const& m) {
        if (!m.step || !m.last) return;
        if (m_hold == m) m_hold = {};
        else m_ran = m;
    }
    bool Skipped(uint32_t opening, uint32_t step) { return m_ran == Mark{opening, step}; }
    bool Closed(uint32_t opening) {
        if (!m_hold.step || m_hold.opening != opening) return true;
        return m_hold = {}, false;
    }
    void Drop() { *this = {}; }

private:
    Mark m_hold, m_ran;
};

}
