// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "companion_input.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/session/names.hpp"
#include "core/base/reflect.hpp"
#include "core/ui/biosf.hpp"
#include "grenades.hpp"
#include "core/lockstep/lockstep.hpp"
#include "medigel.hpp"
#include "text.hpp"
#include "notice.hpp"
#include "net.hpp"

using namespace mecoop;

namespace companion_input {

namespace {

bool g_enabled = true;

struct Functions {
    bool resolved = false;
    UFunction* fireWeapon = nullptr;
    UFunction* enterPowerWheel = nullptr;
    UFunction* enterCommandMenu = nullptr;
    UFunction* tryUseMappedPower = nullptr;
    UFunction* useAbility = nullptr;
    UFunction* tryMelee = nullptr;
    UFunction* tryHolster = nullptr;
    UFunction* useFirstAid = nullptr;
    UFunction* useGrenade = nullptr;
    UFunction* enterWeaponWheel = nullptr;
    UFunction* trySwapWeapon = nullptr;
    UFunction* tightAim = nullptr;
};
Functions g_fn;

UFunction* Function(char const* path) {
    UObject* o = EngineFindObject(path);
    return o && o->IsA(UFunction::StaticClass()) ? static_cast<UFunction*>(o) : nullptr;
}

bool Resolve() {
    static bool tried = false;
    if (g_fn.resolved || tried) return g_fn.resolved;
    if (!EngineReady()) return false;
    tried = true;
    g_fn.fireWeapon = Function("SFXGame.SFXGameModeBase.FireWeapon");
    g_fn.enterPowerWheel = Function("SFXGame.SFXGameModeDefault.EnterPowerWheel");
    g_fn.enterCommandMenu = Function("SFXGame.SFXGameModeDefault.EnterCommandMenu");
    g_fn.tryUseMappedPower = Function("SFXGame.SFXGameModeDefault.TryUseMappedPower");
    g_fn.useAbility = Function("SFXGame.SFXGameModeDefault.UseAbility");
    g_fn.tryMelee = Function("SFXGame.SFXGameModeDefault.TryMelee");
    g_fn.tryHolster = Function("SFXGame.SFXGameModeDefault.TryHolster");
    g_fn.useFirstAid = Function("SFXGame.SFXGameModeDefault.UseFirstAid");
    g_fn.useGrenade = Function("SFXGame.SFXGameModeDefault.UseGrenade");
    g_fn.enterWeaponWheel = Function("SFXGame.SFXGameModeDefault.EnterWeaponWheel");
    g_fn.trySwapWeapon = Function("SFXGame.SFXGameModeDefault.TrySwapWeapon");
    g_fn.tightAim = Function("SFXGame.SFXGameModeDefault.TightAim");
    g_fn.resolved = g_fn.fireWeapon && g_fn.enterPowerWheel && g_fn.enterCommandMenu && g_fn.tryUseMappedPower &&
                    g_fn.useAbility && g_fn.tryMelee && g_fn.tryHolster && g_fn.useFirstAid && g_fn.useGrenade &&
                    g_fn.enterWeaponWheel && g_fn.trySwapWeapon && g_fn.tightAim;
    if (g_fn.resolved) Log("companion_input: functions resolved");
    return g_fn.resolved;
}

bool CallBool(UObject* object, wchar_t const* name) {
    UFunction* fn = FindCallable(object, name);
    if (!fn) return false;
    alignas(16) unsigned char parms[32] = {};
    object->ProcessEvent(fn, parms, nullptr);
    unsigned long result;
    memcpy(&result, parms, sizeof result);
    return result != 0;
}

bool UsingPower(ABioPawn* pawn) {
    ABioPawn_execIsUsingPower_Parms parms;
    CallFunction(pawn, L"IsUsingPower", &parms, true);
    return parms.ReturnValue != 0;
}

void EnableGameMode(APlayerController* pc, unsigned char mode) {
    auto* manager = static_cast<ABioPlayerController*>(pc)->GameModeManager;
    if (!manager) return;
    alignas(16) unsigned char parms[64] = {};
    auto* p = reinterpret_cast<USFXGameModeManager_eventEnableMode_Parms*>(parms);
    p->Mode = mode;
    CallFunction(manager, L"EnableMode", parms);
}

constexpr int kSlots = 4;
struct Held {
    SFXName who{};
    int current = -1, before = -1;
};
Held g_held;

bool SlotFilled(UBioEquipment* equipment, int slot) {
    return slot >= 0 && slot < kSlots && equipment->m_QuickSlotArray[slot];
}

int SwapSlot(ABioPawn* companion, UBioEquipment* equipment) {
    int const current = equipment->m_eQuickSlotCurrent;
    if (g_held.who == companion->Tag && g_held.before != current && SlotFilled(equipment, g_held.before)) return g_held.before;
    for (int slot = kSlots - 1; slot >= 0; --slot)
        if (slot != current && SlotFilled(equipment, slot)) return slot;
    return -1;
}

}

void SetEnabled(bool enabled) {
    g_enabled = enabled;
}

bool Enabled() {
    return g_enabled;
}

ABioPawn* PossessedCompanion(APlayerController* pc) {
    APawn* pawn = pc ? pc->Pawn : nullptr;
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || pawn->IsA(ASFXPawn_Player::StaticClass())) return nullptr;
    return static_cast<ABioPawn*>(pawn);
}

