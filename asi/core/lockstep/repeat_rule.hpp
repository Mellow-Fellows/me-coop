// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "core/lockstep/record.hpp"

namespace mecoop::record {

inline bool CanHaveRow(Draw const& d) { return d.source == DrawSource::NativeRand; }
inline Placed NextInRow(Placed const& p, uint16_t value) {
    Placed next = p;
    ++next.place.call;
    auto& d = std::get<Draw>(next.input);
    ++d.n, d.value = value;
    return next;
}
inline bool FollowsInRow(Placed const& a, Placed const& b) {
    auto const *x = std::get_if<Draw>(&a.input), *y = std::get_if<Draw>(&b.input);
    return x && y && CanHaveRow(*x) && CanHaveRow(*y) && y->value <= 0xFFFF && b.place.op == a.place.op && b.place.slot == a.place.slot &&
           b.place.queueCalls == a.place.queueCalls && b.place.call == a.place.call + 1 && y->siteRva == x->siteRva && y->n == x->n + 1;
}

template <class IO> void RowField(IO& io, Input const& first, std::vector<uint16_t>& row, size_t left) {
    if (auto const* d = std::get_if<Draw>(&first); d && CanHaveRow(*d)) io.Array(row, left, "row");
}
inline std::vector<uint16_t> TakeRow(std::vector<Placed> const& inputs, size_t& i) {
    std::vector<uint16_t> row;
    for (; i + 1 < inputs.size() && FollowsInRow(inputs[i], inputs[i + 1]); ++i)
        row.push_back(static_cast<uint16_t>(std::get<Draw>(inputs[i + 1].input).value));
    return row;
}
inline void PutRow(std::vector<Placed>& inputs, std::vector<uint16_t> const& row) {
    for (uint16_t value : row) {
        Placed next = NextInRow(inputs.back(), value);
        inputs.push_back(std::move(next));
    }
}

constexpr uint32_t kActivationsKept = 8;

inline uint64_t FoldHash(uint64_t h, uint64_t v) {
    h = (h ^ v) + 0x9E3779B97F4A7C15ull;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}

inline void FoldRepeats(std::vector<TraceItem>& trace, Dictionaries const& d) {
    if (trace.size() <= kActivationsKept) return;
    struct Seen {
        uint32_t activations = 0;
        size_t folded = 0;
        uint64_t identity = 0;
    };
    std::unordered_map<OpRef, Seen> seen;
    std::vector<Repeats> folded;
    Repeats order;
    size_t kept = 0;
    for (size_t i = 0; i < trace.size(); ++i) {
        if (auto const* a = std::get_if<Activation>(&trace[i])) {
            Seen& s = seen[a->op];
            if (++s.activations > kActivationsKept) {
                if (s.activations == kActivationsKept + 1) {
                    s.folded = folded.size(), s.identity = OpIdentityIn(d, a->op);
                    folded.push_back({a->op, 0, 0});
                }
                Repeats& r = folded[s.folded];
                ++r.count, ++order.count;
                for (uint64_t v : {static_cast<uint64_t>(a->inputs) << 32 | a->varHash, static_cast<uint64_t>(a->outputs.lo), static_cast<uint64_t>(a->outputs.hi)})
                    r.hash = FoldHash(r.hash, v);
                order.hash = FoldHash(FoldHash(order.hash, i), s.identity);
                continue;
            }
        }
        if (kept != i) trace[kept] = std::move(trace[i]);
        ++kept;
    }
    if (folded.empty()) return;
    trace.resize(kept);
    trace.insert(trace.end(), folded.begin(), folded.end());
    trace.push_back(order);
}

}
