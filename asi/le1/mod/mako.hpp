// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>
#include <vector>

#include "LESDK/Headers.hpp"

namespace mecoop::proto {
struct CarAim;
struct ShotAim;
struct CarFire;
struct CarDrive;
struct CarUse;
struct CarUseAnswer;
}

namespace mako {

bool Install();
void Uninstall();
void EnterOpActivated(USequenceOp* op, void (*activated)(USequenceOp* op));
bool SeatedByGame(APawn* car);
void OnHostSeat(uint32_t kind, uint32_t value, UObject* car, std::vector<float> const& places, uint32_t gap);
void OnScriptReturn(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);

enum class Role : uint8_t { None, Driver, Gunner, Rider };
Role OurRole();
int GunnerSlot();
void OnHostSeats(uint8_t value, uint32_t carId, uint32_t gap);
int DriverSlot();
std::wstring DriverName();
std::wstring GunnerName();
APawn* OurCar();
void FrameStart();
void OnScriptCall(UObject* self, FFrame* stack);
void OnPartnerAim(mecoop::proto::CarAim const& m);
bool PartnerShot(APawn* shooter, AActor* weapon, mecoop::proto::ShotAim* out);
void OnPartnerFire(mecoop::proto::CarFire const& m);
void OnPartnerUse(mecoop::proto::CarUse const& m, int slot);
void OnUseAnswer(mecoop::proto::CarUseAnswer const& m);
void OnMapLoadEntry();

void OnPartnerDrive(mecoop::proto::CarDrive const& m);
void Command(std::string const& arg);

}
