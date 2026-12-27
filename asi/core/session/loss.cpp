// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/loss.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <utility>

#include "core/base/log.hpp"
#include "core/session/players.hpp"

namespace mecoop::loss {

namespace {

constexpr double kWindowMs = 10000, kCopiesOffAfterMs = 30000, kLosingConfirmMs = 1000;
constexpr double kLosingPercent = 0.5;
constexpr size_t kHeartbeatsKept = 100;

struct Sample {
    double ms;
    uint32_t sent, received;
};
using Counts = std::deque<std::pair<uint64_t, uint32_t>>;
struct Way {
    Counts heartbeats;
    std::deque<Sample> samples;
    double percent = -1;
};
struct Watch {
    Way out;
    Way in;
    bool copying = true;
    double belowSinceMs = 0, losingSinceMs = 0;
};
std::array<Watch, session::kSlots> g_watches;
Watch& Of(int slot) { return g_watches[static_cast<size_t>(slot - 1)]; }

void Keep(Counts& counts, uint64_t sentUs, uint32_t datagrams) {
    counts.emplace_back(sentUs, datagrams);
    if (counts.size() > kHeartbeatsKept) counts.pop_front();
}

uint32_t const* At(Counts const& counts, uint64_t sentUs) {
    auto const it = std::find_if(counts.rbegin(), counts.rend(), [&](auto const& c) { return c.first == sentUs; });
    return it == counts.rend() ? nullptr : &it->second;
}

bool Measure(Way& way, double now, uint32_t sent, uint32_t received) {
    std::deque<Sample>& samples = way.samples;
    if (!samples.empty() && sent == samples.back().sent) return false;
    samples.push_back({now, sent, received});
    while (samples.size() > 2 && now - samples[1].ms >= kWindowMs) samples.pop_front();
    Sample const& from = samples.front();
    if (now - from.ms < kWindowMs * 0.9) return false;
    uint32_t const out = samples.back().sent - from.sent, got = samples.back().received - from.received;
    if (!out) return false;
    way.percent = got >= out ? 0 : 100.0 * (out - got) / out;
    return true;
}

bool AddressShared(link::Conn conn) {
    if (link::CurrentRole() != link::Role::Host || !conn) return false;
    link::Address const ours = link::AddressOf(conn);
    for (link::Conn q : link::Peers(link::Listening()))
        if (q != conn && link::AddressOf(q).host == ours.host && link::AddressOf(q).port == ours.port) return true;
    return false;
}

}

void Sent(int slot, link::Conn conn, uint64_t sentUs) { Keep(Of(slot).out.heartbeats, sentUs, link::DatagramsOut(conn)); }

void Echoed(int slot, link::Conn conn, uint64_t echoUs, uint32_t received, double now) {
    Watch& w = Of(slot);
    if (AddressShared(conn)) return void(w.out.samples.clear());
    uint32_t const* const ours = At(w.out.heartbeats, echoUs);
    if (!ours) return;
    bool const first = w.out.percent < 0;
    if (!Measure(w.out, now, *ours, received)) return;
    double const fromMs = w.out.samples.front().ms;
    bool const losing = w.out.percent >= kLosingPercent;
    if (!losing) w.losingSinceMs = 0;
    else if (!w.losingSinceMs) w.losingSinceMs = now;
    if (losing) w.belowSinceMs = 0;
    else if (!w.belowSinceMs) w.belowSinceMs = now;
    bool const held = losing && now - w.losingSinceMs >= kLosingConfirmMs;
    bool const copying = first ? losing : w.copying ? losing || now - w.belowSinceMs < kCopiesOffAfterMs : held;
    if (copying != w.copying)
        Log("net host: copies %s to slot %d (it missed %.2f %% of our datagrams over the last %.0f s)", copying ? "on" : "off", slot, w.out.percent,
            (now - fromMs) / 1000);
    w.copying = copying;
}

void Came(int slot, uint64_t sentUs, uint32_t received) { Keep(Of(slot).in.heartbeats, sentUs, received); }

void SentByThem(int slot, link::Conn conn, uint64_t prevSentUs, uint32_t sent, double now) {
    Watch& w = Of(slot);
    if (AddressShared(conn)) return void(w.in.samples.clear());
    uint32_t const* const received = At(w.in.heartbeats, prevSentUs);
    if (received) Measure(w.in, now, sent, *received);
}

double Out(int slot) { return Of(slot).out.percent; }
double In(int slot) { return Of(slot).in.percent; }
double Worse(int slot) { return std::max(Out(slot), In(slot)); }
bool Copying(int slot) { return Of(slot).copying; }

void Restart(int slot) { Of(slot) = {}; }
void Reset() { g_watches = {}; }

}
