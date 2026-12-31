// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

namespace place {

struct Place {
    float stage[2] = {};
    std::string clip;
    float at[2] = {};
    bool held = false;
    bool operator==(Place const&) const = default;
};
constexpr size_t kMostPath = 160;

struct Held {
    void* movie = nullptr;
    std::string clip;
    float from[2] = {};
};

std::string Taker(void* movie, float const stage[2]);
Held Press(void* movie, float const stage[2], std::string const& on = {});
Place Of(void* movie, float const stage[2], Held const* held = nullptr, std::string* taker = nullptr);
bool Here(void* movie, Place const& p, Held const& held, float stage[2]);
bool Inside(void* movie, std::string const& clip, float const stage[2], float at[2]);

}
