// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"

class ABioPawn;
class APawn;
class UBioActivePower;
class UBioPower;
class UObject;
struct FFrame;

namespace medigel {

bool Install();
void Uninstall();

bool NotedRelease(UBioActivePower* active);
void Released(UBioActivePower* active, UBioPower* power);
void FrameStart();
void OnLoadGame();
void OnLoadGameReturn(int result);
void OnMapLoadEntry();

void OnOrderPower(FFrame* stack);
void OnOrderGrenade(FFrame* stack);
void OrderHealNow(APawn* companion);
void OnHolster(APawn* companion);

enum class HealStart { Wait, Refuse, Go };
bool IsHostHeal(std::string const& power);
HealStart HostBeforeStart(ABioPawn* copy, int slot, uint32_t key, UBioPower** power, int* index, mecoop::proto::CastRefusal* why);
void HostStarted(uint32_t key, uint32_t casterId, UBioActivePower* active);
void HostStartRefused(uint32_t key);
HealStart ShownBeforeStart(ABioPawn* puppet, uint32_t key, UBioPower** power, int* index);
void ShownStarted(uint32_t key, UBioActivePower* active);
void ShownStartRefused(uint32_t key);
void OurHealRefused(mecoop::proto::CastRefusal why, float cooldown);

bool BorrowedOn(APawn* pawn);
bool LookBorrows(UBioPower const* power);

bool HostHealCooldown(float* remaining, float* total);
void OnHostHealCooldown(float remaining, float total);
UBioPower* DisplayHealPower();
UBioPower* ShepardHealPowerNow();

void OnScriptReturn(UObject* self, FFrame* stack);

void Command(std::string const& arg);

}
