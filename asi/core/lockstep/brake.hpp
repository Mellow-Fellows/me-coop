// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <deque>
#include <string>

namespace brake {

constexpr double kOnS = 2.0;
constexpr double kStallS = 10.0;

struct Ours {
    bool asking = false;
    unsigned asked = 0;
    double lag = 0;
    bool lagKnown = false;
    bool caughtUp = false;
    std::string cantWhy;
};
Ours const& Now();

struct HostPresent {
    float storyTime = -1;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
};
void SetHost(HostPresent const& host);
HostPresent const& Host();

void AfterReplay();
void Tick();
void NewWorld();
void Reset();

struct TooSlow {
    std::deque<double> starts;
    bool cantKeepUp = false;
    bool Began(double nowMs) {
        starts.push_back(nowMs);
        while (!starts.empty() && nowMs - starts.front() > 60000) starts.pop_front();
        bool const before = cantKeepUp;
        cantKeepUp = starts.size() >= 3;
        return cantKeepUp && !before;
    }
};

}
