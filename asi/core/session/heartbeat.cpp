// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/heartbeat.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <deque>
#include <vector>

#include "core/base/log.hpp"
#include "core/session/loss.hpp"
#include "core/session/players.hpp"

namespace mecoop::heartbeat {

namespace {

constexpr double kEveryMs = 100;
constexpr double kClockWindowMs = 30000;

struct Sample {
    double atMs;
    int64_t offsetUs;
    int64_t delayUs;
};
struct State {
    uint64_t theirSentUs = 0, receivedUs = 0;
    uint32_t theirDatagramsIn = 0, theirSimulatedLost = 0;
    uint64_t ourPrevSentUs = 0;
    uint32_t ourPrevDatagramsOut = 0;
    uint16_t hostPingMs = 0, hostLossTenths = proto::Heartbeat::kNoLoss;
    uint16_t fpsTenths = 0;
    double nextSendMs = 0, nextLogMs = 0;
    std::deque<Sample> samples;
    Clock clock;
};
std::array<State, session::kSlots> g_states;
State& Of(int slot) { return g_states[static_cast<size_t>(slot - 1)]; }

}

bool Due(int slot, double now) {
    State& s = Of(slot);
    if (now < s.nextSendMs) return false;
    s.nextSendMs = now + kEveryMs;
    return true;
}

void Fill(int slot, bool hosting, uint64_t nowUs, float fps, unsigned pingMs, proto::Heartbeat& m) {
    State const& s = Of(slot);
    m.sentUs = nowUs;
    m.echoUs = s.theirSentUs, m.echoReceivedUs = s.receivedUs;
    m.fpsTenths = static_cast<uint16_t>(std::clamp(fps * 10.0f, 0.0f, 65535.0f));
    if (hosting) {
        double const loss = loss::Worse(slot);
        m.linkPingMs = static_cast<uint16_t>(std::min(pingMs, 65535u));
        m.lossTenths = loss < 0 ? proto::Heartbeat::kNoLoss : static_cast<uint16_t>(std::min(loss * 10 + 0.5, 1000.0));
        return;
    }
    m.datagramsIn = s.theirDatagramsIn, m.simulatedLost = s.theirSimulatedLost;
    m.prevSentUs = s.ourPrevSentUs, m.prevDatagramsOut = s.ourPrevDatagramsOut;
}

void Flushed(int slot, link::Conn conn, bool hosting, uint64_t sentUs) {
    if (hosting) return loss::Sent(slot, conn, sentUs);
    State& s = Of(slot);
    s.ourPrevSentUs = sentUs, s.ourPrevDatagramsOut = link::DatagramsOut(conn);
}

void Came(int slot, bool hosting, proto::Heartbeat const& m, Receipt const& receipt) {
    State& s = Of(slot);
    s.theirSentUs = m.sentUs, s.receivedUs = receipt.atUs, s.fpsTenths = m.fpsTenths;
    if (hosting) return;
    s.theirDatagramsIn = receipt.datagramsIn, s.theirSimulatedLost = receipt.simulatedLost;
    s.hostPingMs = m.linkPingMs, s.hostLossTenths = m.lossTenths;
}

void MeasureLoss(int slot, link::Conn conn, proto::Heartbeat const& m, Receipt const& receipt) {
    if (m.datagramsIn && m.echoUs) loss::Echoed(slot, conn, m.echoUs, m.datagramsIn - m.simulatedLost, receipt.now);
    loss::Came(slot, m.sentUs, receipt.datagramsIn - receipt.simulatedLost);
    if (m.prevSentUs && m.prevDatagramsOut) loss::SentByThem(slot, conn, m.prevSentUs, m.prevDatagramsOut, receipt.now);
}

bool PairClocks(int slot, proto::Heartbeat const& m, Receipt const& receipt) {
    if (!m.echoUs || !m.echoReceivedUs) return false;
    int64_t const t0 = static_cast<int64_t>(m.echoUs), t1 = static_cast<int64_t>(m.echoReceivedUs), t2 = static_cast<int64_t>(m.sentUs),
                  t3 = static_cast<int64_t>(receipt.atUs);
    int64_t const delay = (t3 - t0) - (t2 - t1);
    if (delay < 0) return false;
    State& s = Of(slot);
    s.samples.push_back({receipt.now, ((t1 - t0) + (t2 - t3)) / 2, delay});
    while (!s.samples.empty() && receipt.now - s.samples.front().atMs > kClockWindowMs) s.samples.pop_front();
    auto const best = std::min_element(s.samples.begin(), s.samples.end(), [](Sample const& a, Sample const& b) { return a.delayUs < b.delayUs; });
    bool const first = !s.clock.known;
    s.clock.known = true, s.clock.errorUs = best->delayUs / 2;
    s.clock.offsetUs = std::llabs(best->offsetUs) <= s.clock.errorUs ? 0 : best->offsetUs;
    if (first || receipt.now >= s.nextLogMs) {
        s.nextLogMs = receipt.now + 60000;
        std::vector<int64_t> trips;
        for (Sample const& sample : s.samples) trips.push_back(sample.delayUs);
        std::sort(trips.begin(), trips.end());
        auto const at = [&](double q) { return trips[std::min(trips.size() - 1, static_cast<size_t>(q * trips.size()))] / 1000.0; };
        Log("net join: the host's clock is ours %+.1f ms (+-%.1f ms; of %zu pairs in the last %.0f s, round trip %.1f ms, p50 %.1f, p99 %.1f)",
            s.clock.offsetUs / 1000.0, s.clock.errorUs / 1000.0, s.samples.size(), kClockWindowMs / 1000, best->delayUs / 1000.0, at(0.5), at(0.99));
    }
    return true;
}

Clock HostClock(int slot) { return Of(slot).clock; }
uint16_t FpsTenths(int slot) { return Of(slot).fpsTenths; }
unsigned HostPingMs(int slot) { return Of(slot).hostPingMs; }
double HostLoss(int slot) { return Of(slot).hostLossTenths == proto::Heartbeat::kNoLoss ? -1 : Of(slot).hostLossTenths / 10.0; }

void Restart(int slot) { Of(slot) = {}; }
void Reset() { g_states = {}; }

}
