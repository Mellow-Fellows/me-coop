// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"

class UObject;

namespace statuses {

bool Adding();
void FrameStart();
bool OnPropertyAdd(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before);
bool OnPropertyRemove(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before);
void Apply(mecoop::proto::StatusPut const& m);
void TimeTaken(UObject* manager, UObject* gp, float hosts);
void OnMapLoadEntry();
void Command(std::string const& arg);

}
