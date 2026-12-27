// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace joincode {

constexpr uint8_t kFormat = 1;
constexpr size_t kMaxCandidates = 8;
constexpr size_t kMaxRelease = 40;

struct Candidate {
    enum class Kind : uint8_t { Lan = 0, Public = 1, Mapped = 2, Vpn = 3 } kind = Kind::Lan;
    uint32_t address = 0;
    uint16_t port = 0;
    bool operator==(Candidate const& o) const { return address == o.address && port == o.port; }
};

enum class Kind : uint8_t { Host = 0, Reply = 1 };

struct Code {
    Kind kind = Kind::Host;
    uint16_t protocol = 0;
    std::string release;
    std::array<uint8_t, 16> token{};
    std::vector<Candidate> candidates;
};

std::string Encode(Code const& code);

enum class Error {
    None,
    Empty,
    Malformed,
};
Error Decode(std::string const& text, Code* out);

std::string Describe(Candidate const& c);
char const* KindName(Candidate::Kind k);
int Rank(Candidate::Kind k);

}
