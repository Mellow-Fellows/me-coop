// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "playeraim.hpp"

#include <string>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "companion_input.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"

using namespace mecoop;

namespace playeraim {
namespace {

UFunction* g_onWeaponFired = nullptr;
ObjRef<ABioPawn> g_holder;
ObjRef<ASFXInventoryManager> g_ours;
ObjRef<AInventoryManager> g_plain;
std::string g_holderName;
unsigned g_fired = 0, g_shakes = 0;
unsigned g_fireLines = 0;
ObjRef<ABioPawn> g_warnedWithout, g_warnedAstray;

std::string Name(UObject* o) {
    return o ? kismet::PathOf(o) : std::string("None");
}

template <class F>
void ForEachWeapon(ABioPawn* p, F f) {
    UBioPawnBehavior* const b = p->m_oBehavior;
    UBioEquipment* const e = b ? b->m_oEquipment : nullptr;
    for (int slot = 0; e && slot < 4; ++slot)
        if (e->m_QuickSlotArray[slot]) f(static_cast<AInventory*>(e->m_QuickSlotArray[slot]));
    if (p->Weapon) f(static_cast<AInventory*>(p->Weapon));
}

struct Moved {
    unsigned chain = 0, links = 0;
};
Moved MoveInventory(ABioPawn* p, AInventoryManager* from, AInventoryManager* to) {
    Moved m;
    to->InventoryChain = from->InventoryChain;
    from->InventoryChain = nullptr;
    for (AInventory* i = to->InventoryChain; i && m.chain < 64; i = i->Inventory, ++m.chain)
        if (i->InvManager == from) i->InvManager = to, ++m.links;
    ForEachWeapon(p, [&](AInventory* w) {
        if (w->InvManager == from) w->InvManager = to, ++m.links;
    });
    return m;
}

void GiveBack(char const* why) {
    ABioPawn* const p = g_holder.Get();
    ASFXInventoryManager* const ours = g_ours.Get();
    AInventoryManager* const plain = g_plain.Get();
    if (p && ours && plain && p->InvManager == ours) {
        Moved const m = MoveInventory(p, ours, plain);
        p->InvManager = plain;
        AWeapon* const weapon = p->Weapon;
        ours->Instigator = p;
        AActor_execDestroy_Parms destroy;
        CallFunction(ours, L"Destroy", &destroy, true);
        bool const weaponPutBack = p->Weapon != weapon;
        p->Weapon = weapon;
        counters::Add("aim: the player's inventory manager given back", Name(p));
        Log("aim: %s's own %s given back (%s): ours destroyed %d, chain %u, links %u, weapon %s%s", Name(p).c_str(), Name(plain).c_str(), why,
            destroy.ReturnValue ? 1 : 0, m.chain, m.links, Name(weapon).c_str(), weaponPutBack ? " (put back after our manager's discard)" : "");
    } else if (g_holder.Kept()) {
        Log("aim: %s's manager left as the game left it (%s): holder %s, its manager %s, ours %s, its own %s", g_holderName.c_str(), why, p ? "here" : "gone",
            p ? Name(p->InvManager).c_str() : "-", ours ? "here" : "gone", plain ? "here" : "gone");
    }
    g_holder = nullptr, g_ours = nullptr, g_plain = nullptr, g_holderName.clear();
}

}

bool Install() {
    if (!g_onWeaponFired) g_onWeaponFired = static_cast<UFunction*>(EngineFindObject("SFXGame.BioPawn.OnWeaponFired"));
    return g_onWeaponFired != nullptr;
}

void Uninstall() {
    GiveBack("the module's unload");
}

void Take(APawn* pawn) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || pawn->IsA(ASFXPawn_Player::StaticClass())) return;
    auto* const p = static_cast<ABioPawn*>(pawn);
    if (g_holder.Is(p) && g_ours.Get() && p->InvManager == g_ours.Raw()) return;
    if (g_holder.Kept()) GiveBack("another companion taken");
    AInventoryManager* const plain = p->InvManager;
    if (!plain || plain->IsA(ASFXInventoryManager::StaticClass())) {
        Log("aim: WARNING %s's inventory manager is %s: not taken", Name(p).c_str(), Name(plain).c_str());
        return;
    }
    AActor_execSpawn_Parms spawn;
    spawn.SpawnClass = ASFXInventoryManager::StaticClass();
    spawn.SpawnOwner = p;
    spawn.SpawnLocation = p->Location;
    spawn.SpawnRotation = p->Rotation;
    spawn.bNoCollisionFail = 1;
    CallFunction(p, L"Spawn", &spawn, true);
    if (!spawn.ReturnValue || !spawn.ReturnValue->IsA(ASFXInventoryManager::StaticClass())) {
        Log("aim: WARNING Spawn(SFXInventoryManager) for %s gave %s: player 2 aims without the accuracy, the circle and the kickback", Name(p).c_str(),
            Name(spawn.ReturnValue).c_str());
        return;
    }
    auto* const ours = static_cast<ASFXInventoryManager*>(spawn.ReturnValue);
    AInventoryManager_execSetupFor_Parms setup;
    setup.P = p;
    CallFunction(ours, L"SetupFor", &setup, true);
    Moved const m = MoveInventory(p, plain, ours);
    p->InvManager = ours;
    g_holder = p, g_ours = ours, g_plain = plain, g_holderName = Name(p);
    counters::Add("aim: the player's inventory manager given to our companion", Name(p));
    Log("aim: %s given to %s in place of its own %s: instigator %s, chain %u, links %u, pending fire slots %u", Name(ours).c_str(), Name(p).c_str(),
        Name(plain).c_str(), Name(ours->Instigator).c_str(), m.chain, m.links, plain->PendingFire.Count());
}

