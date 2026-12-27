// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/silence.hpp"

#include <windows.h>

#include <algorithm>
#include <array>

#include "core/base/log.hpp"
#include "core/session/players.hpp"

namespace mecoop::silence {

namespace {

constexpr double kCountdownMs = 30000;
constexpr uint32_t kAfterMs = 3000, kGapMs = 500;
constexpr double kLiftMs = 1000, kResetMs = 10000;
constexpr uint32_t kLinkMarginMs = 15000;

unsigned g_testCountdownS = 0;
std::array<Watch, session::kSlots + 1> g_watches;

Watch& At(int slot) { return g_watches[slot]; }

}

Watch const& Of(int slot) { return At(slot); }
void Clear(int slot) { At(slot) = {}; }

uint32_t SilentMs(link::Conn conn) {
    return conn && link::Connected(conn) ? link::HeardSilentMs(conn) : 0;
}

unsigned SilentSeconds(link::Conn conn) {
    uint32_t const silent = SilentMs(conn);
    return silent >= kAfterMs ? silent / 1000 : 0;
}

uint32_t LinkTimeoutMs() {
    return std::max(static_cast<uint32_t>(kCountdownMs), g_testCountdownS * 1000u) + kLinkMarginMs;
}

bool SetTestCountdown(unsigned seconds) {
    if (seconds == g_testCountdownS) return false;
    g_testCountdownS = seconds;
    if (seconds) Log("net test: the silent-partner pause counts down %u s (tests; ours %.0f s)", seconds, kCountdownMs / 1000);
    else Log("net test: the silent-partner pause counts down its own %.0f s again", kCountdownMs / 1000);
    return true;
}

bool Tick(int slot, link::Conn conn, char const* who, char const* notWatching, double now, std::function<std::string()> const& where) {
    Watch& s = At(slot);
    if (notWatching) {
        if (s.held || s.deadlineMs)
            Log("net stall: the silent-partner pause %s (%s)", s.held ? "lifted, its countdown dropped" : "countdown dropped", notWatching);
        unsigned const holds = s.holds;
        s = {}, s.holds = holds;
        return false;
    }
    s.watching = true;
    uint32_t const silent = SilentMs(conn);
    if (silent > kGapMs) s.liveSinceMs = 0;
    else if (!s.liveSinceMs) s.liveSinceMs = now;
    if (!s.held && silent >= kAfterMs) {
        s.held = true, s.heldSinceMs = now, ++s.holds;
        bool const fresh = !s.deadlineMs;
        double const countdown = g_testCountdownS ? g_testCountdownS * 1000.0 : kCountdownMs;
        if (fresh) s.deadlineMs = now + countdown, s.deadlineTickMs = GetTickCount64() + static_cast<uint64_t>(countdown);
        if (now >= s.deadlineMs)
            Log("net stall: no datagram from %s for %u ms again, the running countdown already out (hold %u): the session ends now", who, silent,
                s.holds);
        else
            Log("net stall: no datagram from %s for %u ms while it was in play (%s): our game pauses; the session "
                "ends in %.0f s unless it answers (hold %u, %s countdown)",
                who, silent, where().c_str(), (s.deadlineMs - now) / 1000, s.holds, fresh ? "a new" : "the running");
    } else if (s.held && s.liveSinceMs && now - s.liveSinceMs >= kLiftMs) {
        s.held = false;
        Log("net stall: %s answers again (its datagrams for %.0f ms, no gap over %u ms): our pause lifts after %.1f s; its countdown "
            "(%.0f s left) restarts after %.0f s of a live partner",
            who, now - s.liveSinceMs, kGapMs, (now - s.heldSinceMs) / 1000, (s.deadlineMs - now) / 1000, kResetMs / 1000);
    }
    if (!s.held && s.deadlineMs && s.liveSinceMs && now - s.liveSinceMs >= kResetMs) {
        s.deadlineMs = 0, s.deadlineTickMs = 0;
        Log("net stall: %s live for %.0f s: the countdown is reset", who, kResetMs / 1000);
    }
    return s.held && now >= s.deadlineMs;
}

void Reset() { g_watches = {}; }

}
