// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace game_build {

struct Build {
    uint64_t version = 0;
    uint8_t sha256[32] = {};
    bool hashed = false;
    char const* supported = nullptr;
};
Build const& Current();

struct Known {
    char const* sha256;
    char const* name;
};
void SetSupported(std::span<Known const> builds);

char const* Supported(uint8_t const sha256[32]);

std::string Hex(uint8_t const sha256[32]);
std::string VersionText(uint64_t version);

}
