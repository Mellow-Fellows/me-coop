// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ladder {

constexpr bool ForUs(uint8_t slot, int ours) { return ours > 0 && slot == ours; }

class Asks {
public:
    struct Ask {
        uint32_t check = 0;
        uint32_t parts = 0;
        uint32_t stays = 0;
        bool landed = false;
        uint32_t gap = 0;
        unsigned wrote = 0, same = 0, missing = 0;
    };
    bool Open() const { return !asks_.empty(); }
    uint32_t Parts() const {
        uint32_t parts = 0;
        for (Ask const& a : asks_) parts |= a.parts;
        return parts;
    }
    void Clear() { asks_.clear(); }
    void Add(uint32_t check, uint32_t parts, uint32_t stays) {
        Ask a;
        a.check = check, a.parts = parts, a.stays = stays;
        asks_.push_back(a);
    }
    void Keep(uint32_t mismatch) {
        for (Ask& a : asks_) a.parts &= mismatch;
        DropEmpty();
    }
    Ask const* Failed(uint32_t gap, uint32_t except = 0) const {
        for (Ask const& a : asks_)
            if (a.landed && gap > a.gap && (a.parts & ~except)) return &a;
        return nullptr;
    }
    void Landed(uint32_t check, uint32_t gap, unsigned wrote, unsigned same, unsigned missing) {
        for (Ask& a : asks_)
            if (a.check == check) a.landed = true, a.gap = gap, a.wrote = wrote, a.same = same, a.missing = missing;
    }
    uint32_t EqualAt(uint32_t check, uint32_t parts) {
        for (Ask& a : asks_) {
            if (a.check != check) continue;
            uint32_t const closes = a.parts & parts & ~a.stays;
            if (closes) a.parts &= ~closes, DropEmpty();
            return closes;
        }
        return 0;
    }
    bool Repaired() const {
        return std::any_of(asks_.begin(), asks_.end(), [](Ask const& a) { return a.landed && a.wrote; });
    }

private:
    void DropEmpty() {
        asks_.erase(std::remove_if(asks_.begin(), asks_.end(), [](Ask const& a) { return a.parts == 0; }), asks_.end());
    }
    std::vector<Ask> asks_;
};

constexpr unsigned kRepeatLimit = 3;
constexpr float kRepeatWindowSeconds = 60.0f;

class Repeats {
public:
    size_t Found(std::string const& cause, uint64_t place, std::string const& map, bool fromSave, float since) {
        bool const same = set_ && map_ == map && (place_ && place ? place_ == place : place_ == place && cause_ == cause);
        if (same && fromSave && !times_.empty()) {
            float const now = times_.back() + since;
            times_.erase(std::remove_if(times_.begin(), times_.end(), [&](float t) { return now - t > kRepeatWindowSeconds; }), times_.end());
            times_.push_back(now);
            repeat_ = true;
        } else {
            set_ = true, cause_ = cause, place_ = place, map_ = map, times_ = {0.0f};
            repeat_ = false;
        }
        return times_.size();
    }
    bool Repeat() const { return repeat_; }
    bool Known() const { return set_; }
    void Forget() { *this = {}; }

private:
    bool set_ = false, repeat_ = false;
    std::string cause_;
    uint64_t place_ = 0;
    std::string map_;
    std::vector<float> times_;
};

class LadderAsks {
public:
    enum class From { OurWorld, Behind, Nowhere };
    enum class Ask { Refused, Stands, Again };

    static constexpr std::optional<From> Of(uint32_t save, bool nowhere, uint32_t ours, bool inOurWorld) {
        if (save != ours) return std::nullopt;
        return nowhere ? From::Nowhere : inOurWorld ? From::OurWorld : From::Behind;
    }
    Ask Asked(int slot, bool sent, From from) {
        if (sent) return Ask::Refused;
        LadderAsks const before = *this;
        if (from == From::Nowhere || (from == From::Behind && Answers(slot))) stuck_ |= Bit(slot);
        carried_ = from == From::Behind && !Answers(slot) ? carried_ | Bit(slot) : carried_ & ~Bit(slot);
        asked_ |= Bit(slot);
        return before == *this ? Ask::Again : Ask::Stands;
    }
    bool operator==(LadderAsks const&) const = default;
    void Over(int slot) { asked_ &= ~Bit(slot), carried_ &= ~Bit(slot), stuck_ &= ~Bit(slot); }
    void Decided(int slot) { carried_ &= ~Bit(slot); }
    void Everyone() { everyone_ = true; }
    void NobodyWaits() { everyone_ = false; }
    void Clear() { *this = {}; }
    void LevelChanges(bool underWay) {
        if (underWay) everyone_ |= asked_ != 0, asked_ = 0, stuck_ = 0;
        carried_ = asked_ & ~stuck_;
    }
    bool Due() const { return (asked_ & ~carried_) != 0; }
    bool Carried() const { return carried_ != 0; }
    bool Waits() const { return Carried() && !Due() && !everyone_; }
    bool Answers(int slot) const { return (asked_ & Bit(slot)) != 0; }
    bool Any() const { return everyone_ || asked_ != 0; }
    bool Apart(int slot, bool joining) const { return Answers(slot) || (everyone_ && !joining); }
    bool Held(int slot, bool making) const { return everyone_ || Answers(slot) || (!making && Due()); }

private:
    static uint32_t Bit(int slot) { return 1u << slot; }
    uint32_t asked_ = 0;
    uint32_t carried_ = 0;
    uint32_t stuck_ = 0;
    bool everyone_ = false;
};

}
