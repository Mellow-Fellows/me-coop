// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

#include "LESDK/Headers.hpp"

namespace classkey {

struct Key {
    uint64_t name = ~0ull, outer = ~0ull;
    bool operator==(Key const&) const = default;
    auto operator<=>(Key const&) const = default;
};

inline uint64_t NameBits(SFXName const& n) {
    uint64_t bits;
    static_assert(sizeof bits == sizeof n);
    std::memcpy(&bits, &n, sizeof bits);
    return bits;
}

inline Key Of(UObject* cls) {
    if (!cls) return {};
    return {NameBits(cls->Name), cls->Outer ? NameBits(cls->Outer->Name) : ~0ull};
}

inline std::string Name(Key k) {
    if (k.name == ~0ull) return "?";
    SFXName n;
    std::memcpy(&n, &k.name, sizeof n);
    char const* text = n.GetName();
    std::string s = text ? text : "None";
    if (n.Number > 0) s += "_" + std::to_string(n.Number - 1);
    return s;
}

struct Hash {
    size_t operator()(Key const& k) const noexcept { return std::hash<uint64_t>{}(k.name * 0x9E3779B97F4A7C15ull ^ k.outer); }
};

}
