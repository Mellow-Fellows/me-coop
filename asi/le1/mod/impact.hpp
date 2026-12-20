// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

class AActor;
class ABioWeapon;
class APawn;
class UObject;

namespace impact {

bool Install();
void Uninstall();

bool EventsFollow(ABioWeapon* weapon, AActor* target);

bool MakeEvents(ABioWeapon* weapon, AActor* target);

bool MakeEquipEvents(APawn* pawn, UObject* oldItem, UObject* newItem);

}
