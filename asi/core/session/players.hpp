// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/net/link.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::session {

constexpr int kSlots = 2;
static_assert(proto::kMaxRosterPlayers >= kSlots, "the Roster holds every slot");

struct Player {
    explicit Player(int s) : slot(s) {}
    int slot = 0;
    link::Conn conn = nullptr;
    uint64_t id = 0;
    uint32_t connection = 0;
    uint32_t joinOrder = 0;
    std::string name;
    std::string rosterSent;
    std::vector<proto::RosterLeave> leavesOwed;
};

Player& At(int slot);
Player* Holding(link::Conn conn);
int PlayersIn();

int Admitted();
void SetAdmitted(int players);

struct Place {
    Player* slot = nullptr;
    bool again = false;
    bool rejoin = false;
};
Place PlaceFor(link::Conn conn, uint64_t id);
bool Admit(Player& player, link::Conn conn, uint64_t id, std::string name);
void Free(Player& player);
void OweLeave(Player const& gone, proto::LeaveReason why);

uint64_t OurPlayerId();

void Reset();

}
