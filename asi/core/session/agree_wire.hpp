// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/base/wire.hpp"
#include "core/session/agreement.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::proto {

enum class AgreeKind : uint8_t { View, Pick, Skip, OutOfStep, Box, BoxOutOfStep };
MECOOP_WIRE_ENUM(AgreeKind, View, BoxOutOfStep)
enum class AgreeBoxKind : uint8_t;
struct AgreeBox {
    AgreeBoxKind kind{};
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t item = 0;
    bool operator==(AgreeBox const&) const = default;
};
struct AgreePlace {
    uint8_t kismetWorld = 0;
    uint32_t gap = 0;
    uint32_t items = 0;
    bool operator==(AgreePlace const&) const = default;
};
constexpr bool AtOrAfter(AgreePlace const& a, AgreePlace const& b) {
    return a.kismetWorld == b.kismetWorld && (a.gap != b.gap ? a.gap > b.gap : a.items >= b.items);
}
constexpr bool IsConversationAgree(AgreeKind k) {
    return k == AgreeKind::View || k == AgreeKind::Pick || k == AgreeKind::Skip || k == AgreeKind::OutOfStep;
}
constexpr size_t kMaxAgreeWhy = 255;
struct Agree {
    uint32_t sequence = 0;
    AgreeKind kind = AgreeKind::View;
    ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool wheel = false;
    ConvPlace line;
    AgreePress press;
    std::string why;
    AgreeBox box;
};
enum class AgreePlayers : uint8_t { Both, HostAlone, OutOfStep };
MECOOP_WIRE_ENUM(AgreePlayers, Both, OutOfStep)
enum class AgreeEvent : uint8_t { None, Committed, Refused, Cancelled };
MECOOP_WIRE_ENUM(AgreeEvent, None, Cancelled)
enum class AgreeBoxRule : uint8_t { Ready, ReadyCancel, Pick };
MECOOP_WIRE_ENUM(AgreeBoxRule, Ready, Pick)
enum class AgreeBoxPick : uint8_t { None, A, B };
MECOOP_WIRE_ENUM(AgreeBoxPick, None, B)
inline char const* AgreeBoxRuleName(AgreeBoxRule r) {
    switch (r) {
        case AgreeBoxRule::Ready: return "ready";
        case AgreeBoxRule::ReadyCancel: return "readycancel";
        case AgreeBoxRule::Pick: return "pick";
    }
    return "?";
}
struct AgreeMarks {
    uint8_t slot = 0;
    uint32_t acked = 0;
    bool pick = false;
    AgreePress press;
    bool skip = false;
    AgreeBoxPick boxPick = AgreeBoxPick::None;
    bool out = false;
    bool boxOut = false;
};
struct AgreeState {
    uint32_t sequence = 0;
    bool conversation = false;
    ConvPlace round;
    uint8_t page = 0;
    uint16_t pageCount = 0;
    bool wheel = false;
    bool closed = false;
    bool hostPick = false;
    AgreePress host;
    ConvPlace line;
    bool hostSkip = false;
    AgreePlayers players = AgreePlayers::Both;
    AgreeEvent event = AgreeEvent::None;
    bool box = false;
    AgreeBox boxKey;
    AgreeBoxRule boxRule = AgreeBoxRule::ReadyCancel;
    AgreeBoxPick boxHostPick = AgreeBoxPick::None;
    AgreePlayers boxPlayers = AgreePlayers::Both;
    AgreeEvent boxEvent = AgreeEvent::None;
    uint8_t boxBy = 0;
    AgreePlace place, opened;
    std::vector<AgreeMarks> others;
};

template <class IO> void Fields(IO& io, ConvPlace& m) {
    io.Varint32(m.run, "run");
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.item, "item");
}
template <class IO> void Fields(IO& io, AgreePress& m) {
    io.U8(m.location, "location");
    io.I32(m.reply, "reply");
    io.I32(m.exportId, "exportId");
    io.U8(m.command, "command");
}
template <class IO> void Fields(IO& io, AgreeBox& m) {
    io.Enum(m.kind, "kind");
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.item, "item");
}
template <class IO> void Fields(IO& io, AgreePlace& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Varint32(m.gap, "gap");
    io.Varint32(m.items, "items");
}
template <class IO> void Fields(IO& io, Agree& m) {
    io.U32(m.sequence, "sequence");
    io.Enum(m.kind, "kind");
    if (IsConversationAgree(m.kind)) {
        Fields(io, m.round);
        io.U8(m.page, "page");
        io.U16(m.pageCount, "pageCount");
        io.Bool(m.wheel, "wheel");
        Fields(io, m.line);
    } else {
        Fields(io, m.box);
    }
    if (m.kind == AgreeKind::Pick || m.kind == AgreeKind::Skip) Fields(io, m.press);
    if (m.kind == AgreeKind::Box) io.U8(m.press.command, "command");
    if (m.kind == AgreeKind::OutOfStep || m.kind == AgreeKind::BoxOutOfStep) io.Str(m.why, kMaxAgreeWhy, "why");
}
template <class IO> void Fields(IO& io, AgreeState& m) {
    io.U32(m.sequence, "sequence");
    io.Bool(m.conversation, "conversation");
    if (m.conversation) {
        Fields(io, m.round);
        io.U8(m.page, "page");
        io.U16(m.pageCount, "pageCount");
        io.Bool(m.wheel, "wheel");
        io.Bool(m.closed, "closed");
        io.Bool(m.hostPick, "hostPick");
        if (m.hostPick) Fields(io, m.host);
        Fields(io, m.line);
        io.Bool(m.hostSkip, "hostSkip");
        io.Enum(m.players, "players");
        io.Enum(m.event, "event");
    }
    io.Bool(m.box, "box");
    if (m.box) {
        Fields(io, m.boxKey);
        io.Enum(m.boxRule, "boxRule");
        io.Enum(m.boxHostPick, "boxHostPick");
        io.Enum(m.boxPlayers, "boxPlayers");
        io.Enum(m.boxEvent, "boxEvent");
        io.U8(m.boxBy, "boxBy");
        Fields(io, m.place);
        Fields(io, m.opened);
    }
    size_t n = m.others.size();
    io.Count(n, kMaxRosterPlayers, 2, "others");
    if constexpr (IO::kDecodes) m.others.assign(n, {});
    for (AgreeMarks& o : m.others) {
        io.U8(o.slot, "slot");
        io.Varint32(o.acked, "acked");
        if (m.conversation) {
            io.Bool(o.pick, "pick");
            if (o.pick) Fields(io, o.press);
            io.Bool(o.skip, "skip");
            io.Bool(o.out, "out");
        }
        if (m.box) {
            io.Enum(o.boxPick, "boxPick");
            io.Bool(o.boxOut, "boxOut");
        }
    }
}

}