void DrawWeapon(ABioPawn* pawn) {
    alignas(16) unsigned char parms[32] = {};
    CallFunction(pawn, L"DrawPrimaryWeapon", parms);
}

void OrderPower(APlayerController* pc, ABioPawn* pawn, SFXName power) {
    ABioPlayerController_execSquadOrderUsePower_Parms o;
    o.nmPower = power;
    o.pPawn = pawn;
    CallFunction(pc, L"SquadOrderUsePower", &o, true);
    ABioPlayerController_execApplyTacticalOrders_Parms ap;
    CallFunction(pc, L"ApplyTacticalOrders", &ap, true);
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!g_enabled || !Resolve()) return;
    UStruct* node = stack->Node;
    if (node != g_fn.fireWeapon && node != g_fn.enterPowerWheel && node != g_fn.enterCommandMenu &&
        node != g_fn.tryUseMappedPower && node != g_fn.useAbility && node != g_fn.tryMelee && node != g_fn.tryHolster &&
        node != g_fn.useFirstAid && node != g_fn.useGrenade && node != g_fn.enterWeaponWheel && node != g_fn.trySwapWeapon &&
        node != g_fn.tightAim)
        return;

    auto* pc = self->Outer && self->Outer->IsA(APlayerController::StaticClass())
                   ? static_cast<APlayerController*>(self->Outer)
                   : nullptr;
    ABioPawn* companion = PossessedCompanion(pc);
    if (!companion) return;
    UObject* input = pc->PlayerInput;
    if (!input || !CallBool(input, L"IsCombatEnabled")) return;
    bool inCombatState = CallBool(companion, L"IsInCombatActionState");

    if (node == g_fn.fireWeapon || node == g_fn.tightAim) {
        if (!inCombatState) DrawWeapon(companion);
    } else if (node == g_fn.enterPowerWheel || node == g_fn.enterWeaponWheel || node == g_fn.enterCommandMenu) {
        if (flash::FindPanel("MessageBox")) return;
        if (!inCombatState) return DrawWeapon(companion);
        unsigned char const mode = node == g_fn.enterPowerWheel ? 2 : node == g_fn.enterWeaponWheel ? 3 : 4;
        Log("companion_input: %s for %s", mode == 2 ? "power wheel" : mode == 3 ? "weapon wheel" : "command menu", FullName(companion).c_str());
        EnableGameMode(pc, mode);
    } else if (node == g_fn.trySwapWeapon) {
        UBioPawnBehavior* behavior = companion->m_oBehavior;
        if (!behavior || !behavior->m_oEquipment || !CallBool(behavior, L"IsAbleToInstigate")) return;
        if (CallBool(companion, L"IsSwitchingWeapons") || UsingPower(companion) || CallBool(companion, L"IsThrowingGrenade")) return;
        if (!inCombatState) return DrawWeapon(companion);
        int const slot = SwapSlot(companion, behavior->m_oEquipment);
        Log("companion_input: weapon swap for %s: slot %d to %d (held before: %d)", FullName(companion).c_str(),
            behavior->m_oEquipment->m_eQuickSlotCurrent, slot, g_held.before);
        if (slot < 0) return;
        USFXGameModeDefault_execSwitchToWeapon_Parms to;
        to.Slot = static_cast<unsigned char>(slot);
        CallFunction(self, L"SwitchToWeapon", &to, true);
    } else if (node == g_fn.tryUseMappedPower) {
        return;
    } else if (node == g_fn.tryMelee) {
        auto* bpc = static_cast<ABioPlayerController*>(pc);
        if (CallBool(companion, L"IsSwitchingWeapons") || UsingPower(companion) ||
            CallBool(companion, L"IsThrowingGrenade") || bpc->bStorming)
            return;
        if (!inCombatState) return DrawWeapon(companion);
        UObject* behavior = companion->m_oBehavior;
        UObject* shootClass = UBioActiveShoot::StaticClass();
        if (behavior && shootClass) {
            alignas(16) unsigned char parms[32] = {};
            *reinterpret_cast<UObject**>(parms) = shootClass;
            CallFunction(behavior, L"ReleaseActiveByClass", parms);
        }
        UObject* owner = nullptr;
        UProperty* slot = nullptr;
        std::string error;
        bool pistol = ResolvePath(behavior, "m_oEquipment.m_eQuickSlotCurrent", &owner, &slot, &error) &&
                      FormatValue(owner, slot) == "0";
        Log("companion_input: melee (%s) through the order path", pistol ? "Pistol_Whip" : "Rifle_Butt");
        OrderPower(pc, companion, SFXName(pistol ? "Pistol_Whip" : "Rifle_Butt", 0));
    } else if (node == g_fn.tryHolster) {
        if (!inCombatState) return DrawWeapon(companion);
        if (CallBool(companion, L"IsSwitchingWeapons") || CallBool(companion, L"IsInAnimatedTransition")) return;
        medigel::OnHolster(companion);
        UBioPawnBehavior* behavior = companion->m_oBehavior;
        if (!behavior) return;
        UBioActive* modal = behavior->m_oCurrentModalActive;
        bool const power = modal && modal->IsA(UBioActivePower::StaticClass());
        if (power) {
            UBioActivePower_execCancelPower_Parms cancel;
            cancel.bOnlyCancelIfCasting = 1;
            CallFunction(modal, L"CancelPower", &cancel);
        }
        bool away = true;
        if (power || CallBool(companion, L"IsFiring")) {
            UBioActorBehavior_execReleaseActive_Parms release;
            CallFunction(behavior, L"ReleaseActive", &release);
            away = release.ReturnValue != 0;
        } else if (modal && modal->IsA(UBioActiveGrenade::StaticClass())) {
            UBioPawnBehavior_execCancelActive_Parms cancel;
            CallFunction(behavior, L"CancelActive", &cancel);
            away = cancel.ReturnValue != nullptr;
        }
        if (!away) return;
        UBioEpicPawnBehavior_execSetActionState_Parms state;
        state.eState = 0;
        CallFunction(behavior, L"SetActionState", &state);
        Log("companion_input: holster for %s", FullName(companion).c_str());
    } else if (node == g_fn.useFirstAid) {
        if (!inCombatState) return DrawWeapon(companion);
        medigel::OrderHealNow(companion);
    } else if (node == g_fn.useGrenade) {
        if (static_cast<ABioPlayerController*>(pc)->bStorming) return;
        grenades::OurThrow("G");
    } else if (node == g_fn.useAbility && inCombatState) {
        int ability = 0;
        memcpy(&ability, stack->Locals, sizeof ability);
        Log("companion_input: UseAbility(%d) as %s (handled by the game's doHotKey)", ability, FullName(companion).c_str());
    }
}

