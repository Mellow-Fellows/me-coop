// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/roster.hpp"

#include <algorithm>
#include <utility>

#include "core/base/log.hpp"
#include "core/session/players.hpp"

namespace mecoop::roster {

namespace {

proto::RosterPlayer const* Entry(std::vector<proto::RosterPlayer> const& players, int slot) {
    for (proto::RosterPlayer const& p : players)
        if (p.slot == slot) return &p;
    return nullptr;
}

}

void Send(std::vector<proto::RosterPlayer> players, std::function<std::string(int slot)> const& text,
          std::function<bool(link::Conn, proto::Roster const&)> const& send) {
    proto::Roster r;
    r.players = std::move(players);
    for (int slot = 1; slot <= session::kSlots; ++slot) {
        session::Player& p = session::At(slot);
        if (!p.conn) continue;
        std::string const line = text(slot);
        if (line == p.rosterSent && p.leavesOwed.empty()) continue;
        r.left = p.leavesOwed;
        if (!send(p.conn, r)) continue;
        p.rosterSent = line;
        for (proto::RosterLeave const& l : p.leavesOwed)
            Log("net host: the roster to slot %d tells player %d's leave (reason %u)", slot, l.slot + 1, static_cast<unsigned>(l.reason));
        p.leavesOwed.clear();
        Log("net host: the roster to slot %d: %s", slot, line.c_str());
    }
}

bool SlotsOk(proto::Roster const& roster) {
    bool seen[session::kSlots + 1] = {};
    for (proto::RosterPlayer const& p : roster.players) {
        if (p.slot < 1 || p.slot > session::kSlots || seen[p.slot]) {
            Log("net client: WARNING the host's roster names slot %u, out of range or twice: not taken", static_cast<unsigned>(p.slot));
            return false;
        }
        seen[p.slot] = true;
    }
    return true;
}

Changes Compare(std::vector<proto::RosterPlayer> const& was, proto::Roster const& now, int ownSlot) {
    Changes c;
    for (int slot = 1; slot <= session::kSlots; ++slot) {
        if (slot == ownSlot) continue;
        proto::RosterPlayer const* const before = Entry(was, slot);
        proto::RosterPlayer const* const after = Entry(now.players, slot);
        if (before && !after) {
            auto const why = std::find_if(now.left.begin(), now.left.end(), [&](proto::RosterLeave const& l) { return l.slot == slot; });
            if (why == now.left.end()) Log("net client: WARNING the host's roster dropped player %d with no reason: our LEFT says it left", slot + 1);
            proto::LeaveReason const reason = why != now.left.end() ? why->reason : proto::LeaveReason::Left;
            Log("net client: player %d left the session (%s; its link was %s)", slot + 1,
                reason == proto::LeaveReason::Crashed ? "its game crashed" : reason == proto::LeaveReason::LostConnection ? "the link lost" : "it left",
                before->link == proto::RosterLink::Silent ? "silent" : "up");
            c.left.push_back({slot, before->name, reason});
        }
        if (after && (!before || before->join != after->join)) c.joined.push_back(slot);
    }
    return c;
}

}
