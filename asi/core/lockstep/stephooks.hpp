// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

class UObject;
class USequenceObject;

namespace steps {

void Admit(UObject* sequence);
bool Cover(USequenceObject* object);
bool Held(UObject* op);

void NewSession();
void NewWorld();
void Tick();
void Uninstall();

unsigned Routed();
unsigned RoutedChanged();
void LogStats();
void LogClasses();

}
