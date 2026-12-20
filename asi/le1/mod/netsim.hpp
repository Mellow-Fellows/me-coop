// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <map>
#include <random>
#include <string>

namespace netsim {

struct Conditions {
    double baseMs = 0;
    double jitterMs = 0;
    double lossPercent = 0;
    bool seeded = false;
    uint64_t seed = 0;
    bool Active() const { return baseMs > 0 || jitterMs > 0 || lossPercent > 0; }
};

std::string Parse(std::string const& args, Conditions& out);

uint64_t Mix(uint64_t x);

enum class Kind : uint8_t {
    Connect,
    Ordered,
    State,
    Bulk,
    Copy,
};

struct Stats {
    unsigned delayed = 0;
    unsigned blocked = 0;
    unsigned resends = 0;
    unsigned lost = 0;
    unsigned stale = 0;
    double extraSumMs = 0, extraMaxMs = 0;
};

struct Line {
    struct Peer {
        double orderedMs = 0;
        double bulkMs = 0;
        double connectMs = 0;
        uint64_t newestState = 0;
        double burstMs = -1e18;
        double burstJitterMs = 0;
        int burstResends = -1;
        unsigned lost = 0, resends = 0;
    };
    std::map<void const*, Peer> peers;
    uint64_t arrivals = 0;
    Stats stats;
};

class Sim {
public:
    void Set(Conditions const& conditions);
    Conditions const& Get() const { return c_; }

    double Arrive(Line& line, void const* peer, Kind kind, double nowMs, uint64_t* arrival, unsigned fragments = 1);
    bool Release(Line& line, void const* peer, Kind kind, uint64_t arrival);

private:
    double Uniform();
    double Jitter();
    double BurstJitter(Line::Peer& p, double nowMs);

    Conditions c_;
    std::mt19937_64 rng_;
};

}
