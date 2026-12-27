// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "core/base/wire.hpp"
#include "core/lockstep/pass_items.hpp"
#include "core/lockstep/record.hpp"
#include "core/session/protocol.hpp"

namespace mecoop::proto {

constexpr size_t kMaxRecordName = 255;

template <class T> struct GapMessage {
    uint32_t gap = 0;
    uint8_t kismetWorld = 0;
    T item;
};
using Event = GapMessage<record::Event>;
using Plot = GapMessage<record::Plot>;
using Levels = GapMessage<record::Levels>;
using Trigger = GapMessage<record::Trigger>;
using Nested = GapMessage<record::Nested>;
using Clock = GapMessage<record::Clock>;
using SubPass = GapMessage<record::SubPass>;
using Expect = GapMessage<record::Expect>;
using Skip = GapMessage<record::Skip>;
using Transition = GapMessage<record::Transition>;
using Preload = GapMessage<record::Preload>;
using Matinee = GapMessage<record::Matinee>;
using Draw = GapMessage<record::Draw>;
using UnitRuns = GapMessage<record::UnitRuns>;
using Collect = GapMessage<record::Collect>;

struct Pass {
    uint8_t kismetWorld = 0;
    record::PassHeader header;
    uint32_t sentUs = 0;
    std::vector<record::Placed> inputs;
    std::vector<record::TraceItem> trace;
};

enum class WorldCause : uint8_t {
    Unshared = 0,
    Resync = 1,
    MapChange = 2,
    NewCareer = 3,
};
MECOOP_WIRE_ENUM(WorldCause, Unshared, NewCareer)
struct WorldBegin {
    uint8_t kismetWorld = 0;
    uint32_t resync = 0;
    WorldCause cause = WorldCause::Unshared;
    uint8_t fromWorld = 0;
    std::string map;
    std::string area, startPoint;
};
struct WorldEnd {
    uint8_t kismetWorld = 0;
    uint32_t lastPass = 0;
    uint32_t resync = 0;
};

struct PathQuery {
    uint8_t kismetWorld = 0;
    std::vector<uint64_t> hashes;
};
struct PathEntry {
    uint64_t hash = 0;
    std::string path;
};
struct PathAnswer {
    uint8_t kismetWorld = 0;
    std::vector<PathEntry> entries;
};

template <class IO, class T> void Fields(IO& io, GapMessage<T>& m) {
    io.U32(m.gap, "gap");
    io.World(m.kismetWorld, "kismetWorld");
    Fields(io, m.item);
}
template <class IO> void Fields(IO& io, Pass& m) {
    io.U32(m.header.pass, "pass");
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.header.deltaBits, "delta");
    io.Flags(m.header.flags, record::kHasGameTime | record::kHasTimeSeconds | record::kHasGapCount | record::kHasItems, "flags");
    if (m.header.flags & record::kHasGameTime) io.U32(m.header.gameTimeBits, "gameTime");
    if (m.header.flags & record::kHasTimeSeconds) io.U32(m.header.timeSecondsBits, "timeSeconds");
    if (m.header.flags & record::kHasGapCount) io.Varint32(m.header.gapCount, "gapCount");
    io.U32(m.sentUs, "sentUs");
    if (m.header.flags & record::kHasItems) Items(io, m.inputs, m.trace);
}
template <class IO> void Fields(IO& io, WorldBegin& m) {
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.resync, "resync");
    io.Enum(m.cause, "cause");
    io.U8(m.fromWorld, "fromWorld");
    io.Str(m.map, kMaxRecordName, "map");
    io.Str(m.area, kMaxRecordName, "area");
    io.Str(m.startPoint, kMaxRecordName, "startPoint");
}
template <class IO> void Fields(IO& io, WorldEnd& m) {
    io.World(m.kismetWorld, "kismetWorld");
    io.U32(m.lastPass, "lastPass");
    io.U32(m.resync, "resync");
}
template <class IO> void Fields(IO& io, PathQuery& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Array(m.hashes, kMaxList, "hashes");
}
template <class IO> void Fields(IO& io, PathEntry& m) {
    io.U64(m.hash, "hash");
    io.Str(m.path, kMaxString, "path");
}
template <class IO> void Fields(IO& io, PathAnswer& m) {
    io.U8(m.kismetWorld, "kismetWorld");
    io.Array(m.entries, kMaxList, "entries");
}

constexpr unsigned kMaxDefinitionDepth = 8;

class DictionaryEncoder final : public wire::RefEncoder {
public:
    void Reset() {
        for (auto& m : index_) m.clear();
        for (uint32_t& c : count_) c = 0;
        staged_.clear();
        worldKnown_ = false;
    }
    void Use(record::Dictionaries const* dictionaries) { dictionaries_ = dictionaries; }
    void Commit() { staged_.clear(); }
    void Rollback() {
        for (auto const& [d, ref] : staged_) index_[d][ref - 1] = 0, --count_[d];
        staged_.clear();
    }
    uint32_t Count(record::Dict d) const { return count_[static_cast<uint8_t>(d)]; }
    uint32_t IndexOf(record::Dict d, uint32_t ref) const {
        auto const& m = index_[static_cast<uint8_t>(d)];
        return ref && ref <= m.size() ? m[ref - 1] : 0;
    }

