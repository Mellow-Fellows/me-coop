// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/brake.hpp"

#include <string>

#include "core/base/log.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/ladder.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/net/link.hpp"

using namespace mecoop;

namespace brake {
namespace {

Ours g_ours;
HostPresent g_host;

bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

bool Lag(double* lag) {
    float replayed = 0;
    if (HostRole() || !net::ClientSettled() || g_host.storyTime < 0 || !lockstep::ReplayedGameTime(&replayed)) return false;
    *lag = g_host.storyTime - replayed;
    return true;
}

}

Ours const& Now() { return g_ours; }
void SetHost(HostPresent const& host) { g_host = host; }
HostPresent const& Host() { return g_host; }
void NewWorld() { g_host = {}; }
void Reset() { g_ours = {}, g_host = {}; }

void Tick() {
    if (HostRole()) return;
    double lag = g_ours.lag;
    bool can = g_ours.cantWhy.empty() && g_ours.lagKnown;
    if (!g_ours.asking && can && lag > kOnS) {
        g_ours.asking = true, ++g_ours.asked;
        Log("net brake: lag %.2f s (our replay behind the host's passes): asking it to wait (brake %u)", lag, g_ours.asked);
    } else if (g_ours.asking && (!can || g_ours.caughtUp)) {
        g_ours.asking = false;
        std::string why = can ? "caught up: our replay ran the host's last pass" : "released: " + (g_ours.lagKnown ? g_ours.cantWhy : "our lag unknown");
        Log("net brake: lag %.2f s (%s)", lag, why.c_str());
    }
}

void AfterReplay() {
    if (HostRole()) return;
    g_ours.lagKnown = Lag(&g_ours.lag);
    if (!g_ours.lagKnown) g_ours.lag = 0;
    uint8_t world = 0;
    uint32_t pass = 0;
    g_ours.caughtUp = lockstep::ReplayedPass(&world, &pass) && world == g_host.kismetWorld && pass >= g_host.pass;
    std::string stall = lockstep::StallText();
    bool stallBrakes = lockstep::StallOnPrecondition() && (lockstep::StallOnLoad() || lockstep::StallSeconds() < kStallS);
    g_ours.cantWhy = net::ClientInLoad()                                 ? "a load"
                     : net::ClientInResync() || ladder::ResyncAsked()    ? "a resync"
                     : !net::HostCouldPause()                            ? "the host can't pause here"
                     : !stall.empty() && !stallBrakes                    ? stall
                                                                         : std::string();
}

}
