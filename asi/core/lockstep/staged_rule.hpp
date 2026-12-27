// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/lockstep/rider_rule.hpp"

namespace stagedrule {

using riderrule::At;

class Hold {
public:
    void ByPass(At const& counts) { state_ = State::Since, since_ = counts, matinee_ = nullptr; }
    void ByPicture(void const* matinee, double picture, double control, At const& last) {
        if (control >= picture) return ByPass(last);
        state_ = State::Waits, matinee_ = matinee, progress_ = picture;
    }

    void Control(void const* matinee, double control, At const& now) {
        if (state_ == State::Waits && matinee == matinee_ && control >= progress_) ByPass(now);
    }
    void RunOver(void const* matinee, At const& now) {
        if (state_ == State::Waits && matinee == matinee_) ByPass(now);
    }
    void Rebase(void const* matinee, double by) {
        if (state_ == State::Waits && matinee == matinee_) progress_ -= by;
    }

    bool Any() const { return state_ != State::None; }
    bool Waits() const { return state_ == State::Waits; }
    bool Against(At const& said) {
        if (state_ == State::Since && (said.world != since_.world || said.pass >= since_.pass)) state_ = State::None;
        return Any();
    }

private:
    enum class State { None, Waits, Since } state_ = State::None;
    At since_;
    void const* matinee_ = nullptr;
    double progress_ = 0;
};

class PassClock {
public:
    void Steps(At const& at, double ms) {
        if (any_ && at.world == at_.world && at.pass == at_.pass) return;
        if (any_) ms_ += ms - lastMs_ < kPassMs ? ms - lastMs_ : kPassMs;
        any_ = true, at_ = at, lastMs_ = ms;
    }
    double Ms() const { return ms_; }

private:
    static constexpr double kPassMs = 100;
    bool any_ = false;
    At at_;
    double lastMs_ = 0, ms_ = 0;
};

}
