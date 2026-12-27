// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

}
