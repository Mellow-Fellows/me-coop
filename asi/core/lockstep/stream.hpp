// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <bitset>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "core/base/log.hpp"
#include "core/lockstep/collect.hpp"
#include "core/lockstep/game.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/recorder.hpp"
#include "core/net/link.hpp"
#include "core/session/players.hpp"

namespace stream {

namespace link = mecoop::link;
namespace proto = mecoop::proto;
namespace record = mecoop::record;
namespace session = mecoop::session;
namespace wire = mecoop::wire;
using mecoop::Log;

inline bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}

template <class M>
std::string RefusedText(M const&, uint32_t, unsigned) {
    return {};
}
inline std::string RefusedText(proto::Pass const& m, uint32_t world, unsigned item) {
    return rec::RefusedText(world, m.inputs, m.trace, item);
}
template <class T>
std::string RefusedText(proto::GapMessage<T> const& m, uint32_t world, unsigned item) {
    record::GapItem gap;
    record::Emplace<T>(gap) = m.item;
    return rec::RefusedText(world, gap, item);
}

template <class M>
bool Encode(M const& msg, std::vector<uint8_t>& bytes, wire::RefEncoder* refs, uint32_t kismetWorld = 0) {
    proto::Row const& row = proto::RowOf<M>();
    wire::Failure why;
    if (proto::EncodePacket(msg, net::EnvelopeWorld(), bytes, why, refs)) return true;
    std::string const what = RefusedText(msg, kismetWorld, why.item);
    Log("net: WARNING %s not sent, an error of the mod: field %s: %s (at byte %zu)%s%s", row.name, why.field, wire::FailText(why.cause), why.offset,
        what.empty() ? "" : ": ", what.c_str());
    return false;
}

class RecordStream final : public rec::Sink {
public:
    void WorldBegin(uint32_t world) override {
        deferred_.clear();
        afterCall_.clear(), inCall_ = false;
        uint32_t from = worldSeen_ ? world_ : 0;
        EndWorld(0, "our map load: a new Kismet world");
        endedForResync_ = false;
        net::HostWorldBegins(world);
        if (!Open(world, true)) return;
        proto::WorldBegin m;
        m.kismetWorld = static_cast<uint8_t>(world);
        net::FillWorldBegin(m, from);
        Put(m, *dictionaries_);
        Log("net host: Kismet world %u begins (%s; map %s, resync %u, from world %u, area %s, start point %s)", world, net::CauseText(m.cause),
            m.map.c_str(), m.resync, m.fromWorld, m.area.empty() ? "-" : m.area.c_str(), m.startPoint.empty() ? "-" : m.startPoint.c_str());
        net::HostWorldBegan(m);
    }
    void Gap(uint32_t world, uint32_t gap, record::GapItem const& item, record::Dictionaries const& dictionaries) override {
        if (!Open(world, gap == 1)) return;
        record::Visit([&](auto const& x) { Put(proto::GapMessage<std::decay_t<decltype(x)>>{gap, static_cast<uint8_t>(world), x}, dictionaries); },
                   item);
        if (std::holds_alternative<record::Transition>(item)) FlushAfterCall();
    }
    void BeginCall() { inCall_ = true; }
    void EndCall() {
        inCall_ = false;
        FlushAfterCall();
    }
    void Pass(record::Record const& r, record::Dictionaries const& dictionaries) override {
        if (!Open(r.kismetWorld, r.header.pass == 1)) return;
        proto::Pass m;
        m.kismetWorld = static_cast<uint8_t>(r.kismetWorld);
        m.header = r.header;
        if (uint32_t stamped = countedGap_ == r.header.pass ? counted_ : 0) m.header.gapCount += stamped, m.header.flags |= record::kHasGapCount;
        m.sentUs = rec::ClockUs();
        m.inputs = r.inputs;
        m.trace = r.trace;
        Put(m, dictionaries);
        net::PassQueued();
        if (HostRole()) link::Flush(link::Listening()), net::PassFlushed();
        lastPass_ = r.header.pass;
        std::vector<std::function<void()>> after;
        after.swap(deferred_);
        for (auto& put : after) put();
    }
    template <class M>
    uint32_t Stamp(M m, bool beforeItsPass = false) {
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        if (!rec::Position(&world, &pass, &inPass) || !Live(world)) return Unplaced(proto::RowOf<M>()), 0;
        m.at.kismetWorld = static_cast<uint8_t>(world);
        if (inPass && !beforeItsPass) {
            m.at.gap = pass + 1;
            deferred_.push_back([this, m] { PutStamped(m); });
            return world;
        }
        m.at.gap = inPass ? pass : pass + 1;
        if (!inPass && !beforeItsPass) rec::StampBetweenPasses();
        if (!inPass && inCall_ && !beforeItsPass) {
            afterCall_.push_back([this, m] { PutStamped(m); });
            return !peers_.empty() ? world : 0;
        }
        PutStamped(m);
        return !peers_.empty() ? world : 0;
    }
    bool EndedForResync() const { return endedForResync_; }
    bool Takes(link::Conn conn) const { return std::find(peers_.begin(), peers_.end(), conn) != peers_.end(); }
    uint32_t StreamWorld() {
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        return rec::Position(&world, &pass, &inPass) && Live(world) ? world : 0;
    }
    void EndWorld(uint32_t resync, char const* why) {
        if (peers_.empty()) return;
        endedForResync_ = resync != 0;
        Put(proto::WorldEnd{static_cast<uint8_t>(world_), lastPass_, resync}, *dictionaries_);
        if (!peers_.empty()) Log("net host: Kismet world %u ends for the client after pass %u (%s)", world_, lastPass_, why);
        End(why);
    }
    void End(char const* why) {
        if (!peers_.empty()) Log("net host: records of Kismet world %u stop: %s", world_, why);
        peers_.clear();
    }
    void End(link::Conn conn, char const* why) {
        auto const it = std::find(peers_.begin(), peers_.end(), conn);
        if (it == peers_.end()) return;
        peers_.erase(it);
        Log("net host: records of Kismet world %u stop for a player: %s (%zu players take them still)", world_, why, peers_.size());
    }

private:
    bool Open(uint32_t world, bool first) {
        if (!worldSeen_ || world != world_) {
            worldSeen_ = true, world_ = world;
            peers_.clear();
            encoder_.Reset();
            countedGap_ = 0, counted_ = 0, lastPass_ = 0;
            if (HostRole() && first && rec::Sending())
                for (int slot = 1; slot <= session::kSlots; ++slot)
                    if (link::Conn const conn = session::At(slot).conn) peers_.push_back(conn);
            if (!peers_.empty())
                Log("net host: records of Kismet world %u go to the client from its start (its driver runs them)", world);
        } else if (!peers_.empty() && !rec::Sending()) {
            End("rec send off");
        } else {
            DropGone();
        }
        return !peers_.empty();
    }
    void DropGone() {
        for (size_t i = 0; i < peers_.size();) {
            link::Conn const conn = peers_[i];
            if (HostRole() && session::Holding(conn) && link::Connected(conn)) ++i;
            else End(conn, "the client left");
        }
    }
    bool Fan(proto::Row const& row, std::vector<uint8_t> const& bytes, char const* what) {
        bool any = false;
        for (size_t i = 0; i < peers_.size();) {
            if (net::SendRecord(peers_[i], row, bytes)) {
                any = true, ++i;
                continue;
            }
            Log("net host: WARNING records of Kismet world %u stop for a player: a %s wasn't sent (%s)", world_, row.name, what);
            peers_.erase(peers_.begin() + static_cast<std::ptrdiff_t>(i));
            net::RecordsStopped();
        }
        return any;
    }
    template <class M>
    void Put(M const& m, record::Dictionaries const& dictionaries) {
        proto::Row const& row = proto::RowOf<M>();
        encoder_.Use(&dictionaries);
        std::vector<uint8_t> bytes;
        if (!Encode(m, bytes, &encoder_, world_)) {
            encoder_.Rollback();
            Log("net host: WARNING records of Kismet world %u stop: a %s wasn't sent (the client would miss what it defines)", world_, row.name);
            peers_.clear();
            net::RecordsStopped();
            return;
        }
        if (!Fan(row, bytes, "the client would miss what it defines")) return encoder_.Rollback();
        encoder_.Commit();
        rec::NoteSent(row, bytes.size());
    }

