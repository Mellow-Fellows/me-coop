// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/inbox.hpp"

#include <windows.h>

#include <algorithm>
#include <deque>
#include <iterator>
#include <utility>

#include "core/base/log.hpp"
#include "core/session/copies.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::inbox {

namespace {

struct Received {
    link::Event event;
    double atMs;
    double releaseMs;
    netsim::Kind kind;
    uint64_t arrival;
    unsigned holdFrames = 0, holdUntil = 0;
    uint32_t datagramsIn = 0, simulatedLost = 0;
};
struct Queue {
    std::deque<Received> events;
    netsim::Line line;
};
Queue g_host, g_player;

Game* g_game = nullptr;
netsim::Sim g_sim;
double g_orderedHoldMs = 0, g_orderedHoldUntil = 0;
unsigned g_orderedHoldSkip = 0;
Current g_current;

Queue& Of(bool host) { return host ? g_host : g_player; }
link::Host HostOfSide(bool host) { return host ? link::Listening() : link::Connecting(); }

netsim::Kind KindOf(link::Event const& e) {
    if (e.type == link::EventType::Connect) return netsim::Kind::Connect;
    if (e.type != link::EventType::Receive) return netsim::Kind::Ordered;
    switch (static_cast<proto::Channel>(e.channelID)) {
        case proto::Channel::State: return netsim::Kind::State;
        case proto::Channel::Bulk: return netsim::Kind::Bulk;
        case proto::Channel::Copies: return netsim::Kind::Copy;
        default: return netsim::Kind::Ordered;
    }
}

void Receive(bool host) {
    link::Host const h = HostOfSide(host);
    if (!h) return;
    auto& [queue, line] = Of(host);
    link::Event e;
    g_game->Servicing(h, g_game->NowMs());
    for (int got; (got = link::Service(h, e)) != 0;) {
        if (got < 0) {
            static unsigned errors = 0;
            if (errors++ < 5) Log("net: WARNING ENet's service failed (%s; %u so far)", host ? "the host's" : "the client's", errors);
            break;
        }
        double const now = g_game->NowMs();
        g_game->Sample(h, now);
        bool const receive = e.type == link::EventType::Receive;
        netsim::Kind const kind = KindOf(e);
        bool const heartbeat = receive && e.packet && e.packet.size() > proto::kEnvelopeHeader &&
                               e.packet.data()[proto::kEnvelopeHeader] == proto::KindOf<proto::Heartbeat>::id;
        if (kind == netsim::Kind::State && !heartbeat) g_game->Snapshot(h);
        if (kind == netsim::Kind::Copy && !host &&
            (g_orderedHoldMs > 0 || g_orderedHoldUntil > now || g_game->HoldArmed() ||
             std::any_of(queue.begin(), queue.end(), [](Received const& q) { return q.holdFrames > 0; }))) {
            copies::Refuse();
            continue;
        }
        unsigned fragments = 1;
        if (receive && e.packet && e.peer) {
            size_t const length = link::FragmentLength(e.peer);
            if (e.packet.size() > length) fragments = static_cast<unsigned>((e.packet.size() + length - 1) / length);
        }
        uint64_t arrival = 0;
        unsigned const hold = g_game->HoldFrames(h, e);
        double release = g_sim.Arrive(line, e.peer.Key(), kind, now, &arrival, fragments);
        if (release < 0) continue;
        if (kind == netsim::Kind::Ordered) {
            if (receive && g_orderedHoldMs > 0 && g_orderedHoldSkip) {
                --g_orderedHoldSkip;
            } else if (receive && g_orderedHoldMs > 0) {
                g_orderedHoldUntil = now + g_orderedHoldMs, g_orderedHoldMs = 0;
                Log("net hold: our ordered channel held for %.0f ms from now (%s among it; snapshots go on)", g_orderedHoldUntil - now,
                    host ? "player 2's asks and requests" : "the host's pass stream");
            }
            release = std::max(release, g_orderedHoldUntil);
        }
        auto at = queue.end();
        while (at != queue.begin() && std::prev(at)->releaseMs > release) --at;
        netsim::Line::Peer const& sim = line.peers[e.peer.Key()];
        uint32_t const datagramsIn = link::DatagramsIn(e.peer), lost = sim.lost + sim.resends;
        queue.insert(at, {std::move(e), now, release, kind, arrival, hold, 0, datagramsIn, lost});
    }
    g_game->Serviced(h, g_game->NowMs());
}

}

void SetGame(Game* game) { g_game = game; }

void Receive() { Receive(true), Receive(false); }