void BeforeRelease(APawn* companion) {
    if (!g_holder.Kept()) return;
    if (companion && !g_holder.Is(companion))
        Log("aim: WARNING the release names %s, our manager is on %s: given back from its holder", Name(companion).c_str(), g_holderName.c_str());
    GiveBack("the release");
}

void OnProcessEvent(UObject* self, UFunction* function, void* parms) {
    if (!g_onWeaponFired || function != g_onWeaponFired || !self || !parms || !g_holder.Is(self)) return;
    auto* const p = static_cast<ABioPawn*>(self);
    APlayerController* const pc = LocalPlayerController();
    ASFXInventoryManager* const ours = g_ours.Get();
    ABioWeaponRanged* const weapon = static_cast<ABioPawn_eventOnWeaponFired_Parms*>(parms)->InWeapon;
    if (!pc || pc->Pawn != p || !ours || p->InvManager != ours || !weapon || !weapon->Stats) return;
    USFXWeaponStatsBase* const stats = weapon->Stats;
    ours->bWeaponFired = 1;
    ABioWeaponRanged_execGetRecoil_Parms recoil;
    CallFunction(weapon, L"GetRecoil", &recoil, true);
    ASFXInventoryManager_execSetWeaponRecoil_Parms set;
    set.PitchRecoil = recoil.ReturnValue * 182.044449f;
    CallFunction(ours, L"SetWeaponRecoil", &set, true);
    USFXCameraShakeBase* shake = nullptr;
    bool const viaPlayer = p->Controller && p->Controller->IsA(ABioPlayerController::StaticClass());
    if (viaPlayer) {
        auto* const bpc = static_cast<ABioPlayerController*>(p->Controller);
        APlayerController_eventClientPlayForceFeedbackWaveform_Parms rumble;
        rumble.FFWaveform = stats->WeaponFireRumble;
        CallFunction(bpc, L"ClientPlayForceFeedbackWaveform", &rumble, true);
        shake = weapon->bIsZoomed ? stats->TightAimFiringShake : stats->FiringShake;
        if (shake && bpc->PlayerCamera && bpc->PlayerCamera->IsA(ASFXPlayerCamera::StaticClass())) {
            ASFXPlayerCamera_execAddScreenShake_Parms add;
            add.Shake = shake->TheShake;
            CallFunction(bpc->PlayerCamera, L"AddScreenShake", &add, true);
            ++g_shakes;
        } else {
            shake = nullptr;
        }
    }
    ++g_fired;
    counters::Add("aim: the player's shot feedback at our companion's OnWeaponFired", {}, "recoil %.3f, zoomed %d, shake %s", recoil.ReturnValue,
                  weapon->bIsZoomed ? 1 : 0, shake ? Name(shake).c_str() : "none");
    if (g_fireLines++ < 5)
        Log("aim: the player's shot feedback at %s's OnWeaponFired (%s): recoil %.3f, zoomed %d, rumble %s, shake %s, total recoil %d/%d", Name(p).c_str(),
            Name(weapon).c_str(), recoil.ReturnValue, weapon->bIsZoomed ? 1 : 0, viaPlayer ? "played" : "no player controller",
            shake ? Name(shake).c_str() : "none", ours->TotalRecoil.Pitch, ours->TotalRecoil.Yaw);
}

