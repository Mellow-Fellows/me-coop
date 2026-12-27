// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/game.hpp"

#include <string_view>

#include "LESDK/Headers.hpp"

namespace storygame {

StepKind StepKindOf(UObject* o, StepKind engine) {
    if (o->IsA(UBioSeqAct_Delay::StaticClass())) return StepKind::World;
    if (o->IsA(UBioSeqAct_DUITimer::StaticClass())) return StepKind::ClockOnly;
    return engine == StepKind::Undecided ? StepKind::World : engine;
}

namespace {
UClass* (*const kHostsEndClasses[])() = {
    &USeqCond_IsAlive::StaticClass,
    &UBioSeqCond_InCombat::StaticClass,
    &UBioSeqCond_IsDriving::StaticClass,
    &UBioSeqCond_CheckChunkStatus::StaticClass,
    &UBioSeqAct_CheckIfInVolume::StaticClass,
    &UBioSeqAct_IsVehicle::StaticClass,
    &UBioSeqAct_IsAbilityEnabled::StaticClass,
    &USFXSeqAct_IsSquadInactive::StaticClass,
    &UBioSeqAct_AreChunksInstalled::StaticClass,
    &UBioSeqAct_GetPropertyPawn::StaticClass,
    &UBioSeqAct_GetPropertyArtPlaceable::StaticClass,
    &UBioSeqAct_GetPropertyVehicle::StaticClass,
    &UBioSeqAct_GetNearestObject::StaticClass,
    &UBioSeqAct_SetSuperMode::StaticClass,
    &UBioSeqAct_SetSuperModeWithWeapon::StaticClass,
    &UBioSeqAct_LockTarget::StaticClass,
    &UBioSeqAct_UnLockTarget::StaticClass,
    &UBioSeqAct_SetWeapon::StaticClass,
    &UBioSeqAct_HideAllWeapons::StaticClass,
    &UBioSeqAct_SetExploreCameraRotation::StaticClass,
    &UBioSeqAct_NonCombatArea::StaticClass,
    &UBioSeqAct_AddSquadToPerception::StaticClass,
    &UBioSeqAct_ClearSavedMap::StaticClass,
    &UBioSeqAct_GrantBonusTalent::StaticClass,
    &UBioSeqAct_IncreaseTalentMaxRank::StaticClass,
    &UBioSeqAct_LootHenchman::StaticClass,
    &UBioSeqAct_GetSquadInfo::StaticClass,
    &UBioSeqAct_GetUseCase::StaticClass,
    &USeqAct_GetDistance::StaticClass,
    &USeqAct_GetLocationAndRotation::StaticClass,
    &USeqAct_GetVelocity::StaticClass,
    &UBioSeqAct_DoActionInVolume::StaticClass,
    &UBioSeqAct_DoActionInRadius::StaticClass,
    &USFXSeqAct_FindTerrainHeight::StaticClass,
    &UBioSeqAct_GetSquad::StaticClass,
    &UBioSeqAct_GetEquippedWeapon::StaticClass,
    &UBioSeqAct_GetTalentRank::StaticClass,
    &UBioSeqAct_PMCheckConditional::StaticClass,
};
bool IsCheckDifficulty(UObject* o) {
    UClass* c = o->Class;
    if (!c || !c->Outer) return false;
    char const* name = c->Name.GetName();
    char const* outer = c->Outer->Name.GetName();
    return name && outer && std::string_view(name) == "BioSeqAct_CheckDifficulty" && std::string_view(outer) == "BIOC_BaseDLC_UNC";
}
}

EndOf EndOfStep(UObject* o) {
    for (auto cls : kHostsEndClasses)
        if (o->IsA(cls())) return EndOf::Host;
    return IsCheckDifficulty(o) ? EndOf::Host : EndOf::Itself;
}

namespace {
struct NamedResult {
    UClass* (*cls)();
    wchar_t const* links[7];
};
NamedResult const kNamedResults[] = {
    {&UBioSeqAct_GetUseCase::StaticClass, {L"Use Case", L"CurrentState", L"State0", L"State1", L"Skill Level", L"New bPlayerOnly", nullptr}},
    {&UBioSeqAct_UseCover::StaticClass, {L"Slot", nullptr}},
};
}

bool IsResultLink(USequenceOp* op, std::wstring_view text) {
    for (NamedResult const& r : kNamedResults) {
        if (!op->IsA(r.cls())) continue;
        for (wchar_t const* name : r.links)
            if (name && text == name) return true;
    }
    return false;
}

bool IsAnimationDraw(uintptr_t rva) {
    return (rva >= 0x2f4be0 && rva < 0x2f4ea7) || (rva >= 0x2f57b0 && rva < 0x2f595b) || rva == 0xc0409e || rva == 0xc199e4;
}

bool IsRandomVariableDraw(uintptr_t rva) {
    return rva == 0x528f5f || rva == 0x528fc1 || rva == 0x528fd6;
}

bool IsDamageStep(UObject* o) {
    static UClass* const aoe = UBioSeqAct_AOECauseDamage::StaticClass();
    static UClass* const bio = UBioSeqAct_CauseDamage::StaticClass();
    static UClass* const engine = USeqAct_CauseDamage::StaticClass();
    return o && (o->IsA(aoe) || o->IsA(bio) || o->IsA(engine));
}

bool IsAiCommandStep(UObject* o) {
    static UClass* const classes[] = {UBioSeqAct_MoveToObject::StaticClass(),      UBioSeqAct_FireWeaponAt::StaticClass(),
                                      UBioSeqAct_UsePowerOn::StaticClass(),        UBioSeqAct_UseCover::StaticClass(),
                                      UBioSeqAct_ThrowGrenadeAt::StaticClass(),    UBioSeqAct_FollowSquadLeader::StaticClass(),
                                      UBioSeqAct_RandomWalk::StaticClass(),        UBioSeqAct_WalkWaypointSet::StaticClass(),
                                      UBioSeqAct_SarenUsePower::StaticClass(),     UBioSeqAct_TempLookAt::StaticClass(),
                                      UBioSeqAct_ResumeWalking::StaticClass()};
    if (!o) return false;
    for (UClass* c : classes)
        if (c && o->IsA(c)) return true;
    return false;
}

namespace {
UFunction* g_barkChance = nullptr;
}

bool FindDrawFunctions() {
    g_barkChance = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.HandleChatterEvent");
    return g_barkChance != nullptr;
}

bool DrawsForItself(UObject* o, UStruct* function) {
    static UClass* const ai = ABioAiController::StaticClass();
    static UClass* const squad = ABioBaseSquad::StaticClass();
    return (o && (o->IsA(ai) || o->IsA(squad))) || (g_barkChance && function == g_barkChance);
}

}
