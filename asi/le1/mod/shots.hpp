// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

class AActor;
struct FVector;

namespace shots {

bool Install();
void NewWorld();
void FrameStart();
void Uninstall();

void Aimed(AActor* weapon, FVector const& start, FVector const& from, AActor* target, FVector const& point, bool answered);
void OwnAim(AActor* weapon, AActor* target, FVector const& point);
bool LastHit(AActor* weapon, AActor** actor, float rel[3], FVector* world);
void FireEdge(AActor* weapon, uint32_t id, uint32_t burst, bool on);
void CopyEdge(AActor* weapon, uint32_t id, uint32_t burst);
bool Baseline();
void Command(std::string const& arg);
void LogStats();

}
