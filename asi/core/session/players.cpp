// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/players.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "core/base/log.hpp"
#include "core/session/copies.hpp"
#include "core/session/handshake.hpp"
#include "core/session/heartbeat.hpp"
#include "core/session/host_saves.hpp"
#include "core/session/inbox.hpp"
#include "core/session/loss.hpp"
#include "core/session/silence.hpp"

namespace mecoop::session {

namespace {

std::array<Player, kSlots> g_players{Player(1), Player(2)};
int g_admitted = kSlots;
uint32_t g_joins = 0;

}

Player& At(int slot) { return g_players[static_cast<size_t>(slot - 1)]; }

Player* Holding(link::Conn conn) {
    if (!conn) return nullptr;
    for (Player& p : g_players)
        if (p.conn == conn) return &p;
    return nullptr;
}

int PlayersIn() {
    return static_cast<int>(std::count_if(g_players.begin(), g_players.end(), [](Player const& p) { return static_cast<bool>(p.conn); }));
}

int Admitted() { return g_admitted; }
void SetAdmitted(int players) { g_admitted = std::clamp(players, 1, kSlots); }

Place PlaceFor(link::Conn conn, uint64_t id) {
    if (Player* const p = Holding(conn)) return {p, true, false};
    for (Player& p : g_players)
        if (p.conn && id && id == p.id) return {&p, false, true};
    if (PlayersIn() < g_admitted)
        for (Player& p : g_players)
            if (!p.conn) return {&p, false, false};
    return {};
}

bool Admit(Player& player, link::Conn conn, uint64_t id, std::string name) {
    bool const fresh = player.conn != conn;
    if (fresh) player.joinOrder = ++g_joins;
    player.conn = conn, ++player.connection;
    player.id = id, player.name = std::move(name);
    player.rosterSent.clear();
    return fresh;
}

void Free(Player& player) {
    player.conn = nullptr, player.id = 0;
    player.name.clear(), player.rosterSent.clear(), player.leavesOwed.clear();
}

void OweLeave(Player const& gone, proto::LeaveReason why) {
    for (Player& q : g_players) {
        if (!q.conn || &q == &gone) continue;
        std::erase_if(q.leavesOwed, [&](proto::RosterLeave const& l) { return l.slot == gone.slot; });
        q.leavesOwed.push_back({static_cast<uint8_t>(gone.slot), why});
    }
}

uint64_t OurPlayerId() {
    std::wstring const file = DataDir() + L"player.txt";
    if (FILE* f = _wfopen(file.c_str(), L"r")) {
        char line[40] = {};
        bool const read = fgets(line, sizeof line, f) != nullptr;
        fclose(f);
        char* end = nullptr;
        unsigned long long const id = read ? strtoull(line, &end, 16) : 0;
        if (id && end && end != line) return id;
        Log("net join: WARNING player.txt unreadable: a new player id made");
    }
    std::random_device random;
    uint64_t id = 0;
    while (!id) id = (static_cast<uint64_t>(random()) << 32) ^ random();
    FILE* f = _wfopen(file.c_str(), L"w");
    bool const ok = f && fprintf(f, "%016llx\n", static_cast<unsigned long long>(id)) > 0;
    if (f && fclose(f) != 0) Log("net join: WARNING player.txt write failed: our player id is this connect's only");
    else if (!ok) Log("net join: WARNING player.txt not writable: our player id is this connect's only");
    else Log("net join: our player id made (player.txt)");
    return id;
}

void Reset() {
    g_players = {Player(1), Player(2)};
    loss::Reset(), copies::Reset(), heartbeat::Reset(), inbox::Reset(), handshake::Reset(), silence::Reset(), host_saves::DropHeld();
}

}