void FrameStart() {
    APlayerController* const pc = LocalPlayerController();
    ABioPawn* const want = pc ? companion_input::PossessedCompanion(pc) : nullptr;
    ABioPawn* const held = g_holder.Get();
    bool const carries = want && g_holder.Is(want) && g_ours.Get() && want->InvManager == g_ours.Raw();
    ABioPawn* const without = want && !carries ? want : nullptr;
    if (without && !g_warnedWithout.Is(without)) {
        counters::Add("aim: our companion without the player's inventory manager", Name(without));
        Log("aim: WARNING our controller possesses %s without the player's inventory manager (its manager %s): it aims as a companion",
            Name(without).c_str(), Name(without->InvManager).c_str());
    }
    g_warnedWithout = without;
    ABioPawn* const astray = held && held != want ? held : nullptr;
    if (astray && !g_warnedAstray.Is(astray)) {
        counters::Add("aim: the player's inventory manager on a companion we don't possess", Name(astray));
        Log("aim: WARNING %s carries the player's inventory manager without our controller (its controller %s): left to the next take or release",
            Name(astray).c_str(), Name(astray->Controller).c_str());
    }
    g_warnedAstray = astray;
}

void Command(std::string const& arg) {
    if (arg != "status") return Log("usage: aim status");
    APlayerController* const pc = LocalPlayerController();
    APawn* const pawn = pc ? pc->Pawn : nullptr;
    AInventoryManager* const m = pawn ? pawn->InvManager : nullptr;
    ASFXInventoryManager* const sfx = m && m->IsA(ASFXInventoryManager::StaticClass()) ? static_cast<ASFXInventoryManager*>(m) : nullptr;
    auto* const weapon = pawn && pawn->Weapon && pawn->Weapon->IsA(ABioWeaponRanged::StaticClass()) ? static_cast<ABioWeaponRanged*>(pawn->Weapon) : nullptr;
    ACamera* const camera = pc ? pc->PlayerCamera : nullptr;
    auto* const shakeMod = camera && camera->IsA(ASFXPlayerCamera::StaticClass()) ? static_cast<ASFXPlayerCamera*>(camera)->ScreenShakeModifier : nullptr;
    Log("aim: status: pawn %s, manager %s (%s, ours %d), accuracy %.4f, fire penalty %.4f, total recoil %d/%d, recoil offset %d/%d, shakes %d, "
        "weapon %s (stats %s, zoomed %d), shots fed %u, shakes added %u",
        Name(pawn).c_str(), Name(m).c_str(), m && m->Class && m->Class->Name.GetName() ? m->Class->Name.GetName() : "-", g_ours.Is(m) ? 1 : 0, sfx ? sfx->Accuracy : -1.0f,
        sfx ? sfx->AccMod_WeaponFired : -1.0f, sfx ? sfx->TotalRecoil.Pitch : 0, sfx ? sfx->TotalRecoil.Yaw : 0, sfx ? sfx->WeaponRecoilOffset.Pitch : 0,
        sfx ? sfx->WeaponRecoilOffset.Yaw : 0, shakeMod ? static_cast<int>(shakeMod->Shakes.Count()) : -1, Name(weapon).c_str(),
        weapon && weapon->Stats ? "yes" : "no", weapon && weapon->bIsZoomed ? 1 : 0, g_fired, g_shakes);
}

}
