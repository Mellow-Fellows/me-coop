// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <vector>

class AActor;
class UClass;
class UObject;

namespace kismet {

UObject* KismetReaches(AActor* actor, UClass* cls, std::vector<UObject*>* events = nullptr);
bool KismetReachesOp(AActor* actor, UClass* eventClass, UObject* target);

UObject* UseTakesEverybody(AActor* actor);

UObject* HackUseReaction(AActor* actor);

bool ReachCommand(std::string const& arg);

}
