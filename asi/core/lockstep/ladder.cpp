// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/ladder.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/check.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/net/link.hpp"

using namespace mecoop;

namespace ladder {
namespace {

struct State {
    bool diverged = false;
    bool carried = false;
    std::string divergedWhy;
    bool resyncAsked = false;
    std::string where;
    Asks asks;
    Repeats repeats;
    std::string hostDiverged;
    double stillMs = 0;
};
State g;

bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

bool RepeatAllowed(char const* why, uint64_t place, char const* cause) {
    float const since = std::max(rec::StoryNow(), 0.0f);
    size_t const times = g.repeats.Found(cause, place, net::MapName(), net::WorldFromResync(), since);
    if (!g.repeats.Repeat()) return true;
    if (times >= kRepeatLimit) {
        g.repeats.Forget();
        net::EndSessionForRepeat(why, cause, place, since);
        return false;
    }
    Log("net join: WARNING the same divergence again after the host's save (%s, place %016llx): %zu of %u within %.0f s of game time (%.1f s "
        "since this world's load): one more fresh reload",
        cause, static_cast<unsigned long long>(place), times, kRepeatLimit, kRepeatWindowSeconds, since);
    return true;
}

}

void Diverged(char const* why, uint64_t place, char const* cause) {
    if (HostRole() || !net::Welcomed()) return;
    g.carried = false;
    if (!g.diverged) {
        g.diverged = true, g.divergedWhy = why;
        Log("net join: diverged: %s: the check stays red until the host's save loads here or a new area is equal", why);
        counters::DumpAtDivergence();
        net::OnDivergence();
        if (!RepeatAllowed(why, place, cause ? cause : why)) return;
    }
    Resync(why);
}

void Resync(char const* why) {
    if (HostRole() || !net::Welcomed() || g.resyncAsked) return;
    g.resyncAsked = true;
    if (net::ResyncFailedHere(why)) return;
    uint8_t world = 0;
    uint32_t pass = 0;
    lockstep::ReplayedPass(&world, &pass);
    Log("lockstep: ladder step 3 at pass %u: %s: a resync asked of the host (its save once it can save)", pass, why);
    net::AskLadderResync();
}

bool Marked() { return g.diverged; }
std::string const& Why() { return g.divergedWhy; }
bool ResyncAsked() { return g.resyncAsked; }
std::string& Where() { return g.where; }

void HostDiverged(std::string why) {
    if (!HostRole()) return;
    if (why.size() > 240) why = why.substr(0, 237) + "...";
    if (!g.hostDiverged.empty()) return;
    Log("net host: WARNING diverged: %s: the check stays red until a save loads", why.c_str());
    g.hostDiverged = why;
    counters::DumpAtDivergence();
    net::OnDivergence();
}
std::string const& HostWhy() { return g.hostDiverged; }
void HostWorldLoaded() { g.hostDiverged.clear(); }

bool Repairing() { return g.asks.Open(); }
bool Repaired() { return g.asks.Repaired(); }

void InSync() {
    g.asks.Clear(), g.where.clear();
    if (g.resyncAsked) g.resyncAsked = false, Log("net join: the resync asked is withdrawn: nothing is red any more");
}

uint32_t OutOfSync(uint32_t check, uint32_t gap, uint32_t mismatch, uint32_t stays) {
    g.asks.Keep(mismatch);
    uint32_t stay = 0, again = 0;
    while (Asks::Ask const* a = g.asks.Failed(gap, stay)) {
        std::string const why = net::PartNames(a->parts) + (a->wrote     ? ": the host's values didn't bring our state back (the next check still differs)"
                                                            : a->same    ? ": the host's values were ours already (the next check still differs)"
                                                            : a->missing ? ": the host's values are of items not here (the next check still differs)"
                                                                         : ": no writer, or the host had no values for it (the next check still differs)");
        net::AfterStepTwo const then = net::StepTwoFailed(a->parts, mismatch, why);
        if (then == net::AfterStepTwo::Resync) {
            Resync(why.c_str());
            return 0;
        }
        stay |= a->parts;
        if (then == net::AfterStepTwo::AskAgain) again |= a->parts;
    }
    g.asks.Keep(~again);
    uint32_t const fresh = mismatch & ~g.asks.Parts();
    if (fresh) g.asks.Add(check, fresh, stays & fresh);
    return fresh;
}

void Landed(uint32_t check, uint32_t gap, unsigned wrote, unsigned same, unsigned missing) {
    g.asks.Landed(check, gap, wrote, same, missing);
}

void EqualAt(uint32_t check, uint32_t parts) {
    if (uint32_t const closed = g.asks.EqualAt(check, parts))
        Log("lockstep: ladder step 2 for %s ends at the host's detail: equal at its place (no step 3 for it)", net::PartNames(closed).c_str());
}

void SaveLoaded() {
    if (g.diverged) Log("net join: the divergence (%s) ends: the host's save loaded here", g.divergedWhy.c_str());
    g.diverged = g.carried = false, g.divergedWhy.clear();
}

void NewWorld() {
    g.asks.Clear(), g.resyncAsked = false, g.where.clear();
    g.carried = g.diverged;
}

void FirstCheck(bool equal) {
    if (!std::exchange(g.carried, false) || !equal) return;
    Log("net join: the divergence (%s) ends: a new area since, and everything compared is equal at its first check", g.divergedWhy.c_str());
    g.diverged = false, g.divergedWhy.clear();
}

void StandsStill(double now, bool inHostWorld, bool saveComing, bool cantGoOn, bool unmarkedToo) {
    constexpr double kStillMs = 5000;
    bool const checked = inHostWorld && net::OurVerdict().status != proto::SyncStatus::Checking;
    bool const owed = Marked() || (unmarkedToo && g.resyncAsked && !inHostWorld);
    if (checked || saveComing || !owed || !(lockstep::StalledForGood() || lockstep::HostWorldOver() || cantGoOn)) return void(g.stillMs = 0);
    if (!g.stillMs) g.stillMs = now;
    if (now - g.stillMs < kStillMs) return;
    g.stillMs = now;
    static unsigned lines = 0;
    if (lines++ < 20) Log("net join: our game stands still where no check of ours decides (in the host's world %d): the host's save asked for again", inHostWorld ? 1 : 0);
    net::AskLadderResync();
}

bool RepeatKnown() { return g.repeats.Known(); }
void ForgetRepeats() { g.repeats.Forget(); }
void Reset() { g = {}; }

}

namespace net {

void TraceMismatch(uint32_t pass, uint64_t place) {
    if (ladder::HostRole() || !Welcomed()) return;
    ReportTraceMismatch(pass);
    ladder::Where() = "the trace at pass " + std::to_string(pass);
    std::string const why = ladder::Where();
    ladder::Diverged(why.c_str(), place, "a trace mismatch");
}

void Diverged(char const* why, uint64_t place) {
    ladder::Diverged(why, place);
}

bool DivergedHere(char const* why) {
    if (ladder::HostRole()) return ladder::HostDiverged(why), true;
    if (!Welcomed()) return false;
    ladder::Diverged(why);
    return true;
}

}
