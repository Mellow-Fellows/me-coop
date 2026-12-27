// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "cover.hpp"

#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "LESDK/Headers.hpp"
#include "common/construct.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/reflect.hpp"
#include "casts.hpp"
#include "companion_input.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "net.hpp"

using namespace mecoop;

namespace cover {
namespace {

UFunction* g_acquired = nullptr;
UObject* g_template = nullptr;
ObjRef<ABioPawn> g_holder;
ObjRef<USFXModule_Cover> g_module;
unsigned g_made = 0;
unsigned long long const g_loaded = GetTickCount64();
unsigned g_lines = 0;

enum Piece : unsigned { kMirror = 1, kModule = 2, kRelease = 4, kApply = 8 };
unsigned g_without = 0;

std::string Name(UObject* o) {
    return o ? kismet::PathOf(o) : std::string("None");
}

void CallPlain(UObject* o, wchar_t const* name) {
    alignas(16) unsigned char parms[128] = {};
    CallFunction(o, name, parms, true);
}

USFXModule_Cover* ModuleOf(ABioPawn* p) {
    for (unsigned i = 0; p && i < p->Modules.Count(); ++i)
        if (USFXModule* m = p->Modules.GetData()[i]; m && m->IsA(USFXModule_Cover::StaticClass())) return static_cast<USFXModule_Cover*>(m);
    return nullptr;
}

void Give(ABioPawn* p) {
    if (USFXModule_Cover* have = ModuleOf(p)) {
        g_holder = p, g_module = have;
        return;
    }
    std::string const name = "MECoopCoverModule_" + std::to_string(g_loaded) + "_" + std::to_string(++g_made);
    UObject* made = ConstructObject(USFXModule_Cover::StaticClass(), p, name, g_template);
    if (!made || !made->IsA(USFXModule_Cover::StaticClass())) {
        if (g_lines++ < 10) Log("cover: WARNING the cover module for %s not made", Name(p).c_str());
        return;
    }
    auto* m = static_cast<USFXModule_Cover*>(made);
    p->Modules.Add(m);
    CallPlain(m, L"PostBeginPlay");
    g_holder = p, g_module = m;
    counters::Add("cover: the module given to our companion", Name(p));
    Log("cover: %s given to %s (modules %u)", Name(m).c_str(), Name(p).c_str(), p->Modules.Count());
}

void TakeBack() {
    ABioPawn* const p = g_holder.Get();
    USFXModule_Cover* const m = g_module.Get();
    if (p && m) {
        CallPlain(m, L"PlayerLeftCover");
        for (unsigned i = 0; i < p->Modules.Count(); ++i)
            if (p->Modules.GetData()[i] == m) {
                p->Modules.Erase(i);
                break;
            }
        counters::Add("cover: the module taken back", Name(p));
        Log("cover: %s taken back from %s (modules %u)", Name(m).c_str(), Name(p).c_str(), p->Modules.Count());
    }
    if (p && (p->bInCover || p->CoverType != 0)) {
        p->bInCover = 1;
        ABioPawn_eventLeaveCover_Parms leave;
        CallFunction(p, L"LeaveCover", &leave, true);
        counters::Add("cover: our released companion out of cover", Name(p));
        Log("cover: %s out of cover at its release (bInCover %d, CoverType %u, radius %.1f)", Name(p).c_str(), p->bInCover ? 1 : 0, p->CoverType,
            p->CylinderComponent ? p->CylinderComponent->CollisionRadius : -1.0f);
    }
    g_holder = nullptr, g_module = nullptr;
}

void Mirror(ABioPawn* p) {
    ABioPawn_execGetDefaultCoverAction_Parms def;
    CallFunction(p, L"GetDefaultCoverAction", &def, true);
    ABioPawn_execSetCoverAction_Parms set;
    set.NewCoverAction = def.ReturnValue;
    CallFunction(p, L"SetCoverAction", &set, true);
    ABioPawn_execCanDoCoverAction_Parms can;
    can.CovAction = 3;
    CallFunction(p, L"CanDoCoverAction", &can, true);
    ABioPawn_execSetCoverLeanBias_Parms bias;
    bias.NewLeanBias = can.ReturnValue ? 1 : 2;
    CallFunction(p, L"SetCoverLeanBias", &bias, true);
    USFXModule_Cover* const m = g_holder.Is(p) ? g_module.Get() : nullptr;
    if (m) CallPlain(m, L"PlayerEnteredCover");
    p->bNotifyCoverAlignment = 1;
    AActor_execSetTimer_Parms timer;
    timer.InRate = 0.5f;
    timer.inTimerFunc = SFXName("NotifyFinishedCoverAlign", 0);
    CallFunction(p, L"SetTimer", &timer, true);
    CallPlain(p, L"ShrinkCollisionForCover");
    CallPlain(p, L"SetAnimatedTransitionPending");
    bool const pc = p->Controller && p->Controller->IsA(ABioPlayerController::StaticClass());
    if (pc) CallPlain(p->Controller, L"OnEnteredCover");
    counters::Add("cover: the mirror ran at our companion's PlayerAcquiredCover", Name(p));
    char const* state = p->Controller ? p->Controller->GetStateName().GetName() : nullptr;
    Log("cover: the mirror at %s's PlayerAcquiredCover: default action %d, lean bias %d, module %s, OnEnteredCover %s (state %s), CoverType %u, radius %.1f",
        Name(p).c_str(), def.ReturnValue, bias.NewLeanBias, m ? "entered" : "none", pc ? "called" : "skipped", state ? state : "?", p->CoverType,
        p->CylinderComponent ? p->CylinderComponent->CollisionRadius : -1.0f);
}

}

bool Install() {
    if (!g_acquired) g_acquired = static_cast<UFunction*>(EngineFindObject("SFXGame.BioPawn.PlayerAcquiredCover"));
    if (!g_template) g_template = EngineFindObject("SFXGame.Default__SFXPawn_Player.CoverMod0");
    if (g_template && !g_template->IsA(USFXModule_Cover::StaticClass())) g_template = nullptr;
    return g_acquired && g_template;
}

bool GiveBackOff() {
    return (g_without & kRelease) != 0;
}

bool CopyApplyOff() {
    return (g_without & kApply) != 0;
}

bool InCoverState(AController* c) {
    if (!c) return false;
    char const* const state = c->GetStateName().GetName();
    return state && (!strcmp(state, "PlayerInCover") || !strcmp(state, "PlayerInAimBack"));
}

void BeforeRelease(APawn* companion) {
    if (GiveBackOff()) return;
    if (!companion || !companion->IsA(ABioPawn::StaticClass())) return;
    auto* const p = static_cast<ABioPawn*>(companion);
    APlayerController* const pc = LocalPlayerController();
    bool const ours = pc && pc->Pawn == p;
    bool const in = p->bInCover || p->CoverType != 0, inState = ours && InCoverState(pc);
    UBioPawnBehavior* const b = p->m_oBehavior;
    UObject* const active = b ? b->m_oCurrentModalActive : nullptr;
    if (in && active) {
        if (active->IsA(UBioActiveGrenade::StaticClass())) {
            counters::Add("cover: our companion's throw at its release in cover, left to its end", Name(p));
            Log("cover: our companion %s throws from cover at its release: left to its own end (its lean request off: grenades)", Name(p).c_str());
        } else {
            casts::EndModalActive(p, "our companion's release in cover");
            counters::Add("cover: our companion's active in cover ended before its release", Name(p));
            Log("cover: %s's %s in cover ended before its release (lean requests %d)", Name(p).c_str(), Name(active).c_str(), p->nCoverLeanRequests);
        }
    }
    char const* const was = inState ? pc->GetStateName().GetName() : nullptr;
    std::string const wasName = was ? was : "none";
    if (inState) {
        UObject_execGotoState_Parms go;
        go.NewState = SFXName("PlayerWalking", 0);
        CallFunction(pc, L"GotoState", &go, true);
    }
    if (g_holder.Is(p)) TakeBack();
    else if (in) g_holder = p, TakeBack();
    bool const small = p->CylinderComponent && p->CylinderComponent->CollisionRadius == p->CoverCollisionRadius;
    if (in || inState || p->bIsCrouched || small) {
        net::CoverStandUp(p);
        char const* const now = pc ? pc->GetStateName().GetName() : nullptr;
        counters::Add("cover: our companion out of cover before its release", Name(p));
        Log("cover: %s out of cover before its release, still ours (controller %s -> %s; bInCover %d, CoverType %u, crouched %d, radius %.1f)",
            Name(p).c_str(), wasName.c_str(), now ? now : "?", p->bInCover ? 1 : 0, p->CoverType, p->bIsCrouched ? 1 : 0,
            p->CylinderComponent ? p->CylinderComponent->CollisionRadius : -1.0f);
    }
}

void Uninstall() {
    TakeBack();
}

void OnProcessEvent(UObject* self, UFunction* function) {
    if (!g_acquired || function != g_acquired || !self || (g_without & kMirror)) return;
    if (self->IsA(ASFXPawn_Player::StaticClass()) || !net::PlayingOurCompanion()) return;
    APlayerController* const pc = LocalPlayerController();
    if (!pc || self != pc->Pawn) return;
    Mirror(static_cast<ABioPawn*>(self));
}

void FrameStart() {
    ABioPawn* want = nullptr;
    if (!(g_without & kModule) && net::PlayingOurCompanion())
        if (APlayerController* pc = LocalPlayerController()) want = companion_input::PossessedCompanion(pc);
    if (want && g_holder.Is(want) && g_module.Get()) return;
    if (ABioPawn* const held = g_holder.Held(); held && held != want && (held->bInCover || held->CoverType != 0) && !net::PawnIsDead(held)) {
        counters::Add("cover: a released companion still in cover at the frame start", Name(held));
        Log("cover: WARNING %s left our controller in cover without our release's step: out of cover now, under %s", Name(held).c_str(),
            Name(held->Controller).c_str());
        net::Diverged("player 2's companion left our controller in cover outside the release (cover)");
    }
    if (g_holder.Kept()) TakeBack();
    if (want) Give(want);
}

void Command(std::string const& arg) {
    if (arg == "status") {
        ABioPawn* const p = g_holder.Get();
        USFXModule_Cover* const m = g_module.Get();
        return Log("cover: status: holder %s, module %s (enabled %d, edges %u, left %d, right %d), test pieces off 0x%x", Name(p).c_str(), Name(m).c_str(),
                   m ? (m->bEnabled ? 1 : 0) : -1, m ? m->EdgeMarkers.Count() : 0, m ? (m->bFoundLeftEdge ? 1 : 0) : -1,
                   m ? (m->bFoundRightEdge ? 1 : 0) : -1, g_without);
    }
    if (arg == "test off") return g_without = 0, net::SetTestCoverRefused(0), (void)Log("cover: test off");
    if (arg == "test without mirror") return g_without |= kMirror, (void)Log("cover: test without mirror");
    if (arg == "test without module") return g_without |= kModule, (void)Log("cover: test without module");
    if (arg == "test without release") return g_without |= kRelease, (void)Log("cover: test without release");
    if (arg == "test without apply") return g_without |= kApply, (void)Log("cover: test without apply");
    if (arg.rfind("test refuse ", 0) == 0) {
        char* end = nullptr;
        unsigned long const n = strtoul(arg.c_str() + 12, &end, 10);
        if (end && end != arg.c_str() + 12 && !*end) return net::SetTestCoverRefused(static_cast<unsigned>(n));
    }
    Log("usage: cover status | cover test without mirror|module|release|apply | cover test refuse <n> | cover test off");
}

}
