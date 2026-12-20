// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UObject;
class UFunction;
class APawn;

namespace cover {

bool Install();
void Uninstall();

void OnProcessEvent(UObject* self, UFunction* function);

void FrameStart();

void BeforeRelease(APawn* companion);

bool GiveBackOff();

bool CopyApplyOff();

void Command(std::string const& arg);

}
