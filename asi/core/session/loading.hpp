// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

namespace mecoop::loading {

class Rule {
public:
    static constexpr double kPlayedMs = 1000, kLongFrameMs = 500;
    static constexpr int kFrames = 10;

    bool on() const { return on_; }
    void Entry(bool counts) {
        ++depth_;
        on_ = counts;
        frames_ = -1;
    }
    bool Return(bool loaded) {
        if (depth_) --depth_;
        return !depth_ && !loaded && Off();
    }
    bool Frame(double nowMs, bool past) {
        if (!on_ || depth_) return false;
        if (!past) return frames_ = -1, false;
        if (frames_ < 0 || nowMs - lastMs_ > kLongFrameMs) frames_ = 0, sinceMs_ = nowMs;
        else ++frames_;
        lastMs_ = nowMs;
        return frames_ >= kFrames && nowMs - sinceMs_ >= kPlayedMs && Off();
    }
    bool Off() {
        bool const was = on_;
        on_ = false;
        return was;
    }

private:
    bool on_ = false;
    int depth_ = 0;
    int frames_ = -1;
    double sinceMs_ = 0, lastMs_ = 0;
};

void Entry(bool counts);
void Return(bool loaded);
void Frame(bool past);
void Off(char const* why);

}