void Service(bool host, double now) {
    Receive(host);
    auto& [queue, line] = Of(host);
    now = std::max(now, g_game->NowMs());
    while (!queue.empty() && HostOfSide(host) && queue.front().releaseMs <= now) {
        if (Received& held = queue.front(); held.holdFrames) {
            unsigned const start = g_game->FrameStarts();
            if (!held.holdUntil) held.holdUntil = start + held.holdFrames;
            if (start < held.holdUntil) break;
            g_game->HoldEnds(held.holdUntil - held.holdFrames, now - held.atMs);
            held.holdFrames = 0;
        }
        Received r = std::move(queue.front());
        queue.pop_front();
        g_current = {r.atMs, r.releaseMs, r.datagramsIn, r.simulatedLost};
        if (!g_sim.Release(line, r.event.peer.Key(), r.kind, r.arrival)) continue;
        if (r.event.type == link::EventType::Disconnect) {
            std::erase_if(queue, [&, &line = line](Received const& q) {
                if (q.event.peer != r.event.peer || (q.kind != netsim::Kind::State && q.kind != netsim::Kind::Copy) || q.arrival > r.arrival)
                    return false;
                return ++line.stats.stale, true;
            });
        }
        g_game->Handle(host, r.event, now);
    }
}

Current const& Handling() { return g_current; }

void Drop(link::Conn conn, bool hostOnly) {
    auto const ofIt = [&](Received const& q) { return q.event.peer == conn; };
    std::erase_if(g_host.events, ofIt);
    if (!hostOnly) std::erase_if(g_player.events, ofIt);
}
void DropAll() { g_host.events.clear(), g_player.events.clear(); }

void DelayCommand(std::string const& args) {
    netsim::Conditions c;
    std::string error = netsim::Parse(args, c);
    if (!error.empty()) return Log("usage: net delay <ms> [jitter <ms>] [loss <percent>] [seed <n>] (%s)", error.c_str());
    if (!c.seeded) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        c.seed = netsim::Mix(static_cast<uint64_t>(t.QuadPart) ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 40));
    }
    g_sim.Set(c);
    if (!c.Active()) return Log("net delay: off (what we receive is handled at the next frame start after it came)");
    Log("net delay: what we receive is handled %.0f ms after it came, plus a jitter of %.1f ms on average, loss %.1f%%; seed %llu%s "
        "(simulated conditions)",
        c.baseMs, c.jitterMs, c.lossPercent, c.seed, c.seeded ? "" : " (from the clock)");
}

void LogDelay() {
    netsim::Stats sim = g_host.line.stats;
    netsim::Stats const& other = g_player.line.stats;
    sim.delayed += other.delayed, sim.blocked += other.blocked, sim.resends += other.resends, sim.lost += other.lost, sim.stale += other.stale;
    sim.extraSumMs += other.extraSumMs, sim.extraMaxMs = std::max(sim.extraMaxMs, other.extraMaxMs);
    netsim::Conditions const& c = g_sim.Get();
    if (!c.Active() && !sim.delayed && !sim.stale) return;
    Log("net delay: %.0f ms, jitter %.1f ms, loss %.1f%%, seed %llu: delayed %u packets, extra delay mean %.1f ms, max %.1f ms; "
        "reliable: held behind an earlier one %u, resends simulated %u; snapshots lost %u, dropped as stale %u",
        c.baseMs, c.jitterMs, c.lossPercent, c.seed, sim.delayed, sim.delayed ? sim.extraSumMs / sim.delayed : 0.0, sim.extraMaxMs,
        sim.blocked, sim.resends, sim.lost, sim.stale);
}

unsigned SimulatedRoundTripMs() { return static_cast<unsigned>(2 * (g_sim.Get().baseMs + g_sim.Get().jitterMs)); }
unsigned RoundTripMs(link::Conn conn) { return conn ? link::RoundTripMs(conn) + SimulatedRoundTripMs() : 0; }

void HoldOrdered(unsigned ms, unsigned skip) {
    g_orderedHoldMs = ms, g_orderedHoldSkip = skip;
    if (ms) return copies::DropKept();
    g_orderedHoldUntil = 0;
    double const now = g_game->NowMs();
    for (Queue* q : {&g_host, &g_player}) {
        for (Received& r : q->events)
            if (r.kind == netsim::Kind::Ordered) r.releaseMs = std::min(r.releaseMs, now);
        std::stable_sort(q->events.begin(), q->events.end(), [](Received const& x, Received const& y) { return x.releaseMs < y.releaseMs; });
    }
}

unsigned EndFrameHolds() {
    unsigned released = 0;
    for (Queue* q : {&g_host, &g_player})
        for (Received& r : q->events)
            if (r.holdFrames) r.holdFrames = 0, ++released;
    return released;
}

void Reset() { g_host = {}, g_player = {}; }

}