namespace {

constexpr char const* kWatchedExecs[] = {
    "SFXGame.SFXGameModeBase.FireWeapon",           "SFXGame.SFXGameModeDefault.UseAbility",
    "SFXGame.SFXGameModeDefault.EnterCommandMenu",  "SFXGame.SFXGameModeDefault.EnterWeaponWheel",
    "SFXGame.SFXGameModeDefault.EnterPowerWheel",   "SFXGame.SFXGameModeDefault.TryUseMappedPower",
    "SFXGame.SFXGameModeDefault.UseGrenade",        "SFXGame.SFXGameModeDefault.UseFirstAid",
    "SFXGame.SFXGameModeDefault.TryHolster",        "SFXGame.SFXGameModeDefault.ToggleCrouch",
    "SFXGame.SFXGameModeDefault.SwitchToWeapon",    "SFXGame.SFXGameModeDefault.TrySwapWeapon",
    "SFXGame.SFXGameModeDefault.PrevWeapon",        "SFXGame.SFXGameModeDefault.NextWeapon",
    "SFXGame.SFXGameModeDefault.TryMelee",          "SFXGame.SFXGameModeDefault.TightAim",
    "SFXGame.SFXGameModeDefault.TryExitCover",      "SFXGame.SFXGameModeDefault.TryFallOrClimb",
    "SFXGame.SFXGameModeBase.SquadCommand_Move1",   "SFXGame.SFXGameModeBase.SquadCommand_Move2",
    "SFXGame.SFXGameModeBase.SquadCommand_Follow",  "SFXGame.SFXGameModeBase.SquadCommand_Attack",
};
constexpr size_t kWatched = sizeof(kWatchedExecs) / sizeof(kWatchedExecs[0]);
UStruct* g_watched[kWatched] = {};
unsigned g_answered[kWatched] = {};
unsigned g_drawn = 0;
unsigned g_lines[kWatched] = {};
unsigned g_drawLines = 0;
unsigned g_orderLines = 0;
UStruct* g_tryFallOrClimb = nullptr;

int WatchedIndex(UStruct* node) {
    for (size_t i = 0; i < kWatched; ++i)
        if (g_watched[i] && g_watched[i] == node) return static_cast<int>(i);
    return -1;
}

bool IsSquadCommand(int watched) {
    return std::strncmp(kWatchedExecs[watched], "SFXGame.SFXGameModeBase.SquadCommand_", 37) == 0;
}

}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!g_enabled || !Resolve()) return false;
    int const watched = WatchedIndex(stack->Node);
    if (watched < 0) return false;
    auto* pc = self->Outer && self->Outer->IsA(APlayerController::StaticClass()) ? static_cast<APlayerController*>(self->Outer) : nullptr;
    if (!pc) return false;
    if (net::InHostsWorld() && pc->Pawn && pc->Pawn->IsA(ASFXPawn_Player::StaticClass())) {
        ++g_answered[watched];
        if (stack->Node == g_tryFallOrClimb && result) *static_cast<uint32_t*>(result) = 0;
        if (g_lines[watched]++ < 3)
            Log("companion_input: %s answered without its body: player 2 only watches (the puppet is the host's Shepard)",
                kWatchedExecs[watched]);
        return true;
    }
    ABioPawn* companion = PossessedCompanion(pc);
    UObject* input = pc->PlayerInput;
    if (IsSquadCommand(watched) && net::InHostsWorld() && net::PlayingOurCompanion() && input && CallBool(input, L"IsCombatEnabled")) {
        ++g_answered[watched];
        if (g_orderLines++ < 5)
            Log("companion_input: %s answered without its body: player 2 plays %s, the host commands the squad", kWatchedExecs[watched],
                FullName(companion).c_str());
        notice::Answer(text::W(text::Id::CantGiveOrders), text::W(text::Id::OnlyHostGivesOrders, {names::Host()}), notice::kShortMs);
        return true;
    }
    if (stack->Node != g_fn.useAbility) return false;
    if (!companion || !input || !CallBool(input, L"IsCombatEnabled") || CallBool(companion, L"IsInCombatActionState")) return false;
    DrawWeapon(companion);
    ++g_drawn;
    if (g_drawLines++ < 5) Log("companion_input: UseAbility out of combat on %s: the draw, not the cast", FullName(companion).c_str());
    return true;
}

