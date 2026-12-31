// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "core/session/build_rule.hpp"

namespace game_build {

struct Build {
    uint64_t version = 0;
    uint8_t sha256[32] = {};
    bool hashed = false;
    char const* supported = nullptr;
    Mismatch mismatch = Mismatch::None;
};
Build const& Current();

void SetSupported(std::span<Known const> builds);
std::string SupportedVersions();

char const* Supported(uint8_t const sha256[32]);
Mismatch OfJoiner(uint64_t version, uint8_t const sha256[32]);
Mismatch OfRefusal(uint64_t hostVersion);

std::string Hex(uint8_t const sha256[32]);
std::string VersionText(uint64_t version);

}
