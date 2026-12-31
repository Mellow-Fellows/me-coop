// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>

namespace pointers {

constexpr double kGlideMs = 40;

struct Glide {
    float x = 0, y = 0;

    void Step(bool fresh, bool changed, float toX, float toY, double nowMs) {
        if (fresh) fromX_ = toX, fromY_ = toY, sinceMs_ = nowMs - kGlideMs;
        else if (changed) fromX_ = x, fromY_ = y, sinceMs_ = lastMs_;
        lastMs_ = nowMs;
        auto const part = static_cast<float>(std::clamp((nowMs - sinceMs_) / kGlideMs, 0.0, 1.0));
        x = fromX_ + (toX - fromX_) * part, y = fromY_ + (toY - fromY_) * part;
    }

private:
    float fromX_ = 0, fromY_ = 0;
    double sinceMs_ = 0, lastMs_ = 0;
};

}
