// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace game_build {

constexpr uint64_t Version(uint16_t major, uint16_t minor, uint16_t build, uint16_t revision) {
    return uint64_t{major} << 48 | uint64_t{minor} << 32 | uint64_t{build} << 16 | revision;
}

struct Known {
    char const* sha256;
    uint64_t version;
    char const* name;
};

enum class Mismatch : unsigned char {
    None,
    Version,
    File,
    Unread,
};

inline Known const* Find(std::span<Known const> supported, std::string_view sha256) {
    for (Known const& k : supported)
        if (sha256 == k.sha256) return &k;
    return nullptr;
}

inline std::vector<uint64_t> Versions(std::span<Known const> supported) {
    std::vector<uint64_t> out;
    for (Known const& k : supported)
        if (std::find(out.begin(), out.end(), k.version) == out.end()) out.push_back(k.version);
    return out;
}

inline Mismatch Judge(std::span<Known const> supported, uint64_t version, std::string_view sha256) {
    if (Find(supported, sha256)) return Mismatch::None;
    std::vector<uint64_t> const versions = Versions(supported);
    if (version && std::find(versions.begin(), versions.end(), version) == versions.end()) return Mismatch::Version;
    return sha256.empty() ? Mismatch::Unread : Mismatch::File;
}

inline Mismatch JudgeJoiner(std::span<Known const> supported, uint64_t version, std::string_view sha256, uint64_t hosts) {
    Mismatch const m = Judge(supported, version, sha256);
    if (m == Mismatch::None ? version == hosts : m != Mismatch::Version) return m;
    return version && hosts ? Mismatch::Version : Mismatch::File;
}

inline Mismatch JudgeRefused(uint64_t version, uint64_t hosts) {
    return version && hosts && version != hosts ? Mismatch::Version : Mismatch::File;
}

}
