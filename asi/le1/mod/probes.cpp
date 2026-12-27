// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "probes.hpp"

#include <windows.h>

#include <cstring>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"
#include "core/base/objref.hpp"
#include "core/base/counters.hpp"
#include "core/lockstep/kismet.hpp"
#include "net.hpp"

using namespace mecoop;

namespace probes {

namespace {

constexpr unsigned kLines = 40;

double NowMs() {
    static LARGE_INTEGER const f = [] {
        LARGE_INTEGER v;
        QueryPerformanceFrequency(&v);
        return v;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

bool InSession() { return net::ClientInSession() || net::HostWithPartner(); }

APawn* ShepardHere() {
    APlayerController* const pc = LocalPlayerController();
    auto* const w = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    ABioPlayerSquad* const squad = w ? w->m_playerSquad : nullptr;
    return squad ? squad->m_playerPawn : nullptr;
}

APawn* PartnersPawnHere() {
    if (net::ClientInSession()) {
        APlayerController* const pc = LocalPlayerController();
        return net::PlayingOurCompanion() && pc ? pc->Pawn : nullptr;
    }
    if (!net::HostWithPartner()) return nullptr;
    APawn* const c = net::PartnersCompanion(net::kFirstPlayer);
    return c && net::PartnerDrives(c) ? c : nullptr;
}

std::string Name(UObject const* o) {
    if (!o) return "None";
    std::string const full = FullName(o);
    size_t const dot = full.find_last_of(". ");
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

UFunction* g_fnBioTrigger = nullptr;
UFunction* g_fnBioTriggerVolume = nullptr;
UFunction* g_fnTrigger = nullptr;

struct Touch {
    ObjRef<AActor> trigger, other;
};
std::vector<Touch> g_touches;
unsigned g_touchLines = 0, g_partnerTouchLines = 0;

std::string SequencePath(USequenceObject const* op) {
    std::string path;
    for (USequence const* s = op ? op->ParentSequence : nullptr; s; s = s->ParentSequence) path = Name(s) + (path.empty() ? "" : "." + path);
    return path;
}

char const* WhoTouched(AActor* other, std::string* detail) {
    if (!other) return "nothing";
    APawn* const shepard = ShepardHere();
    APawn* const partner = PartnersPawnHere();
    if (other->IsA(AVehicle::StaticClass())) {
        APawn* const d = static_cast<AVehicle*>(other)->Driver;
        *detail = d == shepard && d ? "Shepard" : d && d == partner ? "player 2's companion" : Name(d);
        return "a vehicle, driven by";
    }
    if (other == shepard) return net::ClientInSession() ? "Shepard (the host's, a puppet here)" : "Shepard";
    if (other == partner) return "player 2's companion";
    if (!other->IsA(APawn::StaticClass())) return "an actor";
    return net::ClientInSession() ? "a pawn (a puppet here)" : "a pawn";
}

void LogTouch(AActor* trigger, AActor* other) {
    USeqEvent_Touch* mine = nullptr;
    USeqEvent_Touch* any = nullptr;
    for (unsigned i = 0; i < trigger->GeneratedEvents.Count(); ++i) {
        USequenceEvent* const e = trigger->GeneratedEvents.GetData()[i];
        if (!e || !e->IsA(USeqEvent_Touch::StaticClass())) continue;
        auto* const t = static_cast<USeqEvent_Touch*>(e);
        if (!any) any = t;
        if (!mine && SequencePath(t).find("MineField") != std::string::npos) mine = t;
    }
    if (!any) return;
    APawn* const partner = PartnersPawnHere();
    bool const byPartner = other && partner && (other == partner || (other->IsA(AVehicle::StaticClass()) && static_cast<AVehicle*>(other)->Driver == partner));
    if (!mine && !(byPartner && InSession())) return;
    USeqEvent_Touch* const e = mine ? mine : any;
    unsigned& lines = mine ? g_touchLines : g_partnerTouchLines;
    counters::Add(mine ? "probes: touch: a mine field's trigger touched" : "probes: touch: a Kismet trigger touched by player 2's companion");
    if (lines >= kLines) return;
    ++lines;
    APlayerController* const pc = LocalPlayerController();
    float const now = pc && pc->WorldInfo ? pc->WorldInfo->TimeSeconds : -1.0f;
    std::string detail;
    char const* const who = WhoTouched(other, &detail);
    Log("probes: touch: %s %s by %s %s%s%s (on the %s): its event %s in %s, who triggers %u (0 the player only, 1 the squad, 2 everyone, 3 a tag list), "
        "enabled %u, fired %d times, last at %.2f (now %.2f), max %d",
        mine ? "a mine field's trigger" : "a trigger", kismet::PathOf(trigger).c_str(), who, detail.c_str(), detail.empty() ? "" : " ",
        Name(other).c_str(), net::ClientInSession() ? "player 2's game" : "host", Name(e).c_str(), SequencePath(e).c_str(),
        static_cast<unsigned>(e->WhoTriggers), e->bEnabled ? 1u : 0u, e->TriggerCount, e->ActivationTime, now, e->MaxTriggerCount);
}

struct Watched {
    ObjRef<APawn> pawn;
    bool crouched = false;
    double startMs = 0;
    unsigned samples = 0;
    double standBoneZ = 0;
    double standMeshZ = 0;
    bool haveStand = false;
};
Watched g_own, g_partner;
double g_standViewZ = 0;
bool g_haveStandView = false;
unsigned g_crouchLines = 0;
constexpr unsigned kCrouchLines = 4 * kLines;

bool BoneHeights(APawn* p, double* bone, double* mesh) {
    if (!p || !p->Mesh) return false;
    USkeletalMeshComponent_execGetBoneLocation_Parms parms;
    static SFXName const kBone("Camera", 0);
    parms.BoneName = kBone;
    parms.Space = 0;
    if (!CallFunction(p->Mesh, L"GetBoneLocation", &parms, true)) return false;
    *bone = static_cast<double>(parms.ReturnValue.Z) - p->Location.Z;
    *mesh = static_cast<double>(p->Mesh->LocalToWorld.WPlane.Z) - p->Location.Z;
    return true;
}

bool ViewHeight(APawn* p, double* out, std::string* mode) {
    APlayerController* const pc = LocalPlayerController();
    if (!pc || pc->Pawn != p || !pc->PlayerCamera) return false;
    *out = static_cast<double>(pc->PlayerCamera->CameraCache.POV.Location.Z) - p->Location.Z;
    if (mode && pc->PlayerCamera->IsA(ASFXCameraNativeBase::StaticClass())) {
        USFXCameraMode* const m = static_cast<ASFXCameraNativeBase*>(pc->PlayerCamera)->CurrentCameraMode;
        if (m) {
            char text[220];
            snprintf(text, sizeof text, "%s (offset %.1f %.1f %.1f, hook offset %.1f %.1f %.1f, hook %s, its last hook %.1f above the pawn)",
                     Name(m).c_str(), m->Offset.X, m->Offset.Y, m->Offset.Z, m->HookOffset.X, m->HookOffset.Y, m->HookOffset.Z,
                     m->HookName.GetName() ? m->HookName.GetName() : "None", static_cast<double>(m->LastHookPos.Z) - p->Location.Z);
            *mode = text;
        }
    }
    return true;
}

void LogCrouch(Watched const& w, APawn* p, char const* whose, char const* when) {
    counters::Add("probes: crouch: a crouch line");
    if (g_crouchLines >= kCrouchLines) return;
    ++g_crouchLines;
    double view = 0;
    std::string mode = "none";
    bool const haveView = ViewHeight(p, &view, &mode);
    double bone = 0, mesh = 0;
    bool const haveBone = BoneHeights(p, &bone, &mesh);
    UCylinderComponent const* const c = p->CylinderComponent;
    float const meshZ = p->Mesh ? p->Mesh->Translation.Z : 0.0f;
    Log("probes: crouch: %s %s (%s, tag %s, on the %s) %s: crouched %u; eye height %.1f, base eye height %.1f, crouch height %.1f radius %.1f, "
        "cylinder height %.1f radius %.1f, mesh offset z %.1f; our camera above it %s %.1f (standing before %.1f, 0 when not our view), its mode %s; "
        "its camera bone above it %.1f (standing before %.1f), its mesh's origin %.1f (standing before %.1f), read %u",
        whose, Name(p).c_str(), p->Class ? Name(p->Class).c_str() : "?", p->Tag.GetName() ? p->Tag.GetName() : "None",
        net::ClientInSession() ? "player 2's game" : "host", when, p->bIsCrouched ? 1u : 0u, p->EyeHeight, p->BaseEyeHeight, p->CrouchHeight,
        p->CrouchRadius, c ? c->CollisionHeight : -1.0f, c ? c->CollisionRadius : -1.0f, meshZ, haveView ? "" : "(not our view)",
        haveView ? view : 0.0, haveView && g_haveStandView ? g_standViewZ : 0.0, mode.c_str(), bone, w.haveStand ? w.standBoneZ : 0.0, mesh,
        w.haveStand ? w.standMeshZ : 0.0, haveBone ? 1u : 0u);
}

void WatchCrouch(Watched& w, APawn* p, char const* whose) {
    if (!p) {
        w.pawn = nullptr;
        return;
    }
    if (!w.pawn.Is(p)) w.pawn = p, w.crouched = p->bIsCrouched != 0, w.startMs = 0, w.haveStand = false;
    bool const crouched = p->bIsCrouched != 0;
    if (!crouched) {
        double bone = 0, mesh = 0;
        if (BoneHeights(p, &bone, &mesh)) w.standBoneZ = bone, w.standMeshZ = mesh, w.haveStand = true;
        w.startMs = 0;
    } else if (!w.crouched) {
        LogCrouch(w, p, whose, "starts a crouch");
        w.startMs = NowMs(), w.samples = 0;
    } else if (w.startMs && w.samples < 3) {
        static double const kAt[3] = {250.0, 500.0, 1000.0};
        static char const* const kWhen[3] = {"a quarter second into its crouch", "half a second into its crouch", "a second into its crouch"};
        if (NowMs() - w.startMs >= kAt[w.samples]) LogCrouch(w, p, whose, kWhen[w.samples]), ++w.samples;
    }
    w.crouched = crouched;
}

}

bool Install() {
    g_fnBioTrigger = UObject::FindObject<UFunction>(L"Function SFXGame.BioTrigger.Touch");
    g_fnBioTriggerVolume = UObject::FindObject<UFunction>(L"Function SFXGame.BioTriggerVolume.Touch");
    g_fnTrigger = UObject::FindObject<UFunction>(L"Function Engine.Trigger.Touch");
    Log("probes: touch functions found: BioTrigger %d, BioTriggerVolume %d, Trigger %d", g_fnBioTrigger ? 1 : 0, g_fnBioTriggerVolume ? 1 : 0,
        g_fnTrigger ? 1 : 0);
    return g_fnBioTrigger && g_fnBioTriggerVolume && g_fnTrigger;
}

void OnMapLoadEntry() {
    g_touches.clear();
    g_own = {}, g_partner = {}, g_haveStandView = false, g_crouchLines = 0;
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (!stack || !stack->Node) return;
    UFunction* const fn = static_cast<UFunction*>(stack->Node);
    if (fn != g_fnBioTrigger && fn != g_fnBioTriggerVolume && fn != g_fnTrigger) return;
    if (!InSession() || !stack->Locals || !self || g_touches.size() >= 64) return;
    AActor* const other = reinterpret_cast<ATrigger_eventTouch_Parms const*>(stack->Locals)->Other;
    Touch t;
    t.trigger = static_cast<AActor*>(self), t.other = other;
    g_touches.push_back(t);
}

void FrameStart() {
    if (!g_touches.empty()) {
        std::vector<Touch> touches;
        touches.swap(g_touches);
        for (Touch const& t : touches)
            if (AActor* const trigger = t.trigger.Get()) LogTouch(trigger, t.other.Get());
    }
    if (!InSession()) {
        g_own.pawn = nullptr, g_partner.pawn = nullptr;
        return;
    }
    APlayerController* const pc = LocalPlayerController();
    APawn* const own = pc ? pc->Pawn : nullptr;
    if (own && !own->bIsCrouched) {
        double view = 0;
        if (ViewHeight(own, &view, nullptr)) g_standViewZ = view, g_haveStandView = true;
    }
    WatchCrouch(g_own, own, net::ClientInSession() ? "player 2's companion (ours)" : "Shepard (ours)");
    APawn* const partner = net::HostWithPartner() ? PartnersPawnHere() : nullptr;
    WatchCrouch(g_partner, partner && partner != own ? partner : nullptr, "player 2's companion (the host's copy)");
}

}
