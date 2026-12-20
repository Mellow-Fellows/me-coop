// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "common/protocol.hpp"

class AActor;
class ABioPawn;
class APawn;
class UBioActiveGrenade;
class UObject;
struct FFrame;

namespace grenades {

bool Install();
void Uninstall();

void BeforeStart(UBioActiveGrenade* active);
void AfterStart(UBioActiveGrenade* active, bool started);
void AfterEnd(UBioActiveGrenade* active, bool ended);
bool ShownThrowEnding(ABioPawn* thrower);

bool Target(UObject* active, float* point, float distance);

void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);

void OnEdge(mecoop::proto::GrenadeStart const& m);
void OnEdge(mecoop::proto::GrenadeLaunch const& m);
void OnEdge(mecoop::proto::GrenadeStick const& m);
void OnEdge(mecoop::proto::GrenadeExplode const& m);
void OnEdge(mecoop::proto::GrenadeEnd const& m);

void OnPartnerEdge(mecoop::proto::GrenadeStart const& m);
void OnPartnerEdge(mecoop::proto::GrenadeLaunch const& m);
void OnPartnerEdge(mecoop::proto::GrenadeStick const& m);
void OnPartnerEdge(mecoop::proto::GrenadeExplode const& m);
void OnPartnerEdge(mecoop::proto::GrenadeEnd const& m);
void OnAnswer(mecoop::proto::GrenadeAnswer const& m);

void BeforeRelease(APawn* companion);
bool OurEntry(char const* entry);
void OurThrow(char const* entry);
void OurOrder();
void OtherOrder();
void AfterOurOrder(APawn* companion);
void OrdersApplied();
bool OurLauncherDamage(APawn* companion, UObject* damage);
bool SelfHitsSent();
bool IsShownFrisbee(AActor const* actor);
bool ShownFrisbeeHitsOff();

void FrameStart(bool loading);
void OnLoadGame();
void OnLoadGameReturn(int result);
void OnMapLoadEntry();

void Command(std::string const& arg);

}
