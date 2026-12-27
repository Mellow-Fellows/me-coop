// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "core/lockstep/record.hpp"
#include "core/lockstep/repeat_rule.hpp"

namespace mecoop::proto {

#define MECOOP_CORE_PASS_ITEMS(X)     \
    X(Event,         1, Input)        \
    X(Plot,          2, Input)        \
    X(TimedEnd,      3, Input)        \
    X(Running,       4, Input)        \
    X(Draw,          5, Input)        \
    X(Preload,       6, Input)        \
    X(Matinee,      11, Input)        \
    X(Trigger,      12, Input)        \
    X(Activation,   16, Expectation)  \
    X(UpdateInput,  17, Expectation)  \
    X(End,          18, Expectation)  \
    X(Fired,        19, Expectation)  \
    X(PlotWritten,  20, Expectation)  \
    X(Request,      21, Expectation)  \
    X(Conversation, 22, Expectation)  \
    X(Made,         23, Expectation)  \
    X(Retouched,    24, Expectation)  \
    X(Repeats,      40, Expectation)
#define MECOOP_PASS_ITEMS(X) MECOOP_CORE_PASS_ITEMS(X) MECOOP_GAME_PASS_ITEMS(X)

enum class ItemRole : uint8_t { Input, Expectation };
struct ItemRow {
    uint8_t id;
    ItemRole role;
    char const* name;
};
inline constexpr ItemRow kItemRows[] = {
#define MECOOP_ITEM_ROW(item, id, role) {id, ItemRole::role, #item},
    MECOOP_PASS_ITEMS(MECOOP_ITEM_ROW)
#undef MECOOP_ITEM_ROW
};
template <class T> struct ItemOf;
#define MECOOP_ITEM_OF(item, id_, role_)                                \
    template <> struct ItemOf<record::item> {                           \
        static constexpr uint8_t id = id_;                              \
        static constexpr ItemRole role = ItemRole::role_;               \
    };
MECOOP_PASS_ITEMS(MECOOP_ITEM_OF)
#undef MECOOP_ITEM_OF

template <class V> constexpr auto ItemIds() {
    return []<class... T>(std::type_identity<std::variant<T...>>) {
        return std::array<uint8_t, sizeof...(T)>{ItemOf<T>::id...};
    }(std::type_identity<record::Flat<V>>{});
}
inline constexpr auto kInputItems = ItemIds<record::Input>();
inline constexpr auto kTraceItems = ItemIds<record::TraceItem>();
inline constexpr auto kAllItems = [] {
    std::array<uint8_t, kInputItems.size() + kTraceItems.size()> all{};
    size_t n = 0;
    for (uint8_t id : kInputItems) all[n++] = id;
    for (uint8_t id : kTraceItems) all[n++] = id;
    return all;
}();
template <class V> consteval bool AllOfRole(ItemRole role) {
    return [role]<class... T>(std::type_identity<std::variant<T...>>) {
        return ((ItemOf<T>::role == role) && ...);
    }(std::type_identity<record::Flat<V>>{});
}
consteval bool ItemIdsUnique() {
    bool seen[256] = {};
    for (ItemRow const& r : kItemRows) {
        if (r.id == 0 || seen[r.id]) return false;
        seen[r.id] = true;
    }
    return true;
}
static_assert(AllOfRole<record::Input>(ItemRole::Input) && AllOfRole<record::TraceItem>(ItemRole::Expectation),
              "record::Input's alternatives are the inputs, record::TraceItem's the expectations");
static_assert(std::size(kItemRows) == kAllItems.size(), "every item row is an alternative of record::Input or record::TraceItem");
static_assert(ItemIdsUnique(), "item ids are 1-255 and unique");

constexpr ItemRow const* ItemRowOf(uint8_t id) {
    for (ItemRow const& r : kItemRows)
        if (r.id == id) return &r;
    return nullptr;
}

template <class V, class IO> void ItemAlternative(IO& io, uint8_t id, V& v) {
    [&]<class... T>(std::type_identity<std::variant<T...>>) {
        (void)((ItemOf<T>::id == id && (Fields(io, record::Emplace<T>(v)), true)) || ...);
    }(std::type_identity<record::Flat<V>>{});
}
template <class V> uint8_t ItemIdOf(V const& v) {
    return record::Visit([](auto const& x) { return ItemOf<std::decay_t<decltype(x)>>::id; }, v);
}

template <class IO> void Items(IO& io, std::vector<record::Placed>& inputs, std::vector<record::TraceItem>& trace) {
    size_t n = inputs.size() + trace.size();
    io.Count(n, record::kMaxItems, 2, "items");
    if constexpr (IO::kDecodes) {
        inputs.clear();
        trace.clear();
        for (size_t i = 0; i < n && io.ok(); ++i) {
            uint8_t id = 0;
            io.Kind(id, trace.empty() ? std::span<uint8_t const>(kAllItems) : std::span<uint8_t const>(kTraceItems), "item");
            ItemRow const* kind = ItemRowOf(id);
            if (!kind) return;
            if (kind->role == ItemRole::Input) {
                record::Placed& p = inputs.emplace_back();
                std::vector<uint16_t> row;
                io.Framed([&](auto& s) {
                    Fields(s, p.place);
                    ItemAlternative(s, id, p.input);
                    record::RowField(s, p.input, row, n - i - 1);
                }, "item");
                if (!io.ok()) return;
                record::PutRow(inputs, row);
                i += row.size();
            } else {
                record::TraceItem& t = trace.emplace_back();
                io.Framed([&](auto& s) { ItemAlternative(s, id, t); }, "item");
            }
        }
    } else {
        for (size_t i = 0; i < inputs.size(); ++i) {
            record::Placed& p = inputs[i];
            std::vector<uint16_t> row = record::TakeRow(inputs, i);
            uint8_t id = ItemIdOf(p.input);
            io.Kind(id, kInputItems, "item");
            io.Framed([&](auto& s) {
                Fields(s, p.place);
                record::Visit([&](auto& x) { Fields(s, x); }, p.input);
                record::RowField(s, p.input, row, record::kMaxItems);
            }, "item");
        }
        for (record::TraceItem& t : trace) {
            uint8_t id = ItemIdOf(t);
            io.Kind(id, kTraceItems, "item");
            io.Framed([&](auto& s) { std::visit([&](auto& x) { Fields(s, x); }, t); }, "item");
        }
    }
}

}

namespace mecoop::record {
template <class IO> void Fields(IO& io, SubPass& m) {
    io.Ref(Dict::Op, m.sequence, "sequence");
    io.U32(m.callerRva, "callerRva");
    io.U16(m.ordinal, "ordinal");
    io.U32(m.deltaBits, "delta");
    proto::Items(io, m.inputs, m.trace);
}
template <class IO> void Fields(IO& io, Expect& m) {
    uint8_t id = 0;
    if constexpr (!IO::kDecodes) id = proto::ItemIdOf(m.item);
    io.Kind(id, proto::kTraceItems, "item");
    if constexpr (IO::kDecodes) {
        if (proto::ItemRowOf(id)) proto::ItemAlternative(io, id, m.item);
    } else {
        std::visit([&](auto& x) { Fields(io, x); }, m.item);
    }
}
}
