// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UObject;
class UFunction;
class APawn;

namespace playeraim {

bool Install();
void Uninstall();

void Take(APawn* pawn);
void BeforeRelease(APawn* companion);

void OnProcessEvent(UObject* self, UFunction* function, void* parms);

void FrameStart();

void Command(std::string const& arg);

}