    void Ref(wire::Writer& w, uint8_t d, uint32_t ref, char const* f) override {
        if (!ref) return w.Varint32(ref, f);
        size_t size = d < record::kDictionaries && dictionaries_ ? Size(d) : 0;
        if (ref > size) return w.Reject(wire::Fail::BadRef, f);
        auto& m = index_[d];
        if (m.size() < size) m.resize(size, 0);
        if (uint32_t index = m[ref - 1]) return w.Varint32(index, f);
        if (depth_ >= kMaxDefinitionDepth) return w.Reject(wire::Fail::BadRef, f);
        uint32_t index = ++count_[d];
        m[ref - 1] = index;
        staged_.push_back({d, ref});
        w.Varint32(index, f);
        ++depth_;
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: Define(w, dictionaries_->levels[ref - 1]); break;
            case record::Dict::Op: Define(w, dictionaries_->ops[ref - 1]); break;
            case record::Dict::Actor: Define(w, dictionaries_->actors[ref - 1]); break;
            case record::Dict::Key: Define(w, dictionaries_->keys[ref - 1]); break;
            case record::Dict::Member: Define(w, dictionaries_->members[ref - 1]); break;
        }
        --depth_;
    }
    void World(wire::Writer&, uint8_t world) override {
        if (worldKnown_ && world == world_) return;
        Reset();
        worldKnown_ = true, world_ = world;
    }

private:
    size_t Size(uint8_t d) const {
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: return dictionaries_->levels.size();
            case record::Dict::Op: return dictionaries_->ops.size();
            case record::Dict::Actor: return dictionaries_->actors.size();
            case record::Dict::Key: return dictionaries_->keys.size();
            case record::Dict::Member: return dictionaries_->members.size();
        }
        return 0;
    }
    template <class T> void Define(wire::Writer& w, T const& definition) {
        T copy = definition;
        Fields(w, copy);
    }

    record::Dictionaries const* dictionaries_ = nullptr;
    std::vector<uint32_t> index_[record::kDictionaries];
    uint32_t count_[record::kDictionaries] = {};
    std::vector<std::pair<uint8_t, uint32_t>> staged_;
    unsigned depth_ = 0;
    bool worldKnown_ = false;
    uint8_t world_ = 0;
};

class DictionaryDecoder final : public wire::RefDecoder {
public:
    void Reset() {
        entries_ = {};
        worldKnown_ = false;
    }
    record::Dictionaries const& Entries() const { return entries_; }
    bool WorldKnown() const { return worldKnown_; }
    uint8_t CurrentWorld() const { return world_; }
    size_t Size(record::Dict d) const {
        switch (d) {
            case record::Dict::Level: return entries_.levels.size();
            case record::Dict::Op: return entries_.ops.size();
            case record::Dict::Actor: return entries_.actors.size();
            case record::Dict::Key: return entries_.keys.size();
            case record::Dict::Member: return entries_.members.size();
        }
        return 0;
    }

    void Ref(wire::Reader& r, uint8_t d, uint32_t& ref, char const* f) override {
        size_t at = r.offset();
        uint32_t v = 0;
        r.Varint32(v, f);
        ref = 0;
        if (!r.ok() || !v) return;
        if (d >= record::kDictionaries) return r.Reject(wire::Fail::BadRef, f, at);
        size_t n = Size(static_cast<record::Dict>(d));
        if (v <= n) {
            ref = v;
            return;
        }
        if (v != n + 1 || depth_ >= kMaxDefinitionDepth) return r.Reject(wire::Fail::BadRef, f, at);
        ++depth_;
        switch (static_cast<record::Dict>(d)) {
            case record::Dict::Level: Define(r, entries_.levels); break;
            case record::Dict::Op: Define(r, entries_.ops); break;
            case record::Dict::Actor: Define(r, entries_.actors); break;
            case record::Dict::Key: Define(r, entries_.keys); break;
            case record::Dict::Member: Define(r, entries_.members); break;
        }
        --depth_;
        if (r.ok()) ref = v;
    }
    void World(wire::Reader&, uint8_t world) override {
        if (worldKnown_ && world == world_) return;
        entries_ = {};
        worldKnown_ = true, world_ = world;
    }

private:
    template <class T> void Define(wire::Reader& r, std::vector<T>& list) {
        size_t slot = list.size();
        list.emplace_back();
        T definition{};
        Fields(r, definition);
        list[slot] = std::move(definition);
    }

    record::Dictionaries entries_;
    unsigned depth_ = 0;
    bool worldKnown_ = false;
    uint8_t world_ = 0;
};

}
