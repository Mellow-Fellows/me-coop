// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/session/agree_inner.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/counters.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/conversation.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/session/agree_game.hpp"
#include "core/session/names.hpp"
#include "core/ui/wheellook.hpp"

using namespace mecoop;

namespace agree {

namespace inner {

HostSide g_host;
ClientSide g_client;
unsigned g_frame = 0;
unsigned g_lines = 0;

Other& OtherOf(uint8_t slot) {
    auto it = std::find_if(g_host.others.begin(), g_host.others.end(), [&](Other const& o) { return o.slot >= slot; });
    if (it != g_host.others.end() && it->slot == slot) return *it;
    Other o;
    o.slot = slot;
    return *g_host.others.insert(it, o);
}
Other const* FindOther(uint8_t slot) {
    for (Other const& o : g_host.others)
        if (o.slot == slot) return &o;
    return nullptr;
}
char const* Who(uint8_t slot) {
    return slot == 2 ? "player 3" : "player 2";
}
char const* Whose(uint8_t slot) {
    return slot == 2 ? "player 3's" : "player 2's";
}
std::vector<uint8_t> InSlots() {
    std::vector<uint8_t> in;
    for (Other const& o : g_host.others)
        if (o.in) in.push_back(o.slot);
    return in;
}
Other const* PartnerOther() {
    for (Other const& o : g_host.others)
        if (o.in) return &o;
    return nullptr;
}

Role Side() {
    conversation::Role const r = conversation::GetRole();
    if (r == conversation::Role::Host) return Role::Host;
    if (r == conversation::Role::Client && net::ClientInSession() && game::Follows() && !net::ClientLoading()) return Role::Client;
    return Role::None;
}

char const* VotersText(size_t voters, char const* alone, char const* both, char const* majority) {
    return voters <= 1 ? alone : voters == 2 ? both : majority;
}

}

namespace {

unsigned g_testHoldMs = 0;
proto::AgreePlace g_madeAt;
bool g_again = false;
std::deque<std::pair<ULONGLONG, proto::AgreeState>> g_held;

void SendState(proto::AgreeState const& s, bool now) {
    if (g_testHoldMs && !now) {
        g_held.push_back({GetTickCount64() + g_testHoldMs, s});
        return;
    }
    while (!g_held.empty()) {
        game::Send(g_held.front().second);
        g_held.pop_front();
    }
    game::Send(s);
}

void SendHeld() {
    ULONGLONG const now = GetTickCount64();
    while (!g_held.empty() && g_held.front().first <= now) {
        game::Send(g_held.front().second);
        g_held.pop_front();
    }
}

proto::AgreePlace HostPlace() {
    uint32_t world = 0, gap = 0, items = 0;
    if (!rec::RecordPlace(&world, &gap, &items)) return {};
    return {static_cast<uint8_t>(world), gap, items};
}

void HostPlayerInOut(uint8_t slot, bool in) {
    g_host.dirty = true;
    if (in) {
        uint32_t const entered = game::EnteredTag(slot);
        Other& o = OtherOf(slot);
        bool const again = o.in;
        if (again) counters::Add("agree: a player in with another world");
        o.in = true, o.entered = entered, o.acked = 0;
        BoxPlayerIn(slot, entered, again);
        TalkPlayerIn(slot, entered);
        return;
    }
    std::erase_if(g_host.others, [&](Other const& o) { return o.slot == slot; });
    bool const alone = InSlots().empty();
    TalkPlayerOut(slot, alone);
    BoxPlayerOut(slot, alone);
}

void ForgetPlayer(uint8_t slot) {
    Other const* const o = FindOther(slot);
    bool const in = o && o->in;
    TalkForgets(slot);
    BoxForgets(slot, in);
    if (!in) std::erase_if(g_host.others, [&](Other const& other) { return other.slot == slot; });
}

void HostFrame() {
    for (uint8_t slot = 1; slot <= proto::kMaxRosterPlayers; ++slot) {
        bool const in = game::PlayerIn(slot);
        Other const* o = FindOther(slot);
        bool const was = o && o->in;
        uint32_t const world = in && was ? game::EnteredTag(slot) : 0;
        if (in != was || (world && world != o->entered)) HostPlayerInOut(slot, in);
    }
    g_host.partnerIn = !InSlots().empty();
    HostConversation();
    HostBoxFrame();
    if (HostBoxUp() && !(HostPlace() == g_madeAt) && !std::exchange(g_host.dirty, true)) g_again = true;
    HostSend();
}

}

namespace inner {

void HostSend(bool now) {
    if (!now) SendHeld();
    if (!g_host.dirty) return;
    g_host.dirty = false;
    bool const again = std::exchange(g_again, false);
    if (!game::HostWithPartner()) return TalkUnsent(), BoxUnsent();
    proto::AgreeState s;
    s.sequence = ++g_host.sequence;
    TalkState(&s);
    g_madeAt = HostPlace();
    BoxState(&s, g_madeAt);
    for (Other const& o : g_host.others) {
        proto::AgreeMarks e;
        e.slot = o.slot, e.acked = o.acked;
        TalkMarks(o, &e);
        BoxMarks(o, &e);
        s.others.push_back(e);
    }
    if (again) {
        std::vector<uint8_t> bytes;
        wire::Failure why;
        if (proto::EncodePacket(s, 0, bytes, why)) counters::Add("agree: our box state again, our records moved past it:", "", "%zu bytes", bytes.size());
    }
    SendState(s, now);
}

proto::AgreeMarks const* OwnMarks() {
    int const slot = net::OwnSlot();
    for (proto::AgreeMarks const& o : g_client.host.others)
        if (slot > 0 && o.slot == slot) return &o;
    return nullptr;
}
uint32_t OwnAcked() {
    proto::AgreeMarks const* o = OwnMarks();
    return o ? o->acked : 0;
}

void ClientSend(proto::Agree& m) {
    m.sequence = ++g_client.sequence;
    if (!game::Send(m)) Log("agree: our message %u not sent: no session", m.sequence);
}

std::vector<Seat const*> InStep(std::vector<Seat> const& seats, bool others) {
    std::vector<Seat const*> in;
    for (Seat const& t : seats)
        if (!t.out && !(others && t.self)) in.push_back(&t);
    return in;
}
std::wstring JoinNames(std::vector<Seat const*> const& seats, text::Id last) {
    std::wstring s;
    for (size_t i = 0; i < seats.size(); ++i)
        s = !i ? seats[i]->name : text::W(i + 1 == seats.size() ? last : text::Id::NamesComma, {s, seats[i]->name});
    return s;
}
Seat const& Self(std::vector<Seat> const& seats) {
    for (Seat const& t : seats)
        if (t.self) return t;
    return seats.front();
}

void ClientOtherSeats(std::vector<Seat>* seats, bool box) {
    int const own = net::OwnSlot();
    for (proto::AgreeMarks const& e : g_client.host.others) {
        if (e.slot == own || !game::OtherPlayerIn(e.slot)) continue;
        Seat t;
        t.name = game::PlayerName(e.slot), t.slot = e.slot;
        t.out = box ? e.boxOut : e.out;
        if (e.pick) t.pick = {true, e.press};
        t.skip = e.skip, t.boxPick = static_cast<uint8_t>(e.boxPick);
        auto self = std::find_if(seats->begin(), seats->end(), [](Seat const& s) { return s.self; });
        if (e.slot < own && self != seats->end()) seats->insert(self, t);
        else seats->push_back(t);
    }
}

}

void FrameStart() {
    ++g_frame;
    Role const side = Side();
    if (side == Role::Host) HostFrame();
    else if (side == Role::Client) ClientFrame(), ClientBoxFrame();
    else BoxNoSession(), g_client.have = false, TalkNoSession();
    ShowBoxes(side);
    ShowTalk(side);
}

void OnPartner(proto::Agree const& m, uint32_t tag, uint8_t slot) {
    if (Side() != Role::Host) return;
    if (m.kind == proto::AgreeKind::Box || m.kind == proto::AgreeKind::BoxOutOfStep) BoxMessageIn(m, tag, slot);
    else TalkMessage(m, tag, slot);
}

void OnHost(proto::AgreeState const& m) {
    if (conversation::GetRole() != conversation::Role::Client) return;
    bool seen[proto::kMaxRosterPlayers + 1] = {};
    for (proto::AgreeMarks const& o : m.others) {
        if (o.slot < 1 || o.slot > proto::kMaxRosterPlayers || seen[o.slot]) {
            if (g_lines++ < 300) Log("agree: WARNING the host's state %u names slot %u, out of range or twice: not taken", m.sequence, static_cast<unsigned>(o.slot));
            return;
        }
        seen[o.slot] = true;
    }
    proto::AgreeState const before = g_client.host;
    bool const hadBefore = g_client.have;
    g_client.have = true, g_client.host = m;
    BoxFollow(hadBefore ? &before : nullptr);
    uint32_t const acked = OwnAcked();
    TalkTaken(acked);
    BoxTaken(acked);
}

void PlayerGone(uint8_t slot) { ForgetPlayer(slot); }

void NewSession() {
    g_host = {}, g_client = {}, g_lines = 0, g_held.clear(), g_madeAt = {};
    TalkNewSession();
    BoxNewSession();
}

bool HostChecks() {
    return Side() == Role::Host;
}

void Command(std::string const& arg) {
    if (arg == "test hidewheel on" || arg == "test hidewheel off") {
        bool const hide = arg == "test hidewheel on";
        TestHideWheel(hide);
        return Log("agree: test: our wheel read as %s", hide ? "never shown (a plant: the wheel missing)" : "it is");
    }
    unsigned ms = 0;
    if (arg == "test hold off" || sscanf(arg.c_str(), "test hold %u", &ms) == 1) {
        g_testHoldMs = arg == "test hold off" ? 0 : ms;
        if (!g_testHoldMs) {
            while (!g_held.empty()) game::Send(g_held.front().second), g_held.pop_front();
        }
        return Log("agree: test: our frame start's states %s", g_testHoldMs ? "held before they go (a state that must go at once sends them first)" : "go at once");
    }
    if (arg == "look") return Log("agree: %s", wheellook::Status().c_str());
    if (arg == "test tintfail on" || arg == "test tintfail off") return wheellook::TestTintFail(arg == "test tintfail on");
    if (arg == "test newmovie") return wheellook::TestNewMovie();
    if (BoxCommand(arg)) return;
    if (!arg.empty() && arg != "status")
        return Log("usage: agree [status] | agree look | agree test hidewheel on|off | agree test tintfail on|off | agree test newmovie | agree test hold <ms>|off, and, where the game has boxes answered together: agree boxlook | agree test holdcommit <ms>|off");
    Role const side = Side();
    LogTalk(side);
    LogBox(side);
    std::wstring const line = StateLine();
    if (!line.empty()) Log("agree: line: %s", names::Plain(line).c_str());
    LogBoxLines();
}

}
