// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <utility>

namespace mecoop::session {

class OwnChoice {
public:
    void Choose(int32_t value) { held_ = true, chosen_ = value; }
    void Ends() { held_ = false; }
    bool OwnAgain() { return std::exchange(held_, false); }
    bool Held() const { return held_; }
    int32_t Value() const { return chosen_; }

private:
    bool held_ = false;
    int32_t chosen_ = 0;
};

}
