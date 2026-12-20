// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "LESDK/Headers.hpp"

namespace mecoop::proto {
struct PhysicsFlight;
struct PhysicsRest;
}

namespace physobj {

void NewWorld();
void AddLevel(UObject* level, ULevelStreaming* streaming);
void RemoveLevel(void const* streaming);

void OnFlight(mecoop::proto::PhysicsFlight const& m, uint8_t world);
void OnRest(mecoop::proto::PhysicsRest const& m, uint8_t world);

void FrameStart();

void Command(std::string const& arg);

}
