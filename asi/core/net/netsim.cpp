// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "netsim.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace netsim {

namespace {

constexpr int kMaxResends = 32;
constexpr double kMaxMs = 10000;
constexpr double kBurstMs = 1.0;

bool Number(std::string const& word, double& out) {
    char* end = nullptr;
    out = strtod(word.c_str(), &end);
    return !word.empty() && end && *end == 0 && std::isfinite(out);
}

}

std::string Parse(std::string const& args, Conditions& out) {
    std::istringstream words(args);
    std::string word;
    Conditions c;
    double* slots[] = {&c.baseMs, &c.jitterMs, &c.lossPercent};
    char const* names[] = {"the latency", "jitter", "loss"};
    bool filled[3] = {};
    while (words >> word) {
        bool keyword = word == "seed" || word == "jitter" || word == "loss";
        if (keyword && !filled[0]) return "the latency (ms) comes first";
        if (word == "seed") {
            if (!(words >> word)) return "seed without a number";
            char* end = nullptr;
            c.seed = strtoull(word.c_str(), &end, 10);
            if (word[0] == '-' || !end || *end) return "seed " + word + ": not a whole number";
            c.seeded = true;
            continue;
        }
        int slot = word == "jitter" ? 1 : word == "loss" ? 2 : -1;
        if (slot >= 0 && !(words >> word)) return std::string(names[slot]) + " without a number";
        if (slot < 0) slot = !filled[0] ? 0 : !filled[1] ? 1 : !filled[2] ? 2 : 3;
        if (slot == 3) return "one number too many: " + word;
        if (filled[slot]) return std::string(names[slot]) + " twice";
        double v = 0;
        if (!Number(word, v)) return "not a number: " + word;
        if (v < 0) return std::string(names[slot]) + " below 0";
        *slots[slot] = v, filled[slot] = true;
    }
    if (!filled[0]) return "the latency (ms) comes first";
    if (c.baseMs > kMaxMs || c.jitterMs > kMaxMs) return "over 10000 ms";
    if (c.lossPercent >= 100) return "loss must be below 100 %";
    out = c;
    return {};
}

uint64_t Mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

void Sim::Set(Conditions const& conditions) {
    c_ = conditions;
    rng_.seed(Mix(c_.seed ^ 0x6E657473696Dull));
}

double Sim::Uniform() {
    return static_cast<double>(rng_() >> 11) * 0x1.0p-53;
}

double Sim::Jitter() {
    return c_.jitterMs > 0 ? -c_.jitterMs * std::log1p(-Uniform()) : 0;
}

double Sim::BurstJitter(Line::Peer& p, double nowMs) {
    if (nowMs - p.burstMs >= kBurstMs) p.burstMs = nowMs, p.burstJitterMs = Jitter(), p.burstResends = -1;
    return p.burstJitterMs;
}

double Sim::Arrive(Line& line, void const* peer, Kind kind, double nowMs, uint64_t* arrival, unsigned fragments) {
    *arrival = ++line.arrivals;
    Line::Peer& p = line.peers[peer];
    bool active = c_.Active();
    double loss = c_.lossPercent / 100;
    double release = nowMs;
    if (active) {
        bool lossy = kind == Kind::State || kind == Kind::Copy;
        if (lossy && loss > 0 && Uniform() < loss) return ++line.stats.lost, ++p.lost, -1;
        release += c_.baseMs + BurstJitter(p, nowMs);
        int slowest = 0;
        for (unsigned f = 0; !lossy && loss > 0 && f < std::max(fragments, 1u); ++f) {
            int resends = 0;
            if (f == 0 && p.burstResends >= 0) {
                resends = p.burstResends;
            } else {
                while (resends < kMaxResends && Uniform() < loss) ++resends;
                line.stats.resends += resends, p.resends += resends;
                if (f == 0) p.burstResends = resends;
            }
            slowest = std::max(slowest, resends);
        }
        release += slowest * (2 * c_.baseMs + 4 * c_.jitterMs);
    }
    if (kind == Kind::State || kind == Kind::Copy) {
        release = std::max(release, p.connectMs);
    } else if (kind == Kind::Bulk) {
        release = std::max(release, p.connectMs);
        if (release < p.bulkMs) release = p.bulkMs, line.stats.blocked += active ? 1 : 0;
        p.bulkMs = release;
    } else {
        if (release < p.orderedMs) release = p.orderedMs, line.stats.blocked += active ? 1 : 0;
        p.orderedMs = release;
        if (kind == Kind::Connect) p.connectMs = release;
    }
    if (active) {
        double extra = release - nowMs;
        ++line.stats.delayed;
        line.stats.extraSumMs += extra;
        line.stats.extraMaxMs = std::max(line.stats.extraMaxMs, extra);
    }
    return release;
}

bool Sim::Release(Line& line, void const* peer, Kind kind, uint64_t arrival) {
    if (kind != Kind::State) return true;
    Line::Peer& p = line.peers[peer];
    if (arrival < p.newestState) return ++line.stats.stale, false;
    p.newestState = arrival;
    return true;
}

}