void FrameStart() {
    ABioPawn* companion = PossessedCompanion(LocalPlayerController());
    UBioEquipment* equipment = companion && companion->m_oBehavior ? companion->m_oBehavior->m_oEquipment : nullptr;
    if (!equipment || !SlotFilled(equipment, equipment->m_eQuickSlotCurrent)) return;
    int const current = equipment->m_eQuickSlotCurrent;
    if (!(g_held.who == companion->Tag)) {
        g_held = {companion->Tag, current, -1};
    } else if (current != g_held.current) {
        g_held.before = g_held.current;
        g_held.current = current;
    }
}

void AnsweredCommand() {
    for (size_t i = 0; i < kWatched; ++i)
        if (g_answered[i]) Log("companion_input: answered %s %u", kWatchedExecs[i], g_answered[i]);
    Log("companion_input: answered: %u drawn on our companion; %zu execs watched (%zu found)", g_drawn, kWatched,
        static_cast<size_t>(std::count_if(std::begin(g_watched), std::end(g_watched), [](UStruct* f) { return f != nullptr; })));
}

bool Install() {
    bool found = true;
    for (size_t i = 0; i < kWatched; ++i) {
        g_watched[i] = static_cast<UStruct*>(EngineFindObject(kWatchedExecs[i]));
        if (!g_watched[i]) found = false, Log("companion_input: WARNING %s not found", kWatchedExecs[i]);
    }
    g_tryFallOrClimb = static_cast<UStruct*>(EngineFindObject("SFXGame.SFXGameModeDefault.TryFallOrClimb"));
    return Resolve() && found;
}

}
