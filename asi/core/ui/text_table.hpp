// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstddef>

#include "core/ui/text.hpp"

namespace text {

struct Entry {
    size_t key;
    char const* text;
};

template <size_t Count>
using ByKey = std::array<char const*, Count>;
using ByLang = std::array<char const* const*, static_cast<size_t>(Lang::Count)>;

constexpr unsigned Args(char const* s) {
    unsigned bits = 0;
    for (; *s; ++s) {
        if (*s == '{') {
            if (s[1] >= '0' && s[1] <= '9' && s[2] == '}') bits |= 1u << (s[1] - '0'), s += 2;
            else if (s[1] == 'n' && s[2] == '}') bits |= 1u << 10, s += 2;
            else bits |= 1u << 15;
        } else if (*s == '}') {
            bits |= 1u << 15;
        }
    }
    return bits;
}

template <size_t Count, size_t N>
constexpr ByKey<Count> ById(Entry const (&entries)[N]) {
    ByKey<Count> out{};
    for (Entry const& e : entries) out[e.key] = e.text;
    return out;
}

template <size_t Count, size_t N>
constexpr int FirstBad(Entry const (&entries)[N], ByKey<Count> const& english) {
    std::array<int, Count> seen{};
    for (Entry const& e : entries) {
        size_t const i = e.key;
        if (++seen[i] > 1 || !e.text || !*e.text) return static_cast<int>(i);
        if (!english[i] || Args(e.text) != Args(english[i]) || (Args(e.text) & (1u << 15))) return static_cast<int>(i);
    }
    for (size_t i = 0; i < Count; ++i)
        if (seen[i] != 1) return static_cast<int>(i);
    return -1;
}

}