    bool Live(uint32_t world) {
        if (!worldSeen_ || world != world_) return false;
        DropGone();
        return !peers_.empty();
    }
    template <class M>
    void PutStamped(M const& m) {
        if (peers_.empty()) return;
        proto::Row const& row = proto::RowOf<M>();
        if (m.at.gap != countedGap_) countedGap_ = m.at.gap, counted_ = 0;
        std::vector<uint8_t> bytes;
        if (!net::RecordMayGo(row) || !Encode(m, bytes, nullptr)) {
            Log("net host: WARNING records of Kismet world %u stop: a %s wasn't sent (its gap's count)", world_, row.name);
            peers_.clear();
            net::RecordsStopped();
            return;
        }
        if (!Fan(row, bytes, "its gap's count")) return;
        ++counted_;
        rec::NoteSent(row, bytes.size());
    }
    void FlushAfterCall() {
        std::vector<std::function<void()>> after;
        after.swap(afterCall_);
        for (auto& put : after) put();
    }
    void Unplaced(proto::Row const& row) {
        uint8_t id = static_cast<uint8_t>(row.type);
        if (!session::PlayersIn() || unplacedWorld_ != world_) unplacedWorld_ = world_, unplaced_.reset();
        if (!session::PlayersIn() || unplaced_[id]) return;
        unplaced_[id] = true;
        Log("net host: %s not sent: no record stream to the client to place it in (Kismet world %u)", row.name, world_);
    }

    std::vector<link::Conn> peers_;
    uint32_t world_ = 0;
    bool worldSeen_ = false;
    proto::DictionaryEncoder encoder_;
    uint32_t countedGap_ = 0, counted_ = 0;
    uint32_t lastPass_ = 0;
    bool endedForResync_ = false;
    std::vector<std::function<void()>> deferred_;
    bool inCall_ = false;
    std::vector<std::function<void()>> afterCall_;
    std::bitset<256> unplaced_;
    uint32_t unplacedWorld_ = 0;
    record::Dictionaries const* dictionaries_ = &kNoEntries;
    static inline record::Dictionaries const kNoEntries{};
};

template <class T>
void Received(proto::GapMessage<T> const& m, size_t packetBytes) {
    unsigned items = 0;
    if constexpr (std::is_same_v<T, record::SubPass>) items = static_cast<unsigned>(m.item.inputs.size() + m.item.trace.size());
    if constexpr (std::is_same_v<T, record::Expect>) items = 1;
    rec::ReceivedGap(proto::RowOf<proto::GapMessage<T>>(), m.gap, m.kismetWorld, packetBytes, items);
    if constexpr (std::is_same_v<T, record::Collect>)
        collect::HostCollected();
    lockstep::ReceivedGap(m.kismetWorld, m.gap, m.item);
}

}
