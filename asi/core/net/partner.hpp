// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/net/joincode.hpp"

namespace partner {

struct Entry {
    enum class Role : uint8_t { Host, Join } role = Role::Join;
    std::wstring name;
    std::array<uint8_t, 32> key{};
    std::array<uint8_t, 16> token{};
    bool hasToken = false;
    uint16_t ourPort = 0;
    uint32_t process = 0;
    uint64_t player = 0;
    std::vector<joincode::Candidate> candidates;
};

std::vector<Entry> Load();
bool Remember(Entry const& entry, int keep);
void Forget();
std::string Shown(Entry const& entry);

}
