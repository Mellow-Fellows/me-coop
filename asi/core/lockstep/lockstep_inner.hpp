// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "LESDK/Headers.hpp"
#include "core/lockstep/lockstep.hpp"

namespace lockstep {
namespace inner {

namespace R = mecoop::record;

struct Stream;

float FloatOf(uint32_t bits);
std::string Hex(uint64_t v);
std::string PackageOf(std::string const& path);
ULevel* LevelOfPackage(std::string const& package, ULevelStreaming** streaming = nullptr);

enum class Res : uint8_t { Ok, Coming, Missing, NotMade, Unresolvable, Destroyed };
char const* ResText(Res r);
enum class Life : uint8_t { Living, Named };
Res ResolveObject(Stream const& s, R::ObjectName const& o, UObject** out, Life life = Life::Living);
Res ResolveOp(Stream const& s, R::OpRef ref, UObject** out);
uint64_t OpHash(Stream const& s, R::OpRef ref);
std::string ReferentText(R::ObjectName const& o, Res r);
std::string Coming(Stream const& s, R::ObjectName const& n, char const* what);

void Divergence(char const* what, std::string const& detail, uint64_t place = 0);
unsigned& ItemCount(size_t which);

}
using namespace inner;
}
