// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <optional>

namespace placerule {

struct Item {
    bool traced = true;
    uint32_t before = 0;
};
constexpr Item Of(bool hostsAlone, uint32_t count) { return {!hostsAlone, count}; }

struct Write {
    int kind = 0;
    int32_t index = 0;
    constexpr bool operator==(Write const&) const = default;
};
struct Input {
    uint32_t before = 0;
    std::optional<Write> own;
};
struct Point {
    uint32_t count = 0;
    bool ends = false;
    std::optional<Write> next;
};

enum class Fire : uint8_t {
    NotYet,
    Here,
    Ended,
};
constexpr Fire Judge(Input const& host, Point const& ours) {
    bool const here = host.before == ours.count && (!host.own || host.own == ours.next);
    return here ? Fire::Here : ours.ends ? Fire::Ended : Fire::NotYet;
}

}
