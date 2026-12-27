// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace publishrule {

enum class Kind : uint8_t { Bool, Int, Float, Other };

template <class At>
constexpr auto Into(size_t count, At const& at) -> decltype(at(size_t{})) {
    for (size_t k = 0; k < count; ++k)
        if (auto const variable = at(k)) return variable;
    return nullptr;
}

constexpr std::optional<uint32_t> Field(Kind field, uint32_t mask, uint32_t now, Kind value, uint32_t bits) {
    if (field != value || field == Kind::Other) return std::nullopt;
    if (field != Kind::Bool) return bits;
    if (mask != 1) return std::nullopt;
    return (now & ~mask) | (bits ? mask : 0);
}

}
