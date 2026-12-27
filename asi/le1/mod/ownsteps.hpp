// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cstdint>

class AActor;
class APawn;
class UObject;
class USequenceOp;
struct FFrame;

namespace ownsteps {

bool Install();
void NewWorld();
void FrameStart();

bool IsTimedTask(UObject* miniGame);
void HostNoteUse(AActor* placeable, APawn* user, int slot, uint32_t interaction);
void HostKey(int slot, uint32_t interaction, uint8_t button);

bool ScriptOverride(UObject* self, FFrame* stack, void* result);
bool PlaysHere(UObject* miniGame);
void StepStarted(USequenceOp* op);

}
