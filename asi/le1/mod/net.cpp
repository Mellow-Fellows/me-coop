// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "net.hpp"
#include "animbranch.hpp"
#include "progression.hpp"
#include "bag.hpp"
#include "core/base/classkey.hpp"
#include "core/base/counters.hpp"
#include "cover.hpp"
#include "gear.hpp"
#include "mirror.hpp"
#include "core/lockstep/brake.hpp"
#include "core/lockstep/check.hpp"
#include "core/lockstep/collect.hpp"
#include "core/lockstep/ladder.hpp"
#include "core/net/link.hpp"
#include "core/net/seal.hpp"
#include "core/session/names.hpp"

#include <winsock2.h>
#include <windows.h>
#include <shlobj.h>

#include <enet/enet.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <algorithm>
#include <bitset>
#include <functional>
#include <map>
#include <optional>
#include <type_traits>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <random>
#include <variant>
#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/makename.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "game/engine_table.hpp"
#include "core/base/objref.hpp"
#include "core/lockstep/placement.hpp"
#include "common/protocol.hpp"
#include "core/base/reflect.hpp"
#include "blockbox.hpp"
#include "agree.hpp"
#include "aicosmetics.hpp"
#include "areamap.hpp"
#include "tutorialbox.hpp"
#include "conversation.hpp"
#include "common/module_api.hpp"
#include "core/ui/biosf.hpp"
#include "focus.hpp"
#include "core/session/game_build.hpp"
#include "galaxy.hpp"
#include "hud_slots.hpp"
#include "impact.hpp"
#include "hackwatch.hpp"
#include "hacks.hpp"
#include "codex.hpp"
#include "journal.hpp"
#include "core/lockstep/kismet.hpp"
#include "kismet_reach.hpp"
#include "mako.hpp"
#include "shots.hpp"
#include "stepgame.hpp"
#include "core/lockstep/stephooks.hpp"
#include "core/lockstep/stream.hpp"
#include "kismetbox.hpp"
#include "loot.hpp"
#include "partyselect.hpp"
#include "core/net/netsim.hpp"
#include "core/net/reach.hpp"
#include "core/net/signs.hpp"
#include "core/session/copies.hpp"
#include "core/session/handshake.hpp"
#include "core/session/heartbeat.hpp"
#include "core/session/host_saves.hpp"
#include "core/session/inbox.hpp"
#include "core/session/loading.hpp"
#include "core/session/loss.hpp"
#include "core/session/outbox.hpp"
#include "core/session/own_choice.hpp"
#include "core/session/players.hpp"
#include "core/session/roster.hpp"
#include "core/session/silence.hpp"
#include "core/session/unseen_rule.hpp"
#include "core/ui/menuwords.hpp"
#include "text.hpp"
#include "core/ui/link_notice.hpp"
#include "notice.hpp"
#include "optionspage.hpp"
#include "profileread.hpp"
#include "inventory.hpp"
#include "core/lockstep/levelstate.hpp"
#include "core/base/levels.hpp"
#include "loadscreen.hpp"
#include "core/lockstep/lockstep.hpp"
#include "core/lockstep/matinee.hpp"
#include "core/lockstep/movers.hpp"
#include "core/lockstep/rider_rule.hpp"
#include "core/lockstep/riders.hpp"
#include "core/lockstep/staged.hpp"
#include "casts.hpp"
#include "statuses.hpp"
#include "grenades.hpp"
#include "knockrecord.hpp"
#include "knockwatch.hpp"
#include "medigel.hpp"
#include "menusound.hpp"
#include "msgbox.hpp"
#include "overlay.hpp"
#include "physobj.hpp"
#include "doorfollow.hpp"
#include "ownsteps.hpp"
#include "placeable.hpp"
#include "pointing.hpp"
#include "travel.hpp"
#include "recorder_items.hpp"
#include "readscreen.hpp"
#include "screens.hpp"
#include "heldleave.hpp"
#include "core/session/version.hpp"
#include "useprompt.hpp"
#include "core/base/wrap.hpp"

using namespace mecoop;

namespace net {

namespace {
unsigned g_playerVariableSwaps = 0;

constexpr int kStateCheckIntervalMs = 2000;
int g_checkEveryMs = 0;
unsigned g_testCoverRefused = 0;
unsigned g_testNoClear = 0;
unsigned g_testPauseSkip = 0, g_testPauseSkipLeft = 0, g_testPauseSkipAnswers = 0;
bool g_testKnockNoEnd = false;
bool g_testKnockNoStay = false;
uint32_t g_testNoBase = 0;
double g_hostLoadingAtMs = 0;
double g_hostLoadingSinceMs = 0;
bool HostRole() {
    return link::CurrentRole() == link::Role::Host;
}
bool PlayerRole() {
    return link::CurrentRole() == link::Role::Player;
}
constexpr float kCompanionFarUnits = 3000;
constexpr int kInterpolationDelayMs = 100;
constexpr int kOffsetWindowMs = 3000;
constexpr int kApplyIntervalMs = 8;
constexpr uint32_t kShepardId = 1;
constexpr float kRoundingUnits = movers::kRoundingUnits;

double NowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}
double OurClockMs() { return NowMs(); }

std::string PathOf(UObject* object) {
    std::string full = FullName(object);
    return full.substr(full.find(' ') + 1);
}

ABioWorldInfo* World() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo)
                                                                                     : nullptr;
}

float GameTime() {
    return rec::StoryNow();
}

template <typename F>
void ForEachLevelActor(F&& visit) {
    levels::ForEachActor(World(), std::forward<F>(visit));
}

ABioPlayerSquad* PlayerSquad() {
    ABioWorldInfo* world = World();
    return world ? world->m_playerSquad : nullptr;
}

bool InPlayerSquadMembers(APawn* pawn) {
    ABioPlayerSquad* squad = PlayerSquad();
    for (unsigned m = 0; squad && m < squad->Members.Count(); ++m)
        if (squad->Members.GetData()[m].SquadMember == pawn) return true;
    return false;
}

template <typename Fn>
void ForEachPawn(Fn fn) {
    ABioWorldInfo* world = World();
    for (APawn* p = world ? world->PawnList : nullptr; p; p = p->NextPawn) fn(p);
}

APawn* FindPawnByPath(std::string const& path) {
    APawn* found = nullptr;
    ForEachPawn([&](APawn* p) {
        if (!found && PathOf(p) == path) found = p;
    });
    return found;
}

APawn* Shepard() {
    ABioPlayerSquad* squad = PlayerSquad();
    return squad ? squad->m_playerPawn : nullptr;
}

void ApplyWeaponState(APawn* pawn, proto::ActorState const& s, uint8_t& requestedSlot, uint8_t& requestedAction);

struct CoverMemory {
    uint8_t leanShare = 0;
    bool known = false;
    bool asking = false;
    uint8_t askingWhy = 0;
    uint32_t appliedSeq = 0;
    uint8_t refused = 0;
    bool clearedNpcGate = false;
};

UBioEpicPawnBehavior* VitalsBehavior(AActor* a) {
    if (a && a->IsA(ABioPawn::StaticClass())) return static_cast<ABioPawn*>(a)->m_oBehavior;
    if (a && a->IsA(ABioVehicleBase::StaticClass())) return static_cast<ABioVehicleBase*>(a)->m_oBehavior;
    return nullptr;
}

bool InVehicle(APlayerController* pc) {
    return pc && pc->Pawn && pc->Pawn->IsA(ABioVehicleBase::StaticClass());
}

void PawnVitals(APawn* pawn, float& health, float& shield) {
    health = shield = -1;
    UBioEpicPawnBehavior* b = VitalsBehavior(pawn);
    if (!b) return;
    if (b->m_PawnAttributes) health = b->m_PawnAttributes->m_HealthCurrent;
    if (b->m_oShield && b->m_oShield->m_pAttributes) shield = b->m_oShield->m_pAttributes->m_DamageCapacity;
}

void ActorVitals(AActor* a, float& health, float& shield) {
    health = shield = -1;
    if (!a) return;
    if (a->IsA(APawn::StaticClass())) return PawnVitals(static_cast<APawn*>(a), health, shield);
    if (a->IsA(ABioArtPlaceable::StaticClass())) {
        if (UBioArtPlaceableBehavior* b = static_cast<ABioArtPlaceable*>(a)->m_oBehavior) health = b->m_fCurrentHealth;
    } else if (a->IsA(ABioPhysicsActor::StaticClass())) {
        health = static_cast<ABioPhysicsActor*>(a)->m_fCurrentHealth;
    }
}

void SetActorVitals(AActor* a, float health, float shield) {
    if (!a) return;
    if (UBioEpicPawnBehavior* b = VitalsBehavior(a)) {
        if (health >= 0 && b->m_PawnAttributes) b->m_PawnAttributes->m_HealthCurrent = health;
        if (shield >= 0 && b->m_oShield && b->m_oShield->m_pAttributes) b->m_oShield->m_pAttributes->m_DamageCapacity = shield;
    } else if (a->IsA(ABioArtPlaceable::StaticClass())) {
        if (UBioArtPlaceableBehavior* b = static_cast<ABioArtPlaceable*>(a)->m_oBehavior) b->m_fCurrentHealth = health;
    } else if (a->IsA(ABioPhysicsActor::StaticClass())) {
        static_cast<ABioPhysicsActor*>(a)->m_fCurrentHealth = health;
    }
}

UObject* DamageBehavior(AActor* a) {
    if (UBioEpicPawnBehavior* b = VitalsBehavior(a)) return b;
    if (a && a->IsA(ABioArtPlaceable::StaticClass())) return static_cast<ABioArtPlaceable*>(a)->m_oBehavior;
    return nullptr;
}

FRotator PawnAim(APawn* pawn) {
    AController* c = pawn ? pawn->Controller : nullptr;
    if (!c) return pawn ? pawn->Rotation : FRotator{};
    if (c->IsA(APlayerController::StaticClass())) return c->Rotation;
    if (c->IsA(ABioAiController::StaticClass())) {
        ABioAiController_execGetTarget_Parms target;
        CallFunction(c, L"GetTarget", &target, true);
        if (target.ReturnValue) {
            ABioAiController_execGetAimLocation_Parms at;
            CallFunction(c, L"GetAimLocation", &at, true);
            float dx = at.AimLocation.X - pawn->Location.X, dy = at.AimLocation.Y - pawn->Location.Y,
                  dz = at.AimLocation.Z - (pawn->Location.Z + pawn->BaseEyeHeight);
            if (at.ReturnValue && (dx != 0 || dy != 0)) {
                constexpr float kUnits = 32768.0f / 3.14159265f;
                return {static_cast<int>(std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * kUnits), static_cast<int>(std::atan2(dy, dx) * kUnits), 0};
            }
        }
    }
    return pawn->Rotation;
}

uint8_t CollisionBits(AActor const* a) {
    return static_cast<uint8_t>((a->bCollideWorld ? proto::kCollideWorld : 0) | (a->bCollideActors ? proto::kCollideActors : 0) |
                                (a->bBlockActors ? proto::kBlockActors : 0) | (a->bIgnoreEncroachers ? proto::kIgnoreEncroachers : 0));
}

std::string CollisionText(uint8_t bits) {
    char text[16];
    snprintf(text, sizeof text, "%d/%d/%d/%d", (bits & proto::kCollideWorld) ? 1 : 0, (bits & proto::kCollideActors) ? 1 : 0,
             (bits & proto::kBlockActors) ? 1 : 0, (bits & proto::kIgnoreEncroachers) ? 1 : 0);
    return text;
}

uint8_t ActionStateGoing(UBioPawnBehavior* b) {
    if (UBioActive* modal = b->m_oCurrentModalActive; modal && modal->IsA(UBioActiveSelectWeapon::StaticClass())) {
        uint8_t pending = static_cast<UBioActiveSelectWeapon*>(modal)->m_ePendingActionState;
        if (pending < 2) return pending;
    }
    return b->m_eCurrentActionState;
}

uint8_t QuickSlotGoing(UBioPawnBehavior* b) {
    if (UBioActive* modal = b->m_oCurrentModalActive; modal && modal->IsA(UBioActiveSelectWeapon::StaticClass())) {
        auto const* const active = static_cast<UBioActiveSelectWeapon*>(modal);
        if (!active->m_bHolsterCurrentWeapon && !active->m_bDrawCurrentWeapon && active->m_eWeaponToSwitchTo < 4 && active->m_oEquipment)
            return active->m_eWeaponToSwitchTo;
    }
    return b->m_oEquipment->m_eQuickSlotCurrent;
}

void MoverNameLine(uint32_t id, APawn* pawn);
void CoverStateOf(APawn* pawn, bool oursToDrive, proto::ActorState& s);
uint32_t HostIdOf(AActor* actor);
bool IsDead(APawn* pawn);
bool Lying(APawn const* p);
constexpr uint8_t kRecoverStarted = 1;
struct Peer;
void HostEndCopyKnockdown(Peer& p, char const* why);
void NoteOwnShot(uint32_t id, AActor* weapon, proto::ShotAim const* shot);
void SendShotAims(link::Conn peer, std::vector<proto::ActorState> const& states);

FRotator RotatorTo(float dx, float dy, float dz) {
    constexpr float kUnits = 32768.0f / 3.14159265f;
    return {static_cast<int>(std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * kUnits), static_cast<int>(std::atan2(dy, dx) * kUnits), 0};
}

AActor* ShotWeaponOf(APawn* pawn) {
    if (!pawn) return nullptr;
    if (pawn->IsA(ABioVehicleBase::StaticClass())) {
        UBioVehicleBehaviorBase* const b = static_cast<ABioVehicleBase*>(pawn)->m_oBehavior;
        if (!b || !b->IsA(UBioVehicleBehaviorWheeled::StaticClass())) return nullptr;
        int const i = static_cast<UBioVehicleBehaviorWheeled*>(b)->m_nVehicleMachineGun;
        return i >= 0 && static_cast<unsigned>(i) < b->m_aVehicleWeaponInfo.Count() ? b->m_aVehicleWeaponInfo.GetData()[i].oVehicleWeaponPtr : nullptr;
    }
    return pawn->Weapon && pawn->Weapon->IsA(ABioWeaponRanged::StaticClass()) ? pawn->Weapon : nullptr;
}

constexpr float kShotTraceRange = 30000;
unsigned g_shotAimsMade = 0, g_shotAimsTarget = 0, g_shotAimsFromHit = 0;
unsigned g_shotAimsSent = 0, g_shotAimEntriesSent = 0, g_shotAimEntriesTaken = 0;

uint32_t ShotTargetId(AActor* actor) {
    if (!actor) return 0;
    return IsHost() ? HostIdOf(actor) : QuietActorId(actor);
}

}

uint32_t ShotTargetIdOf(AActor* actor) {
    return ShotTargetId(actor);
}

AActor* ShotWeaponOfPawn(APawn* pawn) {
    return ShotWeaponOf(pawn);
}

bool ShotAimOf(APawn* pawn, proto::ShotAim* out) {
    *out = {};
    AActor* const weapon = ShotWeaponOf(pawn);
    if (!pawn || !weapon) return false;
    APawn_eventGetWeaponStartTraceLocation_Parms st;
    st.CurrentWeapon = static_cast<AWeapon*>(weapon);
    CallFunction(pawn, L"GetWeaponStartTraceLocation", &st, true);
    FVector const start = st.ReturnValue;
    FRotator rot = PawnAim(pawn);
    AController* const c = pawn->Controller;
    if (c && c->IsA(ABioPlayerController::StaticClass())) {
        ABioPlayerController_execGetAdjustedAimFor_Parms a;
        a.W = static_cast<AWeapon*>(weapon), a.StartFireLoc = start;
        CallFunction(c, L"GetAdjustedAimFor", &a, true);
        rot = a.ReturnValue;
    } else if (c && c->IsA(ABioAiController::StaticClass())) {
        ABioAiController_execGetTarget_Parms target;
        CallFunction(c, L"GetTarget", &target, true);
        ABioAiController_execGetAimLocation_Parms at;
        if (target.ReturnValue) CallFunction(c, L"GetAimLocation", &at, true);
        if (target.ReturnValue && at.ReturnValue)
            rot = RotatorTo(at.AimLocation.X - start.X, at.AimLocation.Y - start.Y, at.AimLocation.Z - start.Z);
    }
    constexpr float kRadians = 3.14159265f / 32768.0f;
    float const pitch = rot.Pitch * kRadians, yaw = rot.Yaw * kRadians;
    float const dir[3] = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
    AActor_execTrace_Parms t;
    t.TraceStart = start;
    t.TraceEnd = {start.X + dir[0] * kShotTraceRange, start.Y + dir[1] * kShotTraceRange, start.Z + dir[2] * kShotTraceRange};
    t.bTraceActors = 1;
    t.ExtraTraceFlags = 1;
    CallFunction(pawn, L"Trace", &t, true);
    ++g_shotAimsMade;
    AActor* const hit = t.ReturnValue;
    FVector const at = hit ? t.HitLocation : t.TraceEnd;
    {
        placement::Axes const own = placement::AxesOf(pawn->Rotation.Pitch, pawn->Rotation.Yaw, pawn->Rotation.Roll);
        float const rel[3] = {start.X - pawn->Location.X, start.Y - pawn->Location.Y, start.Z - pawn->Location.Z};
        placement::ToFrame(own, rel, out->start);
    }
    AActor* lastActor = nullptr;
    float lastRel[3];
    FVector lastWorld;
    if (shots::LastHit(weapon, &lastActor, lastRel, &lastWorld)) {
        out->target = 0;
        out->point[0] = lastWorld.X, out->point[1] = lastWorld.Y, out->point[2] = lastWorld.Z;
        uint32_t const lastId = ShotTargetId(lastActor);
        if (lastId) {
            for (int i = 0; i < 3; ++i) out->point[i] = lastRel[i];
            out->target = lastId;
            ++g_shotAimsTarget;
        }
        ++g_shotAimsFromHit;
        return true;
    }
    out->target = 0;
    out->point[0] = at.X, out->point[1] = at.Y, out->point[2] = at.Z;
    uint32_t const id = hit && !hit->IsA(AWorldInfo::StaticClass()) ? ShotTargetId(hit) : 0;
    shots::OwnAim(weapon, id ? hit : nullptr, at);
    if (!id) return true;
    placement::Axes const axes = placement::AxesOf(hit->Rotation.Pitch, hit->Rotation.Yaw, hit->Rotation.Roll);
    float const world[3] = {at.X - hit->Location.X, at.Y - hit->Location.Y, at.Z - hit->Location.Z};
    placement::ToFrame(axes, world, out->point);
    out->target = id;
    ++g_shotAimsTarget;
    return true;
}

namespace {

void FillPawnState(APawn* pawn, proto::ActorState& s, bool oursToDrive) {
    MoverNameLine(s.id, pawn);
    s.weaponSlot = s.actionState = 0xFF;
    s.desiredSpeed = -1;
    s.physics = pawn ? pawn->Physics : proto::kPhysicsUnknown;
    PawnVitals(pawn, s.health, s.shield);
    FRotator aim = PawnAim(pawn);
    s.aim[0] = static_cast<int16_t>(aim.Pitch), s.aim[1] = static_cast<int16_t>(aim.Yaw);
    bool const ownAim = pawn && !IsDead(pawn) && !(!oursToDrive && IsHost() && PartnerDrives(pawn));
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!b) return;
    s.desiredSpeed = b->m_fDesiredMaxSpeed;
    s.sprint = animbranch::Sprints(pawn);
    s.actionState = ActionStateGoing(b);
    proto::ShotAim shot;
    bool const aimed = ownAim && b->m_eCurrentActionState == 1 && ShotAimOf(pawn, &shot);
    NoteOwnShot(s.id, aimed ? ShotWeaponOf(pawn) : nullptr, aimed ? &shot : nullptr);
    if (b->m_oEquipment) s.weaponSlot = QuickSlotGoing(b);
    CoverStateOf(pawn, oursToDrive, s);
}

unsigned g_vitalsLogged = 0, g_carLookLogged = 0;
void ClientApplyVitals(APawn* pawn, proto::ActorState const& s) {
    UBioEpicPawnBehavior* b = VitalsBehavior(pawn);
    if (!b) return;
    bool changed = false, healthChanged = false;
    float const healthWas = b->m_PawnAttributes ? b->m_PawnAttributes->m_HealthCurrent : -1;
    if (s.health >= 0 && b->m_PawnAttributes && b->m_PawnAttributes->m_HealthCurrent != s.health)
        b->m_PawnAttributes->m_HealthCurrent = s.health, changed = healthChanged = true;
    if (s.shield >= 0 && b->m_oShield && b->m_oShield->m_pAttributes && b->m_oShield->m_pAttributes->m_DamageCapacity != s.shield)
        b->m_oShield->m_pAttributes->m_DamageCapacity = s.shield, changed = true;
    if (changed && g_vitalsLogged++ < 10) Log("net join: %s health %.0f shield %.0f from the host", PathOf(pawn).c_str(), s.health, s.shield);
    if (healthChanged && pawn->IsA(ABioVehicleBase::StaticClass())) {
        UBioVehicleBehaviorBase_execUpdateDamageModel_Parms parms;
        CallFunction(b, L"UpdateDamageModel", &parms, true);
        counters::Add("net join: a car's damage look updated with the host's health", "", "%s %.0f to %.0f", PathOf(pawn).c_str(), healthWas, s.health);
        if (g_carLookLogged++ < 20)
            Log("net join: %s's damage look updated: health %.0f to %.0f from the host", PathOf(pawn).c_str(), healthWas, s.health);
    }
}

unsigned g_weaponStateLogged = 0, g_weaponRefusedLogged = 0;
struct SentWeapon {
    uint32_t sequence = 0;
    uint8_t slot = 0xFF, action = 0xFF;
    uint32_t baseKey = 0;
    uint8_t cover = 0xFF, coverAction = 0xFF;
    float radius = 0, height = 0;
};
constexpr unsigned kSentWeapons = 256;
SentWeapon g_sentWeapon[kSentWeapons];
bool SwitchingWeapons(APawn* pawn) {
    ABioPawn_execIsSwitchingWeapons_Parms parms;
    CallFunction(pawn, L"IsSwitchingWeapons", &parms, true);
    return parms.ReturnValue != 0;
}
bool AbleToInstigate(UBioPawnBehavior* b) {
    UBioPawnBehavior_execIsAbleToInstigate_Parms parms{};
    CallFunction(b, L"IsAbleToInstigate", &parms, true);
    return parms.ReturnValue != 0;
}
bool SwitchHasToWait(UBioPawnBehavior* b) {
    UBioActive* const modal = b->m_oCurrentModalActive;
    if (b->m_eCurrentActionState == 1) return modal || !AbleToInstigate(b);
    return modal && modal->IsA(UBioActiveSelectWeapon::StaticClass());
}
bool StartWeaponSwitch(UBioPawnBehavior* b, uint8_t slot) {
    UBioPawnBehavior_execAcquireActive_Parms acquire{};
    acquire.clsActive = UBioActiveSelectWeapon::StaticClass();
    CallFunction(b, L"AcquireActive", &acquire, true);
    if (!acquire.ReturnValue || !acquire.ReturnValue->IsA(UBioActiveSelectWeapon::StaticClass())) return false;
    auto* const active = static_cast<UBioActiveSelectWeapon*>(acquire.ReturnValue);
    active->m_eWeaponToSwitchTo = slot;
    active->m_oEquipment = b->m_oEquipment;
    active->m_oPawnBehavior = b;
    UBioActiveSelectWeapon_execStartActive_Parms start{};
    CallFunction(active, L"StartActive", &start, true);
    return true;
}

void ApplyWeaponState(APawn* pawn, proto::ActorState const& s, uint8_t& requestedSlot, uint8_t& requestedAction) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!b) return;
    if (b->m_oEquipment && s.weaponSlot < 4) {
        unsigned const from = QuickSlotGoing(b);
        bool const drawn = b->m_eCurrentActionState == 1;
        if (from == s.weaponSlot) {
            requestedSlot = 0xFF;
        } else if (SwitchHasToWait(b)) {
            if (requestedSlot != s.weaponSlot)
                counters::Add("net: a copy's weapon switch waits for its action's end:",
                              b->m_oCurrentModalActive ? b->m_oCurrentModalActive->Class->Name.GetName() : "it is down", "%s to slot %u", PathOf(pawn).c_str(),
                              s.weaponSlot);
            requestedSlot = s.weaponSlot;
        } else {
            if (drawn) {
                StartWeaponSwitch(b, s.weaponSlot);
            } else {
                UBioEquipment_execChangeToQuickSlot_Parms parms;
                parms.Slot = s.weaponSlot;
                CallFunction(b->m_oEquipment, L"ChangeToQuickSlot", &parms, true);
                ABioPawn_eventUpdatePrimaryAndSecondaryWeapons_Parms update{};
                CallFunction(pawn, L"UpdatePrimaryAndSecondaryWeapons", &update);
            }
            if (QuickSlotGoing(b) == s.weaponSlot) {
                counters::Add("net: a copy's weapon switch started:", drawn ? "drawn" : "holstered", "%s slot %u to %u", PathOf(pawn).c_str(), from, s.weaponSlot);
                if (g_weaponStateLogged++ < 20)
                    Log("net: weapon slot %u for %s (was %u, %s)", s.weaponSlot, PathOf(pawn).c_str(), from, drawn ? "drawn" : "holstered");
                requestedSlot = 0xFF;
            } else {
                counters::Add("net: a copy's weapon switch refused by the game (asked again with the next state)", drawn ? "drawn" : "holstered", "%s slot %u to %u",
                              PathOf(pawn).c_str(), from, s.weaponSlot);
                if (g_weaponRefusedLogged++ < 10)
                    Log("net: weapon slot %u for %s refused by the game (it stays %u): asked again with the next state", s.weaponSlot, PathOf(pawn).c_str(), from);
            }
        }
    }
    if (s.actionState < 2) {
        uint8_t const going = ActionStateGoing(b);
        if (going == s.actionState) {
            requestedAction = 0xFF;
        } else if (requestedAction != s.actionState && going == b->m_eCurrentActionState && !SwitchingWeapons(pawn)) {
            UBioEpicPawnBehavior_execSetActionState_Parms parms;
            parms.eState = s.actionState;
            CallFunction(b, L"SetActionState", &parms, true);
            if (ActionStateGoing(b) == s.actionState) {
                requestedAction = s.actionState;
                counters::Add("net: action state:", std::to_string(s.actionState) + (s.actionState ? " (combat) for " : " (explore) for ") +
                                                        (pawn->Tag.GetName() ? pawn->Tag.GetName() : "-"), "%s", PathOf(pawn).c_str());
                if (g_weaponStateLogged++ < 20) Log("net: action state %u (%s) for %s", s.actionState, s.actionState ? "combat" : "explore", PathOf(pawn).c_str());
            } else if (g_weaponRefusedLogged++ < 10) {
                Log("net: action state %u (%s) for %s refused by the game (it stays %u): asked again with the next state", s.actionState,
                    s.actionState ? "combat" : "explore", PathOf(pawn).c_str(), ActionStateGoing(b));
            }
        }
    }
}

uint8_t CopyCoverStateOfAction(uint8_t action) {
    switch (action) {
        case 1: case 3: return 2;
        case 2: case 4: return 3;
        case 7: case 8: return 4;
        default: return 1;
    }
}

std::map<uint32_t, uint8_t> g_coverSent;
std::map<uint32_t, unsigned> g_coverSentLines;
unsigned g_coverCheckLines = 0;
std::set<uint32_t> g_coverLeanSent;

void CoverStateOf(APawn* pawn, bool oursToDrive, proto::ActorState& s) {
    s.cover = 0, s.coverAction = 0xFF;
    s.coverNormal[0] = s.coverNormal[1] = s.coverNormal[2] = 0;
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return;
    auto* const p = static_cast<ABioPawn*>(pawn);
    bool const player = oursToDrive || (pawn->Controller && pawn->Controller->IsA(APlayerController::StaticClass()));
    uint8_t const type = p->CoverType & 3;
    s.cover = static_cast<uint8_t>((p->bInCover ? proto::kCoverIn : 0) | (type << proto::kCoverTypeShift) | (p->bIsCrouched ? proto::kCoverCrouched : 0) |
                                   (p->eDesiredLeanAnimationState == 2 ? proto::kCoverLean : 0) | (player ? proto::kCoverPlayer : 0) |
                                   (p->CylinderComponent && p->CylinderComponent->CollisionRadius == p->CoverCollisionRadius ? proto::kCoverShrunk : 0));
    uint8_t const action = p->CoverAction & 0x0F;
    uint8_t const state = player ? (type != 0 ? CopyCoverStateOfAction(action) : 0) : (p->eCoverState & 7);
    s.coverAction = static_cast<uint8_t>(action | (state << 4));
    s.coverNormal[0] = p->CoverNormal.X, s.coverNormal[1] = p->CoverNormal.Y, s.coverNormal[2] = p->CoverNormal.Z;
    if (!s.id) return;
    if (s.cover & proto::kCoverLean) {
        if (g_coverLeanSent.insert(s.id).second) counters::Add("net: cover: a lean out sent", std::to_string(s.id), "%s", PathOf(pawn).c_str());
    } else {
        g_coverLeanSent.erase(s.id);
    }
    uint8_t const seen = static_cast<uint8_t>(s.cover & ~proto::kCoverLean);
    auto [it, fresh] = g_coverSent.try_emplace(s.id, seen);
    if (fresh || it->second == seen) return;
    it->second = seen;
    if (g_coverSentLines[s.id]++ < 12)
        Log("net: cover of id %u (%s): in %d, type %u, crouched %d, action %u, state %u%s", s.id, PathOf(pawn).c_str(), (s.cover & proto::kCoverIn) ? 1 : 0, type,
            (s.cover & proto::kCoverCrouched) ? 1 : 0, action, state, player ? " (the player's kind)" : "");
}

using UnCrouchFn = void(APawn* pawn, uint32_t clientSimulation);
constexpr size_t kUnCrouchSlot = 0xac0;
void NativeUnCrouch(APawn* pawn) {
    auto* const vtable = *reinterpret_cast<UnCrouchFn* const* const*>(pawn);
    vtable[kUnCrouchSlot / sizeof(void*)](pawn, 0);
}

bool ActiveHoldsLean(ABioPawn* p) {
    UBioPawnBehavior* const b = p->m_oBehavior;
    if (!b) return false;
    auto holds = [](UBioActive* a) {
        if (!a) return false;
        if (a->IsA(UBioActivePower::StaticClass())) return (*reinterpret_cast<uint32_t const*>(reinterpret_cast<BYTE const*>(a) + 0x11c) & 0x800000u) != 0;
        if (a->IsA(UBioActiveGrenade::StaticClass())) return static_cast<UBioActiveGrenade*>(a)->m_bRequestedCoverLean != 0;
        return a->IsA(UBioActiveShoot::StaticClass());
    };
    if (holds(b->m_oCurrentModalActive)) return true;
    for (unsigned i = 0; i < b->m_aRegisteredActive.Count(); ++i)
        if (holds(b->m_aRegisteredActive.GetData()[i])) return true;
    return false;
}

unsigned g_coverRefusedLines = 0, g_coverShareLines = 0;
bool g_coverModuleWorld = true;

float DefaultRadius(ABioPawn* p) {
    using Fn = float (*)(ABioPawn*);
    void** const vtable = *reinterpret_cast<void***>(p);
    return reinterpret_cast<Fn>(vtable[0xb18 / sizeof(void*)])(p);
}

void ApplyCoverState(APawn* pawn, proto::ActorState const& s, CoverMemory& mem) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || s.coverAction == 0xFF) return;
    auto* const p = static_cast<ABioPawn*>(pawn);
    bool const in = (s.cover & proto::kCoverIn) != 0;
    uint8_t const type = (s.cover >> proto::kCoverTypeShift) & 3;
    bool const crouched = (s.cover & proto::kCoverCrouched) != 0, lean = (s.cover & proto::kCoverLean) != 0, shrunk = (s.cover & proto::kCoverShrunk) != 0;
    uint8_t const action = s.coverAction & 0x0F, state = (s.coverAction >> 4) & 7;
    if (!mem.known) {
        mem.known = true;
        mem.leanShare = g_coverModuleWorld && p->nCoverLeanRequests > 0 && !ActiveHoldsLean(p) ? 1 : 0;
    }
    mem.asking = false, mem.askingWhy = 0;
    if (p->bTestNPCCover) p->bTestNPCCover = 0, mem.clearedNpcGate = true;
    bool const copyIn = p->bInCover || p->CoverType != 0;
    if (!in && type == 0) {
        if (copyIn) {
            p->bInCover = 1;
            ABioPawn_eventLeaveCover_Parms leave;
            CallFunction(p, L"LeaveCover", &leave, true);
            if (p->bInCover || p->CoverType) mem.asking = true, mem.askingWhy |= 1;
        }
    } else {
        p->CoverType = type;
        p->CoverNormal.X = s.coverNormal[0], p->CoverNormal.Y = s.coverNormal[1], p->CoverNormal.Z = s.coverNormal[2];
        p->bInCover = in ? 1 : 0;
        p->eCoverState = state;
        if (p->CoverAction != action) {
            ABioPawn_execSetCoverAction_Parms sa;
            sa.NewCoverAction = action;
            CallFunction(p, L"SetCoverAction", &sa, true);
            if (p->CoverAction != action) mem.asking = true, mem.askingWhy |= 1;
        }
    }
    int const want = lean && in ? 1 : 0;
    if (want != mem.leanShare) {
        p->nCoverLeanRequests += want - mem.leanShare, mem.leanShare = static_cast<uint8_t>(want);
        if (want) counters::Add("net: cover: a lean out applied", std::to_string(s.id), "%s", PathOf(pawn).c_str());
    }
    if (p->nCoverLeanRequests < mem.leanShare) {
        if (g_coverShareLines++ < 10)
            Log("net: WARNING %s's cover lean requests %d below our share %u: a cast's or throw's undo took ours", PathOf(pawn).c_str(), p->nCoverLeanRequests,
                mem.leanShare);
        Diverged("a copy's cover lean requests below our share (cover)");
        p->nCoverLeanRequests = mem.leanShare;
    }
    if (crouched != (p->bIsCrouched != 0)) {
        if (crouched) {
            APawn_execForceCrouch_Parms fc;
            CallFunction(p, L"ForceCrouch", &fc, true);
        } else {
            NativeUnCrouch(p);
        }
        if (crouched != (p->bIsCrouched != 0)) {
            mem.asking = true, mem.askingWhy |= crouched ? 2 : 4;
            if (!(mem.refused & 1) && g_coverRefusedLines++ < 20)
                Log("net: %s's %s refused by the game: asked again with the next state", PathOf(pawn).c_str(), crouched ? "crouch" : "uncrouch");
            mem.refused |= 1;
        }
    }
    if (shrunk && in && p->CylinderComponent && p->CylinderComponent->CollisionRadius != p->CoverCollisionRadius) {
        ABioPawn_execShrinkCollisionForCover_Parms sh;
        CallFunction(p, L"ShrinkCollisionForCover", &sh, true);
        if (p->CylinderComponent->CollisionRadius != p->CoverCollisionRadius) {
            mem.asking = true, mem.askingWhy |= 8;
            if (!(mem.refused & 2) && g_coverRefusedLines++ < 20) Log("net: %s's cover radius refused by the game: asked again with the next state", PathOf(pawn).c_str());
            mem.refused |= 2;
        }
    }
    if (!in && type == 0 && !p->bInCover && p->CylinderComponent) {
        float const radius = p->CylinderComponent->CollisionRadius;
        float const want = shrunk ? p->CoverCollisionRadius : (radius == p->CoverCollisionRadius ? DefaultRadius(p) : radius);
        if (want > 0 && radius != want) {
            AActor_execSetCollisionSize_Parms cs;
            cs.NewRadius = want, cs.NewHeight = p->CylinderComponent->CollisionHeight;
            CallFunction(p, L"SetCollisionSize", &cs, true);
            if (!shrunk) counters::Add("net: cover: a copy's cylinder set to its default out of cover (rule 5b)", PathOf(pawn));
        }
    }
}

void StandUpFromCover(ABioPawn* p, bool uncrouch) {
    if (p->bInCover) return;
    if (uncrouch && p->bIsCrouched) NativeUnCrouch(p);
    if (p->CylinderComponent && p->CylinderComponent->CollisionRadius == p->CoverCollisionRadius) {
        ABioPawn_execRestoreCollisionFromCover_Parms rc;
        CallFunction(p, L"RestoreCollisionFromCover", &rc, true);
    }
}

void CoverGiveBack(APawn* pawn, CoverMemory& mem, char const* why) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || !mem.known || cover::GiveBackOff()) return void(mem = {});
    auto* const p = static_cast<ABioPawn*>(pawn);
    int const requestsBefore = p->nCoverLeanRequests;
    bool const wasIn = p->bInCover || p->CoverType != 0, wasCrouched = p->bIsCrouched != 0;
    p->nCoverLeanRequests = std::max(0, p->nCoverLeanRequests - static_cast<int>(mem.leanShare));
    if (wasIn) {
        p->bInCover = 1;
        ABioPawn_eventLeaveCover_Parms leave;
        CallFunction(p, L"LeaveCover", &leave, true);
    }
    StandUpFromCover(p, wasIn);
    if (mem.clearedNpcGate) p->bTestNPCCover = 1;
    if (wasIn || mem.leanShare || mem.clearedNpcGate) {
        counters::Add("net: cover: a copy given back", PathOf(pawn));
        Log("net: cover: %s given back (%s): lean requests %d -> %d, in cover %d -> %d, crouched %d -> %d, radius %.1f, NPC gate %s", PathOf(pawn).c_str(), why,
            requestsBefore, p->nCoverLeanRequests, wasIn ? 1 : 0, p->bInCover ? 1 : 0, wasCrouched ? 1 : 0, p->bIsCrouched ? 1 : 0,
            p->CylinderComponent ? p->CylinderComponent->CollisionRadius : -1.0f, mem.clearedNpcGate ? "set again" : "untouched");
    }
    mem = {};
}

bool IsDead(APawn* pawn) {
    if (!pawn->IsA(ABioPawn::StaticClass())) return false;
    auto* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    return behavior && behavior->m_bIsDead;
}

struct Snapshot {
    uint32_t sequence = 0;
    double hostTimeMs = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    float healRemaining = -1, healTotal = -1;
    std::vector<proto::ActorState> actors;

    proto::ActorState const* Find(uint32_t id) const {
        for (auto const& a : actors)
            if (a.id == id) return &a;
        return nullptr;
    }
};

using Placement = riders::Place;

struct SampleOf {
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    staged::At from{};
    uint32_t snapshot = 0;
    float desiredSpeed = -1;
    bool sprint = false;
};

using riders::WorldOf;
void MoverAbsent(APawn* pawn, uint32_t key, SampleOf const& of, uint32_t id, char const* who);
struct DrivenHold;
bool SceneHolds(APawn* pawn, DrivenHold& h, Placement const& at, SampleOf const& of);
uint16_t ClientPlacementDiffers(proto::StateCheck const& msg);
struct InputShare;
extern InputShare g_share;
void InputShareFill(proto::StateCheck& m);
bool ResolveInputShare();
uint16_t ClientInputDiffers(proto::StateCheck const& msg);
void InputShareNewWorld();
void RecordDrivenBase(uint32_t id, APawn* pawn, uint32_t sampledKey);
void DropDrivenBase(uint32_t id);
void FillPlace(APawn* pawn, float place[3], uint32_t* baseKey);

struct Delayed {
    double releaseMs;
    Snapshot snapshot;
};

float LerpAngle(int32_t a, int32_t b, float t) {
    int32_t d = ((b - a) % 65536 + 65536 + 32768) % 65536 - 32768;
    return static_cast<float>(a) + static_cast<float>(d) * t;
}

struct Interp {
    std::deque<Snapshot> buffer;
    std::deque<std::pair<double, double>> offsets;
    double clockOffsetMs = 0;
    double delayMs = kInterpolationDelayMs;
    bool haveOffset = false;
    unsigned held = 0;
    unsigned sprintHolds = 0;

    bool Current(uint32_t sequence) const {
        return buffer.empty() || sequence >= buffer.back().sequence;
    }

    void Push(Snapshot s, double now) {
        if (!buffer.empty() && s.sequence == buffer.back().sequence) {
            auto& actors = buffer.back().actors;
            actors.insert(actors.end(), s.actors.begin(), s.actors.end());
            return;
        }
        if (!Current(s.sequence)) return;
        offsets.emplace_back(now, s.hostTimeMs - now);
        while (now - offsets.front().first > kOffsetWindowMs) offsets.pop_front();
        double best = -1e18, worst = 1e18;
        for (auto const& [t, o] : offsets) best = std::max(best, o), worst = std::min(worst, o);
        clockOffsetMs = best;
        delayMs = std::max<double>(kInterpolationDelayMs, best - worst + kSnapshotIntervalMs);
        haveOffset = true;
        buffer.push_back(std::move(s));
        while (buffer.size() > 64) buffer.pop_front();
    }

    proto::ActorState const* Latest(uint32_t id, uint32_t* sequence = nullptr) const {
        for (auto it = buffer.rbegin(); it != buffer.rend(); ++it)
            if (proto::ActorState const* s = it->Find(id)) {
                if (sequence) *sequence = it->sequence;
                return s;
            }
        return nullptr;
    }

    bool Sample(uint32_t id, double now, Placement* at, FRotator* rot, FVector* vel, uint8_t* physics = nullptr, SampleOf* of = nullptr) {
        if (buffer.empty() || !haveOffset) return false;
        double renderTime = now + clockOffsetMs - delayMs;
        for (size_t i = 0; i + 1 < buffer.size(); ++i) {
            if (!(buffer[i].hostTimeMs <= renderTime && renderTime <= buffer[i + 1].hostTimeMs)) continue;
            proto::ActorState const* a = buffer[i].Find(id);
            proto::ActorState const* b = buffer[i + 1].Find(id);
            if (!a || !b) break;
            float t = static_cast<float>((renderTime - buffer[i].hostTimeMs) /
                                         std::max(1.0, buffer[i + 1].hostTimeMs - buffer[i].hostTimeMs));
            at->baseKey = b->baseKey;
            if (a->baseKey == b->baseKey) {
                at->place.X = a->place[0] + (b->place[0] - a->place[0]) * t;
                at->place.Y = a->place[1] + (b->place[1] - a->place[1]) * t;
                at->place.Z = a->place[2] + (b->place[2] - a->place[2]) * t;
            } else {
                at->place = {b->place[0], b->place[1], b->place[2]};
            }
            *rot = {};
            rot->Pitch = static_cast<int>(LerpAngle(a->rotation[0], b->rotation[0], t));
            rot->Yaw = static_cast<int>(LerpAngle(a->rotation[1], b->rotation[1], t));
            rot->Roll = static_cast<int>(LerpAngle(a->rotation[2], b->rotation[2], t));
            vel->X = b->velocity[0], vel->Y = b->velocity[1], vel->Z = b->velocity[2];
            if (physics)
                *physics = a->physics == proto::kPhysicsInterpolating || b->physics == proto::kPhysicsInterpolating ? proto::kPhysicsInterpolating : b->physics;
            if (of)
                of->from = {buffer[i].kismetWorld, buffer[i].pass}, of->kismetWorld = buffer[i + 1].kismetWorld, of->pass = buffer[i + 1].pass, of->snapshot = buffer[i + 1].sequence,
                of->desiredSpeed = b->desiredSpeed, of->sprint = b->sprint;
            return true;
        }
        for (auto it = buffer.rbegin(); it != buffer.rend(); ++it) {
            if (proto::ActorState const* s = it->Find(id)) {
                at->baseKey = s->baseKey;
                at->place = {s->place[0], s->place[1], s->place[2]};
                *rot = {};
                rot->Pitch = s->rotation[0], rot->Yaw = s->rotation[1], rot->Roll = s->rotation[2];
                *vel = {};
                if (physics) *physics = s->physics;
                if (of) of->from = {it->kismetWorld, it->pass}, of->kismetWorld = it->kismetWorld, of->pass = it->pass, of->snapshot = it->sequence, of->desiredSpeed = s->desiredSpeed, of->sprint = s->sprint;
                if (s->sprint && sprintHolds++ < 10)
                    Log("net: actor %u's newest state held while it sprints (%.0f ms past its snapshot's time)", id, renderTime - it->hostTimeMs);
                ++held;
                return true;
            }
        }
        return false;
    }
};

struct HostActor {
    uint32_t id;
    ObjRef<APawn> pawn;
    proto::ActorKind kind;
    uint8_t squadIndex;
    std::string path;
    std::string tag{};
    ObjRef<> squadSent{};
    bool squadKnown = false;
    bool memberSent = false;
    bool collisionKnown = false;
    uint8_t collisionSent = 0;
    bool dead = false;
    bool hideOwed = false;
    bool atWorldStart = false;
    uint32_t announcedIn = 0;
};

struct DrivenHold {
    bool held = false;
    unsigned physicsFound = 0;
    uint8_t found = 0;
    float fellAt = -1;
    uint8_t skipLined = 0;
    bool leftDown = false;
    float getUpAt = -1;
    bool getUpWarned = false;
    bool strandedWarned = false;
    bool endWarned = false;
    bool ragdollSkipped = false;
    bool easeOwed = false;
    bool easing = false;
    FVector easeOffset{};
    double easeStartMs = 0;
    double easeMs = 0;
};

struct ClientActor {
    proto::ActorKind kind;
    uint8_t squadIndex;
    std::string path;
    ObjRef<APawn> local;
    ObjRef<APawn> destroyedHere;
    uint8_t requestedSlot = 0xFF, requestedAction = 0xFF;
    CoverMemory cover;
    uintptr_t triedLevels = 0;
    bool keyed = false, keyWarned = false;
    bool placed = false;
    uint64_t maker = 0;
    uint32_t madePass = 0, madeN = 0, announcedGap = 0;

    bool puppet = false;
    ObjRef<AController> ai;
    unsigned applied = 0;
    unsigned repossessed = 0;
    bool seatWarned = false;
    DrivenHold hold;
    unsigned originHeld = 0;
    Placement lastDriven;
    int lastYaw = 0;
    bool haveDriven = false;
    unsigned ownMoves = 0;
    uint32_t hostSequence = 0;
    uint32_t handedBack = 0;
    Placement hostAt;
    uint8_t hostPhysics = 0;
    uint8_t hostCollision = 0;
    bool collisionKnown = false;
    ObjRef<APawn> collisionOn;
    uint8_t hostKismetWorld = 0;
    uint32_t hostPass = 0;
    bool goneHidden = false;
    proto::GoneReason goneReason = proto::GoneReason::Removed;
    bool hostDropped = false;
    bool markedDead = false;
    bool retaken = false;
    ObjRef<AController> passive;
    unsigned passiveFailed = 0;
    bool squadTold = false;
    bool squadMember = true;
    std::string squadPath;
    ObjRef<> squad;
    unsigned squadChanges = 0;
};

struct EventActor {
    uint32_t id = 0;
    bool player = false;
    std::string ref;
    bool Named() const { return id || player || !ref.empty(); }
};

struct Rate {
    unsigned last = 0;
    double lastMs = 0, perSecond = 0;
    double Update(unsigned count, double now) {
        if (now - lastMs >= 1000) {
            perSecond = lastMs && count >= last ? (count - last) * 1000.0 / (now - lastMs) : 0;
            last = count, lastMs = now;
        }
        return perSecond;
    }
};

struct DrivenAim {
    FRotator aim;
    unsigned frame;
};
struct HostOptionsSent {
    uint32_t world = 0;
    std::map<int, int32_t> sent;
};
struct HostProgressionSent {
    uint32_t world = 0;
    proto::ProgressionSquad squad;
    std::map<std::string, proto::ProgressionMember> members;
    std::vector<proto::ProgressionRecord> records;
    std::vector<std::string> squadTags;
    std::vector<proto::ProgressionNotice> notices;
    bag::List bag, pending;
    bool bagOver = false, pendingOver = false;
    unsigned noticeLines = 0;
};
struct ClientProgression {
    bool known = false;
    proto::ProgressionSquad squad;
    std::map<std::string, proto::ProgressionMember> members;
    std::map<std::string, ObjRef<APawn>> appliedTo;
    std::set<std::string> present;
    bool recordsKnown = false;
    std::vector<proto::ProgressionRecord> records;
    std::vector<std::string> squadTags;
    bool bagKnown = false, pendingKnown = false;
    bag::List bag, pending;
    bool listsDiverged = false;
    bool gearDiverged = false;
    std::set<std::string> gearHeld;
    unsigned lines = 0, listLines = 0, noticeLines = 0, gearLines = 0;
    bool deferred = false, menuDiverged = false;
};
struct StartedUse {
    ObjRef<ABioArtPlaceable> object;
    ObjRef<UBioPawnBehavior> user;
    UBioActive* active = nullptr;
};
struct HostUse {
    uint32_t interaction = 0;
    StartedUse use;
    bool skillGame = false;
    bool used = false;
    ObjRef<> handler;
    bool haveDecision = false;
    proto::UiDecision decision{};
    bool isMission = false;
    ObjRef<> mission;
    std::vector<ObjRef<>> events;
    bool paused = false;
    bool held = false;
    bool froze = false;
    bool frozeWas = false;
    bool savedWas = false;
};
struct ClientUse {
    uint32_t interaction = 0;
    bool granted = false;
    bool panel = false;
    StartedUse use;
    bool used = false;
    bool shepardOnly = false;
    bool paused = false;
};
constexpr int kSlots = net::kPlayerSlots;
static_assert(kSlots == session::kSlots, "net.hpp's number for the other files is the session's");

struct Corpse {
    ObjRef<AActor> self;
    uint32_t id;
    mecoop::unseen::Body<kSlots> unseen{};
};

uint32_t g_clientUseLast = 0;

struct SaveGate {
    uint32_t ableWorld = 0, ablePass = 0;
    double ableSinceMs = 0;
};

struct Remote {
    uint32_t id = 0;
    ObjRef<APawn> pawn;
    uint8_t requestedSlot = 0xFF, requestedAction = 0xFF;
    CoverMemory cover;
    uint32_t weaponSnapshot = 0;
    Interp interp;
    unsigned received = 0, applied = 0, staleEpoch = 0, forcedMoves = 0;
    unsigned sweeps = 0, sweepFrames = 0, sweepLines = 0;
    bool inSweep = false;
    float lastSpeed = 0;
    uint16_t epoch = 0;
    Placement lastDriven;
    bool haveDriven = false;
    bool forceNext = false;
    char const* forceWhy = "";
    uint32_t baseRecord = 0, baseRecordSnapshot = 0;
    bool suspended = false;
    struct KnockWatch {
        UObject const* pawn = nullptr;
        int last[6] = {};
    } knockWatch;
    struct CopyDown {
        double sinceMs = 0, hadMs = 0;
        float missingAt = -1;
        uint32_t knocks = 0;
        uint32_t pass = 0;
        uint8_t world = 0;
        bool placed = false, saidUp = false, warned = false;
    } down;
    uint8_t seenWorld = 0;
    uint32_t seenPass = 0;
    bool restoreTried = false;
    bool releaseOwed = false;
    double storyCheckMs = 0;
    DrivenHold hold;
    struct Fell {
        bool pending = false;
        uint8_t collision = 0;
    } fell;
};

struct LootOwed {
    ObjRef<ABioArtPlaceable> object;
    uint32_t interaction = 0;
};

struct Present {
    float gameTime = 0;
    uint8_t kismetWorld = 0;
    uint32_t pass = 0;
    bool hostCouldPause = false;
};

struct RosterEntry : proto::RosterPlayer, proto::RosterPlayerGame {};
struct RosterHere {
    std::vector<RosterEntry> players;
};

struct Peer {
    explicit Peer(int s) : slot(s) {}
    int slot = 0;
    session::Player& who() { return session::At(slot); }
    session::Player const& who() const { return session::At(slot); }
    bool awaitsLoad = false;
    bool joining = false;
    bool announce = false;
    unsigned resyncGiveUps = 0;
    int companionSlot = 1;
    std::string character;
    std::string chosen;
    std::vector<uint32_t> chosenBefore;
    bool picked = false;
    uint32_t offered = 0;
    bool offerSent = false;
    bool offerTurnedDown = false;
    HostUse use;
    std::vector<LootOwed> lootOwed;
    Remote remote;
    struct Pause {
        bool remote = false;
        uint8_t remoteMode = 0;
        std::string remotePanel;
        uint8_t remoteKismetWorld = 0;
        uint32_t remotePass = 0;
        proto::PausedUnit remoteUnit = proto::PausedUnit::None;
        uint32_t remoteOpener = 0;
        bool remoteWheel = false;
        uint8_t remoteWheelMode = 0;
        proto::PartnerActivity remoteActivity = proto::PartnerActivity::None;
        uint8_t remoteBy = 0;
        uint64_t remoteCountdownTickMs = 0;
        proto::PauseState sent;
        bool partnerHolds = false;
    } pause;
    brake::TooSlow brakes;
    Present present;
    struct World {
        uint8_t peer = 0, newestPeer = 0, pendingPeer = 0;
        bool peerKnown = false, newestKnown = false, pendingKnown = false;
        uint8_t stalePeer = 0;
        bool stalePeerKnown = false;
        unsigned droppedStalePeer = 0;
    } world;
    struct Load {
        bool settled = false;
        std::string remoteMap;
        uint32_t remoteResync = 0;
        uint8_t remoteWorld = 0;
        bool remoteWorldKnown = false;
        bool waitLoading = false;
        uint32_t syncFrom = 0;
    } load;
    check::Verdict sync;
};

struct State {
    bool running = false;
    bool clientWelcomed = false;
    int answering = 0;
    bool clientWasDriven = false;
    std::array<Peer, kSlots> peers{Peer(1), Peer(2)};
    RefusedJoin lobbyRefused;
    bool anyInterface = false;
    uint16_t port = mecoop::proto::kDefaultPort;
    double startMs = 0;
    double nextSnapshotMs = 0;
    double nextApplyMs = 0;
    uint32_t sequence = 0;

    std::map<APawn*, DrivenAim> drivenAim;
    struct ShotIn {
        proto::ShotAim shot;
        uint32_t burst = 0;
    };
    std::map<uint32_t, ShotIn> shotsIn;
    struct OwnShot {
        AActor* weapon = nullptr;
        proto::ShotAim shot;
    };
    std::map<uint32_t, OwnShot> shotsOut;
    std::map<uint32_t, uint32_t> fireBursts;
    std::unordered_map<AActor*, Corpse> corpses;
    std::set<std::string> deathRecord;
    HostOptionsSent hostOptions;
    HostProgressionSent hostProgression;
    ClientProgression clientProgression;
    std::deque<std::pair<uint32_t, std::vector<std::string>>> checkSquads;
    bool recordsStopped = false;
    double castLogMs = 0;
    ClientUse clientUse;
    double lastTickMs = 0;

    std::vector<HostActor> hostActors;
    bool hostTableBuilt = false;
    unsigned tableAddLines = 0, tableDropLines = 0;
    unsigned reviveLines = 0;
    unsigned destroyNameLines = 0;
    unsigned nativeSpawnLines = 0, nativeNamedLines = 0, nativeTypeLines = 0, actorPathLines = 0, destroyedDeathLines = 0;
    std::vector<std::string> deadPaths;
    uint32_t nextId = kShepardId;
    std::unordered_map<std::string, uint32_t> hostIds;

    std::map<uint32_t, ClientActor> clientActors;

    int latencyMs = 0;
    int lossPercent = 0;
    std::mt19937 rng{12345};
    std::deque<Delayed> delayed;

    Interp interp;

    unsigned hostCopyWatchLines = 0;

    struct Join {
        bool active = false;
        int squadIndex = 1;
        std::string character;
        std::string asked;
        proto::JoinStart start = proto::JoinStart::HostSave;
        bool awaitingHostLoad = false;
        bool awaitingSave = false;
        bool newCareer = false;
        bool ownWorld = false;
        std::deque<proto::EquipEvents> heldEquip;
        session::LobbyInfo::Link link = session::LobbyInfo::Link::Connecting;
        RefusedJoin refused;
        std::string address;
        struct HostScreen {
            bool known = false;
            uint8_t world = 0;
            bool told = false;
            bool down = false;
            uint32_t downAfter = 0;
            double dropAtMs = 0;
            bool waits = false;
        } hostScreen;
        bool byCode = false;
        std::string helloName;
        int slot = 0;
        RosterHere roster;
        std::string rosterText;
        std::array<bool, kSlots + 1> joinedPending{};
        struct World {
            bool requested = false, granted = false;
            uint32_t controlledId = 0, shepardId = 0;
            std::set<std::string> pendingDeaths;
            uintptr_t pendingDeathsLevels = 0;
            ObjRef<APawn> companion;
            ObjRef<AController> form;
            bool taken = false;
            bool repossessTried = false;
            ObjRef<APawn> shepard;
            std::set<uint32_t> refused;
            bool hostLetGo = false;
            std::string leftTag;
            std::wstring leftName;
            std::string grantTag;
            std::wstring grantName;
            unsigned grantScreens = 0;
            uint32_t offered = 0;
            bool offerKnown = false;
            bool hostStory = false;
            bool settleSceneChecked = false;
            DrivenHold shepardHold;
            double hostStoryEndedMs = 0;
            bool spectateScene = false;
            bool ownStory = false;
            bool haveStood = false;
            FVector stood{};
            std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> driveBases;
            unsigned placementLines = 0;
            unsigned inputLines = 0;
            struct Fell {
                bool pending = false;
                char const* why = nullptr;
                FVector at{};
                uint8_t physics = 0;
                float missSince = -1;
                float missFor = 0;
                bool haveCollision = false;
                uint8_t collision = 0;
                bool havePutAt = false;
                FVector putAt{};
                bool gaveUp = false;
                unsigned tries = 0;
                bool comingLogged = false;
                bool falling = false;
                FVector fallFrom{};
            } fell;
            struct HeldMove {
                bool on = false;
                proto::ForcedMove msg;
                ObjRef<APawn> pawn;
                uint8_t physics = 0;
                std::string waiting;
                double sinceMs = 0;
            } heldMove;
        } world;
        uint32_t sequence = 0;
        unsigned sent = 0, shepardApplied = 0, forcedMoves = 0;
        unsigned spectatePasses = 0, spectateNoShepard = 0, spectateNoSample = 0, spectateDriven = 0;
        double nextSendMs = 0;
        double nextShepardFailLog = 0;
        uint16_t epoch = 0;
    } join;

    struct Pause {
        bool localSent = false;
        uint8_t localMode = 0;
        std::string localPanel;
        proto::PausedUnit localUnit = proto::PausedUnit::None;
        uint32_t localOpener = 0;
        uint8_t localUnitWorld = 0;
        uint32_t localUnitPass = 0;
        bool unitHold = false;
        std::string unitLogged;
        bool unitDiverged = false;
        bool waitingLogged = false;
        bool applied = false;
        enum class Form : uint8_t { Pauser, Menu } form = Form::Pauser;
        bool stallApplied = false;
        bool localWheel = false;
        proto::PartnerActivity localActivity = proto::PartnerActivity::None;
        bool activityOwed = false;
        uint8_t sentKismetWorld = 0;
        uint32_t sentPass = 0;
        bool ours = false;
        bool wasCovered = false;
        bool wheelsIgnoredLogged = false;
        unsigned sent = 0, received = 0;
    } pause;

    struct Load {
        std::string map;
        unsigned pcGeneration = 0;
        bool newWorld = false;
        bool clearing = false;
        unsigned clearingMapLoads = 0;
        double clearingMs = 0;
        bool inMapLoad = false;
        unsigned mapLoads = 0;
        uint32_t matchStarted = 0;
        bool ready = false;
        double sinceMs = 0;
        bool startPending = false, startWait = false;
        bool lateLogged = false;
        bool noPawnLogged = false;
        bool hostLoadFailed = false;
        bool retryNext = false;
        proto::SaveReason noteReason = proto::SaveReason::HostLoad;
        bool noteOwed = false;
        uint32_t noteSequence = 0;
        std::string lastLoadName, worldSave;
        bool startWaiting = false;
        uint32_t startResync = 0;
        uint32_t hostGaveUp = 0;
        bool minStepDue = false;
        uint8_t meetWorld = 0;
        bool meetKnown = false;
        std::string startCancel;
        std::wstring waitLineFor;
        int waitLineLeft = 0;
        bool holding = false;
        double holdSinceMs = 0;
        bool syncSent = false;
        uint32_t syncSequence = 0;
        double syncSentMs = 0;
        uint32_t syncPending = 0;
        proto::WorldCause cause = proto::WorldCause::Unshared;
        std::string causeMap, causeArea, causeStartPoint;
        bool careerStarting = false;
    } load;

    struct Resync {
        enum class Phase { None, WaitAble, Saving, Sent };
        Phase phase = Phase::None;
        bool joining = false;
        ladder::LadderAsks asks;
        bool ownLoad = false;
        bool retry = false;
        bool hostLoadIssued = false, hostLoaded = false, scanned = false;
        double hostLoadMs = 0;
        bool clientLoads = false;
        ladder::LadderAsks asksAfter;
        std::string name;
        std::string ownName;
        std::string issuedLoad;
        std::wstring file;
        ObjRef<UBioSaveGame> game;
        FILETIME before{};
        uint32_t sequence = 0;
        double sinceMs = 0;
        std::string reasonLogged;
        SaveGate gate;
        enum class ClientPhase { None, WaitRecord, Loading };
        ClientPhase clientPhase = ClientPhase::None;
        std::string loadName;
        bool loadAnswersLadder = false;
        unsigned travelDueAt = 0, mapLoadsAtReturn = 0;
        unsigned controllerDueAt = 0;
    } resync;
    uint32_t resyncSequence = 0;
    struct ZoneSave {
        enum class Phase { None, Due, Saving };
        Phase phase = Phase::None;
        std::string map;
        SaveGate gate;
        std::string reasonLogged;
        ObjRef<UBioSaveGame> game;
        double sinceMs = 0;
    } zoneSave;

    struct QuickCopy {
        enum class Phase { None, Quick, Due, Copy };
        Phase phase = Phase::None;
        bool again = false;
        uint32_t world = 0;
        std::wstring quickFile;
        FILETIME seen{};
        SaveGate gate;
        std::string reasonLogged;
        std::string name;
        ObjRef<UBioSaveGame> game;
    } quickCopy;

    bool hostSceneSent = false;

    struct World {
        uint8_t own = 0;
        bool syncing = false;
        unsigned droppedSource = 0, droppedStale = 0, droppedUnsynced = 0, logged = 0;
        unsigned oneShotLogged = 0;
        std::vector<unsigned> endingOneShots;
        unsigned withheld = 0, withheldOneShots = 0;
        char const* withheldWhy = nullptr;
    } world;
    struct Areas {
        std::vector<ABioTriggerStream*> volumes;
        UObject* level = nullptr;
        unsigned pcGeneration = ~0u;
        std::vector<std::string> shown;
        bool haveShown = false;
        unsigned catchUps = 0, catchUpFailed = 0;
        unsigned doorLocks = 0, doorLockFailed = 0, doorLockInside = 0;
        unsigned voidPutBacks = 0;
    } areas;
    struct Wall {
        Placement last{};
        FVector unitFrom{};
        bool unitHave = false;
        unsigned unitMoves = 0, unitLines = 0, jumpLines = 0;
        bool lastHidden = false;
        uint16_t epoch = 0;
        bool have = false, blocking = false;
        unsigned frames = 0, stops = 0;
    } wall;
    struct LevelWatch {
        ObjRef<AWorldInfo> world;
        unsigned pcGeneration = ~0u;
        struct Level {
            ObjRef<> self;
            SFXName package{};
            uint8_t bits = 0;
            double askedShowMs = 0, askedLoadMs = 0;
            bool seen = false;
            bool stateLogged = false;
            unsigned collectCallsAtAsk = 0;
            bool nothingBrings = false;
            bool nothingLogged = false;
        };
        std::unordered_map<ULevelStreaming*, Level> levels;
        std::vector<ULevelStreaming*> order;
        bool stateControlled = false;
        bool statesOwed = false;
    } levelWatch;

    unsigned sent = 0, received = 0, dropped = 0, setLocationFailed = 0;
    unsigned announced = 0, gone = 0;
    double lastFrameEndMs = 0;
    unsigned frameStarts = 0, frameEnds = 0, frameEndsNotLive = 0;
    unsigned frames = 0;
    bool frameEnded = false;
    float lastFrameGameTime = 0, frameGameDelta = 0;
    unsigned frameGeneration = ~0u;
    struct HostConversation {
        std::string conversation, ownerPath, targetPath;
        uint32_t run = 0;
        uint32_t ownerId = 0, targetId = 0;
        double arrivedMs = 0;
        uint32_t gap = 0;
        bool started = false;
    };
    std::vector<HostConversation> gapStarts;
    uint32_t convRun = 0;
    struct Sync {
        double nextCheckMs = 0;
        std::vector<std::string> actorIssues;
        std::vector<std::string> statusIssues;
        std::vector<std::string> animIssues;
        uint64_t statusPlace = 0;
        uint64_t animPlace = 0;
        std::string knockWhy;
        uint64_t knockPlace = 0;
        std::vector<proto::GameOption> hostOptions;
    } sync;
    unsigned sceneFrames = 0;
    double nextLevelCheckMs = 0;
    struct {
        Rate sent, received, remote, bytesOut, bytesIn, passes;
    } rates;
};
State g;

using session::PlayersIn;

Peer& SlotPeer(int slot) { return g.peers[static_cast<size_t>(slot - 1)]; }

Peer* PeerOf(link::Conn conn) {
    if (!conn) return nullptr;
    if (!HostRole()) return conn == link::ToHost() ? &g.peers[0] : nullptr;
    session::Player const* const who = session::Holding(conn);
    return who ? &SlotPeer(who->slot) : nullptr;
}

Peer& Other() {
    if (HostRole())
        for (Peer& p : g.peers)
            if (p.who().conn) return p;
    return g.peers[0];
}

bool AnyUseFroze() {
    for (Peer const& p : g.peers)
        if (p.use.froze) return true;
    return false;
}

bool OtherPlayerDrives(Peer const& p, APawn const* pawn) {
    if (!pawn) return false;
    for (Peer const& q : g.peers)
        if (&q != &p && q.who().conn && q.remote.pawn.Raw() == pawn) return true;
    return false;
}

bool DrivenBy(Peer const& p, link::Conn peer) {
    return p.remote.id && peer && peer == p.who().conn;
}

Peer* DriverOf(AActor const* actor) {
    if (!actor) return nullptr;
    for (Peer& q : g.peers)
        if (q.remote.id && q.remote.pawn.Is(actor)) return &q;
    return nullptr;
}
bool IsPlayersCompanionId(uint32_t id) {
    if (!id) return false;
    for (Peer const& q : g.peers)
        if (q.remote.id == id) return true;
    return false;
}

unsigned g_aimAnswered = 0;

void ApplyAim(APawn* pawn, proto::ActorState const& s) {
    FRotator aim{s.aim[0], s.aim[1], 0};
    g.drivenAim[pawn] = {aim, g.frames};
    if (!pawn->IsA(ABioPawn::StaticClass())) return;
    constexpr float kRadians = 3.14159265f / 32768.0f;
    float pitch = aim.Pitch * kRadians, yaw = aim.Yaw * kRadians;
    static_cast<ABioPawn*>(pawn)->m_vAimDirection = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}

bool (*g_possessPawn)(APawn* pawn) = nullptr;
bool (*g_release)(APawn* ours) = nullptr;

void CallSimple(UObject* object, wchar_t const* name, void* parms, char const* site = __builtin_FUNCTION(), int line = __builtin_LINE()) {
    knockwatch::Site const named(site, line);
    CallFunction(object, name, parms, true);
}

using proto::MsgClass;

bool WorldNewer(uint8_t a, uint8_t b) {
    uint8_t d = static_cast<uint8_t>(a - b) & proto::kWorldGeneration;
    return d != 0 && d < 64;
}

void CombatNewWorld();

void BumpWorld(char const* why) {
    g.world.own = static_cast<uint8_t>(g.world.own + 1) & proto::kWorldGeneration;
    g_coverModuleWorld = false;
    g.world.logged = 0, g.world.oneShotLogged = 0;
    g.world.withheldOneShots = 0, g.world.withheldWhy = nullptr;
    CombatNewWorld();
    animbranch::Reset();
    Log("net: our world %u (%s)", g.world.own, why);
}

bool WorldLive() {
    return g.load.ready && !g.load.clearing;
}

bool EndingWorld() {
    return g.load.clearing && g.load.clearingMapLoads == g.load.mapLoads;
}

bool LossMatters(proto::Row const& row) {
    using T = proto::MsgType;
    return row.cls == MsgClass::Interaction && row.type != T::SyncVerdict && row.type != T::ScriptQuery && row.type != T::PathQuery &&
           row.type != T::PathAnswer && row.type != T::AgreeState;
}

void CountFireGateDrop(proto::Row const& row);
void CountFireNotSent(proto::Row const& row);

void WorldDropped(unsigned& counter, proto::Row const& row, char const* why) {
    ++counter;
    unsigned type = static_cast<unsigned>(row.type);
    if (LossMatters(row)) {
        if (g.world.oneShotLogged++ >= 20) return;
        if (!HostRole() && g.join.awaitingHostLoad)
            return Log("net: WARNING world: one-shot message %u %s: the host sent world traffic to a client waiting for its next load "
                       "(its gate failed)",
                       type, why);
        return Log("net: WARNING world: one-shot message %u %s (lost)", type, why);
    }
    if (g.world.logged++ < 40) Log("net: world: message %u %s", type, why);
}

void EndingWorldKept(proto::Row const& row) {
    ++g.world.droppedSource;
    unsigned const type = static_cast<unsigned>(row.type);
    g.world.endingOneShots.push_back(type);
    if (g.world.logged++ < 40) Log("net: world: one-shot message %u not sent: our load is ending the world it is about", type);
}

void EndingWorldGoesOn() {
    for (unsigned const type : g.world.endingOneShots)
        if (g.world.oneShotLogged++ < 20)
            Log("net: WARNING world: one-shot message %u not sent: our load was ending its world, and failed: the world goes on (lost)", type);
    g.world.endingOneShots.clear();
}

bool RecordsEndedForResync();
char const* WithoutWorld(Peer const& p) {
    auto const& r = g.resync;
    if (p.joining) return "the client has no world of ours (it joins with our save once we can save)";
    if ((r.phase == State::Resync::Phase::Saving || r.phase == State::Resync::Phase::Sent) && !r.hostLoaded)
        return "the client has no world of ours (both load our save; its world is our load's)";
    if (p.awaitsLoad) return "the client has no world of ours (it waits for our next load)";
    if (RecordsEndedForResync()) return "the client has no world of ours (a resync's save ended its stream; the fresh resync brings one)";
    return nullptr;
}

char const* PartnerWithoutWorld() {
    if (!HostRole()) return nullptr;
    if (!PlayersIn()) return link::ConnectedCount(link::Listening()) ? "no partner yet (no accepted hello)" : nullptr;
    char const* why = nullptr;
    for (Peer const& p : g.peers)
        if (p.who().conn && !(why = WithoutWorld(p))) return nullptr;
    return why;
}

char const* PeerWithoutWorld(link::Conn conn) {
    if (!HostRole()) return nullptr;
    if (!conn) return PartnerWithoutWorld();
    Peer const* p = PeerOf(conn);
    return p ? WithoutWorld(*p) : "no partner yet (no accepted hello)";
}

bool SyncWaitsFor(Peer const& p) {
    return p.who().conn && !WithoutWorld(p);
}

bool AnyUnsettled() {
    for (Peer const& p : g.peers)
        if (SyncWaitsFor(p) && !p.load.settled) return true;
    return false;
}

bool CheckPlayersSettled() {
    bool any = false;
    for (Peer const& p : g.peers) {
        if (!SyncWaitsFor(p)) continue;
        if (!p.load.settled) return false;
        any = true;
    }
    return any;
}

bool AnyStallHeld() {
    for (Peer const& p : g.peers)
        if ((HostRole() ? p.who().conn != nullptr : &p == &g.peers[0]) && silence::Of(p.slot).held) return true;
    return false;
}

std::wstring PeerName(Peer const& p) {
    return names::Slot(p.slot, p.who().name);
}

template <class Pred>
std::wstring PeerNames(Pred const& pred, size_t* count) {
    std::vector<std::wstring> named;
    for (Peer const& p : g.peers)
        if (p.who().conn && pred(p)) named.push_back(PeerName(p));
    *count = named.size();
    if (named.empty()) return {};
    if (named.size() == 1) return named[0];
    return text::W(text::Id::NamesAnd, {named[0], named[1]});
}

Peer const& ShownVerdict() {
    if (!HostRole()) return g.peers[0];
    auto rank = [](proto::SyncStatus s) { return s == proto::SyncStatus::OutOfSync ? 3 : s == proto::SyncStatus::InSync ? 1 : 2; };
    Peer const* shown = &Other();
    for (Peer const& p : g.peers)
        if (p.who().conn && rank(p.sync.status) > rank(shown->sync.status)) shown = &p;
    return *shown;
}

void WorldWithheld(proto::Row const& row, char const* why) {
    ++g.world.withheld;
    if (LossMatters(row)) ++g.world.withheldOneShots;
    if (g.world.withheldWhy && !strcmp(g.world.withheldWhy, why)) return;
    g.world.withheldWhy = why;
    Log("net: world: message %u not sent: %s", static_cast<unsigned>(row.type), why);
}

template <class M>
bool PartnerTakes() {
    if (!HostRole() || link::ConnectedCount(link::Listening()) == 0) return false;
    proto::Row const& row = proto::RowOf<M>();
    char const* why = PartnerWithoutWorld();
    if (why) WorldWithheld(row, why);
    return !why;
}

bool CreationAgreement(proto::Row const& row) {
    return (row.type == proto::MsgType::Agree || row.type == proto::MsgType::AgreeState) &&
           (mirror::Leading() || (mirror::Following() && !mirror::GaveUp()));
}

bool SendGateOurWorld(proto::Row const& row) {
    MsgClass c = row.cls;
    if (c == MsgClass::PassStream || CreationAgreement(row)) return true;
    if (LossMatters(row) && EndingWorld() && !g.world.syncing) return CountFireNotSent(row), EndingWorldKept(row), false;
    if ((c == MsgClass::WorldState || c == MsgClass::Interaction) && !WorldLive() && !g.world.syncing)
        return CountFireNotSent(row), WorldDropped(g.world.droppedSource, row, "not sent: our world isn't live (a load clears or builds it)"), false;
    return true;
}

char const* SendGateReceiver(proto::Row const& row, link::Conn to) {
    if (row.cls == MsgClass::PassStream || row.cls == MsgClass::Session || g.world.syncing || CreationAgreement(row)) return nullptr;
    return PeerWithoutWorld(to);
}

bool SendGate(proto::Row const& row, link::Conn to) {
    MsgClass c = row.cls;
    if (c == MsgClass::PassStream || CreationAgreement(row)) return true;
    if (!SendGateOurWorld(row)) return false;
    if (char const* why = SendGateReceiver(row, to)) return WorldWithheld(row, why), false;
    if (!HostRole() && c != MsgClass::Session && !g.world.syncing && g.join.ownWorld)
        return CountFireNotSent(row), WorldWithheld(row, "our world isn't the host's until our load of its save"), false;
    return true;
}

static_assert(proto::kReliableCapacity == link::kMaxPacket, "the reliable channel's capacity is ENet's packet limit");

void LinkSnapshotOut(link::Host h);
bool CopiesOrderedArrived(link::Event const& e);
void CopiesDrain(link::Conn peer, double now);

bool g_hostWorldKept = false;
struct MainMenuOwed {
    bool owed = false;
    bool issued = false;
    char const* why = "";
    double levelsSince = 0;
} g_mainMenu;
constexpr uintptr_t kEngineFlagsRva = 0x16be7b0;
constexpr uint32_t kReturnToMenuFlag = 0x10000;
void LinkPassQueued();
void LinkPassFlushed();

size_t SendBytes(link::Conn peer, proto::Row const& row, std::vector<uint8_t> const& bytes, bool note = true) {
    if (!peer) return 0;
    if (note && row.channel == proto::Channel::State && row.type != proto::MsgType::Heartbeat) LinkSnapshotOut(link::HostOf(peer));
    return outbox::Send(peer, row.channel, bytes, NowMs());
}

template <class M>
size_t SendMsg(link::Conn peer, M const& msg, wire::RefEncoder* refs = nullptr) {
    proto::Row const& row = proto::RowOf<M>();
    if (!peer) return 0;
    if (!SendGate(row, HostRole() ? peer : nullptr)) return 0;
    std::vector<uint8_t> bytes;
    if (!stream::Encode(msg, bytes, refs)) return 0;
    return SendBytes(peer, row, bytes);
}

template <class M, class Per = std::nullptr_t>
size_t SendAll(M const& msg, Per per = nullptr) {
    if (!HostRole()) return 0;
    proto::Row const& row = proto::RowOf<M>();
    if (!SendGateOurWorld(row)) return 0;
    if (!PlayersIn()) {
        if (char const* why = SendGateReceiver(row, nullptr)) WorldWithheld(row, why);
        return 0;
    }
    std::vector<uint8_t> bytes;
    char const* withheld = nullptr;
    size_t sent = 0;
    bool sentOne = false;
    for (Peer& p : g.peers) {
        if (!p.who().conn) continue;
        if (char const* why = SendGateReceiver(row, p.who().conn)) {
            withheld = why;
            continue;
        }
        if constexpr (std::is_same_v<Per, std::nullptr_t>) {
            if (bytes.empty() && !stream::Encode(msg, bytes, nullptr)) return 0;
        } else {
            M own = msg;
            per(p.who().conn, own);
            bytes.clear();
            if (!stream::Encode(own, bytes, nullptr)) return 0;
        }
        if (size_t b = SendBytes(p.who().conn, row, bytes, !sentOne)) sent = b, sentOne = true;
    }
    if (withheld) WorldWithheld(row, withheld);
    return sent;
}

template <class M>
size_t SendRelay(M const& msg, Peer const& from) {
    size_t sent = 0;
    if (!HostRole()) return 0;
    for (Peer& p : g.peers)
        if (p.who().conn && &p != &from)
            if (size_t bytes = SendMsg(p.who().conn, msg)) sent = bytes;
    return sent;
}

ObjRef<> g_profile;
void HostProfileTick() {
    if (g_profile.Get()) return;
    g_profile = nullptr;
    ABioWorldInfo* world = World();
    if (!world) return;
    ABioWorldInfo_execGetBioGamerProfile_Parms parms;
    CallFunction(world, L"GetBioGamerProfile", &parms, true);
    if (parms.ReturnValue) g_profile = parms.ReturnValue;
}

int g_resyncWorld = -1;

}

uint8_t EnvelopeWorld() {
    return static_cast<uint8_t>((g.world.own & proto::kWorldGeneration) | (g.world.syncing ? proto::kWorldSyncPoint : 0));
}

bool RecordMayGo(proto::Row const& row) {
    return SendGate(row, nullptr);
}

size_t SendRecord(link::Conn to, proto::Row const& row, std::vector<uint8_t> const& bytes) {
    return SendBytes(to, row, bytes);
}

void RecordsStopped() {
    g.recordsStopped = true;
}

void PassQueued() {
    LinkPassQueued();
}

void PassFlushed() {
    LinkPassFlushed();
}

void HostWorldBegins(uint32_t world) {
    if (g.load.cause == proto::WorldCause::Resync) {
        for (Peer& p : g.peers) {
            if (p.sync.status == proto::SyncStatus::OutOfSync) {
                Log("net host: resync %u: the out-of-sync report of slot %d was on our last world: cleared", g.resync.sequence, p.slot);
                p.sync.status = proto::SyncStatus::Checking, p.sync.mismatch = 0, ladder::Where().clear();
            }
            p.sync.partnerAwaitsSave = false;
        }
        g_resyncWorld = static_cast<int>(world & 0xff);
    } else {
        g_resyncWorld = -1;
    }
}

void FillWorldBegin(proto::WorldBegin& m, uint32_t from) {
    m.cause = g.load.cause;
    m.resync = m.cause == proto::WorldCause::Resync ? g.resync.sequence : 0;
    m.map = g.load.causeMap;
    if (m.cause == proto::WorldCause::MapChange)
        m.fromWorld = static_cast<uint8_t>(from), m.area = g.load.causeArea, m.startPoint = g.load.causeStartPoint;
}

void HostWorldBegan(proto::WorldBegin const& m) {
    if (m.cause == proto::WorldCause::NewCareer) {
        if (UObject* profile = g_profile.Get()) rec::AddCareerProfileRows(profile);
        else Log("net host: WARNING a new career without our account profile known: its values don't go to the client");
    }
}

namespace {

stream::RecordStream g_records;
bool RecordsEndedForResync() {
    return g_records.EndedForResync();
}

bool WorldAccept(proto::Row const& row, uint8_t world, Peer& from) {
    MsgClass c = row.cls;
    if (c == MsgClass::Session || c == MsgClass::PassStream || CreationAgreement(row)) return true;
    uint8_t gen = world & proto::kWorldGeneration;
    Peer::World& w = from.world;
    if (w.newestKnown && WorldNewer(w.newestPeer, gen)) {
        CountFireGateDrop(row);
        WorldDropped(g.world.droppedStale, row, "dropped: from an older world of the other side");
        return false;
    }
    if (!w.newestKnown || WorldNewer(gen, w.newestPeer)) {
        w.newestPeer = gen, w.newestKnown = true;
        if (HostRole()) Log("net: world: player %d's world %u", from.slot + 1, gen);
        else Log("net: world: the other side's world %u", gen);
    }
    if (world & proto::kWorldSyncPoint) return true;
    if (HostRole() && w.stalePeerKnown && gen == w.stalePeer) {
        if (w.droppedStalePeer++ == 0)
            Log("net host: world: player %d's messages from its world %u (before our new world) dropped until its next sync", from.slot + 1, gen);
        CountFireGateDrop(row);
        return false;
    }
    bool synced = (w.peerKnown && gen == w.peer) || (w.pendingKnown && gen == w.pendingPeer) || (!w.peerKnown && HostRole());
    if (synced && WorldLive()) return true;
    CountFireGateDrop(row);
    WorldDropped(g.world.droppedUnsynced, row,
                 synced ? "dropped: our world isn't live" : "dropped: from a world of the other side our last sync point wasn't of");
    return false;
}

void HostResyncStart(char const* why, bool joining, bool ownLoad = false);
bool HostFirstCheckFirst();
void HostResyncRelease(char const* why, Peer* failed = nullptr);
void ClientResyncGiveUp(char const* why);
void HostLoadFailed(char const* why);
void HostOnSaveLoading(Peer& p, proto::SaveLoading const& m);
void ClientOnSaveFile(proto::SaveFile const& m);
void ForgetHostSaves(char const* why);
void HostSavesRescanTick();
void HostOnUseRequest(Peer& p, proto::UseRequest const& m);
bool PausedHackBesides(Peer const& p);
void HostOnUiDecision(Peer& p, proto::UiDecision const& m);
void HostUseReset(Peer& p, char const* why);
void HostUseMapLoad(Peer& p);
void HostLootNewWorld();
void ClientOnUseResult(proto::UseResult const& r);
void ClientUseReset();
void ClientUseHostGone();
void ClientSessionEnd(char const* why);
bool InteractionScriptOverride(UObject* self, FFrame* stack, void* result);
bool MenuPauseScriptOverride(UObject* self, FFrame* stack, void* result);
bool MenuPauseResolve();
void InteractionOnScriptCall(UObject* self, FFrame* stack);
bool InteractionInstall();
UFunction* g_clearCurrentGame = nullptr;
UFunction* g_bioStartMatch = nullptr;
void GameOverOnScriptCall(FFrame* stack);
extern bool g_applyingGameOver;
void ClientBlockAutoSave(bool session);
void ControlsWatch(char const* why);
void ControlsTick();
void ClientStasisTick();
bool BlocksInstall();
void BlocksNewSession();
UFunction* g_gameOverHandleEvent = nullptr;
UBioSFPanel* GameOverPanel(UBioSFManager** manager);
void ClientLeaveGameOver();
void ClientSaveLoaded();
bool StartLoad(std::string const& name, bool leaveGameOver);
void HostControlRequest(Peer& p, uint32_t id);
void HostReleaseRemote(Peer& p, char const* why);
bool LocalStoryMode();
uint8_t StoryModeCode();
void HostSendPlotState();
void PauseReceived(Peer& p, proto::PauseState const& msg);
void HostOnVerdict(Peer& p, proto::SyncVerdict const& v);
void SendMapReady(link::Conn peer, int secondsLeft = 0);
EventActor DescribeVarObject(UObject* o);
UObject* FindObjectByPath(std::string const& path);
bool DescribeMember(UObject* o, proto::ObjectRef& ref);
UObject* ResolveRefHere(proto::ObjectRef const& ref, std::string const& path);
void PlayerSwapEnd(char const* why);
void SetActorCollision(AActor* actor, uint8_t bits);
bool PutCollisionBack(APawn* p, uint8_t before);
void PlayerSwapScriptCall(UObject* self, FFrame* stack);
void SwapLogsNewSession();

}

void BeginHostCall() {
    g_records.BeginCall();
    rec::NoteHostCall();
}

void EndHostCall() {
    g_records.EndCall();
}

namespace {
void ClientOnSyncDone(proto::SyncDone const& m, uint8_t world);
void HostOnHit(link::Conn peer, proto::Hit const& m);
void OnFireStateReceived(Peer& from, proto::FireState const& m, bool taken);
void OnMapReady(Peer& p, proto::MapReady const& m);
void HostOnExistsAsk(proto::ExistsAsk const& m, link::Conn peer);
void ClientOnExistsDetail(proto::ExistsDetail const& m);
void HostOnCorpseUnseen(Peer& p, uint32_t id, std::string const& ref);
void ClientOnActorDestroyed(uint32_t id, std::string const& ref, bool held);
void ForgetHeldRemovals();
std::vector<uint32_t> HostBodyKeys();
void ClientCheckHeldRemovals(std::vector<uint32_t> const& hostBodies);
void ClientOnActorSpawned(proto::ActorSpawned const& m);
void HostNoteCorpse(APawn* pawn, uint32_t id);
void HostForgetCorpse(APawn* pawn);
void ClientOnConvStart(proto::ConvStart const& m);
bool EndAi(ClientActor& a);
struct HeldPawn {
    ObjRef<APawn> pawn;
    ObjRef<AController> ai;
    ObjRef<AController> passive;
    uint8_t physics = 0;
    FVector at{};
    bool leftDown = false;
    unsigned regained = 0, physicsSet = 0, passiveFailed = 0;
};
std::vector<HeldPawn> g_held;
unsigned g_holdLines = 0;
void ClientHoldUnnamed();
void ReleaseHeld(char const* why);
void EndHeldAis();
bool LevelUnloadAsked(AActor* pawn);
void PuppetTakesHostCollision(uint32_t id, ClientActor& a, char const* when);
void ClientCollisionWrite();
UBioGlobalVariableTable* PlotTable();

std::string SquadTag(APawn* pawn) {
    char const* tag = pawn ? pawn->Tag.GetName() : nullptr;
    return tag ? tag : "";
}

void HostAnnounce(HostActor& a) {
    APawn* const pawn = a.pawn.Held();
    std::string key = a.kind == proto::ActorKind::LevelActor ? a.path : a.kind == proto::ActorKind::SquadMember ? a.tag : "";
    proto::ActorAnnounce m{a.id, a.kind, a.squadIndex, key};
    m.placed = a.kind == proto::ActorKind::LevelActor && pawn && (kismet::IsLoadedActor(pawn) || a.atWorldStart);
    if (a.kind == proto::ActorKind::LevelActor && a.pawn.Get() && !kismet::IsLoadedActor(pawn))
        m.keyed = rec::MadeKeyOf(pawn, &m.maker, &m.madePass, &m.madeN);
    a.announcedIn = g_records.StreamWorld();
    a.announcedIn = g_records.Stamp(m, true);
    ++g.announced;
    if (a.dead && pawn) g_records.Stamp(proto::ActorGone{a.id, proto::GoneReason::Dead, kismet::ActorRef(pawn)}, true);
}

void HostEnsureAnnounced(HostActor& a) {
    uint32_t const world = g_records.StreamWorld();
    if (!world || a.announcedIn == world) return;
    static unsigned lines = 0;
    if (lines++ < 20) Log("net host: id %u (%s) named in Kismet world %u, announced first (it was in %u)", a.id, a.path.c_str(), world, a.announcedIn);
    HostAnnounce(a);
}

HostActor* HostActorById(uint32_t id) {
    for (HostActor& a : g.hostActors)
        if (a.id == id) return &a;
    return nullptr;
}

void HostSendDead(std::string const& path) {
    g_records.Stamp(proto::ActorDead{path});
}

bool InShownLevel(AActor* a, ABioWorldInfo* world) {
    UObject* level = a->Outer;
    if (level == world->Outer) return true;
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = world->StreamingLevels.GetData()[i]; l && l->LoadedLevel == level) return levelstate::Visible(levelstate::StageOf(l));
    return false;
}

std::array<uint32_t, net::kPlayerSlots> g_checkCompanions{};

bool g_companionGameOverOwed = false;
int g_companionGameOverSlot = 0;
unsigned g_tableWriters = 0;
struct TableWrite {
    TableWrite() { ++g_tableWriters; }
    ~TableWrite() { --g_tableWriters; }
    TableWrite(TableWrite const&) = delete;
    TableWrite& operator=(TableWrite const&) = delete;
};

bool HostTableLive() {
    return HostRole() && g.hostTableBuilt && !g.load.inMapLoad;
}

struct DestroyedPawn {
    mecoop::ObjRef<APawn> pawn;
    uint32_t id = 0;
    uint32_t unit = 0;
};
std::vector<DestroyedPawn> g_destroyedPawns;

DestroyedPawn const* HostDestroyedNow(AActor const* actor) {
    for (DestroyedPawn const& d : g_destroyedPawns)
        if (d.pawn.Is(actor)) return &d;
    return nullptr;
}

struct NativeSpawnInFlight {
    proto::NativeSpawner by{};
    std::vector<std::pair<ULevel*, unsigned>> counts;
    mecoop::ObjRef<AActor> keyed;
    uint32_t n = 0;
    proto::ActorSpawned stamped;
};
std::vector<NativeSpawnInFlight> g_nativeInFlight;

NativeSpawnInFlight* NativeSpawnOf(AActor const* a) {
    if (g_nativeInFlight.empty() || !a || !a->Outer || !a->Outer->IsA(ULevel::StaticClass())) return nullptr;
    auto const* level = static_cast<ULevel const*>(a->Outer);
    for (auto it = g_nativeInFlight.rbegin(); it != g_nativeInFlight.rend(); ++it) {
        bool const ofItsClass = it->by == proto::NativeSpawner::Beacon ? a->IsA(ABioPawn::StaticClass()) : a->IsA(ABioArtPlaceable::StaticClass());
        if (!ofItsClass) continue;
        for (auto const& [l, count] : it->counts)
            if (l == level && level->Actors.Count() > count && level->Actors.GetData()[count] == a) return &*it;
    }
    return nullptr;
}

bool HostWantsLevelPawn(APawn* p, ABioWorldInfo* world) {
    return p && world && !p->bDeleteMe && !HostDestroyedNow(p) && !p->bHidden && !IsDead(p) && InShownLevel(p, world) && !NativeSpawnOf(p);
}

struct Want {
    APawn* pawn;
    proto::ActorKind kind;
    uint8_t squadIndex;
};

std::vector<Want> SquadWant() {
    std::vector<Want> want;
    ABioPlayerSquad* squad = PlayerSquad();
    APawn* shepard = squad ? squad->m_playerPawn : nullptr;
    if (!shepard || shepard->bDeleteMe) return want;
    want.push_back({shepard, proto::ActorKind::Player, 0});
    for (unsigned m = 0; m < squad->Members.Count(); ++m) {
        APawn* member = squad->Members.GetData()[m].SquadMember;
        if (!member || member == shepard || member->bDeleteMe) continue;
        if (member->IsA(AVehicle::StaticClass())) {
            if (HostWantsLevelPawn(member, World())) want.push_back({member, proto::ActorKind::LevelActor, 0});
            continue;
        }
        want.push_back({member, proto::ActorKind::SquadMember, static_cast<uint8_t>(m)});
    }
    return want;
}

HostActor* HostEntryOf(APawn* p) {
    for (HostActor& a : g.hostActors)
        if (a.pawn.Is(p)) return &a;
    return nullptr;
}

HostActor& HostAddEntry(APawn* pawn, proto::ActorKind kind, uint8_t squadIndex, char const* why) {
    TableWrite writing;
    std::string path = PathOf(pawn);
    auto [known, fresh] = g.hostIds.try_emplace(path, g.nextId);
    if (fresh) ++g.nextId;
    g.hostActors.push_back(HostActor{known->second, pawn, kind, squadIndex, std::move(path)});
    HostActor& a = g.hostActors.back();
    a.tag = SquadTag(pawn);
    HostAnnounce(a);
    if (kind != proto::ActorKind::LevelActor)
        Log("net host: id %u = %s (%s %u%s)", a.id, a.path.c_str(), kind == proto::ActorKind::Player ? "player" : "squad slot", a.squadIndex,
            IsDead(pawn) ? ", dead" : "");
    else if (why && g.tableAddLines++ < 60)
        Log("net host: id %u = %s (%s)", a.id, a.path.c_str(), why);
    return a;
}

void HostRecordCollision(HostActor& a, APawn* pawn) {
    uint8_t const bits = CollisionBits(pawn);
    if (a.collisionKnown && bits == a.collisionSent) return;
    if (!rec::RecordCollision(pawn, bits)) return;
    static unsigned logged = 0;
    if (logged++ < 40 && a.collisionKnown)
        Log("net host: id %u's collision %s (was %s)", a.id, CollisionText(bits).c_str(), CollisionText(a.collisionSent).c_str());
    a.collisionKnown = true, a.collisionSent = bits;
}

void HostDropEntry(size_t i, char const* why, proto::GoneReason const* forced = nullptr) {
    TableWrite writing;
    HostActor& a = g.hostActors[i];
    APawn* const pawn = a.pawn.Get();
    proto::GoneReason reason = forced          ? *forced
                               : !pawn         ? proto::GoneReason::Removed
                               : IsDead(pawn)  ? proto::GoneReason::Dead
                               : pawn->bHidden ? proto::GoneReason::Hidden
                                               : proto::GoneReason::Removed;
    proto::ActorGone msg{a.id, reason};
    if (reason == proto::GoneReason::Dead && pawn) msg.deadRef = kismet::ActorRef(pawn), g.deadPaths.push_back(msg.deadRef);
    if (reason == proto::GoneReason::Hidden && pawn && a.kind != proto::ActorKind::Player && !IsPlayersCompanionId(a.id)) HostRecordCollision(a, pawn);
    if (a.kind != proto::ActorKind::LevelActor || g.tableDropLines++ < 60)
        Log("net host: id %u (%s) no longer synced (%s: %s)", a.id, pawn ? PathOf(pawn).c_str() : a.path.c_str(),
            reason == proto::GoneReason::Dead ? "dead" : reason == proto::GoneReason::Hidden ? "hidden" : "removed", why);
    g_records.Stamp(msg);
    ++g.gone;
    g.hostActors.erase(g.hostActors.begin() + static_cast<long>(i));
}

void HostBuildTable(char const* why) {
    if (!HostRole() || g.hostTableBuilt) return;
    TableWrite writing;
    std::vector<Want> const squad = SquadWant();
    ABioWorldInfo* world = World();
    if (squad.empty() || !world) return;
    g.hostTableBuilt = true;
    for (Want const& w : squad)
        if (!HostEntryOf(w.pawn)) HostAddEntry(w.pawn, w.kind, w.squadIndex, nullptr);
    for (HostActor& a : g.hostActors) a.atWorldStart = true;
    ForEachLevelActor([&](AActor* a) {
        if (!a->IsA(APawn::StaticClass())) return;
        auto* p = static_cast<APawn*>(a);
        if (!HostWantsLevelPawn(p, world) || HostEntryOf(p)) return;
        g.hostActors.push_back(HostActor{0, p, proto::ActorKind::LevelActor, 0, PathOf(p)});
        HostActor& added = g.hostActors.back();
        auto [known, fresh] = g.hostIds.try_emplace(added.path, g.nextId);
        if (fresh) ++g.nextId;
        added.id = known->second, added.tag = SquadTag(p), added.atWorldStart = true;
        HostAnnounce(added);
    });
    Log("net host: the synced table built (%s): %zu actors", why, g.hostActors.size());
}

uint32_t HostOfferRule(Peer const& p, std::vector<uint32_t> const& taken) {
    if (p.companionSlot == kNoCompanion) return 0;
    auto isTaken = [&](uint32_t id) { return std::find(taken.begin(), taken.end(), id) != taken.end(); };
    bool looked = false;
    APawn* locker = nullptr;
    auto lockers = [&](HostActor const& a, APawn* pawn) {
        if (!std::exchange(looked, true)) locker = inventory::LockerMember();
        if (!locker || pawn != locker) return false;
        counters::Add("net host: the crew locker's member not offered", a.tag);
        return true;
    };
    if (!p.chosen.empty()) {
        for (HostActor const& a : g.hostActors)
            if (a.kind == proto::ActorKind::SquadMember && a.pawn.Get() && a.tag == p.chosen &&
                std::find(p.chosenBefore.begin(), p.chosenBefore.end(), a.id) == p.chosenBefore.end() && !lockers(a, a.pawn.Get()))
                return a.dead || IsDead(a.pawn.Get()) || isTaken(a.id) ? 0 : a.id;
        return 0;
    }
    uint32_t first = 0;
    unsigned firstSlot = 0;
    for (HostActor const& a : g.hostActors) {
        APawn* const pawn = a.pawn.Get();
        if (a.kind != proto::ActorKind::SquadMember || !pawn || lockers(a, pawn) || isTaken(a.id)) continue;
        bool const ours = p.character.empty() ? a.squadIndex == p.companionSlot : a.tag == p.character;
        bool const dead = a.dead || IsDead(pawn);
        if (ours) {
            if (!dead) return a.id;
            counters::Add("net host: player 2's character lies dead: not offered until revived", a.tag);
            return 0;
        }
        if (!dead && (!first || a.squadIndex < firstSlot)) first = a.id, firstSlot = a.squadIndex;
    }
    return first;
}

void HostOffer(char const* why) {
    if (!HostRole()) return;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    if (rec::Position(&world, &pass, &inPass) && inPass) return;
    auto held = [](Peer const& p) { return p.remote.pawn.Get() && !p.remote.releaseOwed ? p.remote.id : 0u; };
    std::vector<Peer*> order;
    std::vector<uint32_t> taken;
    for (Peer& p : g.peers) {
        if (!p.who().conn) continue;
        order.push_back(&p);
        if (uint32_t const id = held(p)) taken.push_back(id);
    }
    std::sort(order.begin(), order.end(), [](Peer const* x, Peer const* y) { return x->who().joinOrder < y->who().joinOrder; });
    for (Peer* pp : order) {
        Peer& p = *pp;
        uint32_t id = held(p);
        if (!id && (id = HostOfferRule(p, taken)) && !(p.offerTurnedDown && id == p.offered)) taken.push_back(id);
        if (id == p.offered && p.offerSent) continue;
        p.offered = id, p.offerSent = true, p.offerTurnedDown = false;
        g_records.Stamp(proto::ControlOffer{id, static_cast<uint8_t>(p.slot)});
        HostActor const* a = id ? HostActorById(id) : nullptr;
        Log("net host: we offer the client %s (%s; slot %d%s%s%s)",
            a ? ("id " + std::to_string(id) + " (" + a->tag + ", our squad[" + std::to_string(a->squadIndex) + "])").c_str() : "no companion", why, p.slot,
            p.chosen.empty() ? "" : "; it chose ", p.chosen.c_str(), !p.chosen.empty() && !a ? ", not in our squad yet" : "");
    }
}

void HostNoteRemoteLeft(Peer& p, char const* why) {
    if (!p.remote.pawn.Kept() || p.remote.releaseOwed) return;
    p.remote.releaseOwed = true;
    g_records.Stamp(proto::CompanionReleased{p.remote.id, static_cast<uint8_t>(p.slot)});
    Log("net host: the client's companion id %u %s: released at its place", p.remote.id, why);
}

void HostScanSquad() {
    std::vector<Want> const want = SquadWant();
    if (want.empty()) return;
    ABioWorldInfo* world = World();
    for (size_t i = 0; i < g.hostActors.size();) {
        HostActor& a = g.hostActors[i];
        if (a.kind == proto::ActorKind::LevelActor) {
            ++i;
            continue;
        }
        bool inSquad = false;
        for (Want const& w : want) inSquad = inSquad || a.pawn.Is(w.pawn);
        if (inSquad) {
            ++i;
            continue;
        }
        for (Peer& p : g.peers)
            if (p.remote.id && a.id == p.remote.id) HostNoteRemoteLeft(p, "left our squad");
        if (APawn* const pawn = a.pawn.Get(); pawn && HostWantsLevelPawn(pawn, world)) {
            a.kind = proto::ActorKind::LevelActor, a.squadIndex = 0, a.tag = SquadTag(pawn), a.dead = false;
            a.squadKnown = false, a.squadSent = nullptr, a.collisionKnown = false;
            HostAnnounce(a);
            Log("net host: id %u (%s) left the player squad: a level pawn", a.id, a.path.c_str());
            ++i;
            continue;
        }
        HostDropEntry(i, "left the player squad");
    }
    for (Want const& w : want) {
        HostActor* a = HostEntryOf(w.pawn);
        if (!a) {
            HostAddEntry(w.pawn, w.kind, w.squadIndex, w.kind == proto::ActorKind::LevelActor ? "a car in the player squad" : nullptr);
            continue;
        }
        if (a->kind != w.kind) {
            a->kind = w.kind, a->squadIndex = w.squadIndex, a->tag = SquadTag(w.pawn);
            a->squadKnown = false, a->squadSent = nullptr, a->collisionKnown = false;
            HostAnnounce(*a);
            Log("net host: id %u (%s) joined the player squad (slot %u)", a->id, a->path.c_str(), a->squadIndex);
        } else if (a->kind == proto::ActorKind::SquadMember && a->squadIndex != w.squadIndex) {
            a->squadIndex = w.squadIndex;
            HostAnnounce(*a);
        }
    }
    HostOffer("our squad at this unit");
}

void HostScanLevels() {
    std::vector<ULevelStreaming*> const changed = rec::TakeChangedLevels();
    if (changed.empty()) return;
    ABioWorldInfo* world = World();
    if (!world) return;
    for (size_t i = 0; i < g.hostActors.size();) {
        HostActor& a = g.hostActors[i];
        APawn* const pawn = a.pawn.Get();
        if (a.kind != proto::ActorKind::LevelActor || (pawn && InShownLevel(pawn, world))) {
            ++i;
            continue;
        }
        HostDropEntry(i, "its level no longer shown");
    }
    for (ULevelStreaming* l : changed) {
        if (!l || !l->LoadedLevel || !levelstate::Visible(levelstate::StageOf(l))) continue;
        auto const& actors = l->LoadedLevel->Actors;
        for (unsigned k = 0; k < actors.Count(); ++k) {
            AActor* a = actors.GetData()[k];
            if (!a || !a->IsA(APawn::StaticClass())) continue;
            auto* p = static_cast<APawn*>(a);
            if (HostWantsLevelPawn(p, world) && !HostEntryOf(p)) HostAddEntry(p, proto::ActorKind::LevelActor, 0, "its level shown");
        }
    }
}

void HostScanHidden() {
    for (size_t i = 0; i < g.hostActors.size();) {
        HostActor& a = g.hostActors[i];
        APawn* const pawn = a.pawn.Get();
        if (!a.hideOwed) {
            ++i;
            continue;
        }
        a.hideOwed = false;
        if (pawn && pawn->bHidden) {
            HostDropEntry(i, "hidden in its unit");
            continue;
        }
        ++i;
    }
}

void HostSendDestroyed(AActor* pawn, bool held, UObject* by = nullptr);
void HostFlushDamage(AActor* which = nullptr, bool died = false, std::vector<uint64_t> const& running = {});
mecoop::ObjRef<AActor> g_scriptDestroying;
mecoop::ObjRef<AActor> g_deathEffectRemoving;

void HostPawnDestroyed(APawn* pawn) {
    TableWrite writing;
    HostFlushDamage(pawn);
    HostActor const* const entry = HostEntryOf(pawn);
    bool const squad = entry && entry->kind != proto::ActorKind::LevelActor;
    g_destroyedPawns.push_back({pawn, entry ? entry->id : 0u, rec::CurrentUnit()});
    for (Peer& p : g.peers)
        if (p.remote.pawn.Is(pawn)) HostNoteRemoteLeft(p, "was destroyed");
    proto::GoneReason const removed = proto::GoneReason::Removed;
    for (size_t i = 0; i < g.hostActors.size(); ++i)
        if (g.hostActors[i].pawn.Is(pawn)) {
            HostDropEntry(i, "destroyed", &removed);
            break;
        }
    if (g_scriptDestroying.Is(pawn) || squad) return;
    HostSendDestroyed(pawn, g_deathEffectRemoving.Is(pawn) && !rec::CurrentUnit());
}

void HostCheckTable() {
    if (!HostRole() || !g.hostTableBuilt) return;
    ABioWorldInfo* world = World();
    std::vector<Want> const squad = SquadWant();
    if (!world || squad.empty()) return;
    std::string missing, extra;
    unsigned missingCount = 0, extraCount = 0;
    auto name = [](std::string& list, unsigned& count, APawn* p, std::string const& path, char const* what) {
        if (count++ < 4)
            list += std::string(list.empty() ? "" : "; ") + path + (p ? " (" + kismet::ClassShortName(p) + ", level " + PathOf(p->Outer) + ")" : "") + ": " + what;
    };
    for (Want const& w : squad)
        if (!HostEntryOf(w.pawn)) name(missing, missingCount, w.pawn, PathOf(w.pawn), "in the player squad");
    ForEachLevelActor([&](AActor* a) {
        if (!a->IsA(APawn::StaticClass())) return;
        auto* p = static_cast<APawn*>(a);
        bool inSquad = false;
        for (Want const& w : squad) inSquad = inSquad || w.pawn == p;
        if (!inSquad && HostWantsLevelPawn(p, world) && !HostEntryOf(p)) name(missing, missingCount, p, PathOf(p), "shown, alive, in a shown level");
    });
    for (HostActor const& a : g.hostActors) {
        APawn* const p = a.pawn.Get();
        if (a.kind != proto::ActorKind::LevelActor) {
            bool inSquad = false;
            for (Want const& w : squad) inSquad = inSquad || a.pawn.Is(w.pawn);
            if (!inSquad) name(extra, extraCount, p, a.path, "no longer in the player squad");
        } else if (!HostWantsLevelPawn(p, world)) {
            name(extra, extraCount, p, a.path, !p ? "gone" : IsDead(p) ? "dead" : p->bHidden ? "hidden" : "not in a shown level");
        }
    }
    if (!missingCount && !extraCount) return;
    Log("net host: WARNING our synced table differs from our world: %u wanted and not in it (%s), %u in it and not wanted (%s): a signal "
        "we lack",
        missingCount, missing.empty() ? "none" : missing.c_str(), extraCount, extra.empty() ? "none" : extra.c_str());
    ladder::HostDiverged("our synced table differs from our world (" + (missing.empty() ? extra : missing) + ")");
}

struct SquadName {
    mecoop::record::SquadForm form = mecoop::record::SquadForm::None;
    UObject* named = nullptr;
};
bool SquadByPath(UObject* squad) {
    return kismet::IsLoadedActor(squad) || kismet::NamedSpawn(squad);
}

SquadName NameSquad(UObject* squad, UObject* before, std::unordered_map<UObject*, UObject*> const* hackedFrom, AActor const* of) {
    using F = mecoop::record::SquadForm;
    if (!squad) return {F::None, nullptr};
    if (squad->IsA(ABioPlayerSquad::StaticClass())) return {F::Player, squad};
    if (SquadByPath(squad)) return {F::Placed, squad};
    auto source = [&](UObject* s) {
        return s && s->IsA(ABioBaseSquad::StaticClass()) && SquadByPath(s) && static_cast<ABioBaseSquad*>(s)->m_pHackedSquad == squad;
    };
    if (source(before)) return {F::Hacked, before};
    if (UObject* owner = squad->IsA(AActor::StaticClass()) ? static_cast<AActor*>(squad)->Owner : nullptr; source(owner)) return {F::Hacked, owner};
    if (hackedFrom)
        if (auto it = hackedFrom->find(squad); it != hackedFrom->end() && source(it->second)) return {F::Hacked, it->second};
    if (of && squad->IsA(AActor::StaticClass()) && static_cast<AActor*>(squad)->Owner == of) return {F::Owned, squad};
    return {F::Other, squad};
}

bool InSquadMembers(UObject* squad, APawn* pawn) {
    if (!squad || !squad->IsA(ABioBaseSquad::StaticClass())) return false;
    auto const& members = static_cast<ABioBaseSquad*>(squad)->Members;
    for (unsigned i = 0; i < members.Count(); ++i)
        if (members.GetData()[i].SquadMember == pawn) return true;
    return false;
}

std::string SquadText(SquadName const& n, bool member) {
    using F = mecoop::record::SquadForm;
    std::string const out = n.form != F::None && !member ? ", not in its member list" : "";
    switch (n.form) {
        case F::None: return "squad None";
        case F::Player: return "the player's squad" + out;
        case F::Placed: return "squad " + PathOf(n.named) + out;
        case F::Hacked: return "squad hacked from " + PathOf(n.named) + out;
        case F::Other: return "a squad made at run time (" + kismet::ClassShortName(n.named) + ")" + out;
        case F::Owned: return "the squad its pawn owns (" + kismet::ClassShortName(n.named) + ")" + out;
    }
    return "?";
}

}

namespace {
void HostProgressionScan();
}

void HostScanSynced() {
    if (!HostRole()) return;
    if (g.hostTableBuilt && !g_tableWriters) {
        TableWrite writing;
        HostScanHidden(), HostScanLevels(), HostScanSquad();
    }
    for (HostActor& a : g.hostActors) {
        APawn* const pawn = a.pawn.Get();
        if (!pawn || a.kind == proto::ActorKind::Player || IsDead(pawn)) continue;
        if (rec::ShownAfterFlushedCollect(pawn)) continue;
        if (!IsPlayersCompanionId(a.id)) HostRecordCollision(a, pawn);
        if (a.kind != proto::ActorKind::LevelActor || !pawn->IsA(ABioPawn::StaticClass())) continue;
        UBioPawnBehavior* b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
        UObject* squad = b ? b->Squad : nullptr;
        bool const member = InSquadMembers(squad, pawn);
        if (a.squadKnown && (squad ? a.squadSent.Is(squad) : !a.squadSent.Kept()) && a.memberSent == member) continue;
        UObject* const before = a.squadSent.Get();
        SquadName const n = NameSquad(squad, before, nullptr, pawn);
        if (!rec::RecordSquad(pawn, n.form, n.named, member)) continue;
        a.squadKnown = true, a.squadSent = squad, a.memberSent = member;
        static unsigned logged = 0;
        if (logged++ < 40) Log("net host: id %u in %s", a.id, SquadText(n, member).c_str());
    }
    HostProgressionScan();
}

void HostProgressionCompare() {
    HostProgressionScan();
}

namespace {

void HostSendSnapshot(double now) {
    if (!HostRole() || g.hostActors.empty()) return;
    if (!PartnerTakes<proto::Snapshot>()) return;
    std::vector<proto::ActorState> states;
    states.reserve(g.hostActors.size());
    for (HostActor const& a : g.hostActors) {
        APawn* p = a.pawn.Get();
        if (!p) continue;
        proto::ActorState& s = states.emplace_back();
        s.id = a.id;
        FillPlace(p, s.place, &s.baseKey);
        s.rotation[0] = p->Rotation.Pitch, s.rotation[1] = p->Rotation.Yaw, s.rotation[2] = p->Rotation.Roll;
        s.velocity[0] = p->Velocity.X, s.velocity[1] = p->Velocity.Y, s.velocity[2] = p->Velocity.Z;
        FillPawnState(p, s, false);
    }
    uint32_t sequence = ++g.sequence;
    float healRemaining = -1, healTotal = -1;
    medigel::HostHealCooldown(&healRemaining, &healTotal);
    size_t first = 0;
    do {
        size_t count = std::min<size_t>(states.size() - first, proto::kActorsPerSnapshotPacket);
        proto::Snapshot m;
        m.sequence = sequence;
        m.hostTimeMs = static_cast<uint32_t>(now - g.startMs);
        m.gameTime = GameTime();
        if (uint32_t world = 0, pass = 0; [&] { bool in = false; return rec::Position(&world, &pass, &in); }())
            m.kismetWorld = static_cast<uint8_t>(world), m.pass = pass;
        m.healRemaining = healRemaining, m.healTotal = healTotal;
        m.actors.assign(states.data() + first, states.data() + first + count);
        SendAll(m);
        first += count;
    } while (first < states.size());
    SendShotAims(nullptr, states);
    ++g.sent;
}

using handshake::Inbound;

Peer& From(Inbound const& in) {
    Peer* const p = PeerOf(in.peer);
    return p ? *p : Other();
}

#define MECOOP_HANDLER(kind, ...) [[maybe_unused]] void OnMessage(proto::kind const& m, Inbound const& in);
MECOOP_CORE_MESSAGES(MECOOP_HANDLER)
MECOOP_MESSAGES(MECOOP_HANDLER)
#undef MECOOP_HANDLER

constexpr int kHostOptions[] = {0, 2, 4, 15, 24, 40};
constexpr int kSubtitles = 5, kAutosave = 25;
constexpr int kOwnOptions[] = {0, 2, 4, kSubtitles, 15, 24, kAutosave, 40};

UObject* SessionProfile() {
    HostProfileTick();
    return g_profile.Get();
}

int GetOptionOf(UObject* profile, int option) {
    UBioGamerProfile_execGetOption_Parms p;
    p.i_nOptionType = option;
    CallFunction(profile, L"GetOption", &p, true);
    return p.i_nOptionValue;
}

bool g_ourOptionWrite = false;

void SetOptionOf(UObject* profile, int option, int value) {
    UBioGamerProfile_execSetOption_Parms p;
    p.i_nOptionType = option, p.i_nOptionValue = value, p.i_bSuppressUpdate = false;
    bool const was = std::exchange(g_ourOptionWrite, true);
    CallFunction(profile, L"SetOption", &p, true);
    g_ourOptionWrite = was;
}

std::string OptionsText(std::vector<proto::GameOption> const& options) {
    std::string text;
    for (auto const& o : options) text += (text.empty() ? "" : ", ") + std::to_string(o.option) + "=" + std::to_string(o.value);
    return text;
}

std::vector<proto::GameOption> HostOptionsNow() {
    std::vector<proto::GameOption> options;
    if (UObject* profile = SessionProfile())
        for (int option : kHostOptions) options.push_back({static_cast<uint8_t>(option), GetOptionOf(profile, option)});
    return options;
}

void HostSendOptionsTo(link::Conn peer, std::vector<proto::GameOption> const& options, char const* why) {
    if (!HostRole() || !peer || options.empty()) return;
    proto::HostOptions m;
    m.options = options;
    if (!SendMsg(peer, m)) return;
    Peer const* p = PeerOf(peer);
    Log("net host: our gameplay options to player %d at once (%s): %s", p ? p->slot : 0, why, OptionsText(options).c_str());
}

void HostStampOptions(std::vector<proto::GameOption> const& options, char const* why) {
    if (!HostRole()) return;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    bool const positioned = rec::Position(&world, &pass, &inPass);
    bool recorded = false;
    for (Peer const& p : g.peers) {
        if (!p.who().conn) continue;
        if (positioned && !WithoutWorld(p)) recorded = true;
        else HostSendOptionsTo(p.who().conn, options, positioned ? "a player not in our world yet" : "outside a Kismet world of ours");
    }
    if (!recorded || !PartnerTakes<proto::GameOptions>()) return;
    if (world != g.hostOptions.world) g.hostOptions.sent.clear(), g.hostOptions.world = world;
    proto::GameOptions m;
    for (auto const& o : options)
        if (auto it = g.hostOptions.sent.find(o.option); it == g.hostOptions.sent.end() || it->second != o.value) m.options.push_back(o);
    if (m.options.empty() || !g_records.Stamp(m)) return;
    for (auto const& o : m.options) g.hostOptions.sent[o.option] = o.value;
    Log("net host: our gameplay options to the client (world %u, pass %u%s; %s): %s", world, pass, inPass ? ", inside it" : "", why,
        OptionsText(m.options).c_str());
}

constexpr uintptr_t kProfileSetOptionSlotRva = 0x122cf08, kProfileSetOptionRva = 0xa0a7a0;
using SetOptionFn = void(void* profile, int32_t option, int32_t value, uint32_t suppressUpdate);
SetOptionFn* g_setOption = nullptr;
void** g_setOptionSlot = nullptr;

void OwnOptionChanged(int option, int value);

void SetOptionHook(void* profile, int32_t option, int32_t value, uint32_t suppressUpdate) {
    loaderguard::Frame frame;
    bool const hostOption = std::find(std::begin(kHostOptions), std::end(kHostOptions), option) != std::end(kHostOptions);
    if (!HostRole() && !hostOption && !g_ourOptionWrite && profile == g_profile.Raw() && ClientInSession() && !mirror::Following()) OwnOptionChanged(option, value);
    g_setOption(profile, option, value, suppressUpdate);
    if (!HostRole() || profile != g_profile.Raw() || !hostOption) return;
    HostStampOptions({{static_cast<uint8_t>(option), value}}, "its SetOption call");
}

void KeepHostOptions(UBioSFHandler_PCOptions* h) {
    auto* profile = static_cast<UBioGamerProfile*>(g_profile.Raw());
    if (!h || !profile) return Log("net join: WARNING our Options page's apply with no profile known: the host's options not kept on it");
    FGameOptions const& host = profile->m_GameOptions;
    FGameOptions& page = h->m_oNewOptions;
    struct Field {
        int option;
        int FGameOptions::*field;
    };
    static constexpr Field kFields[] = {{0, &FGameOptions::m_nCombatDifficulty}, {2, &FGameOptions::m_nAutoLevelUp}, {4, &FGameOptions::m_nTutorialFlag},
                                        {15, &FGameOptions::m_nTargetingAssistMode}, {24, &FGameOptions::m_nSquadPowerUse},
                                        {40, &FGameOptions::m_nLegacyLevelUpMode}};
    static_assert(std::size(kFields) == std::size(kHostOptions));
    std::vector<proto::GameOption> changed;
    for (Field const& f : kFields)
        if (page.*f.field != host.*f.field) changed.push_back({static_cast<uint8_t>(f.option), page.*f.field}), page.*f.field = host.*f.field;
    Log("net join: our Options page's apply keeps the host's gameplay options: %s", changed.empty() ? "the page had them" : ("the page's " + OptionsText(changed) + " set back").c_str());
}

bool ClientSetHostOptions(std::vector<proto::GameOption> const& options, std::vector<proto::GameOption>* changed) {
    UObject* profile = SessionProfile();
    if (!profile) return false;
    for (auto const& o : options) {
        if (GetOptionOf(profile, o.option) == o.value) continue;
        SetOptionOf(profile, o.option, o.value);
        changed->push_back(o);
    }
    return true;
}

void ClientOnGameOptions(proto::GameOptions const& m) {
    std::vector<proto::GameOption> changed;
    if (!ClientSetHostOptions(m.options, &changed))
        return Log("net join: WARNING the host's gameplay options at gap %u: our profile isn't known; ours stay", m.at.gap);
    Log("net join: the host's gameplay options here at gap %u: %s", m.at.gap, changed.empty() ? "ours were the same" : OptionsText(changed).c_str());
}

UBioInventory* SquadInventory() {
    ABioPlayerSquad* squad = PlayerSquad();
    return squad ? squad->m_Inventory : nullptr;
}

template <class F>
void ForEachProgressionMember(ABioPlayerSquad* squad, F&& f) {
    if (!squad) return;
    for (unsigned i = 0; i < squad->Members.Count(); ++i) {
        APawn* p = squad->Members.GetData()[i].SquadMember;
        if (!p || !p->IsA(ABioPawn::StaticClass()) || !static_cast<ABioPawn*>(p)->m_oBehavior) continue;
        UObject* attributes = static_cast<ABioPawn*>(p)->m_oBehavior->m_PawnAttributes;
        if (!attributes || !attributes->IsA(UBioAttributesPawnParty::StaticClass())) continue;
        f(static_cast<ABioPawn*>(p), static_cast<UBioAttributesPawnParty*>(attributes), p == squad->m_playerPawn);
    }
}

proto::ProgressionSquad ReadProgressionSquad(ABioPlayerSquad* squad, UBioInventory* inventory) {
    proto::ProgressionSquad m;
    m.xp = squad->m_nSquadExperience, m.level = squad->m_nSquadLevel;
    m.credits = inventory->m_nResourceCredits, m.grenades = inventory->m_nResourceGrenades;
    m.medigel = inventory->m_fResourceMedigel, m.salvage = inventory->m_fResourceSalvage;
    return m;
}

proto::ProgressionMember ReadProgressionMember(ABioPawn* pawn, UBioAttributesPawnParty* a, bool shepard) {
    proto::ProgressionMember m;
    char const* tag = pawn->Tag.GetName();
    m.tag = tag ? tag : "";
    m.level = a->m_XPLevel, m.points = a->m_TalentPoints, m.poolPoints = a->m_TalentPoolPoints;
    m.stamina = a->m_Stamina.m_Base, m.focus = a->m_Focus.m_Base, m.precision = a->m_Precision.m_Base, m.coordination = a->m_Coordination.m_Base;
    m.healthPerLevel = a->m_HealthPerLevel.m_Base;
    if (shepard && a->IsA(UBioAttributesPawnPlayer::StaticClass())) {
        auto* p = static_cast<UBioAttributesPawnPlayer*>(a);
        m.shepard = 1;
        m.charm = p->m_SkillCharm.m_Base, m.intimidate = p->m_SkillIntimidate.m_Base, m.haggle = p->m_SkillHaggle.m_Base;
        m.specialization = p->m_SpecializationBonusID, m.spectreRank = p->m_SpectreRank;
    }
    if (UBioTalentContainer* c = pawn->m_oBehavior->m_Talents) {
        for (unsigned i = 0; i < c->m_TalentSpecArray.Count(); ++i) {
            FBioTalentSpecification const& spec = c->m_TalentSpecArray.GetData()[i];
            if (!spec.m_Talent) continue;
            proto::ProgressionTalent t;
            t.id = spec.m_Talent->m_nID, t.rank = spec.m_Talent->m_nRank;
            t.maxRank = spec.m_MaxRank, t.levelOffset = spec.m_LevelOffset, t.levelsPerRank = spec.m_LevelsPerRank, t.visualOrder = spec.m_VisualOrder;
            for (unsigned k = 0; k < spec.m_PrereqTalentIDArray.Count() && k < proto::kMaxProgressionPrereqs; ++k)
                t.prereqIds.push_back(spec.m_PrereqTalentIDArray.GetData()[k]);
            for (unsigned k = 0; k < spec.m_PrereqTalentRankArray.Count() && k < proto::kMaxProgressionPrereqs; ++k)
                t.prereqRanks.push_back(spec.m_PrereqTalentRankArray.GetData()[k]);
            if (m.talents.size() < proto::kMaxProgressionTalents) m.talents.push_back(std::move(t));
        }
        for (unsigned i = 0; i < c->m_SimpleTalentArray.Count(); ++i) {
            UBioTalent* talent = c->m_SimpleTalentArray.GetData()[i];
            if (!talent || m.talents.size() >= proto::kMaxProgressionTalents) continue;
            proto::ProgressionTalent t;
            t.id = talent->m_nID, t.rank = talent->m_nRank, t.simple = 1;
            m.talents.push_back(std::move(t));
        }
    }
    gear::Read(pawn, &m);
    return m;
}

bool SameBits(float a, float b) {
    return memcmp(&a, &b, sizeof a) == 0;
}
bool SameProgressionSquad(proto::ProgressionSquad const& a, proto::ProgressionSquad const& b) {
    return a.xp == b.xp && a.level == b.level && a.credits == b.credits && a.grenades == b.grenades && SameBits(a.medigel, b.medigel) &&
           SameBits(a.salvage, b.salvage);
}
bool SameProgressionTalent(proto::ProgressionTalent const& a, proto::ProgressionTalent const& b) {
    return a.id == b.id && a.rank == b.rank && a.simple == b.simple && a.maxRank == b.maxRank && a.levelOffset == b.levelOffset &&
           a.levelsPerRank == b.levelsPerRank && a.visualOrder == b.visualOrder && a.prereqIds == b.prereqIds && a.prereqRanks == b.prereqRanks;
}
bool SameProgressionTalents(std::vector<proto::ProgressionTalent> const& a, std::vector<proto::ProgressionTalent> const& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!SameProgressionTalent(a[i], b[i])) return false;
    return true;
}
bool SameProgressionMember(proto::ProgressionMember const& a, proto::ProgressionMember const& b, bool gearToo = true) {
    return (!gearToo || gear::Same(a, b)) && SameProgressionTalents(a.talents, b.talents) && a.tag == b.tag && a.level == b.level && a.points == b.points && a.poolPoints == b.poolPoints && a.stamina == b.stamina &&
           a.focus == b.focus && a.precision == b.precision && a.coordination == b.coordination && SameBits(a.healthPerLevel, b.healthPerLevel) &&
           a.shepard == b.shepard && SameBits(a.charm, b.charm) && SameBits(a.intimidate, b.intimidate) && SameBits(a.haggle, b.haggle) &&
           a.specialization == b.specialization && a.spectreRank == b.spectreRank;
}

std::string ProgressionMemberDiff(proto::ProgressionMember const& mine, proto::ProgressionMember const& host) {
    using std::to_string;
    std::string out;
    auto put = [&](std::string const& text) { out += (out.empty() ? "" : ", ") + text; };
    auto i32 = [&](char const* what, int32_t ours, int32_t theirs) {
        if (ours != theirs) put(std::string(what) + " " + to_string(ours) + "/" + to_string(theirs));
    };
    auto f32 = [&](char const* what, float ours, float theirs) {
        if (SameBits(ours, theirs)) return;
        char b[96];
        snprintf(b, sizeof b, "%s %.9g/%.9g", what, ours, theirs);
        put(b);
    };
    i32("level", mine.level, host.level), i32("points", mine.points, host.points), i32("pool", mine.poolPoints, host.poolPoints);
    i32("stamina", mine.stamina, host.stamina), i32("focus", mine.focus, host.focus), i32("precision", mine.precision, host.precision);
    i32("coordination", mine.coordination, host.coordination), f32("health per level", mine.healthPerLevel, host.healthPerLevel);
    i32("shepard", mine.shepard, host.shepard), f32("charm", mine.charm, host.charm), f32("intimidate", mine.intimidate, host.intimidate);
    f32("haggle", mine.haggle, host.haggle), i32("specialization", mine.specialization, host.specialization);
    i32("spectre rank", mine.spectreRank, host.spectreRank), i32("talents", static_cast<int32_t>(mine.talents.size()), static_cast<int32_t>(host.talents.size()));
    auto text = [&](proto::ProgressionTalent const& t) {
        std::string s = to_string(t.id) + " (rank " + to_string(t.rank);
        if (t.simple) return s + " simple)";
        s += " max " + to_string(t.maxRank) + " offset " + to_string(t.levelOffset) + " per " + to_string(t.levelsPerRank) + " order " + to_string(t.visualOrder) + " prereqs";
        for (size_t k = 0; k < t.prereqIds.size(); ++k) s += " " + to_string(t.prereqIds[k]) + ":" + (k < t.prereqRanks.size() ? to_string(t.prereqRanks[k]) : "?");
        return s + ")";
    };
    auto find = [](std::vector<proto::ProgressionTalent> const& list, int32_t id) -> proto::ProgressionTalent const* {
        for (proto::ProgressionTalent const& t : list)
            if (t.id == id) return &t;
        return nullptr;
    };
    for (proto::ProgressionTalent const& o : mine.talents) {
        proto::ProgressionTalent const* h = find(host.talents, o.id);
        if (!h) put("talent " + text(o) + "/none");
        else if (!SameProgressionTalent(o, *h)) put("talent " + text(o) + "/" + text(*h));
    }
    for (proto::ProgressionTalent const& h : host.talents)
        if (!find(mine.talents, h.id)) put("talent none/" + text(h));
    return out.empty() ? "nothing but the gear, or the talents' order" : out;
}

USFXSaveGame* CurrentSaveGame() {
    auto* engine = *reinterpret_cast<UObject**>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + 0x17813f0);
    return engine && engine->IsA(USFXEngine::StaticClass()) ? static_cast<USFXEngine*>(engine)->CurrentSaveGame : nullptr;
}

static_assert(sizeof(FHenchmanSaveRecord) == 0x94 && sizeof(FItemSaveRecord) == 0x24 && sizeof(FSimpleTalentSaveRecord) == 0x8 &&
              sizeof(FComplexTalentSaveRecord) == 0x38 && sizeof(FItemModSaveRecord) == 0x10, "a save record's SDK size isn't the game's");

proto::ProgressionItem ItemOf(FItemSaveRecord const& r) {
    proto::ProgressionItem m;
    m.id = r.ItemId, m.manufacturer = r.Manufacturer, m.plotConditional = r.PlotConditionalID;
    m.isNew = r.bNewItem, m.junk = r.bJunkItem, m.sophistication = r.sophistication;
    for (unsigned i = 0; i < r.XMods.Count() && i < proto::kMaxProgressionItemMods; ++i) {
        FItemModSaveRecord const& x = r.XMods.GetData()[i];
        m.mods.push_back({x.ItemId, x.Manufacturer, x.PlotConditionalID, x.sophistication});
    }
    return m;
}

void PutItem(FItemSaveRecord& r, proto::ProgressionItem const& m) {
    r.ItemId = m.id, r.Manufacturer = m.manufacturer, r.PlotConditionalID = m.plotConditional;
    r.bNewItem = m.isNew, r.bJunkItem = m.junk, r.sophistication = m.sophistication;
    r.XMods.Resize(static_cast<unsigned>(m.mods.size()));
    for (size_t i = 0; i < m.mods.size(); ++i) {
        FItemModSaveRecord& x = r.XMods.GetData()[i];
        x.ItemId = m.mods[i].id, x.Manufacturer = m.mods[i].manufacturer, x.PlotConditionalID = m.mods[i].plotConditional, x.sophistication = m.mods[i].sophistication;
    }
}

bool SameItem(proto::ProgressionItem const& a, proto::ProgressionItem const& b) {
    if (a.id != b.id || a.manufacturer != b.manufacturer || a.plotConditional != b.plotConditional || a.isNew != b.isNew || a.junk != b.junk ||
        a.sophistication != b.sophistication || a.mods.size() != b.mods.size())
        return false;
    for (size_t i = 0; i < a.mods.size(); ++i)
        if (a.mods[i].id != b.mods[i].id || a.mods[i].manufacturer != b.mods[i].manufacturer || a.mods[i].plotConditional != b.mods[i].plotConditional ||
            a.mods[i].sophistication != b.mods[i].sophistication)
            return false;
    return true;
}
bool SameItems(std::vector<proto::ProgressionItem> const& a, std::vector<proto::ProgressionItem> const& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!SameItem(a[i], b[i])) return false;
    return true;
}

proto::ProgressionRecord RecordOf(FHenchmanSaveRecord const& r) {
    proto::ProgressionRecord m;
    char const* tag = r.Tag.GetName();
    m.tag = tag ? tag : "";
    for (unsigned i = 0; i < r.simpleTalents.Count(); ++i) {
        proto::ProgressionTalent t;
        t.id = r.simpleTalents.GetData()[i].TalentID, t.rank = r.simpleTalents.GetData()[i].CurrentRank, t.simple = 1;
        m.talents.push_back(t);
    }
    for (unsigned i = 0; i < r.complexTalents.Count(); ++i) {
        FComplexTalentSaveRecord const& c = r.complexTalents.GetData()[i];
        proto::ProgressionTalent t;
        t.id = c.TalentID, t.rank = c.CurrentRank, t.maxRank = c.MaxRank, t.levelOffset = c.LevelOffset, t.levelsPerRank = c.LevelsPerRank, t.visualOrder = c.VisualOrder;
        for (unsigned k = 0; k < c.PrereqTalentIDArray.Count(); ++k) t.prereqIds.push_back(c.PrereqTalentIDArray.GetData()[k]);
        for (unsigned k = 0; k < c.PrereqTalentRankArray.Count(); ++k) t.prereqRanks.push_back(c.PrereqTalentRankArray.GetData()[k]);
        m.talents.push_back(std::move(t));
    }
    for (unsigned i = 0; i < r.Equipment.Count(); ++i) m.equipment.push_back(ItemOf(r.Equipment.GetData()[i]));
    for (unsigned i = 0; i < r.Weapons.Count(); ++i) m.weapons.push_back(ItemOf(r.Weapons.GetData()[i]));
    m.points = r.TalentPoints, m.poolPoints = r.TalentPoolPoints, m.autoLevelUpTemplate = r.AutoLevelUpTemplateID, m.lastName = r.LastName, m.className = r.ClassName;
    m.healthPerLevel = r.HealthPerLevel, m.stability = r.StabilityCurrent, m.toxic = r.ToxicCurrent;
    m.stamina = r.Stamina, m.focus = r.Focus, m.precision = r.Precision, m.coordination = r.Coordination;
    m.health = r.HealthCurrent, m.shield = r.ShieldCurrent, m.healthMax = r.HealthMax, m.level = r.XPLevel;
    m.helmetShown = r.HelmetShown, m.classBase = r.ClassBase, m.gender = r.gender, m.race = r.Race;
    m.attributePrimary = r.AttributePrimary, m.attributeSecondary = r.AttributeSecondary, m.quickSlot = r.CurrentQuickSlot;
    return m;
}

void PutRecord(FHenchmanSaveRecord& r, proto::ProgressionRecord const& m) {
    r.Tag = MakeName(m.tag);
    unsigned simple = 0, complex = 0;
    for (proto::ProgressionTalent const& t : m.talents) (t.simple ? simple : complex)++;
    r.simpleTalents.Resize(simple), r.complexTalents.Resize(complex);
    unsigned si = 0, ci = 0;
    for (proto::ProgressionTalent const& t : m.talents) {
        if (t.simple) {
            r.simpleTalents.GetData()[si].TalentID = t.id, r.simpleTalents.GetData()[si].CurrentRank = t.rank, ++si;
            continue;
        }
        FComplexTalentSaveRecord& c = r.complexTalents.GetData()[ci++];
        c.TalentID = t.id, c.CurrentRank = t.rank, c.MaxRank = t.maxRank, c.LevelOffset = t.levelOffset, c.LevelsPerRank = t.levelsPerRank, c.VisualOrder = t.visualOrder;
        c.PrereqTalentIDArray.Resize(static_cast<unsigned>(t.prereqIds.size()));
        for (size_t k = 0; k < t.prereqIds.size(); ++k) c.PrereqTalentIDArray.GetData()[k] = t.prereqIds[k];
        c.PrereqTalentRankArray.Resize(static_cast<unsigned>(t.prereqRanks.size()));
        for (size_t k = 0; k < t.prereqRanks.size(); ++k) c.PrereqTalentRankArray.GetData()[k] = t.prereqRanks[k];
    }
    r.Equipment.Resize(static_cast<unsigned>(m.equipment.size()));
    for (size_t i = 0; i < m.equipment.size(); ++i) PutItem(r.Equipment.GetData()[i], m.equipment[i]);
    r.Weapons.Resize(static_cast<unsigned>(m.weapons.size()));
    for (size_t i = 0; i < m.weapons.size(); ++i) PutItem(r.Weapons.GetData()[i], m.weapons[i]);
    r.TalentPoints = m.points, r.TalentPoolPoints = m.poolPoints, r.AutoLevelUpTemplateID = m.autoLevelUpTemplate, r.LastName = m.lastName, r.ClassName = m.className;
    r.HealthPerLevel = m.healthPerLevel, r.StabilityCurrent = m.stability, r.ToxicCurrent = m.toxic;
    r.Stamina = m.stamina, r.Focus = m.focus, r.Precision = m.precision, r.Coordination = m.coordination;
    r.HealthCurrent = m.health, r.ShieldCurrent = m.shield, r.HealthMax = m.healthMax, r.XPLevel = m.level;
    r.HelmetShown = m.helmetShown, r.ClassBase = m.classBase, r.gender = m.gender, r.Race = m.race;
    r.AttributePrimary = m.attributePrimary, r.AttributeSecondary = m.attributeSecondary, r.CurrentQuickSlot = m.quickSlot;
}

bool SameRecord(proto::ProgressionRecord const& a, proto::ProgressionRecord const& b) {
    return a.tag == b.tag && SameProgressionTalents(a.talents, b.talents) && SameItems(a.equipment, b.equipment) && SameItems(a.weapons, b.weapons) &&
           a.points == b.points && a.poolPoints == b.poolPoints && a.autoLevelUpTemplate == b.autoLevelUpTemplate && a.lastName == b.lastName &&
           a.className == b.className && SameBits(a.healthPerLevel, b.healthPerLevel) && SameBits(a.stability, b.stability) && SameBits(a.toxic, b.toxic) &&
           a.stamina == b.stamina && a.focus == b.focus && a.precision == b.precision && a.coordination == b.coordination && SameBits(a.health, b.health) &&
           SameBits(a.shield, b.shield) && SameBits(a.healthMax, b.healthMax) && a.level == b.level && a.helmetShown == b.helmetShown &&
           a.classBase == b.classBase && a.gender == b.gender && a.race == b.race && a.attributePrimary == b.attributePrimary &&
           a.attributeSecondary == b.attributeSecondary && a.quickSlot == b.quickSlot;
}
bool SameRecords(std::vector<proto::ProgressionRecord> const& a, std::vector<proto::ProgressionRecord> const& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!SameRecord(a[i], b[i])) return false;
    return true;
}

bool InSquadByTag(ABioPlayerSquad* squad, char const* tag) {
    for (unsigned i = 0; squad && tag && i < squad->Members.Count(); ++i) {
        APawn* p = squad->Members.GetData()[i].SquadMember;
        char const* t = p ? p->Tag.GetName() : nullptr;
        if (t && !strcmp(t, tag)) return true;
    }
    return false;
}

std::vector<proto::ProgressionRecord> ReadAbsentRecords(ABioPlayerSquad* squad) {
    std::vector<proto::ProgressionRecord> out;
    USFXSaveGame* save = CurrentSaveGame();
    for (unsigned i = 0; save && i < save->HenchmanRecords.Count(); ++i) {
        FHenchmanSaveRecord const& r = save->HenchmanRecords.GetData()[i];
        if (InSquadByTag(squad, r.Tag.GetName())) continue;
        if (out.size() < proto::kMaxProgressionRecords) out.push_back(RecordOf(r));
    }
    std::sort(out.begin(), out.end(), [](proto::ProgressionRecord const& a, proto::ProgressionRecord const& b) { return a.tag < b.tag; });
    return out;
}

std::vector<std::string> SquadTags(ABioPlayerSquad* squad) {
    std::vector<std::string> out;
    for (unsigned i = 0; squad && i < squad->Members.Count() && out.size() < proto::kMaxProgressionMembers; ++i) {
        APawn* p = squad->Members.GetData()[i].SquadMember;
        char const* t = p ? p->Tag.GetName() : nullptr;
        if (t && *t) out.emplace_back(t);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void PutAbsentRecords(ABioPlayerSquad* squad, std::vector<proto::ProgressionRecord> const& host, std::vector<std::string> const& hostSquad) {
    USFXSaveGame* save = CurrentSaveGame();
    if (!save) return;
    auto& records = save->HenchmanRecords;
    for (proto::ProgressionRecord const& m : host) {
        unsigned i = 0;
        for (; i < records.Count(); ++i) {
            char const* t = records.GetData()[i].Tag.GetName();
            if (t && m.tag == t) break;
        }
        if (i == records.Count()) records.Add();
        PutRecord(records.GetData()[i], m);
    }
    for (unsigned i = 0; i < records.Count();) {
        char const* t = records.GetData()[i].Tag.GetName();
        bool const hostHas = t && (std::any_of(host.begin(), host.end(), [&](proto::ProgressionRecord const& m) { return m.tag == t; }) ||
                                   std::find(hostSquad.begin(), hostSquad.end(), t) != hostSquad.end());
        if (!t || hostHas || InSquadByTag(squad, t)) {
            ++i;
            continue;
        }
        Log("net join: our saved record of %s removed: the host has no record of it and it's in neither squad", t);
        records.Erase(i);
    }
}

void HostProgressionList(UBioInventory* inv, bag::List const& sent, bool fresh, bool* over, char const* which, uint8_t section, proto::Progression& m,
                         bag::List& out) {
    if (!fresh && bag::Same(inv, sent)) return;
    std::string why;
    if (!bag::Read(inv, &out, &why)) {
        out.clear();
        if (!std::exchange(*over, true)) {
            Log("net host: WARNING our %s can't go to the client: %s", which, why.c_str());
            DivergedHere("a list of our items is past the wire's maxima");
        }
        return;
    }
    m.sections |= section;
}

void HostProgressionScan() {
    static bool busy = false;
    if (busy || !HostRole() || !Other().who().conn) return;
    if (screens::HostInCall()) {
        static unsigned held = 0;
        if (held++ < 20) Log("net host: our progression scan inside a watched call of our followed screen: held for the next frame start (%u so far)", held);
        return;
    }
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    ABioPlayerSquad* squad = rec::Position(&world, &pass, &inPass) ? PlayerSquad() : nullptr;
    UBioInventory* inventory = squad ? squad->m_Inventory : nullptr;
    if (inPass || !inventory || !PartnerTakes<proto::Progression>()) return;
    HostProgressionSent& sent = g.hostProgression;
    bool const fresh = world != sent.world;
    if (fresh) sent.bagOver = sent.pendingOver = false;
    proto::Progression m;
    m.squad = ReadProgressionSquad(squad, inventory);
    if (fresh || !SameProgressionSquad(m.squad, sent.squad)) m.sections |= proto::kProgressionSquad;
    for (auto it = sent.members.begin(); it != sent.members.end();) it = InSquadByTag(squad, it->first.c_str()) ? std::next(it) : sent.members.erase(it);
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        proto::ProgressionMember member = ReadProgressionMember(p, a, shepard);
        auto const it = sent.members.find(member.tag);
        if ((fresh || it == sent.members.end() || !SameProgressionMember(it->second, member)) && m.members.size() < proto::kMaxProgressionMembers)
            m.members.push_back(std::move(member));
    });
    if (!m.members.empty()) m.sections |= proto::kProgressionMembers;
    std::vector<proto::ProgressionRecord> records = ReadAbsentRecords(squad);
    std::vector<std::string> squadTags = SquadTags(squad);
    if (fresh || !SameRecords(records, sent.records) || squadTags != sent.squadTags)
        m.records = std::move(records), m.squadTags = std::move(squadTags), m.sections |= proto::kProgressionRecords;
    HostProgressionList(inventory, sent.bag, fresh, &sent.bagOver, "bag", proto::kProgressionBag, m, m.bag);
    HostProgressionList(bag::Pending(), sent.pending, fresh, &sent.pendingOver, "pending loot", proto::kProgressionPending, m, m.pending);
    m.notices = sent.notices;
    if (!m.sections && m.notices.empty()) return;
    wire::Sizer total, lists;
    proto::Fields(total, m);
    lists.Array(m.bag, proto::kMaxProgressionListItems, "bag"), lists.Array(m.pending, proto::kMaxProgressionListItems, "pending");
    busy = true;
    uint32_t const went = g_records.Stamp(m);
    busy = false;
    if (!went) return;
    sent.notices.clear();
    if (fresh) sent.members.clear();
    sent.world = world, sent.squad = m.squad;
    if (m.sections & proto::kProgressionRecords) sent.records = m.records, sent.squadTags = m.squadTags;
    if (m.sections & proto::kProgressionBag) sent.bag = m.bag;
    if (m.sections & proto::kProgressionPending) sent.pending = m.pending;
    std::string names;
    for (proto::ProgressionMember const& member : m.members) {
        auto const was = sent.members.find(member.tag);
        bool const gearChanged = was == sent.members.end() || !gear::Same(was->second, member);
        names += (names.empty() ? "" : ", ") + member.tag + " level " + std::to_string(member.level) + " points " + std::to_string(member.points) +
                 (gearChanged ? " (" + gear::Text(member) + ")" : "");
        sent.members[member.tag] = member;
    }
    Log("net host: our progression to the client (world %u%s): squad XP %d, level %d, credits %d, grenades %d, medi-gel %.0f, omni-gel %.0f; members: %s; absent records: %s; "
        "bag: %s; pending loot: %s; our notices: %zu (%zu bytes, the lists' %zu%s)",
        world, fresh ? ", its first" : "", m.squad.xp, m.squad.level, m.squad.credits, m.squad.grenades, m.squad.medigel, m.squad.salvage,
        names.empty() ? "none changed" : names.c_str(), (m.sections & proto::kProgressionRecords) ? std::to_string(m.records.size()).c_str() : "as before",
        (m.sections & proto::kProgressionBag) ? bag::Text(m.bag).c_str() : "as before", (m.sections & proto::kProgressionPending) ? bag::Text(m.pending).c_str() : "as before",
        m.notices.size(), total.size(), lists.size(), total.size() > proto::kMaxCopiedPacket ? ", past the copies' limit" : "");
}

void SetAttribute(UObject* attributes, char const* name, int value) {
    UBioAttributesPawn_execSetIntAttribute_Parms p;
    p.attribute = MakeName(name), p.nValue = value, p.nIndexOfAttributeInArray = 0;
    CallFunction(attributes, L"SetIntAttribute", &p, true);
}
void SetAttribute(UObject* attributes, char const* name, float value) {
    UBioAttributesPawn_execSetFloatAttribute_Parms p;
    p.attribute = MakeName(name), p.fValue = value, p.nIndexOfAttributeInArray = 0;
    CallFunction(attributes, L"SetFloatAttribute", &p, true);
}

void PutProgressionSquad(ABioPlayerSquad* squad, UBioInventory* inventory, proto::ProgressionSquad const& m) {
    if (squad->m_nSquadLevel != m.level) {
        ABioPlayerSquad_execInitPlayerSquadLevel_Parms p;
        p.nInitLevel = m.level;
        CallFunction(squad, L"InitPlayerSquadLevel", &p, true);
        ABioWorldInfo* world = World();
        auto* gri = world && world->GRI && world->GRI->IsA(ABioGameReplicationInfo::StaticClass()) ? static_cast<ABioGameReplicationInfo*>(world->GRI) : nullptr;
        if (gri && gri->DifficultyHandler) gri->DifficultyHandler->bNeedsUpdate = 1;
    }
    if (squad->m_nSquadExperience != m.xp) {
        ABioPlayerSquad_execInitPlayerSquadExperience_Parms p;
        p.nInitXP = m.xp;
        CallFunction(squad, L"InitPlayerSquadExperience", &p, true);
    }
    inventory->m_nResourceCredits = m.credits, inventory->m_nResourceGrenades = m.grenades;
    inventory->m_fResourceMedigel = m.medigel, inventory->m_fResourceSalvage = m.salvage;
}

bool g_progressionApplying = false;

void PutProgressionTalents(ABioPawn* pawn, std::vector<proto::ProgressionTalent> const& host) {
    UBioPawnBehavior* behaviour = pawn->m_oBehavior;
    UBioTalentContainer* c = behaviour ? behaviour->m_Talents : nullptr;
    if (!c) return;
    bool changed = false;
    std::set<int32_t> ours, wanted;
    for (proto::ProgressionTalent const& t : host) wanted.insert(t.id);
    for (unsigned i = 0; i < c->m_TalentSpecArray.Count(); ++i) {
        FBioTalentSpecification& spec = c->m_TalentSpecArray.GetData()[i];
        if (!spec.m_Talent) continue;
        ours.insert(spec.m_Talent->m_nID);
        auto const it = std::find_if(host.begin(), host.end(), [&](proto::ProgressionTalent const& t) { return t.id == spec.m_Talent->m_nID; });
        if (it == host.end()) continue;
        if (spec.m_MaxRank != it->maxRank) {
            if (it->maxRank > spec.m_MaxRank) {
                UBioTalentContainer_execIncreaseTalentMaxRank_Parms p;
                p.Id = it->id, p.MaxRank = it->maxRank;
                CallFunction(c, L"IncreaseTalentMaxRank", &p, true);
            }
            spec.m_MaxRank = it->maxRank;
            changed = true;
        }
        spec.m_LevelOffset = it->levelOffset, spec.m_LevelsPerRank = it->levelsPerRank;
        if (spec.m_Talent->m_nRank != it->rank) {
            UBioTalent_execScaleToRank_Parms p;
            p.Rank = it->rank;
            CallFunction(spec.m_Talent, L"ScaleToRank", &p, true);
            changed = true;
        }
    }
    for (unsigned i = 0; i < c->m_SimpleTalentArray.Count(); ++i) {
        UBioTalent* talent = c->m_SimpleTalentArray.GetData()[i];
        if (!talent) continue;
        ours.insert(talent->m_nID);
        auto const it = std::find_if(host.begin(), host.end(), [&](proto::ProgressionTalent const& t) { return t.id == talent->m_nID; });
        if (it != host.end() && talent->m_nRank != it->rank) {
            UBioTalent_execScaleToRank_Parms p;
            p.Rank = it->rank;
            CallFunction(talent, L"ScaleToRank", &p, true);
            changed = true;
        }
    }
    for (proto::ProgressionTalent const& t : host) {
        if (ours.count(t.id)) continue;
        UBioTalentImporter_execLoadTalent_Parms lt;
        lt.Behavior = behaviour, lt.TalentID = t.id, lt.Rank = t.rank;
        CallFunction(UBioTalentImporter::StaticClass()->ClassDefaultObject, L"LoadTalent", &lt, true);
        if (!lt.ReturnValue) {
            Log("net join: WARNING the host's talent %d of %s couldn't be made here (LoadTalent gave None)", t.id, FullName(pawn).c_str());
            continue;
        }
        if (t.simple) {
            UBioTalentContainer_execAddSimpleTalent_Parms p;
            p.Talent = lt.ReturnValue;
            CallFunction(c, L"AddSimpleTalent", &p, true);
        } else {
            UBioTalentContainer_execAddTalent_Parms p;
            p.Talent = lt.ReturnValue, p.MaxRank = t.maxRank, p.LevelOffset = t.levelOffset, p.LevelsPerRank = t.levelsPerRank, p.VisualOrder = t.visualOrder;
            CallFunction(c, L"AddTalent", &p, true);
            for (size_t k = 0; k < t.prereqIds.size() && k < t.prereqRanks.size(); ++k) {
                UBioTalentContainer_execAddPrerequisiteTalent_Parms q;
                q.TalentID = t.id, q.prereqID = t.prereqIds[k], q.prereqRank = t.prereqRanks[k];
                CallFunction(c, L"AddPrerequisiteTalent", &q, true);
            }
        }
        changed = true;
    }
    for (unsigned i = c->m_SimpleTalentArray.Count(); i-- > 0;) {
        UBioTalent* talent = c->m_SimpleTalentArray.GetData()[i];
        if (!talent || wanted.count(talent->m_nID)) continue;
        ours.erase(talent->m_nID);
        c->m_SimpleTalentArray.Erase(i);
        changed = true;
        Log("net join: our simple talent %d on %s removed: the host's member has none", talent->m_nID, FullName(pawn).c_str());
    }
    for (int32_t id : ours) {
        if (wanted.count(id)) continue;
        UBioTalentContainer_execRemoveTalent_Parms p;
        p.Id = id;
        CallFunction(c, L"RemoveTalent", &p, true);
        changed = true;
    }
    if (!changed) return;
    ABioPawn_execRecomputeCapabilities_Parms r;
    CallFunction(pawn, L"RecomputeCapabilities", &r, true);
}

void PutProgressionScalars(UBioAttributesPawnParty* a, proto::ProgressionMember const& m) {
    if (a->m_XPLevel != m.level) SetAttribute(a, "m_XPLevel", m.level);
    a->m_TalentPoints = m.points, a->m_TalentPoolPoints = m.poolPoints;
    if (a->m_Stamina.m_Base != m.stamina) SetAttribute(a, "m_Stamina", m.stamina);
    if (a->m_Focus.m_Base != m.focus) SetAttribute(a, "m_Focus", m.focus);
    if (a->m_Precision.m_Base != m.precision) SetAttribute(a, "m_Precision", m.precision);
    if (a->m_Coordination.m_Base != m.coordination) SetAttribute(a, "m_Coordination", m.coordination);
    if (!SameBits(a->m_HealthPerLevel.m_Base, m.healthPerLevel)) SetAttribute(a, "m_HealthPerLevel", m.healthPerLevel);
    if (!m.shepard || !a->IsA(UBioAttributesPawnPlayer::StaticClass())) return;
    auto* p = static_cast<UBioAttributesPawnPlayer*>(a);
    p->m_SpecializationBonusID = m.specialization, p->m_SpectreRank = m.spectreRank;
    if (!SameBits(p->m_SkillCharm.m_Base, m.charm)) SetAttribute(a, "m_SkillCharm", m.charm);
    if (!SameBits(p->m_SkillIntimidate.m_Base, m.intimidate)) SetAttribute(a, "m_SkillIntimidate", m.intimidate);
    if (!SameBits(p->m_SkillHaggle.m_Base, m.haggle)) SetAttribute(a, "m_SkillHaggle", m.haggle);
}

bool PutProgressionGear(ABioPawn* pawn, proto::ProgressionMember const& m) {
    ClientProgression& c = g.clientProgression;
    gear::Done d;
    bool const applying = std::exchange(g_progressionApplying, true);
    std::string const failed = gear::Apply(pawn, m, &d);
    g_progressionApplying = applying;
    if (!failed.empty()) {
        Log("net join: WARNING the host's gear of %s couldn't be made ours (%s; %u kept, %u flags, %u swapped, %u made, %u cleared): a divergence", m.tag.c_str(),
            failed.c_str(), d.kept, d.flags, d.swapped, d.made, d.cleared);
        if (!std::exchange(c.gearDiverged, true)) Diverged("our gear couldn't be made the host's");
        return true;
    }
    if ((d.swapped || d.cleared || d.flags || d.helmet) && c.gearLines++ < 200)
        Log("net join: the host's gear of %s made ours in %.0f us: %u slots kept, %u flags written, %u swapped (%u made), %u cleared, helmet %s (%s)", m.tag.c_str(), d.us,
            d.kept, d.flags, d.swapped, d.made, d.cleared, d.helmet ? "set" : "as it was", gear::Text(m).c_str());
    return d.bagTouched;
}

bool PutProgressionMember(ABioPawn* pawn, UBioAttributesPawnParty* a, proto::ProgressionMember const& m) {
    g_progressionApplying = true;
    PutProgressionScalars(a, m);
    PutProgressionTalents(pawn, m.talents);
    g_progressionApplying = false;
    return PutProgressionGear(pawn, m);
}

bool ClientProgressionUnderCopy(ABioPlayerSquad* squad, UBioInventory* inventory, bool squadToo, bool all) {
    ClientProgression& c = g.clientProgression;
    bool bagTouched = false;
    std::string differs;
    if (squadToo && c.known && !SameProgressionSquad(ReadProgressionSquad(squad, inventory), c.squad)) differs = "the squad's";
    if (squadToo && c.recordsKnown && !SameRecords(ReadAbsentRecords(squad), c.records)) differs += std::string(differs.empty() ? "" : ", ") + "the absent records";
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        char const* tag = p->Tag.GetName();
        auto const it = c.members.find(tag ? tag : "");
        if (it == c.members.end()) return;
        ObjRef<APawn>& on = c.appliedTo[it->first];
        if (!all && on.Is(p)) return;
        if (medigel::BorrowedOn(p)) {
            on = nullptr;
            if (c.lines++ < 20) Log("net join: the host's section of %s held under our copy: our look-cast's borrow is in place on it", it->first.c_str());
            return;
        }
        on = p;
        bagTouched |= PutProgressionGear(p, it->second);
        proto::ProgressionMember const mine = ReadProgressionMember(p, a, shepard);
        if (SameProgressionMember(mine, it->second, false)) return;
        std::string ranks;
        for (proto::ProgressionTalent const& h : it->second.talents)
            for (proto::ProgressionTalent const& o : mine.talents)
                if (o.id == h.id && o.rank != h.rank) ranks += " " + std::to_string(h.id) + ":" + std::to_string(o.rank) + "/" + std::to_string(h.rank);
        differs += (differs.empty() ? "" : ", ") + it->first + "'s (points " + std::to_string(mine.points) + "/" + std::to_string(it->second.points) +
                   ", ranks ours/the host's" + (ranks.empty() ? std::string(" equal") : ranks) + ")";
    });
    if (differs.empty()) return bagTouched;
    c.deferred = true;
    Log("net join: WARNING the host's progression differs from ours under our copy of its followed screen (%s): not written until our copy closes", differs.c_str());
    if (!std::exchange(c.menuDiverged, true)) Diverged("the host's progression differs from ours under our copy of its followed screen");
    return bagTouched;
}

void ClientReconcileList(UBioInventory* inv, bag::List const& host, char const* which) {
    ClientProgression& c = g.clientProgression;
    if (!inv) return;
    bag::Done d;
    g_progressionApplying = true;
    std::string const failed = bag::Reconcile(inv, host, &d);
    g_progressionApplying = false;
    if (!failed.empty()) {
        Log("net join: WARNING the host's %s couldn't be made ours (%s; %u exact, %u fixed, %u made, %u removed, %u added): a divergence", which, failed.c_str(), d.exact,
            d.fixed, d.made, d.removed, d.added);
        if (!std::exchange(c.listsDiverged, true)) Diverged("our item list couldn't be made the host's");
        return;
    }
    bool const changed = d.fixed || d.made || d.removed || d.added || d.reordered;
    if (changed) counters::Add("net join: list written", which);
    if (changed ? c.listLines++ < 200 : c.listLines++ < 40)
        Log("net join: the host's %s made ours in %.0f us: %zu items; %u kept as they were, %u fixed (%u mods out, %u in, %u made), %u made, %u removed, %u added%s", which, d.us,
            host.size(), d.exact, d.fixed, d.uninstalled, d.installed, d.modsMade, d.made, d.removed, d.added,
            d.reordered ? ", the host's order written" : changed ? "" : " (ours was the host's already)");
}

void ClientReconcileLists(UBioInventory* inventory) {
    ClientProgression& c = g.clientProgression;
    if (c.bagKnown) ClientReconcileList(inventory, c.bag, "bag");
    if (c.pendingKnown) ClientReconcileList(bag::Pending(), c.pending, "pending loot");
}

void ClientApplyProgression(bool squadToo, bool listsToo, bool all) {
    ClientProgression& c = g.clientProgression;
    ABioPlayerSquad* squad = PlayerSquad();
    UBioInventory* inventory = squad ? squad->m_Inventory : nullptr;
    if (!inventory) return;
    if (screens::HoldsProgression()) {
        bool const bagTouched = ClientProgressionUnderCopy(squad, inventory, squadToo, all);
        if (listsToo || bagTouched) ClientReconcileLists(inventory);
        return;
    }
    if (squadToo && c.known) PutProgressionSquad(squad, inventory, c.squad);
    if (squadToo && c.recordsKnown) PutAbsentRecords(squad, c.records, c.squadTags);
    bool bagTouched = false;
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool) {
        char const* tag = p->Tag.GetName();
        auto const it = c.members.find(tag ? tag : "");
        if (it == c.members.end()) return;
        ObjRef<APawn>& on = c.appliedTo[it->first];
        if (!all && on.Is(p)) return;
        if (medigel::BorrowedOn(p)) {
            on = nullptr;
            if (c.lines++ < 20) Log("net join: the host's section of %s held: our look-cast's borrow is in place on it", it->first.c_str());
            return;
        }
        bagTouched |= PutProgressionMember(p, a, it->second);
        on = p;
    });
    if (listsToo || bagTouched) ClientReconcileLists(inventory);
}

void ClientProgressionWrite() {
    ClientProgression& c = g.clientProgression;
    ABioPlayerSquad* squad = PlayerSquad();
    UBioInventory* inventory = squad ? squad->m_Inventory : nullptr;
    if (!inventory || !c.known) return;
    struct {
        UBioInventory* inv;
        bool known;
        bag::List const* host;
        char const* which;
    } const lists[] = {{inventory, c.bagKnown, &c.bag, "bag"}, {bag::Pending(), c.pendingKnown, &c.pending, "pending loot"}};
    for (auto const& l : lists) {
        if (!l.known || bag::Same(l.inv, *l.host) || c.lines++ >= 20) continue;
        bag::List mine;
        std::string why;
        bag::Read(l.inv, &mine, &why);
        Log("net join: our %s differed from the host's (ours %s; the host's %s): the host's", l.which, bag::Text(mine).c_str(), bag::Text(*l.host).c_str());
    }
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        proto::ProgressionMember const mine = ReadProgressionMember(p, a, shepard);
        auto const it = c.members.find(mine.tag);
        if (it != c.members.end() && !gear::Same(mine, it->second) && c.lines++ < 20)
            Log("net join: our gear of %s differed from the host's (ours %s; the host's %s): the host's", mine.tag.c_str(), gear::Text(mine).c_str(), gear::Text(it->second).c_str());
    });
    if (screens::HoldsProgression()) {
        ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty*, bool) {
            char const* tag = p->Tag.GetName();
            auto const it = c.members.find(tag ? tag : "");
            if (it == c.members.end()) return;
            if (medigel::BorrowedOn(p)) {
                c.gearHeld.insert(it->first);
                if (c.lines++ < 20) Log("net join: the repair's gear of %s held under our copy: our look-cast's borrow is in place on it", it->first.c_str());
                return;
            }
            PutProgressionGear(p, it->second);
        });
        ClientReconcileLists(inventory);
        c.deferred = true;
        if (c.lines++ < 20) Log("net join: the repair of our progression but the lists and the gear waits for our copy of the host's followed screen to close");
        return;
    }
    proto::ProgressionSquad const ours = ReadProgressionSquad(squad, inventory);
    if (!SameProgressionSquad(ours, c.squad) && c.lines++ < 20)
        Log("net join: our copy of the squad's progression differed from the host's: XP %d (the host's %d), level %d (%d), credits %d (%d), grenades %d (%d), medi-gel %.0f (%.0f), omni-gel %.0f (%.0f): the host's",
            ours.xp, c.squad.xp, ours.level, c.squad.level, ours.credits, c.squad.credits, ours.grenades, c.squad.grenades, ours.medigel, c.squad.medigel,
            ours.salvage, c.squad.salvage);
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        proto::ProgressionMember const mine = ReadProgressionMember(p, a, shepard);
        auto const it = c.members.find(mine.tag);
        if (it != c.members.end() && !SameProgressionMember(mine, it->second, false) && c.lines++ < 20)
            Log("net join: our copy of %s's progression differed from the host's (ours/the host's: %s): the host's", mine.tag.c_str(),
                ProgressionMemberDiff(mine, it->second).c_str());
    });
    if (c.recordsKnown && !SameRecords(ReadAbsentRecords(squad), c.records) && c.lines++ < 20)
        Log("net join: our copy of the absent members' records differed from the host's (%zu of ours, %zu of the host's): the host's", ReadAbsentRecords(squad).size(),
            c.records.size());
    ClientApplyProgression(true, true, true);
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        if (medigel::BorrowedOn(p)) return;
        proto::ProgressionMember const mine = ReadProgressionMember(p, a, shepard);
        auto const it = c.members.find(mine.tag);
        if (it != c.members.end() && !SameProgressionMember(mine, it->second, false) && c.lines++ < 20)
            Log("net join: WARNING our copy of %s's progression still differs from the host's after its write (ours/the host's: %s)", mine.tag.c_str(),
                ProgressionMemberDiff(mine, it->second).c_str());
    });
}

void ClientProgressionAfterMenu() {
    ClientProgression& c = g.clientProgression;
    if (screens::HoldsProgression()) return;
    c.menuDiverged = false;
    c.gearHeld.clear();
    if (!std::exchange(c.deferred, false)) return;
    Log("net join: our copy of the host's followed screen closed or its world ran with it up: the host's progression held back under it written now");
    ClientApplyProgression(true, true, true);
}

void ClientProgressionJoins() {
    ClientProgression& c = g.clientProgression;
    std::set<std::string> now;
    ForEachProgressionMember(PlayerSquad(), [&](ABioPawn* p, UBioAttributesPawnParty*, bool) {
        if (char const* tag = p->Tag.GetName()) now.insert(tag);
    });
    for (std::string const& tag : c.present) {
        if (now.count(tag) || !c.members.erase(tag)) continue;
        c.appliedTo.erase(tag);
        if (c.lines++ < 20) Log("net join: %s left our squad: the host's section of it dropped (the host sends it whole at its rejoin)", tag.c_str());
    }
    c.present = std::move(now);
    if (!c.gearHeld.empty()) {
        ABioPlayerSquad* squad = PlayerSquad();
        bool bagTouched = false;
        ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty*, bool) {
            char const* tag = p->Tag.GetName();
            auto const held = c.gearHeld.find(tag ? tag : "");
            if (held == c.gearHeld.end() || medigel::BorrowedOn(p)) return;
            if (auto const it = c.members.find(*held); it != c.members.end()) {
                if (c.lines++ < 20) Log("net join: the repair's gear of %s written: our look-cast's borrow on it ended", held->c_str());
                bagTouched |= PutProgressionGear(p, it->second);
            }
            c.gearHeld.erase(held);
        });
        if (bagTouched && squad && squad->m_Inventory) ClientReconcileLists(squad->m_Inventory);
    }
    if (!c.members.empty()) ClientApplyProgression(false, false, false);
}

void ClientShowNotices(std::vector<proto::ProgressionNotice> const& notices) {
    ClientProgression& c = g.clientProgression;
    ABioWorldInfo* world = World();
    UBioEventNotifier* notifier = world ? world->EventNotifier : nullptr;
    if (!notifier) {
        if (!notices.empty()) Log("net join: WARNING the host's %zu notices not shown: no event notifier", notices.size());
        return;
    }
    for (proto::ProgressionNotice const& n : notices) {
        UBioEventNotifier_execAddNotice_Parms p;
        p.nType = n.type, p.nContext = n.context, p.nTimeToLive = n.timeToLive, p.nIconIndex = n.icon, p.srTitle = n.titleRef;
        new (&p.strTitle) FString(FromUtf8(n.title).c_str());
        p.nQuantity = n.quantity, p.nQuantMin = n.quantityMin, p.nQuantMax = n.quantityMax;
        unsigned const before = notifier->m_lstNotices.Count();
        CallFunction(notifier, L"AddNotice", &p, true);
        p.strTitle.~FString();
        if (c.noticeLines++ < 60)
            Log("net join: the host's notice shown: type %d, context %d, icon %d, quantity %d, min %d, max %d, title %d \"%s\"%s", n.type, n.context, n.icon, n.quantity,
                n.quantityMin, n.quantityMax, n.titleRef, n.title.c_str(), notifier->m_lstNotices.Count() > before ? "" : " (our notifier didn't take it: disabled)");
    }
}

void ClientOnProgression(proto::Progression const& m) {
    ClientProgression& c = g.clientProgression;
    if (m.sections & proto::kProgressionSquad) c.known = true, c.squad = m.squad;
    if (m.sections & proto::kProgressionRecords) c.recordsKnown = true, c.records = m.records, c.squadTags = m.squadTags;
    if (m.sections & proto::kProgressionBag) c.bagKnown = true, c.bag = m.bag;
    if (m.sections & proto::kProgressionPending) c.pendingKnown = true, c.pending = m.pending;
    std::string names;
    for (proto::ProgressionMember const& member : m.members) {
        c.members[member.tag] = member, c.appliedTo.erase(member.tag);
        names += (names.empty() ? "" : ", ") + member.tag + " level " + std::to_string(member.level) + " points " + std::to_string(member.points) + " (" +
                 gear::Text(member) + ")";
    }
    ClientApplyProgression((m.sections & (proto::kProgressionSquad | proto::kProgressionRecords)) != 0, (m.sections & (proto::kProgressionBag | proto::kProgressionPending)) != 0,
                           false);
    ClientShowNotices(m.notices);
    Log("net join: the host's progression here at gap %u: squad %s (XP %d, level %d, credits %d, grenades %d, medi-gel %.0f, omni-gel %.0f); members: %s; "
        "bag: %s; pending loot: %s; its notices: %zu",
        m.at.gap, (m.sections & proto::kProgressionSquad) ? "changed" : "as before", c.squad.xp, c.squad.level, c.squad.credits, c.squad.grenades, c.squad.medigel,
        c.squad.salvage, names.empty() ? "none" : names.c_str(), (m.sections & proto::kProgressionBag) ? bag::Text(m.bag).c_str() : "as before",
        (m.sections & proto::kProgressionPending) ? bag::Text(m.pending).c_str() : "as before", m.notices.size());
}

struct {
    bool fileChecked = false, captured = false;
    std::vector<proto::GameOption> values;
    double nextCheckMs = 0;
    unsigned subtitlesBack = 0;
    bool fileDue = false;
    bool career = false;
    uint32_t characters = 0;
    std::wstring lastCareer, lastSave;
} g_own;
struct {
    bool known = false;
    std::wstring id;
} g_ownGame;

std::wstring TextOf(FString const& s) {
    return std::wstring(s.Chars(), s.Length());
}

void SetText(FString& to, std::wstring const& text) {
    to.~FString();
    if (text.empty()) new (&to) FString();
    else new (&to) FString(text.c_str());
}

mecoop::session::OwnChoice g_chosenSubtitles;

std::wstring OwnOptionsFile() {
    return DataDir() + L"own-options.txt";
}

uint64_t GameRunTag() {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    return (static_cast<uint64_t>(created.dwHighDateTime) << 32 | created.dwLowDateTime) ^ GetCurrentProcessId();
}

void WriteOwnOptionsFile() {
    if (FILE* f = _wfopen(OwnOptionsFile().c_str(), L"w")) {
        fprintf(f, "%llu\n", static_cast<unsigned long long>(GameRunTag()));
        for (auto const& o : g_own.values) fprintf(f, "%d %d\n", o.option, o.value);
        fclose(f);
    }
}

void OwnOptionChanged(int option, int value) {
    if (option == kSubtitles && g_chosenSubtitles.Held()) {
        if (value == g_chosenSubtitles.Value()) return;
        g_chosenSubtitles.OwnAgain();
        Log("net join: the subtitles are our own again: %d (the career's Options page had %d)", value, g_chosenSubtitles.Value());
    }
    for (auto& o : g_own.values) {
        if (o.option != option || o.value == value) continue;
        Log("net join: our own option %d changed in the session (%d, was %d): kept for after it", option, value, o.value);
        o.value = value, g_own.fileDue = true;
    }
}

void ClientCaptureOwnOptions() {
    g_chosenSubtitles.Ends();
    if (g_own.captured) return;
    UObject* profile = SessionProfile();
    if (!profile) return Log("net join: WARNING our profile isn't known at the welcome: our options can't be put back after the session");
    g_own.values.clear();
    for (int option : kOwnOptions) g_own.values.push_back({static_cast<uint8_t>(option), GetOptionOf(profile, option)});
    g_own.captured = true;
    auto* p = static_cast<UBioGamerProfile*>(profile);
    g_own.career = true, g_own.characters = p->lstCharacterProfiles.Count();
    g_own.lastCareer = TextOf(p->m_sLastPlayedCharacterID), g_own.lastSave = TextOf(p->m_sLastSaveGame);
    if (ABioWorldInfo* world = World(); world && world->CurrentGame && !(g_ownGame.known && g_hostWorldKept))
        g_ownGame.known = true, g_ownGame.id = TextOf(world->CurrentGame->m_sCharacterID);
    WriteOwnOptionsFile();
    std::string careers;
    for (unsigned i = 0; i < p->lstCharacterProfiles.Count(); ++i) careers += (i ? ", " : "") + ToUtf8(TextOf(p->lstCharacterProfiles.GetData()[i].sCharacterID));
    Log("net join: our own careers at this welcome, %u: %s", g_own.characters, careers.c_str());
    Log("net join: our own options kept for after the session: %s; our %u careers, the last '%s', its save '%s'", OptionsText(g_own.values).c_str(),
        g_own.characters, ToUtf8(g_own.lastCareer).c_str(), ToUtf8(g_own.lastSave).c_str());
}

void OwnCareersBack(UBioGamerProfile* profile) {
    if (!g_own.career) return;
    g_own.career = false;
    auto& list = profile->lstCharacterProfiles;
    uint32_t theirs = list.Count() > g_own.characters ? list.Count() - g_own.characters : 0;
    if (list.Count() < g_own.characters) Log("net: WARNING our profile lists %u careers after the session, %u before it", list.Count(), g_own.characters);
    if (theirs) list.Erase(g_own.characters, theirs);
    std::wstring career = TextOf(profile->m_sLastPlayedCharacterID), save = TextOf(profile->m_sLastSaveGame);
    if (!theirs && career == g_own.lastCareer && save == g_own.lastSave) return Log("net: our own careers after the session: they were ours");
    SetText(profile->m_sLastPlayedCharacterID, g_own.lastCareer), SetText(profile->m_sLastSaveGame, g_own.lastSave);
    Log("net: our own careers back after the session: %u of the host's out of our list, the last '%s' (the session's '%s'), its save '%s' ('%s')", theirs,
        ToUtf8(g_own.lastCareer).c_str(), ToUtf8(career).c_str(), ToUtf8(g_own.lastSave).c_str(), ToUtf8(save).c_str());
}

void OwnOptionsTick(double now) {
    if (!g_own.fileChecked) {
        g_own.fileChecked = true;
        if (FILE* f = _wfopen(OwnOptionsFile().c_str(), L"r")) {
            unsigned long long tag = 0;
            int option = 0, value = 0;
            bool ours = fscanf(f, "%llu", &tag) == 1 && tag == GameRunTag();
            while (ours && fscanf(f, "%d %d", &option, &value) == 2) g_own.values.push_back({static_cast<uint8_t>(option), value});
            fclose(f);
            if (ours && !g_own.values.empty()) {
                g_own.captured = true;
                Log("net: our own options from before this module, kept by the last one: %s", OptionsText(g_own.values).c_str());
            } else {
                _wremove(OwnOptionsFile().c_str());
                g_own.values.clear();
                if (!ours) Log("net: an own-options file of another game run deleted (our profile file has our own)");
            }
        }
    }
    if (std::exchange(g_own.fileDue, false) && g_own.captured) WriteOwnOptionsFile();
    if (!g_own.captured || ClientLoading()) return;
    bool session = !HostRole() && g.join.active && g.clientWelcomed;
    if (session && mirror::Following() && !mirror::GaveUp()) {
        g_own.nextCheckMs = 0;
        return;
    }
    if (session && now < g_own.nextCheckMs) return;
    g_own.nextCheckMs = now + 1000;
    UObject* profile = SessionProfile();
    if (!profile) return;
    if (session) {
        for (auto const& o : g_own.values) {
            if (o.option != kSubtitles && o.option != kAutosave) continue;
            bool const chosen = o.option == kSubtitles && g_chosenSubtitles.Held();
            int const value = chosen ? g_chosenSubtitles.Value() : o.value;
            if (GetOptionOf(profile, o.option) == value) continue;
            SetOptionOf(profile, o.option, value);
            if (g_own.subtitlesBack++ >= 6) continue;
            if (chosen) Log("net join: the subtitles back to the career's (%d; a save's load set the host's)", value);
            else Log("net join: our own option %d back to ours (%d; a save's load or the new career's Options page set the host's)", o.option, value);
        }
        return;
    }
    g_chosenSubtitles.Ends();
    std::vector<proto::GameOption> back;
    for (auto const& o : g_own.values)
        if (GetOptionOf(profile, o.option) != o.value) SetOptionOf(profile, o.option, o.value), back.push_back(o);
    Log("net: our own options back after the session: %s", back.empty() ? "they were ours" : OptionsText(back).c_str());
    OwnCareersBack(static_cast<UBioGamerProfile*>(profile));
    _wremove(OwnOptionsFile().c_str());
    g_own.captured = false, g_own.values.clear(), g_own.subtitlesBack = 0;
}

template <class M>
void Handle(M const& m, Inbound const& in) {
    if constexpr (requires { stream::Received(m, in.packet); }) stream::Received(m, in.packet);
    else OnMessage(m, in);
}

template <class M>
void Deliver(proto::Row const& row, uint8_t const* p, size_t n, Inbound const& in) {
    if (in.host && !PeerOf(in.peer) && row.type != proto::MsgType::Hello) {
        static unsigned dropped = 0;
        if (dropped++ < 5) Log("net host: %s from a peer that isn't our partner dropped (%u so far)", row.name, dropped);
        return;
    }
    M m{};
    wire::Failure why;
    if (row.cls == MsgClass::PassStream) {
        if (!proto::Decode(p, n, m, why, &rec::ReceivedDictionaries())) return rec::ReceiveFailed(row, why, n);
        return Handle(m, in);
    }
    if (!proto::Decode(p, n, m, why))
        return Log("net: WARNING %s from the %s: field %s: %s at byte %zu of %zu: not applied", row.name, in.host ? "client" : "host", why.field,
                   wire::FailText(why.cause), why.offset, n);
    if (!WorldAccept(row, in.world, From(in))) return;
    Handle(m, in);
}

void Dispatch(proto::Row const& row, uint8_t const* p, size_t n, Inbound const& in) {
    switch (row.type) {
#define MECOOP_CASE(kind, ...) \
    case proto::MsgType::kind: return Deliver<proto::kind>(row, p, n, in);
        MECOOP_CORE_MESSAGES(MECOOP_CASE)
        MECOOP_MESSAGES(MECOOP_CASE)
#undef MECOOP_CASE
    }
}

void ClientMainMenuOwed(char const* why);
void DropPeer(link::Conn peer, proto::DisconnectReason why, bool later = false) {
    bool const first = handshake::OurDisconnect(peer);
    if (first && why == proto::DisconnectReason::Format && (HostRole() ? PeerOf(peer) != nullptr : g.clientWelcomed && peer == link::ToHost()))
        notice::BuildsDisagree();
    if (!HostRole() && g.clientWelcomed && peer == link::ToHost())
        ClientMainMenuOwed(why == proto::DisconnectReason::Format   ? "the builds disagree"
                           : why == proto::DisconnectReason::Repeat ? "the host's save led into the same divergence 3 times within 60 s"
                           : why == proto::DisconnectReason::Resync ? "a resync failed twice in a row"
                                                                    : "our own end of it");
    link::Disconnect(peer, proto::DisconnectData(why), later ? link::When::Later : link::When::Queued);
}

template <class T>
bool ReadGameTail(std::vector<uint8_t> const& bytes, T& out, char const* kind, link::Conn peer) {
    wire::Failure why;
    if (proto::Decode(bytes, out, why)) return true;
    static unsigned lines = 0;
    if (lines++ < 10)
        Log("net: WARNING the %s's %s's game fields: field %s: %s at byte %zu of %zu: disconnecting, the builds disagree",
            HostRole() ? "client" : "host", kind, why.field, wire::FailText(why.cause), why.offset, bytes.size());
    DropPeer(peer, proto::DisconnectReason::Format);
    return false;
}

}

bool DesignerNoSave() {
    ABioWorldInfo* w = World();
    return w && w->bDesignerSaysNoSave;
}

namespace {

void PartnerEndedNotice(std::wstring heading, char const* icon, std::wstring const& who) {
    if (HostRole() && DesignerNoSave())
        notice::Ended(std::move(heading), text::W(text::Id::RejoinOnLoad, {who}), notice::kEndedMs, text::W(text::Id::NoSaveHint), icon);
    else if (HostRole()) notice::Ended(std::move(heading), text::W(text::Id::RejoinMainMenu), notice::kEndedMs, {}, icon);
    else notice::Ended(std::move(heading), text::W(text::Id::BackToMainMenu), notice::kEndedMs, text::W(text::Id::JoinAgainOnceTheyHost), icon);
}

bool g_leaveAsked = false;
void ClientMainMenuOwed(char const* why) {
    if (HostRole()) return;
    g_mainMenu = {.owed = true, .why = why};
    Log("net: the session ends (%s): our game goes back to its main menu once no load of ours runs", why);
}

void LogDisconnectReason(uint32_t data, bool ours, std::wstring const& who) {
    if (ours && !data) return Log("net: our disconnect completed (acknowledged, or ENet gave up on it)");
    if (!data) Log("net: the other side stopped answering: the link's deadline ended the session");
    else if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::End)) Log("net: the other side ended the session (its protocol v%u)", data & 0xffff);
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Format))
        Log("net: the other side found our messages malformed (its protocol v%u): the builds disagree", data & 0xffff);
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Dropped))
        Log("net: the other side dropped us: we didn't answer until its silent-partner countdown, its link's deadline or its wait at the start point ran out (its protocol v%u)", data & 0xffff);
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Resync)) {
        Log("net: WARNING the other side ended the session: the resync failed twice in a row");
        notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::ResyncFailedRepeatedly), notice::kEndedMs, text::W(text::Id::PreventResyncLoops));
    }
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Repeat)) {
        Log("net: WARNING the other side ended the session: our save led it back into the same divergence 3 times within 60 s of game time");
        notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::PlayerRepeatDivergence, {HostRole() ? who : names::Partner()}), notice::kEndedMs,
                      text::W(text::Id::PreventResyncLoops));
    }
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::HostLoad)) {
        Log("net: WARNING the other side ended the session: Shepard's game couldn't finish its load");
        notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::PlayerLoadFailedRepeatedly, {names::Host()}), notice::kEndedMs, text::W(text::Id::PreventLoadingLoop));
    }
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::GameStopped)) {
        Log("net: WARNING the other side ended the session: its game stopped (its render thread died; it ends through its crash report)");
        if (!HostRole()) PartnerEndedNotice(text::W(text::Id::PlayerGameCrashed, {who}), "left", who);
    }
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::StoryEnd)) {
        Log("net: the other side ended the session at the story's end (its script's travel to the main menu after the credits)");
        notice::Ended(text::W(text::GameId::StoryComplete), text::W(text::Id::BackToMainMenu), notice::kEndedMs, text::W(text::GameId::ThanksForPlaying), "info");
    }
    if (data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Crashed)) {
        Log("net: WARNING the other side ended the session: its game crashed (it told us from its crash report)");
        if (!HostRole()) PartnerEndedNotice(text::W(text::Id::PlayerGameCrashed, {who}), "left", who);
    }
}

unsigned PingMs(link::Conn peer);
void HostLinkFigures(Peer const& p, unsigned* ping, double* loss) {
    *ping = p.who().conn ? PingMs(p.who().conn) : 0;
    *loss = loss::Worse(p.slot);
}

void LogClockPair(char const* when, link::Conn peer) {
    SYSTEMTIME utc;
    GetSystemTime(&utc);
    uint64_t ours = rec::ClockUs64();
    TIME_ZONE_INFORMATION zone;
    DWORD daylight = GetTimeZoneInformation(&zone);
    long bias = zone.Bias + (daylight == TIME_ZONE_ID_DAYLIGHT ? zone.DaylightBias : 0);
    std::string const address = peer ? link::FormatAddress(link::AddressOf(peer)) : std::string("-");
    Log("net: %s: UTC %04u-%02u-%02u %02u:%02u:%02u.%03u = our clock %llu us (local UTC%+ld min); the other side at %s", when, utc.wYear, utc.wMonth,
        utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds, static_cast<unsigned long long>(ours), -bias, address.c_str());
}

void HostRefusedJoin(RefusedJoin const& r);

void HostPeerGone(link::Conn peer, Peer* player);
void HostDropOldPeer(Peer& player);
void HostResyncDone();
void AfterLoadNotice();

void HostPlayerLeft(Peer& p, proto::LeaveReason why, bool ownNote) {
    if (ownNote) notice::PartnerLeft(why, PeerName(p));
    session::OweLeave(p.who(), why);
    Log("net host: player %d's part of the session ended (%s): the other players' next roster says so", p.slot + 1,
        why == proto::LeaveReason::Crashed ? "its game crashed" : why == proto::LeaveReason::LostConnection ? "the link lost" : "it left");
}

void HostHandle(link::Event const& e) {
    if (e.type == link::EventType::Connect) {
        if (!handshake::HostConnect(e.peer, e.data)) return;
        link::SetThrottleDeceleration(e.peer, 0);
        link::SetDeadline(e.peer, silence::LinkTimeoutMs());
        Log("net host: peer connected (ENet's throttle: deceleration 0; timeout %u ms)", silence::LinkTimeoutMs());
        LogClockPair("the client's connect", e.peer);
    } else if (e.type == link::EventType::Receive) {
        handshake::HostPacket(e.peer, e.channelID, e.packet.data(), e.packet.size(), NowMs());
    } else if (e.type == link::EventType::Disconnect) {
        handshake::HostEnd const end = handshake::HostDisconnect(e.peer);
        bool const ours = end.ours;
        if (end.refused) return Log("net host: the refused client disconnected");
        Peer* const player = PeerOf(e.peer);
        LogDisconnectReason(e.data, ours, player ? PeerName(*player) : names::Partner());
        bool const partner = player != nullptr;
        Log("net host: peer disconnected%s", partner ? " (our partner)" : " (not our partner)");
        if (partner && !ours) {
            using R = proto::DisconnectReason;
            uint32_t const reason = e.data >> 16;
            bool const lost = !e.data || reason == static_cast<uint32_t>(R::Dropped);
            bool const crashed = e.data && (reason == static_cast<uint32_t>(R::Crashed) || reason == static_cast<uint32_t>(R::GameStopped));
            if (e.data && reason == static_cast<uint32_t>(R::Format)) notice::BuildsDisagree();
            HostPlayerLeft(*player, lost ? proto::LeaveReason::LostConnection : crashed ? proto::LeaveReason::Crashed : proto::LeaveReason::Left,
                           lost || crashed || reason == static_cast<uint32_t>(R::End));
            Log("net: %s: no menu opened, our game plays on alone", lost ? "the link lost" : "the partner left");
        } else if (partner) {
            HostPlayerLeft(*player, proto::LeaveReason::Left, false);
        }
        HostPeerGone(e.peer, player);
    }
}

void HostPeerGone(link::Conn peer, Peer* player) {
    if (!player) {
        return;
    }
    Peer& p = *player;
    bool const bridge = &p == &Other();
    uint64_t const gone = p.who().id;
    g_records.End(peer, "the client left"), p.awaitsLoad = false, p.resyncGiveUps = 0;
    p.joining = false, p.announce = false;
    notice::DropInLobby(p.slot, "that player left again");
    p.load = {}, p.world = {};
    if (p.remote.id) g.shotsIn.erase(p.remote.id);
    agree::PlayerGone(static_cast<uint8_t>(p.slot));
    session::Free(p.who());
    if (bridge && PlayersIn()) names::SetPartner(Other().who().name);
    reach::HostPlayerGone(gone, session::Admitted() - PlayersIn());
    if (g.resync.asks.Answers(p.slot)) g.resync.asks.Asked(p.slot, false, ladder::LadderAsks::From::Nowhere);
    if (g.resync.asksAfter.Answers(p.slot)) g.resync.asksAfter.Asked(p.slot, false, ladder::LadderAsks::From::Nowhere);
    if (!PlayersIn()) {
        g.load.noteOwed = false, g.load.retryNext = false;
        if (g.resync.phase != State::Resync::Phase::None) Log("net host: resync %u given up (client disconnected)", g.resync.sequence);
        g.resync = {};
    } else if (g.resync.phase == State::Resync::Phase::WaitAble && g.resync.joining && !g.resync.asks.Any() &&
               !g.resync.ownLoad && std::none_of(g.peers.begin(), g.peers.end(), [](Peer const& q) { return q.who().conn && q.joining; })) {
        Log("net host: resync %u given up (the player it was for left; %d still in)", g.resync.sequence, PlayersIn());
        g.resync = {};
    } else if (g.resync.phase == State::Resync::Phase::Sent &&
               std::none_of(g.peers.begin(), g.peers.end(), [](Peer const& q) { return q.who().conn && !q.joining; })) {
        uint32_t const sequence = g.resync.sequence;
        Log("net host: resync %u given up (every player it went to left; %d joined after it): a fresh one for them", sequence, PlayersIn());
        g.resync = {};
        SendAll(proto::ResyncGivenUp{sequence});
        HostResyncStart("the players that joined while the last resync's save was out", true);
    } else {
        HostResyncDone();
    }
    if (PlayersIn() && g.load.syncSent && !AnyUnsettled()) AfterLoadNotice();
    p.pause.remote = false, p.pause.remoteWheel = false;
    p.pause.remoteActivity = proto::PartnerActivity::None;
    silence::Clear(p.slot);
    if (p.remote.id) HostReleaseRemote(p, "client disconnected");
    pointing::PlayerGone(p.slot);
    mirror::OnPlayerGone(p.slot);
}

void HostDropOldPeer(Peer& player) {
    link::Conn const old = player.who().conn;
    Log("net host: player %d joined again from a new connection while we held its old one (silent for %u ms): the old one dropped",
        player.slot + 1, link::HeardSilentMs(old));
    inbox::Drop(old, true);
    handshake::Forget(old);
    link::Disconnect(old, proto::DisconnectData(proto::DisconnectReason::End), link::When::Now);
    HostPeerGone(old, &player);
}

std::string Capped(std::string s) {
    if (s.size() > proto::kMaxEnvironmentText) s.resize(proto::kMaxEnvironmentText);
    return s;
}

std::string WineBuild() {
    using TextFn = char const* (*)();
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto version = ntdll ? reinterpret_cast<TextFn>(GetProcAddress(ntdll, "wine_get_version")) : nullptr;
    auto build = ntdll ? reinterpret_cast<TextFn>(GetProcAddress(ntdll, "wine_get_build_id")) : nullptr;
    if (!version) return {};
    char const* v = version();
    char const* b = build ? build() : nullptr;
    return Capped(std::string(v ? v : "?") + (b ? std::string(" (") + b + ")" : std::string()));
}

proto::Environment LocalEnvironment() {
    proto::Environment e;
    e.language = Capped(text::LauncherCode());
    e.mxcsr = rec::Mxcsr();
    e.proton = WineBuild();
    return e;
}

std::string g_testModVersion;
uint16_t g_testProtocol = 0;
uint8_t g_testGame = 0;
uint16_t g_testGameProtocol = 0;

std::string OurRelease() {
    return g_testModVersion.empty() ? std::string(kModVersion) : g_testModVersion;
}
uint16_t OurProtocol() {
    return g_testProtocol && !HostRole() ? g_testProtocol : proto::kCoreVersion;
}
proto::Intro OurIntro() {
    proto::Intro in{OurProtocol(), BuildIdNumber(), OurRelease()};
    in.game = g_testGame && !HostRole() ? g_testGame : proto::kGame;
    in.gameProtocol = g_testGameProtocol && !HostRole() ? g_testGameProtocol : proto::kVersion;
    return in;
}

bool MainMenuUp() {
    return flash::FindPanel("MainMenu") != nullptr;
}

void HostRefusedJoin(RefusedJoin const& r) {
    if (MainMenuUp() && r.kind == RefusedJoin::Kind::SessionFull) return Log("net host: the refused join isn't on the lobby's card: our partner is in");
    if (MainMenuUp()) {
        g.lobbyRefused = r;
        return Log("net host: the lobby's card says the refused join");
    }
    size_t in = 0;
    std::wstring const with = PeerNames([](Peer const&) { return true; }, &in);
    notice::JoinRefused(r, true, in ? with : names::Partner());
}

void JoinRefused(RefusedJoin const& r) {
    g.join.refused = r;
    g.join.link = session::LobbyInfo::Link::Refused;
    if (!MainMenuUp()) notice::JoinRefused(r, false);
}

class HandshakeGame final : public handshake::Game {
    proto::Intro OurIntro() override { return net::OurIntro(); }
    char const* BuildText() override { return BuildIdText(); }
    double NowMs() override { return OurClockMs(); }
    void Count(char const* what) override { counters::Add(what); }
    std::optional<handshake::Kind> KindOf(uint8_t id) override {
        proto::Row const* const row = proto::RowOf(id);
        if (!row) return std::nullopt;
        return handshake::Kind{row->name, row->channel, row->dir};
    }
    void Dispatch(uint8_t id, uint8_t const* payload, size_t size, Inbound const& in) override { net::Dispatch(*proto::RowOf(id), payload, size, in); }
    void Drop(link::Conn conn, proto::DisconnectReason why, bool later) override { DropPeer(conn, why, later); }
    void HostRefused(RefusedJoin const& r) override { HostRefusedJoin(r); }
    void WeAreRefused(RefusedJoin const& r) override { JoinRefused(r); }
} g_handshakeGame;
[[maybe_unused]] bool const g_handshakeGameSet = (handshake::SetGame(&g_handshakeGame), true);

void CompareEnvironment(proto::Environment const& theirs, char const* side) {
    proto::Environment ours = LocalEnvironment();
    auto text = [](std::string const& s, char const* none) { return s.empty() ? none : s.c_str(); };
    Log("net: the %s's VO language %s, MXCSR 0x%08x, Wine %s; ours %s, 0x%08x, %s", side, text(theirs.language, "not given"), theirs.mxcsr,
        text(theirs.proton, "none"), text(ours.language, "not given"), ours.mxcsr, text(ours.proton, "none"));
    if (theirs.language != ours.language)
        Log("net: WARNING the %s's VO language (%s) isn't ours (%s): its voice cues have other lengths, its lines end apart from ours", side,
            text(theirs.language, "not given"), text(ours.language, "not given"));
    if (theirs.mxcsr != ours.mxcsr)
        Log("net: WARNING the %s's MXCSR (0x%08x) isn't ours (0x%08x): float results may differ between the games", side, theirs.mxcsr, ours.mxcsr);
    if (theirs.proton != ours.proton)
        Log("net: WARNING the %s's Wine (%s) isn't ours (%s): its math and timing may differ", side, text(theirs.proton, "none"),
            text(ours.proton, "none"));
}

bool MenuMap(std::string const& map);

void OnMessage(proto::Hello const& hello, Inbound const& in) {
    proto::HelloGame ask;
    if (!ReadGameTail(hello.game, ask, "hello", in.peer)) return;
    CompareEnvironment(ask.environment, "client");
    game_build::Build const& own = game_build::Current();
    char const* clientBuild = game_build::Supported(ask.exeSha256);
    proto::Intro const* const intro = handshake::IntroOf(in.peer);
    proto::GameRefusal const gameRefusal = !clientBuild                    ? proto::GameRefusal::UnsupportedBuild
                                           : ask.gameVersion != own.version ? proto::GameRefusal::GameVersion
                                                                            : proto::GameRefusal::None;
    handshake::Verdict const verdict = handshake::Judge(in.peer, hello, gameRefusal != proto::GameRefusal::None);
    session::Place const& place = verdict.place;
    proto::Refusal const refusal = verdict.refusal;
    bool const accepted = refusal == proto::Refusal::None;
    bool const noWorld = MenuMap(g.load.map) || g.load.map.empty();
    proto::JoinStart const start = ask.start == proto::JoinStart::HostNextLoad || noWorld ? proto::JoinStart::HostNextLoad : proto::JoinStart::HostSave;
    proto::Welcome w;
    w.accepted = accepted, w.hostTimeMs = static_cast<uint32_t>(NowMs() - g.startMs), w.refusal = refusal;
    w.gameRefusal = static_cast<uint8_t>(gameRefusal);
    w.name = ToUtf8(names::Own());
    if (accepted) w.slot = static_cast<uint8_t>(place.slot->slot);
    if (wire::Failure why; !proto::EncodeTail(proto::WelcomeGame{LocalEnvironment(), start, own.version}, w.game, why)) {
        Log("net host: WARNING our welcome's game fields: field %s: %s: no welcome; disconnecting the client", why.field, wire::FailText(why.cause));
        return DropPeer(in.peer, proto::DisconnectReason::Format);
    }
    SendMsg(in.peer, w);
    RefusedJoin const release = handshake::ReleaseRefusal(intro, intro ? intro->protocol : proto::kCoreVersion);
    std::string const theirs = intro ? release.theirs : "no intro", ours = release.ours;
    Log("net host: hello: client game %s (exe sha256 %s, %s), %s -> %s", game_build::VersionText(ask.gameVersion).c_str(),
        game_build::Hex(ask.exeSha256).c_str(), clientBuild ? clientBuild : "not a supported build", theirs.c_str(),
        accepted                                                ? "accepted"
        : gameRefusal == proto::GameRefusal::UnsupportedBuild ? "REFUSED (unsupported game build)"
        : gameRefusal == proto::GameRefusal::GameVersion      ? "REFUSED (another game version)"
        : refusal == proto::Refusal::SessionFull              ? "REFUSED (another player 2 is in our session)"
            : ("REFUSED (another ME-Coop release: ours is " + ours + ")").c_str());
    if (!accepted) {
        RefusedJoin r;
        using K = RefusedJoin::Kind;
        if (refusal == proto::Refusal::ModRelease) r = release;
        else if (refusal == proto::Refusal::SessionFull) r.kind = K::SessionFull;
        else r = handshake::GameBuildRefusal(game_build::OfJoiner(ask.gameVersion, ask.exeSha256), ask.gameVersion);
        r.name = hello.name;
        HostRefusedJoin(r);
        return DropPeer(in.peer, proto::DisconnectReason::End, true);
    }
    Peer& p = SlotPeer(place.slot->slot);
    if (place.rejoin) HostDropOldPeer(p);
    p.load.settled = false, p.load.syncFrom = 0, g.load.syncSent = false;
    p.load.remoteMap.clear(), p.load.remoteWorldKnown = false;
    p.world = {};
    g.pause.localSent = false, g.pause.localWheel = false;
    p.pause.sent = {};
    g.pause.activityOwed = true;
    if (p.who().conn != in.peer)
        p.pause.remote = false, p.pause.remoteMode = 0, p.pause.remotePanel.clear(), p.pause.remoteWheel = false, p.pause.remoteActivity = proto::PartnerActivity::None;
    if (g.load.ready) SendMapReady(in.peer);
    bool const newPlayer = session::Admit(p.who(), in.peer, hello.player, ToUtf8(names::Filter(FromUtf8(hello.name))));
    if (std::vector<proto::GameOption> const options = HostOptionsNow(); !options.empty())
        HostSendOptionsTo(in.peer, options, "the player's welcome");
    else
        Log("net host: WARNING our profile isn't known at player %d's welcome: our gameplay options not sent (its own stay until our next "
            "change; the state check finds them)",
            p.slot);
    Log("net host: the client holds slot %d (players in: %d of %d admitted)", p.slot, PlayersIn(), session::Admitted());
    if (&p == &Other()) names::SetPartner(hello.name);
    reach::HostPlayerIn(link::RawHost(link::Listening()), link::AddressOf(in.peer).host, link::AddressOf(in.peer).port, p.who().id, FromUtf8(p.who().name), session::Admitted() - PlayersIn(), session::Admitted());
    g.lobbyRefused = {};
    notice::DropEnded("player 2 joined: a new session");
    p.resyncGiveUps = 0;
    p.companionSlot = ask.companionSlot == 0xFF ? kNoCompanion : ask.companionSlot;
    p.character = ask.companionCharacter;
    p.chosen.clear(), p.chosenBefore.clear(), p.picked = false;
    p.offered = 0, p.offerSent = false, p.offerTurnedDown = false;
    loss::Restart(p.slot), heartbeat::Restart(p.slot), p.present = {};
    g.hostOptions = {};
    g.hostProgression = {};
    p.sync.status = proto::SyncStatus::Unknown, p.sync.mismatch = 0, p.sync.verdictMs = 0, p.sync.checks = 0, p.sync.repairs = 0;
    p.sync.partnerAwaitsSave = false;
    p.brakes = {};
    if (start != ask.start) Log("net host: the client asked to start from %s; it starts from %s (our world decides)",
                                ask.start == proto::JoinStart::HostSave ? "our save" : "our next load",
                                  start == proto::JoinStart::HostSave ? "our save" : "our next load");
    p.joining = start == proto::JoinStart::HostSave;
    p.announce = p.joining && session::Admitted() > 1;
    if (p.joining) p.load.waitLoading = true;
    if (p.joining && g.resync.phase == State::Resync::Phase::WaitAble) g.resync.joining = true;
    if (p.joining) HostResyncStart("the client joins", true);
    if (start == proto::JoinStart::HostNextLoad) {
        p.load.waitLoading = true;
        p.awaitsLoad = true;
        Log("net host: the client starts from the save we load next");
        if (newPlayer && noWorld) notice::PlayerInLobby(p.slot, PeerName(p), 1 + PlayersIn(), 1 + session::Admitted());
    }
}

void OnMessage(proto::MapReady const& m, Inbound const& in) {
    if (auto& screen = g.join.hostScreen; !HostRole() && m.hostWorldKnown) {
        if (!(screen.known && screen.world == m.hostWorld)) screen = {}, screen.known = true, screen.world = m.hostWorld;
        else if (!screen.told && !screen.down) screen.waits = true;
        if (m.secondsLeft) screen.dropAtMs = NowMs() + m.secondsLeft * 1000.0;
    }
    OnMapReady(From(in), m);
}

void OnMessage(proto::FireState const& m, Inbound const& in) {
    Peer& p = From(in);
    OnFireStateReceived(p, m, in.host ? DrivenBy(p, in.peer) && (!p.remote.suspended || !m.firing) : p.load.settled);
}

void OnMessage(proto::PauseState const& m, Inbound const& in) {
    PauseReceived(From(in), m);
}

void OnMessage(proto::Hit const& m, Inbound const& in) {
    HostOnHit(in.peer, m);
}

void AfterLoadNotice() {
    if (!g.load.noteOwed || g.load.startResync != g.load.noteSequence) return;
    g.load.noteOwed = false;
    if (g.load.noteReason == proto::SaveReason::Resync)
        notice::Info(text::W(text::Id::BackInSync), text::W(text::Id::BackInSyncLine), notice::kAfterLoadMs, {}, "resync");
    else if (g.load.noteReason == proto::SaveReason::Retry)
        notice::Info(text::W(text::Id::SecondTryLoad), text::W(text::Id::SecondTryLoadLine), notice::kAfterLoadMs, {}, "resync");
}

void HostResyncDone() {
    if (g.resync.phase != State::Resync::Phase::Sent || !g.resync.hostLoaded || !g.load.syncSent || AnyUnsettled()) return;
    bool waited = false;
    for (Peer const& p : g.peers) waited |= SyncWaitsFor(p);
    if (!waited) return;
    Log("net host: resync %u done: the client plays from our save", g.resync.sequence);
    ladder::LadderAsks const after = g.resync.asksAfter;
    bool const again = after.Any();
    g.resync = {};
    bool joinAfter = false;
    for (Peer& p : g.peers) {
        if (SyncWaitsFor(p)) p.resyncGiveUps = 0;
        joinAfter |= p.who().conn && p.joining;
    }
    if (!again && !joinAfter) return;
    HostResyncStart(joinAfter ? "a player joined while the last resync's save was out" : "the client's ladder asked in the last resync's world", joinAfter);
    g.resync.asks = after;
}

void OnMessage(proto::SyncAck const& ack, Inbound const& in) {
    Peer& p = From(in);
    if (p.load.syncFrom && ack.sequence >= p.load.syncFrom && ack.sequence <= g.load.syncSequence && !p.load.settled) {
        p.load.settled = true;
        g.pause.activityOwed = true;
        if (!AnyUnsettled()) AfterLoadNotice();
        p.world.peer = in.world & proto::kWorldGeneration, p.world.peerKnown = true, p.world.stalePeerKnown = false;
        Log("net host: sync %u applied by the client after %.0f ms", ack.sequence, NowMs() - g.load.syncSentMs);
        if (session::Admitted() > 1)
            Log("net host: sync %u: player %d settled (%d players in, %s)", ack.sequence, p.slot + 1, PlayersIn(),
                AnyUnsettled() ? "waiting for the other" : "every player settled");
        if (std::exchange(p.announce, false)) notice::PlayerJoined(PeerName(p));
        HostResyncDone();
    }
}

void OnMessage(proto::SyncVerdict const& m, Inbound const& in) {
    HostOnVerdict(From(in), m);
}

void OnMessage(proto::ScriptQuery const& m, Inbound const& in) {
    check::OnQuery(m, From(in).slot);
}

void OnMessage(proto::ExistsAsk const& m, Inbound const& in) {
    HostOnExistsAsk(m, in.peer);
}

void OnMessage(proto::CorpseUnseen const& m, Inbound const& in) {
    HostOnCorpseUnseen(From(in), m.id, m.ref);
}

void OnMessage(proto::ControlRequest const& m, Inbound const& in) {
    HostControlRequest(From(in), m.id);
}

void OnMessage(proto::ControlReturn const& m, Inbound const& in) {
    Peer& p = From(in);
    if (!HostRole() || !DrivenBy(p, in.peer) || m.id != p.remote.id || !p.remote.pawn.Kept())
        return Log("net host: the client handed back id %u, which isn't the companion it controls (id %u): nothing to do", m.id, p.remote.id);
    Log("net host: the client couldn't take id %u: back to our AI", m.id);
    HostReleaseRemote(p, "the client couldn't take it");
    if (m.id == p.offered) p.offerTurnedDown = true;
}

void OnMessage(proto::UseRequest const& m, Inbound const& in) {
    if (DrivenBy(From(in), in.peer)) return HostOnUseRequest(From(in), m);
    Log("net host: use %u of the client (%s) refused: we have no companion of its", m.interaction, m.path.c_str());
    SendMsg(in.peer, proto::UseResult{m.interaction, false, proto::UseRefusal::NotFound});
}

void OnMessage(proto::UiDecision const& m, Inbound const& in) {
    if (DrivenBy(From(in), in.peer)) HostOnUiDecision(From(in), m);
}

void OnMessage(proto::SaveLoading const& m, Inbound const& in) {
    HostOnSaveLoading(From(in), m);
}

ladder::LadderAsks::From AskedFrom(Peer const& p, uint8_t world) {
    uint8_t const gen = world & proto::kWorldGeneration;
    bool const behind = (g.load.newWorld && p.world.peerKnown && gen == p.world.peer) || (p.world.stalePeerKnown && gen == p.world.stalePeer);
    return behind ? ladder::LadderAsks::From::Behind : ladder::LadderAsks::From::OurWorld;
}

void OnMessage(proto::ResyncRequest const& m, Inbound const& in) {
    bool const running = g.resync.phase != State::Resync::Phase::None;
    if (m.why == proto::ResyncAsk::Ladder && !WithoutWorld(From(in))) From(in).sync.partnerAwaitsSave = true;
    if (m.why == proto::ResyncAsk::NoWorld && running) {
        g.load.startCancel = "the client has no world of ours";
        g.resync.joining = true;
        if (g.resync.phase == State::Resync::Phase::WaitAble) From(in).joining = true;
        return Log("net host: the client has no world of ours: resync %u is its join", g.resync.sequence);
    }
    if (running && m.why == proto::ResyncAsk::Ladder && g.resync.phase == State::Resync::Phase::Sent && g.resync.clientLoads && !From(in).load.waitLoading) {
        g.resync.asksAfter.Asked(From(in).slot, false, ladder::LadderAsks::From::OurWorld);
        return Log("net host: the client's ladder asks a resync in resync %u's world: it follows that resync's end", g.resync.sequence);
    }
    if (running && m.why != proto::ResyncAsk::GaveUp) {
        if (m.why != proto::ResyncAsk::Ladder) g.resync.asks.Everyone();
        else if (g.resync.asks.Asked(From(in).slot, g.resync.phase == State::Resync::Phase::Sent, AskedFrom(From(in), in.world)) == ladder::LadderAsks::Ask::Again) return;
        if (g.resync.phase == State::Resync::Phase::WaitAble && !HostFirstCheckFirst()) g.load.startCancel = "the client asked for a resync";
        return Log("net host: the client asks a resync while resync %u runs: it comes", g.resync.sequence);
    }
    if (m.why == proto::ResyncAsk::NoWorld)
        return From(in).joining = true, HostResyncStart("the client has no world of ours: its copy of our new career couldn't follow", true);
    if (running) {
        g.load.startCancel = "the client gave the resync up";
        return HostResyncRelease("the client gave it up", &From(in));
    }
    bool const ladder = m.why == proto::ResyncAsk::Ladder;
    HostResyncStart(ladder ? "the client's ladder asked" : "the client asked", false);
    if (ladder) g.resync.asks = {}, g.resync.asks.Asked(From(in).slot, false, AskedFrom(From(in), in.world));
    if (!HostFirstCheckFirst()) g.load.startCancel = "the client asked for a resync";
}

void OnMessage(proto::ResyncGivenUp const& m, Inbound const&) {
    if (HostRole()) return;
    g.load.hostGaveUp = m.sequence;
    Log("net join: the host gave resync %u up: a fresh one follows%s", m.sequence,
        g.load.startWaiting && g.load.startResync == m.sequence ? " (our wait at its start point ends)" : "");
}

void OnMessage(proto::PathQuery const& m, Inbound const& in) {
    SendMsg(in.peer, rec::AnswerPaths(m));
}

void OnMessage(proto::ClientSnapshot const& h, Inbound const& in) {
    bool valid = DrivenBy(From(in), in.peer) && h.actors.size() == 1 && h.actors[0].id == From(in).remote.id;
    if (valid && h.epoch != From(in).remote.epoch) {
        ++From(in).remote.staleEpoch;
    } else if (valid) {
        Snapshot s;
        s.sequence = h.sequence;
        s.hostTimeMs = h.hostTimeMs;
        s.kismetWorld = h.kismetWorld, s.pass = h.pass;
        s.actors.assign(h.actors.begin(), h.actors.end());
        From(in).remote.interp.Push(std::move(s), NowMs());
        ++From(in).remote.received;
        From(in).remote.seenWorld = h.kismetWorld, From(in).remote.seenPass = h.pass;
        knockrecord::PartnerKnocks(From(in).slot, h.actors[0].id, h.knocks);
    }
}

void ClientResolve(uint32_t id, ClientActor& a, bool quiet = false) {
    APawn* local = nullptr;
    if (a.kind == proto::ActorKind::Player) {
        local = Shepard();
    } else if (a.kind == proto::ActorKind::SquadMember) {
        ABioPlayerSquad* squad = PlayerSquad();
        if (a.path.empty()) {
            if (!quiet) Log("net client: WARNING id %u: the host's squad member (slot %u) announced without its character", id, a.squadIndex);
            Diverged("the host's squad member announced without its character");
        }
        auto const namedByAnother = [id](APawn* pawn) {
            for (auto const& [other, b] : g.clientActors)
                if (other != id && !b.hostDropped && b.local.Get() == pawn) return true;
            return false;
        };
        for (unsigned m = 0; squad && m < squad->Members.Count() && !local && !a.path.empty(); ++m) {
            APawn* member = squad->Members.GetData()[m].SquadMember;
            if (member && SquadTag(member) == a.path && !namedByAnother(member)) local = member;
        }
    } else if (a.keyed) {
        UObject* made = rec::FindMade(a.maker, a.madePass, a.madeN);
        local = made && made->IsA(APawn::StaticClass()) ? static_cast<APawn*>(made) : nullptr;
    } else if (a.placed) {
        local = FindPawnByPath(a.path);
    }
    a.local = local;
    if (!a.local.Get() && !quiet && !a.keyed)
        Log("net client: id %u (%d %s) NOT resolved%s", id, static_cast<int>(a.kind), a.path.c_str(),
            a.kind == proto::ActorKind::LevelActor && !a.placed ? " (a spawn of the host's without a key: not looked up by its name)" : "");
}

APawn* ClientActorFor(uint32_t id) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return nullptr;
    ClientActor& a = it->second;
    if (APawn* const found = a.local.Get()) return found;
    if (a.destroyedHere.Kept()) return nullptr;
    bool retry = a.kind != proto::ActorKind::LevelActor || a.keyed;
    if (!retry) {
        uintptr_t levels = kismet::LevelsSignature();
        retry = levels != a.triedLevels;
        a.triedLevels = levels;
    }
    if (!retry) return nullptr;
    bool const hadOne = a.local.Kept();
    ClientResolve(id, a, true);
    APawn* const found = a.local.Get();
    if (found) {
        Log("net client: id %u resolved late: %s", id, PathOf(found).c_str());
        if (id == g.join.world.shepardId) g.join.world.shepard = a.local;
    } else if (a.keyed && !a.keyWarned && hadOne) {
        a.keyWarned = true;
    } else if (a.keyed && !a.keyWarned && lockstep::Replayed(a.announcedGap)) {
        a.keyWarned = true;
        Log("net client: WARNING id %u (the host's Kismet spawn %s) not made here under its key (maker %016llx, n %u)", id, a.path.c_str(),
            static_cast<unsigned long long>(a.maker), a.madeN);
    }
    return found;
}

void JoinGranted(proto::ControlGrant const& grant);
void RememberCompanion(std::string const& tag);
void ClientOnPlotState(proto::PlotState const& m);
void ClientActorGone(uint32_t id, proto::GoneReason reason, std::string const& deadRef);
void ClientOnRevived(uint32_t id);
void ClientOnGameOver(int32_t text);
void ClientActorDead(std::string const& path);
void ClientApplyPendingDeaths();
void ClientOnForcedMove(proto::ForcedMove const& msg);
void HostSendForcedMove(Peer& p, proto::MoveReason reason);
void HostDrivenAt(Peer& p, APawn* pawn) {
    p.remote.lastDriven = riders::Now(pawn);
    p.remote.haveDriven = true;
    pawn->bJustTeleported = 0;
    p.remote.baseRecord = p.remote.baseRecordSnapshot = 0;
}
void JoinRelease(char const* why, bool everyPuppet = true);
bool JoinCompanionInSquad();
void JoinLeftNotice();
std::wstring CompanionName(APawn* pawn);
void ClientOnDamage(proto::Damage const& m);

using check::Fnv;
using check::InLeavingLevel;
using check::kFnvBasis;
using check::OutOfWorld;
using check::ScriptIdentity;
using check::ScriptItemId;
using check::ScriptObjectKey;

std::string DeathKey(AActor* a) {
    std::string ref = kismet::ActorRef(a);
    return ref.empty() ? PathOf(a) : ref;
}

bool InPersistentLevel(AActor* a) {
    UObject* level = a->Outer;
    while (level && !level->IsA(ULevel::StaticClass())) level = level->Outer;
    UWorld* world = GWorld ? *GWorld : nullptr;
    return level && world && level == reinterpret_cast<UObject*>(world->PersistentLevel);
}

}

void LevelDeathsEnd(std::string const& package) {
    std::string const prefix = "path:" + package + ".";
    unsigned n = 0;
    for (auto it = g.deathRecord.begin(); it != g.deathRecord.end();)
        if (_strnicmp(it->c_str(), prefix.c_str(), prefix.size()) == 0) it = g.deathRecord.erase(it), ++n;
        else ++it;
    static unsigned lines = 0;
    if (n && lines++ < 100) Log("net: level %s dropped: its %u deaths leave the check's record", package.c_str(), n);
}

namespace {
std::string DeathKeyOf(std::string const& ref) {
    return kismet::IsExactRef(ref) || ref.rfind("spawned:", 0) == 0 ? ref : "path:" + ref;
}

struct Fingerprint {
    uint16_t deathCount = 0;
    std::vector<std::string> squad, deaths, levels;
};
Fingerprint g_fingerprint;

std::string CurrentTriggerKey();
uint32_t HostIdOf(AActor* actor);

struct ActorName {
    uint32_t id = 0;
    std::string ref;
};
ActorName NameActor(AActor* a);
AActor* ActorNamed(uint32_t id, std::string const& ref);
ActorName NameHolder(AActor* a, char const* what);
AActor* HolderNamed(uint32_t id, std::string const& ref);

bool PlayerCouldPause() {
    return loot::CouldPause();
}

UBioActorBehavior* SwitchBehavior(UObject* o) {
    if (o && o->IsA(ABioArtPlaceable::StaticClass())) return static_cast<ABioArtPlaceable*>(o)->m_oBehavior;
    if (o && o->IsA(ABioPawn::StaticClass())) return static_cast<ABioPawn*>(o)->m_oBehavior;
    return nullptr;
}
uint32_t SwitchBits(UBioActorBehavior const* b) {
    uint32_t v = (b->bActive ? 1u : 0u) | (b->m_bTargetable ? 2u : 0u) | (b->m_bTargetableOverride ? 4u : 0u) | (b->m_bCombatTargetable ? 8u : 0u) |
                 (b->m_bCombatTargetableOverride ? 16u : 0u);
    if (b->IsA(UBioArtPlaceableBehavior::StaticClass())) {
        auto const* p = static_cast<UBioArtPlaceableBehavior const*>(b);
        v |= (p->m_bUseCaseOverride ? 32u : 0u) | (p->m_bPlayerOnly ? 64u : 0u) | (p->Enabled ? 128u : 0u) | (static_cast<uint32_t>(p->m_eUseCase) << 8) |
             (static_cast<uint32_t>(p->m_SkillDifficulty) << 16);
    }
    return v;
}
std::string SwitchText(uint32_t v) {
    char t[96];
    snprintf(t, sizeof t, "%s, targetable %d/%d, combat %d/%d, use case %u%s%s%s, skill %u", (v & 1) ? "on" : "off", (v >> 1) & 1, (v >> 2) & 1, (v >> 3) & 1,
             (v >> 4) & 1, (v >> 8) & 0xff, (v & 32) ? " (override)" : "", (v & 64) ? ", player only" : "", (v & 128) ? ", enabled" : "", (v >> 16) & 0xff);
    return t;
}

}

void ForEachWorldItem(std::function<void(uint8_t part, UObject* o, char const* what, uint32_t value, std::string const& text)> const& item) {
    std::unordered_map<UObject*, UObject*> hackedFrom;
    ForEachLevelActor([&](AActor* a) {
        if (a->IsA(ABioBaseSquad::StaticClass()) && !a->bDeleteMe)
            if (UObject* hacked = static_cast<ABioBaseSquad*>(a)->m_pHackedSquad) hackedFrom[hacked] = a;
        if (!a->IsA(ABioArtPlaceable::StaticClass()) || a->bDeleteMe || InLeavingLevel(a)) return;
        auto* p = static_cast<ABioArtPlaceable*>(a);
        UBioState* state = p->FSM ? p->FSM->CurrentState : nullptr;
        char const* name = state ? state->StateName.GetName() : nullptr;
        std::string text = std::string(name ? name : "no state") + (p->bHidden ? ", hidden" : "") + (p->bCollideActors ? "" : ", no collision");
        item(proto::kPartObjects, static_cast<UObject*>(a), "state", Fnv(kFnvBasis, text), text);
        if (UBioActorBehavior* b = SwitchBehavior(a)) {
            uint32_t const v = SwitchBits(b);
            item(proto::kPartObjects, static_cast<UObject*>(a), "switch", v, SwitchText(v));
        }
        uint32_t list = 0;
        std::string listText;
        if (loot::CrateCheck(p, &list, &listText)) item(proto::kPartObjects, static_cast<UObject*>(a), "crate list", list, listText);
    });
    ForEachLevelActor([&](AActor* a) {
        if (!a->IsA(APawn::StaticClass()) || a->bDeleteMe || InLeavingLevel(a)) return;
        if (!kismet::IsLoadedActor(a) && kismet::ActorRef(a).rfind("key:", 0) != 0) return;
        auto* p = static_cast<APawn*>(a);
        if (IsDead(p)) return;
        bool synced = HostRole() ? HostIdOf(a) != 0 : InHostsTable(a);
        std::string text = p->bHidden ? "hidden" : "shown";
        if (p->IsA(ABioPawn::StaticClass()) && static_cast<ABioPawn*>(p)->m_nTalkedToCount)
            text += ", talked " + std::to_string(static_cast<ABioPawn*>(p)->m_nTalkedToCount);
        uint32_t const pawnId = HostRole() ? HostIdOf(a) : ClientActorId(a);
        bool const players = pawnId && std::find(g_checkCompanions.begin(), g_checkCompanions.end(), pawnId) != g_checkCompanions.end();
        if (!synced) text += std::string(p->bCollideActors ? "" : ", no collision") + (p->bHidden ? "" : ", physics " + std::to_string(p->Physics));
        else if (!players) text += ", collision " + CollisionText(CollisionBits(p));
        item(proto::kPartObjects, static_cast<UObject*>(a), "pawn", Fnv(kFnvBasis, text), text);
        if (synced && p->IsA(ABioPawn::StaticClass()))
            if (UBioPawnBehavior* b = static_cast<ABioPawn*>(p)->m_oBehavior) {
                std::string const squad = SquadText(NameSquad(b->Squad, nullptr, &hackedFrom, p), InSquadMembers(b->Squad, p));
                item(proto::kPartObjects, static_cast<UObject*>(a), "squad", Fnv(kFnvBasis, squad), squad);
            }
        if (UBioActorBehavior* b = SwitchBehavior(a)) {
            uint32_t const v = SwitchBits(b);
            item(proto::kPartObjects, static_cast<UObject*>(a), "switch", v, SwitchText(v));
        }
    });
    if (ABioWorldInfo* world = World(); world && world->m_oCurrentConversation) {
        auto* c = static_cast<UBioConversation*>(world->m_oCurrentConversation);
        std::string text = "entry " + std::to_string(c->m_nCurrentEntry) + (c->m_bConversationOver ? ", over" : "") + ", owner " +
                           ScriptObjectKey(c->m_pConversationOwner) + ", player " + ScriptObjectKey(c->m_pConversationPlayer);
        item(proto::kPartObjects, static_cast<UObject*>(c), "conversation", Fnv(kFnvBasis, text), text);
    }
}

void ForEachStoryTimer(std::function<void(uint32_t id, float value, std::string const& name)> const& timer) {
    if (UBioGlobalVariableTable* t = PlotTable())
        for (unsigned i = 0; i < t->FloatVariables.Count(); ++i) {
            std::string name = "plot float " + std::to_string(i);
            timer(Fnv(kFnvBasis, name), t->FloatVariables.GetData()[i], name);
        }
}

bool IsCompanionForm(UObject* controller, APawn** companion) { return controller == OurCompanionForm(companion); }

namespace {

uint32_t ProgressionHash() {
    uint32_t h = kFnvBasis;
    ABioPlayerSquad* squad = PlayerSquad();
    UBioInventory* inventory = squad ? squad->m_Inventory : nullptr;
    if (!inventory) return h;
    proto::ProgressionSquad const q = ReadProgressionSquad(squad, inventory);
    h = Fnv(h, &q.xp, sizeof q.xp), h = Fnv(h, &q.level, sizeof q.level), h = Fnv(h, &q.credits, sizeof q.credits);
    h = Fnv(h, &q.grenades, sizeof q.grenades), h = Fnv(h, &q.medigel, sizeof q.medigel), h = Fnv(h, &q.salvage, sizeof q.salvage);
    std::map<std::string, proto::ProgressionMember> members;
    ForEachProgressionMember(squad, [&](ABioPawn* p, UBioAttributesPawnParty* a, bool shepard) {
        proto::ProgressionMember m = ReadProgressionMember(p, a, shepard);
        members[m.tag] = m;
    });
    for (auto const& [tag, m] : members) {
        h = Fnv(h, tag);
        int32_t const ints[] = {m.level, m.points, m.poolPoints, m.stamina, m.focus, m.precision, m.coordination, m.shepard, m.specialization, m.spectreRank};
        float const floats[] = {m.healthPerLevel, m.charm, m.intimidate, m.haggle};
        h = Fnv(h, ints, sizeof ints), h = Fnv(h, floats, sizeof floats);
        for (proto::ProgressionTalent const& t : m.talents) {
            int32_t const tints[] = {t.id, t.rank, t.simple, t.maxRank, t.levelOffset, t.levelsPerRank, t.visualOrder};
            h = Fnv(h, tints, sizeof tints);
            for (int32_t v : t.prereqIds) h = Fnv(h, &v, sizeof v);
            for (int32_t v : t.prereqRanks) h = Fnv(h, &v, sizeof v);
        }
        h = gear::Fold(h, m);
    }
    for (proto::ProgressionRecord const& r : ReadAbsentRecords(squad)) {
        h = Fnv(h, r.tag);
        int32_t const ints[] = {r.points, r.poolPoints, r.autoLevelUpTemplate, r.lastName, r.className, r.stamina, r.focus, r.precision, r.coordination, r.level,
                                r.helmetShown, r.classBase, r.gender, r.race, r.attributePrimary, r.attributeSecondary, r.quickSlot};
        float const floats[] = {r.healthPerLevel, r.stability, r.toxic, r.health, r.shield, r.healthMax};
        h = Fnv(h, ints, sizeof ints), h = Fnv(h, floats, sizeof floats);
        for (proto::ProgressionTalent const& t : r.talents) {
            int32_t const tints[] = {t.id, t.rank, t.simple, t.maxRank, t.levelOffset, t.levelsPerRank, t.visualOrder};
            h = Fnv(h, tints, sizeof tints);
            for (int32_t v : t.prereqIds) h = Fnv(h, &v, sizeof v);
            for (int32_t v : t.prereqRanks) h = Fnv(h, &v, sizeof v);
        }
        for (auto const* items : {&r.equipment, &r.weapons})
            for (proto::ProgressionItem const& i : *items) {
                int32_t const iints[] = {i.id, i.manufacturer, i.plotConditional, i.isNew, i.junk, i.sophistication};
                h = Fnv(h, iints, sizeof iints);
                for (proto::ProgressionItemMod const& x : i.mods) {
                    int32_t const xints[] = {x.id, x.manufacturer, x.plotConditional, x.sophistication};
                    h = Fnv(h, xints, sizeof xints);
                }
            }
    }
    h = bag::Fold(h, inventory);
    h = bag::Fold(h, bag::Pending());
    return h;
}

}

uint32_t JudgedParts() { return 0; }
void ForEachJudgedItem(std::function<void(uint16_t part, std::string const& name, char const* what, std::string const& text)> const&) {}
bool Unsettled() { return false; }
uint32_t HashedParts() { return proto::kPartPlot | proto::kPartSquad | proto::kPartDeaths | proto::kPartLevels | proto::kPartProgression; }

void FillHashes(check::Hashes& hashes) {
    Fingerprint& f = g_fingerprint = {};
    if (UBioGlobalVariableTable* t = PlotTable()) {
        uint32_t h = kFnvBasis;
        h = Fnv(h, t->BoolVariables.GetData(), 4ull * t->BoolVariables.Count());
        h = Fnv(h, t->IntVariables.GetData(), 4ull * t->IntVariables.Count());
        hashes.Set(0, h);
    }
    uint32_t h = kFnvBasis;
    APlayerController* const seatPc = LocalPlayerController();
    APawn* const ourCar = InVehicle(seatPc) ? seatPc->Pawn : nullptr;
    if (ABioPlayerSquad* squad = PlayerSquad()) {
        for (unsigned m = 0; m < squad->Members.Count(); ++m) {
            APawn* p = squad->Members.GetData()[m].SquadMember;
            char const* tag = p ? p->Tag.GetName() : nullptr;
            f.squad.push_back(p ? std::string(tag ? tag : "?") + "/" + (p->Class ? FullName(p->Class).substr(6) : "?") +
                                      (p->IsA(ABioPawn::StaticClass()) ? ", talked " + std::to_string(static_cast<ABioPawn*>(p)->m_nTalkedToCount) : "") +
                                      (ourCar && p != ourCar ? p->Base == ourCar && p->bHardAttach && p->bHidden ? ", rides the car" : ", not in the car" : "")
                            : "None");
            h = Fnv(h, f.squad.back());
        }
    }
    {
        APlayerController* pc = LocalPlayerController();
        auto idOf = [](AActor* a) { return HostRole() ? HostIdOf(a) : ClientActorId(a); };
        std::string seat = "seat: on foot";
        if (InVehicle(pc)) {
            auto* car = static_cast<AVehicle*>(pc->Pawn);
            seat = "seat: in the car id " + std::to_string(idOf(car)) + ", its driver id " + std::to_string(idOf(car->Driver));
            mako::Role const role = mako::OurRole();
            int const driver = mako::DriverSlot();
            seat += role == mako::Role::None ? ", no role"
                    : !driver                ? ", the host drives"
                    : driver == 2            ? ", player 3 drives"
                                             : ", player 2 drives";
            if (role != mako::Role::None) {
                int const gunner = mako::GunnerSlot();
                seat += !gunner ? ", the host guns" : gunner == 2 ? ", player 3 guns" : ", player 2 guns";
            }
            seat += ", physics " + std::to_string(car->Physics);
        }
        f.squad.push_back(seat);
        h = Fnv(h, f.squad.back());
    }
    hashes.Set(1, h);
    ForEachLevelActor([&](AActor* a) {
        if (!g.deathRecord.empty() && a->IsA(APawn::StaticClass()) && !a->bDeleteMe && !IsDead(static_cast<APawn*>(a))) {
            std::string const key = DeathKey(a);
            if (key.rfind("path:", 0) != 0 || InPersistentLevel(a)) g.deathRecord.erase(key);
        }
    });
    std::set<std::string> deaths = g.deathRecord;
    ForEachLevelActor([&](AActor* a) {
        if (a->IsA(APawn::StaticClass()) && !a->bDeleteMe && IsDead(static_cast<APawn*>(a)) && !InLeavingLevel(a)) deaths.insert(DeathKey(a));
    });
    f.deaths.assign(deaths.begin(), deaths.end());
    h = kFnvBasis;
    for (std::string const& d : f.deaths) h = Fnv(h, d);
    hashes.Set(2, h);
    f.deathCount = static_cast<uint16_t>(f.deaths.size());
    h = kFnvBasis;
    if (ABioWorldInfo* world = World())
        for (unsigned i = 0; i < world->m_WorldStreamingStates.Count(); ++i) {
            auto const& state = world->m_WorldStreamingStates.GetData()[i];
            char const* name = state.Name.GetName();
            if (state.Enabled) f.levels.push_back(std::string("streaming state ") + (name ? name : "?"));
        }
    std::sort(f.levels.begin(), f.levels.end());
    if (std::string trigger = CurrentTriggerKey(); !trigger.empty()) f.levels.push_back(trigger);
    for (std::string const& l : f.levels) h = Fnv(h, l);
    hashes.Set(3, h);
    hashes.Set(7, ProgressionHash());
}

namespace {

uint32_t ActorKeyHash(proto::ActorKind kind, std::string const& key) {
    return Fnv(Fnv(kFnvBasis, std::to_string(static_cast<int>(kind)) + ":"), key);
}

void LevelsInFlightLines(char const* who, uint32_t sequence) {
    ABioWorldInfo* world = World();
    if (!world) return;
    char const* gworld = *reinterpret_cast<char**>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + 0x1783b48);
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        if (!l || !levelstate::Coming(levelstate::StageOf(l))) continue;
        char const* name = l->PackageName.GetName() ? l->PackageName.GetName() : "?";
        char const* level = reinterpret_cast<char const*>(l->LoadedLevel);
        auto flag = [&](size_t at) { return level ? *reinterpret_cast<int const*>(level + at) : -1; };
        Log("net levels: at %s check %u, in flight: %s, should load %d show %d, loaded %d, visible %d, its stages %d %d %d %d %d %d %d %d %d, resume %d %d %d %d, the world's pending level 0x%llx", who, sequence, name,
            l->bShouldBeLoaded ? 1 : 0, l->bShouldBeVisible ? 1 : 0, level ? 1 : 0, l->bIsVisible ? 1 : 0, flag(0x2f4), flag(0x2f8), flag(0x2fc), flag(0x304), flag(0x31c), flag(0x308), flag(0x30c), flag(0x328), flag(0x32c),
            flag(0x340), flag(0x344), flag(0x348), flag(0x34c), gworld ? static_cast<unsigned long long>(*reinterpret_cast<uintptr_t const*>(gworld + 0xa0)) : 0ull);
    }
}

struct ExistsRows {
    std::vector<proto::ExistsLevel> rows;
    std::unordered_map<uint32_t, std::string> names;
    unsigned items = 0;
};

uint32_t LevelKey(UObject* level) {
    UObject* package = level;
    while (package && package->Outer) package = package->Outer;
    return package ? Fnv(kFnvBasis, PathOf(package)) : 0;
}

std::string SpawnedName(AActor* a) {
    char const* tag = a->Tag.GetName();
    return kismet::ClassShortName(a) + ":" + (tag ? tag : "None") + (a->bHidden ? " hidden" : "");
}

struct ExistsItem {
    uint32_t id = 0;
    std::string text;
};

ExistsRows ExistsList(uint32_t itemsOf = 0xfffffffeu, std::vector<ExistsItem>* items = nullptr) {
    ExistsRows out;
    std::unordered_map<uint32_t, proto::ExistsLevel> rows;
    for (UObject* level : check::ShownLevels()) {
        uint32_t const key = LevelKey(level);
        rows[key].level = key;
        UObject* package = level;
        while (package->Outer) package = package->Outer;
        out.names[key] = PathOf(package);
    }
    rows[0].level = 0;
    out.names[0] = "(spawned pawns)";
    bool const want = items != nullptr;
    auto add = [&](uint32_t key, uint32_t id, std::string const& text) {
        auto it = rows.find(key);
        if (it == rows.end()) return;
        ++it->second.count, it->second.sum += id, ++out.items;
        if (want && (itemsOf == ~0u || itemsOf == key)) items->push_back({id, out.names[key] + ": " + text});
    };
    ForEachLevelActor([&](AActor* a) {
        if ((a->bStatic || a->bNoDelete) && !a->IsA(ASkeletalMeshActor::StaticClass())) return;
        if (a->bDeleteMe || InLeavingLevel(a) || OutOfWorld(a)) return;
        if (a->IsA(APawn::StaticClass())) {
            if (kismet::IsLoadedActor(a) || IsDead(static_cast<APawn*>(a))) return;
            std::string const name = SpawnedName(a);
            add(0, Fnv(kFnvBasis, name), want ? "spawned " + name : std::string());
            return;
        }
        if (!kismet::IsLoadedActor(a) || a->IsA(ABioArtPlaceable::StaticClass())) return;
        char const* what = a->IsA(ASkeletalMeshActor::StaticClass()) ? (a->bHidden ? "hidden" : "shown") : "exists";
        add(LevelKey(a->Outer), ScriptItemId(a, what), want ? PathOf(a) + " " + what : std::string());
    });
    for (auto& [key, row] : rows) out.rows.push_back(row);
    std::sort(out.rows.begin(), out.rows.end(), [](proto::ExistsLevel const& x, proto::ExistsLevel const& y) { return x.level < y.level; });
    return out;
}

std::vector<std::string> ExistsOnlyHere(std::vector<ExistsItem> const& ours, std::vector<uint32_t> const& theirs) {
    std::unordered_map<uint32_t, int> left;
    for (uint32_t id : theirs) ++left[id];
    std::vector<std::string> only;
    for (ExistsItem const& i : ours)
        if (left[i.id]-- <= 0) only.push_back(i.text);
    std::sort(only.begin(), only.end());
    return only;
}

std::set<uint32_t> g_existsDiffer;
bool g_existsNewWorld = false;
std::string g_existsWhere;
std::unordered_map<uint32_t, std::string> g_existsNames;
bool ClientExistsDiffer(proto::StateCheck const& msg) {
    ExistsRows ours = ExistsList();
    std::unordered_map<uint32_t, proto::ExistsLevel const*> mine;
    for (proto::ExistsLevel const& r : ours.rows) mine[r.level] = &r;
    std::set<uint32_t> differ;
    std::unordered_map<uint32_t, proto::ExistsLevel const*> host;
    for (proto::ExistsLevel const& h : msg.exists) {
        host[h.level] = &h;
        auto const it = mine.find(h.level);
        if (it != mine.end() && (it->second->count != h.count || it->second->sum != h.sum)) differ.insert(h.level);
    }
    if (differ != g_existsDiffer || g_existsNewWorld) {
        if (differ.empty()) Log("net join: which actors exist: the same again");
        for (uint32_t level : differ) {
            if (!g_existsNewWorld && g_existsDiffer.count(level)) continue;
            Log("net join: which actors exist differs, level %s: host %u, ours %u", ours.names[level].c_str(), host[level]->count, mine[level]->count);
            std::vector<ExistsItem> items;
            ExistsList(level, &items);
            proto::ExistsAsk ask{level, msg.sequence, {}};
            for (ExistsItem const& i : items) ask.ids.push_back(i.id);
            g_existsNames[level] = ours.names[level];
            SendMsg(link::ToHost(), ask);
        }
        g_existsDiffer = differ, g_existsNewWorld = false;
    }
    g_existsWhere = differ.empty() ? std::string() : "which actors exist in " + ours.names[*differ.begin()];
    return !differ.empty();
}

void HostOnExistsAsk(proto::ExistsAsk const& m, link::Conn peer) {
    check::StartWalk();
    std::vector<ExistsItem> items;
    ExistsRows rows = ExistsList(m.level, &items);
    char const* level = rows.names.count(m.level) ? rows.names[m.level].c_str() : "not shown here";
    std::vector<std::string> only = ExistsOnlyHere(items, m.ids);
    Log("net host: which actors exist, level %s, at B's check %u: %zu items here, %zu of B's; only here: %zu", level, m.check, items.size(), m.ids.size(), only.size());
    for (size_t i = 0; i < only.size() && i < 40; ++i) Log("net host:   only here: %s", only[i].c_str());
    proto::ExistsDetail detail{m.level, m.check, {}};
    for (ExistsItem const& i : items) detail.ids.push_back(i.id);
    SendMsg(peer, detail);
}

void ClientOnExistsDetail(proto::ExistsDetail const& m) {
    check::StartWalk();
    std::vector<ExistsItem> items;
    ExistsList(m.level, &items);
    std::vector<std::string> only = ExistsOnlyHere(items, m.ids);
    auto const name = g_existsNames.find(m.level);
    Log("net join: which actors exist, level %s, at check %u: %zu items here, %zu of the host's; only ours: %zu (the host's own: its log)",
        name != g_existsNames.end() ? name->second.c_str() : "?", m.check, items.size(), m.ids.size(), only.size());
    for (size_t i = 0; i < only.size() && i < 40; ++i) Log("net join:   only ours: %s", only[i].c_str());
}

void ExistsCommandHere(std::string const& arg) {
    check::StartWalk();
    std::vector<ExistsItem> items;
    ExistsRows rows = ExistsList(~0u, arg == "names" ? &items : nullptr);
    for (proto::ExistsLevel const& r : rows.rows) Log("exists level %s: %u items, sum %08x", rows.names[r.level].c_str(), r.count, r.sum);
    std::sort(items.begin(), items.end(), [](ExistsItem const& x, ExistsItem const& y) { return x.text < y.text; });
    for (ExistsItem const& i : items) Log("exists item %s", i.text.c_str());
    Log("exists: %u items in %zu rows", rows.items, rows.rows.size());
}

float StatusRate();

void StatusesLine(char const* who, std::vector<proto::PawnStatuses> const& list) {
    static std::map<std::string, std::pair<size_t, size_t>> last;
    static unsigned lines = 0;
    static ABioWorldInfo* lastWorld = nullptr;
    if (ABioWorldInfo* const world = World(); world != lastWorld) lastWorld = world, lines = 0, last.clear();
    size_t with = 0, count = 0;
    for (proto::PawnStatuses const& p : list) {
        count += p.statuses.size();
        if (!p.statuses.empty() || p.stasis) ++with;
    }
    auto& seen = last[who];
    if (seen == std::make_pair(with, count) || lines >= 200) return;
    seen = {with, count}, ++lines;
    Log("%s: %zu of %zu synced living pawns with statuses (%zu statuses)", who, with, list.size(), count);
}

void StatusesSampleLine(char const* who, uint32_t sequence, std::vector<proto::PawnStatuses> const& list) {
    static unsigned lines = 0;
    static ABioWorldInfo* lastWorld = nullptr;
    if (ABioWorldInfo* const world = World(); world != lastWorld) lastWorld = world, lines = 0;
    std::string text;
    char item[128];
    for (proto::PawnStatuses const& p : list) {
        for (proto::StatusValue const& v : p.statuses) {
            snprintf(item, sizeof item, "%sid %u %s/%d %.2f", text.empty() ? "" : ", ", p.id, v.name.c_str(), v.group, v.left);
            text += item;
        }
        if (p.stasis & proto::kStasisOn) {
            snprintf(item, sizeof item, "%sid %u stasis %.2f", text.empty() ? "" : ", ", p.id, p.stasisLeft);
            text += item;
        }
    }
    if (text.empty() || lines >= 3000) return;
    ++lines;
    Log("%s: check %u at story time %.3f: %s", who, sequence, GameTime(), text.c_str());
}

void InCombatLine(char const* who, uint32_t sequence) {
    static int last[2] = {-1, -1};
    static ABioWorldInfo* lastWorld = nullptr;
    if (ABioWorldInfo* const world = World(); world != lastWorld) lastWorld = world, last[0] = last[1] = -1;
    UObject* const squad = OurPlayerSquad();
    if (!squad || !squad->IsA(ABioPlayerSquad::StaticClass())) return;
    ABioPlayerSquad_execIsInCombat_Parms p{};
    CallFunction(squad, L"IsInCombat", &p, true);
    int& l = last[HostRole() ? 0 : 1];
    int const now = p.ReturnValue ? 1 : 0;
    if (now == l) return;
    l = now;
    Log("%s: in combat %d at check %u (story time %.3f)", who, now, sequence, GameTime());
}

bool AnimOf(uint32_t id, APawn* p, proto::PawnAnim* out) {
    animbranch::Inputs in;
    if (!animbranch::Read(p, &in, false)) return false;
    out->id = id;
    out->flags = static_cast<uint8_t>((in.matinee ? proto::kAnimMatinee : 0) | (in.gestures ? proto::kAnimGestures : 0));
    out->child = in.child;
    out->recover = in.recover;
    knockrecord::FillAnim(id, p, out);
    return true;
}

bool FallEnds(ABioPawn* copy, float fellAt) {
    if (copy->Physics == proto::kPhysicsFalling || fellAt == GameTime()) return true;
    return !copy->m_bBioFalling || copy->m_oBehavior->m_eCurrentActionState != 0 || animbranch::Lands(copy);
}

}

void BeforeCheck() {
    HostFlushDamage();
    HostProgressionScan();
    loot::HostStampCrates();
    rec::StampBetweenPasses();
    HostCheckTable();
    for (Peer const& p : g.peers) g_checkCompanions[static_cast<size_t>(p.slot - 1)] = p.who().conn && p.remote.pawn.Get() ? p.remote.id : 0;
}

void FillCheck(proto::StateCheck& m) {
    LevelsInFlightLines("our", m.sequence);
    Fingerprint const& f = g_fingerprint;
    double const existsStart = NowMs();
    ExistsRows exists = ExistsList();
    static unsigned s_existsItems = ~0u;
    if (exists.items != s_existsItems)
        s_existsItems = exists.items,
        Log("net: which actors exist: %u items in %zu levels, %.0f us", exists.items, exists.rows.size(),
            (NowMs() - existsStart) * 1000);
    uint8_t const storyMode = StoryModeCode();
    std::vector<proto::ActorValue> actors;
    for (HostActor const& a : g.hostActors) {
        std::string key = a.kind == proto::ActorKind::LevelActor ? a.path : a.kind == proto::ActorKind::SquadMember ? a.tag : "";
        actors.push_back({a.id, ActorKeyHash(a.kind, key)});
    }
    if (actors.size() > 0xffff) actors.resize(0xffff);
    g.checkSquads.emplace_back(m.sequence, f.squad);
    if (g.checkSquads.size() > 8) g.checkSquads.pop_front();
    m.deathCount = f.deathCount;
    m.actors = std::move(actors);
    m.exists = std::move(exists.rows);
    m.bodies = HostBodyKeys();
    for (HostActor const& a : g.hostActors) {
        APawn* const p = a.pawn.Get();
        if (!p || p->bDeleteMe || IsDead(p) || InLeavingLevel(p)) continue;
        proto::PawnStatuses s;
        s.id = a.id;
        if (casts::ReadStatuses(p, s)) m.statuses.push_back(std::move(s));
    }
    m.statusRate = StatusRate();
    StatusesLine("net: the statuses check", m.statuses);
    StatusesSampleLine("net: the statuses sample", m.sequence, m.statuses);
    InCombatLine("net: our squad", m.sequence);
    for (HostActor const& a : g.hostActors) {
        APawn* const p = a.pawn.Get();
        if (!p || p->bDeleteMe || IsDead(p) || InLeavingLevel(p)) continue;
        if (proto::PawnAnim v; AnimOf(a.id, p, &v)) m.anims.push_back(v);
    }
    m.storyMode = storyMode;
    movers::Fill(&m.movers);
    galaxy::FillCheck(&m.map);
    partyselect::FillCheck(&m.party);
    screens::FillCheck(&m.menu);
    journal::FillCheck(&m.journal);
    codex::FillCheck(&m.codex);
    areamap::FillCheck(&m.areaMap);
    InputShareFill(m);
    if (UObject* profile = SessionProfile())
        for (int option : kHostOptions) m.options.push_back({static_cast<uint8_t>(option), GetOptionOf(profile, option)});
    for (Peer& p : g.peers) {
        if (!p.who().conn) continue;
        proto::CheckCompanion c;
        c.slot = static_cast<uint8_t>(p.slot);
        c.id = g_checkCompanions[static_cast<size_t>(p.slot - 1)];
        bool const drives = p.remote.id && !LocalStoryMode() && !p.remote.suspended;
        if (drives && p.remote.baseRecordSnapshot) c.base = p.remote.baseRecord, c.baseSnapshot = p.remote.baseRecordSnapshot;
        if (LocalStoryMode() || p.remote.suspended) p.remote.weaponSnapshot = 0;
        if (APawn* const copy = drives ? p.remote.pawn.Get() : nullptr; copy && p.remote.weaponSnapshot && copy->IsA(ABioPawn::StaticClass()))
            if (UBioPawnBehavior* b = static_cast<ABioPawn*>(copy)->m_oBehavior; b && b->m_oEquipment) {
                c.snapshot = p.remote.weaponSnapshot;
                auto* const bp = static_cast<ABioPawn*>(copy);
                UBioActive* const modal = b->m_oCurrentModalActive;
                bool const inFall = modal && modal->IsA(UBioActiveFall::StaticClass());
                bool const falls = inFall && FallEnds(bp, p.remote.hold.fellAt);
                bool const waits = SwitchHasToWait(b) && !knockwatch::Stranded(bp) &&
                                   (!inFall || falls || Lying(copy) || bp->m_eRagdollRecoverState > kRecoverStarted);
                c.quickSlot = static_cast<uint8_t>(b->m_oEquipment->m_eQuickSlotCurrent | (waits ? 0x80 : 0));
                uint8_t const going = ActionStateGoing(b);
                c.action = static_cast<uint8_t>(going | (going != b->m_eCurrentActionState || falls || SwitchingWeapons(copy) ? 0x80 : 0));
                c.cover = static_cast<uint8_t>((bp->bInCover ? proto::kCoverIn : 0) | ((bp->CoverType & 3) << proto::kCoverTypeShift) |
                                               (bp->bIsCrouched ? proto::kCoverCrouched : 0) | (p.remote.cover.asking ? 0x80 : 0));
                c.coverAction = bp->CoverAction & 0x0F;
                if (UCylinderComponent const* cyl = copy->CylinderComponent) c.radius = cyl->CollisionRadius, c.height = cyl->CollisionHeight;
            }
        loot::FillCheck(p.slot, &c.personal, &c.personalList);
        m.companions.push_back(c);
    }
}

uint32_t StampAtPlace(proto::StateCheck const& m) { return g_records.Stamp(m); }
uint32_t StampAtPlace(proto::ScriptDetail const& m) { return g_records.Stamp(m); }
uint32_t StampAtPlace(proto::ScriptFix const& m) { return g_records.Stamp(m); }
void SendToHost(proto::SyncVerdict const& m) { SendMsg(link::ToHost(), m); }
void SendToHost(proto::ScriptQuery const& m) { SendMsg(link::ToHost(), m); }
void SendToHost(proto::RedItems const& m) { SendMsg(link::ToHost(), m); }
void SendToPlayer(int slot, proto::RedNames const& m) { SendMsg(SlotPeer(slot).who().conn, m); }
double ClockMs() { return NowMs(); }
check::Verdict& OurVerdict() { return Other().sync; }
void SendPlotToCompare() { HostSendPlotState(); }

std::string LevelLabel(std::string const& package) {
    return package.rfind("BIOA_", 0) == 0 ? package.substr(5) : package;
}

std::string NameObject(UObject* o, uint32_t* id, bool* player) {
    EventActor d = DescribeVarObject(o);
    *id = d.id, *player = d.player;
    return d.ref;
}

bool DescribeFix(UObject* o, char const* what, proto::FixItem& item) {
    std::string w = what;
    if (w == "switch" && SwitchBehavior(o)) {
        item.kind = proto::FixKind::Switch, item.a = static_cast<int32_t>(SwitchBits(SwitchBehavior(o)));
    } else if (w == "squad" && o->IsA(ABioPawn::StaticClass()) && static_cast<ABioPawn*>(o)->m_oBehavior) {
        std::unordered_map<UObject*, UObject*> hackedFrom;
        ForEachLevelActor([&](AActor* a) {
            if (a->IsA(ABioBaseSquad::StaticClass()) && !a->bDeleteMe)
                if (UObject* hacked = static_cast<ABioBaseSquad*>(a)->m_pHackedSquad) hackedFrom[hacked] = a;
        });
        SquadName const n = NameSquad(static_cast<ABioPawn*>(o)->m_oBehavior->Squad, nullptr, &hackedFrom, static_cast<AActor*>(o));
        item.kind = proto::FixKind::Squad, item.a = static_cast<int32_t>(n.form);
        item.b = InSquadMembers(static_cast<ABioPawn*>(o)->m_oBehavior->Squad, static_cast<APawn*>(o)) ? 1 : 0;
        if (n.form == mecoop::record::SquadForm::Placed || n.form == mecoop::record::SquadForm::Hacked) item.text = PathOf(n.named);
        if (n.form == mecoop::record::SquadForm::Owned) item.text = kismet::ClassShortName(n.named);
    } else {
        return false;
    }
    return true;
}

namespace {

float StatusRate() {
    ABioWorldInfo* const world = World();
    return world ? world->TimeDilation : 1.0f;
}

bool ClientStatusesDiffer(proto::StateCheck const& msg) {
    g.sync.statusIssues.clear();
    unsigned taken = 0;
    for (proto::PawnStatuses const& h : msg.statuses) {
        auto const it = g.clientActors.find(h.id);
        if (it == g.clientActors.end() || it->second.hostDropped) continue;
        APawn* const p = ClientActorFor(h.id);
        if (!p || p->bDeleteMe || IsDead(p) || InLeavingLevel(p)) continue;
        taken += casts::TakeStatusTimes(p, h);
    }
    if (taken) counters::Add("net join: the host's status times taken at a check", "checks");
    std::vector<proto::PawnStatuses> ours;
    for (auto const& [id, a] : g.clientActors) {
        if (a.hostDropped) continue;
        APawn* const p = ClientActorFor(id);
        if (!p || p->bDeleteMe || IsDead(p) || InLeavingLevel(p)) continue;
        proto::PawnStatuses s;
        s.id = id;
        if (casts::ReadStatuses(p, s)) ours.push_back(std::move(s));
    }
    auto name = [](uint32_t id) {
        auto it = g.clientActors.find(id);
        return "id " + std::to_string(id) + " (" + (it == g.clientActors.end() ? "?" : it->second.path.empty() ? "the player" : it->second.path) + ")";
    };
    StatusesLine("net join: statuses compared, ours", ours);
    StatusesSampleLine("net join: the statuses sample, ours", msg.sequence, ours);
    InCombatLine("net join: our squad", msg.sequence);
    std::vector<std::pair<uint32_t, std::string>> keys;
    casts::CompareStatuses(msg.statuses, ours, msg.statusRate * casts::kStatusToleranceSeconds, name, g.sync.statusIssues, &keys);
    g.sync.statusPlace = 0;
    for (auto const& [id, key] : keys) {
        auto const it = g.clientActors.find(id);
        uint64_t const h = mecoop::record::PathHash((it == g.clientActors.end() ? std::string("?") : it->second.path) + " " + key);
        if (!g.sync.statusPlace || h < g.sync.statusPlace) g.sync.statusPlace = h;
    }
    return !g.sync.statusIssues.empty();
}

bool ClientAnimsDiffer(proto::StateCheck const& msg) {
    g.sync.animIssues.clear();
    g.sync.animPlace = 0;
    g.sync.knockWhy.clear();
    g.sync.knockPlace = 0;
    for (proto::PawnAnim const& h : msg.anims) {
        auto it = g.clientActors.find(h.id);
        if (it == g.clientActors.end() || it->second.hostDropped) continue;
        APawn* const p = ClientActorFor(h.id);
        if (!p || p->bDeleteMe || IsDead(p) || InLeavingLevel(p)) continue;
        proto::PawnAnim ours;
        if (!AnimOf(h.id, p, &ours)) continue;
        std::string knockText;
        if (uint8_t const marks = knockrecord::AtCheck(h, ours, &knockText)) {
            std::string const name = it->second.path.empty() ? "the player" : it->second.path;
            uint64_t const place = mecoop::record::PathHash("knock " + it->second.path + " " + std::to_string(marks));
            if (!g.sync.knockPlace || place < g.sync.knockPlace)
                g.sync.knockPlace = place, g.sync.knockWhy = "a synced pawn's knockdowns differ from the host's: " + knockText + " (id " + std::to_string(h.id) + ", " + name + ")";
        }
        uint8_t const differs = (ours.flags ^ h.flags) & (proto::kAnimMatinee | proto::kAnimGestures);
        if (!differs) continue;
        char text[300];
        snprintf(text, sizeof text, "id %u (%s): the host's matinee %d gestures %d (child %d, recover %u), ours matinee %d gestures %d (child %d, recover %u)", h.id,
                 it->second.path.empty() ? "the player" : it->second.path.c_str(), (h.flags & proto::kAnimMatinee) ? 1 : 0,
                 (h.flags & proto::kAnimGestures) ? 1 : 0, h.child, h.recover, (ours.flags & proto::kAnimMatinee) ? 1 : 0,
                 (ours.flags & proto::kAnimGestures) ? 1 : 0, ours.child, ours.recover);
        g.sync.animIssues.push_back(text);
        uint64_t const hash = mecoop::record::PathHash("anim " + it->second.path + " " + std::to_string(differs));
        if (!g.sync.animPlace || hash < g.sync.animPlace) g.sync.animPlace = hash;
    }
    return !g.sync.animIssues.empty();
}

void HostOnVerdict(Peer& p, proto::SyncVerdict const& v) {
    if (g_resyncWorld >= 0 && v.kismetWorld != g_resyncWorld) {
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        if (rec::Position(&world, &pass, &inPass) && static_cast<int>(world & 0xff) == g_resyncWorld) {
            static int s_lines = 0;
            if (s_lines++ < 20)
                Log("net host: player 2's report on Kismet world %u dropped: our resync's world %d replaced it", static_cast<unsigned>(v.kismetWorld),
                    g_resyncWorld);
            return;
        }
    }
    uint32_t const before = p.sync.mismatch;
    if (!g.load.newWorld && v.kismetWorld == g.load.meetWorld) g.resync.asks.Decided(p.slot);
    check::OnVerdict(p.sync, v, p.slot);
    if (v.status == proto::SyncStatus::OutOfSync && (v.mismatch & proto::kPartSquad) && v.mismatch != before)
        for (auto const& [sequence, lines] : g.checkSquads)
            if (sequence == v.sequence) {
                std::string list;
                for (std::string const& m : lines) list += " " + m;
                Log("net host:   our squad at check %u:%s", sequence, list.c_str());
            }
}

}

void PlayerInSync(int slot) {
    if (g.resync.asks.Answers(slot) && g.resync.phase == State::Resync::Phase::WaitAble) {
        g.resync.asks.Over(slot);
        if (std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& q) { return q.who().conn && q.joining; })) {
            Log("net host: resync %u: the ladder's ask withdrawn by a green check, a player's join keeps it", g.resync.sequence);
        } else if (g.resync.asks.Any()) {
            Log("net host: resync %u: player %d's ask withdrawn by a green check, another cause keeps it", g.resync.sequence, slot + 1);
        } else {
            Log("net host: resync %u dropped: the client's check is in sync again (after %.1f s of waiting to save)", g.resync.sequence,
                (NowMs() - g.resync.sinceMs) / 1000.0);
            g.resync = {};
        }
    }
}

namespace {

bool LevelInFlightHere(std::string const& actorPath) {
    ABioWorldInfo* world = World();
    if (!world || actorPath.empty()) return false;
    std::string package = actorPath.substr(0, actorPath.find('.'));
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        if (!name || package != name) continue;
        return levelstate::Coming(levelstate::StageOf(l));
    }
    return false;
}

bool ClientActorsDiffer(std::vector<proto::ActorValue> const& host) {
    g.sync.actorIssues.clear();
    std::unordered_map<uint32_t, uint32_t> hostKeys;
    for (proto::ActorValue const& a : host) hostKeys[a.id] = a.key;
    for (auto const& [id, a] : g.clientActors) {
        if (a.hostDropped) continue;
        std::string what = "id " + std::to_string(id) + " (" + (a.path.empty() ? "the player" : a.path) + ")";
        auto it = hostKeys.find(id);
        if (it == hostKeys.end()) g.sync.actorIssues.push_back(what + " known here, the host doesn't sync it");
        else if (it->second != ActorKeyHash(a.kind, a.path)) g.sync.actorIssues.push_back(what + " is another actor on the host");
        else if (!ClientActorFor(id) && !LevelInFlightHere(a.path)) g.sync.actorIssues.push_back(what + " not found here");
    }
    for (auto const& [id, key] : hostKeys)
        if (!g.clientActors.count(id)) g.sync.actorIssues.push_back("the host's id " + std::to_string(id) + " not known here");
    return !g.sync.actorIssues.empty();
}

}

void ClientOnEquipEvents(proto::EquipEvents const& m);
void HostOnEquipAsk(Peer& p, proto::EquipAsk const& m);

bool Welcomed() { return g.clientWelcomed; }
std::string const& MapName() { return g.load.map; }
bool WorldFromResync() { return g.load.cause == proto::WorldCause::Resync; }
void OnDivergence() { casts::FlushHeld(); }
std::string PartNames(uint32_t mask) {
    std::string out;
    char const* names[] = {"plot", "squad", "deaths", "levels", "scripts", "timers", "objects", "progression", "actors", "input", "diverged", "options",
                           "companion", "mode", "placement", "ui", "statuses", "anim"};
    for (int i = 0; i < static_cast<int>(std::size(names)); ++i)
        if (mask & (1 << i)) out += (out.empty() ? "" : ", ") + std::string(names[i]);
    return out;
}
void ReportTraceMismatch(uint32_t pass) {
    if (Other().sync.status != proto::SyncStatus::OutOfSync) {
        Log("net join: out of sync from the trace mismatch at pass %u (until the host's save loads here or a new area is equal)", pass);
        uint8_t world = 0;
        uint32_t replayed = 0;
        lockstep::ReplayedPass(&world, &replayed);
        SendMsg(link::ToHost(), proto::SyncVerdict{0, proto::SyncStatus::OutOfSync, 0, false, false, static_cast<uint16_t>(std::min(Other().sync.repairs, 0xffffu)),
                                                world, pass});
    }
    Other().sync.status = proto::SyncStatus::OutOfSync;
}
bool ResyncFailedHere(char const* why) {
    if (!g.load.startPending || !g.load.startResync) return false;
    ClientResyncGiveUp(why);
    return true;
}
void AskLadderResync() { SendMsg(link::ToHost(), proto::ResyncRequest{proto::ResyncAsk::Ladder}); }
AfterStepTwo StepTwoFailed(uint32_t, uint32_t, std::string const&) { return AfterStepTwo::Resync; }
void ItemsDiffer(std::vector<ItemApart> const&) {}
bool ClientInLoad() { return !g.clientWelcomed || !Other().load.settled || g.load.holding; }
bool ClientInResync() { return g.resync.clientPhase != State::Resync::ClientPhase::None || g.join.awaitingSave; }
bool HostCouldPause() { return Other().present.hostCouldPause; }

void ExistsCommand(std::string const& arg) {
    ExistsCommandHere(arg);
}

void HostOnModeChanged();

namespace {

bool LevelNothingBringsHere();

}

void CheckComes(proto::StateCheck const& msg) {
    g_checkCompanions.fill(0);
    proto::CheckCompanion const* own = nullptr;
    for (proto::CheckCompanion const& c : msg.companions) {
        if (c.slot < 1 || c.slot > kSlots) {
            Log("net join: WARNING the host's check names a companion of slot %u, not a player's", static_cast<unsigned>(c.slot));
            continue;
        }
        g_checkCompanions[static_cast<size_t>(c.slot - 1)] = c.id;
        if (c.slot == OwnSlot()) own = &c;
    }
    static bool s_ownMissing = false;
    if (!own && g.join.world.granted && !s_ownMissing)
        Log("net join: WARNING the host's check has no entry for our slot %d while we drive: our companion's part not compared", OwnSlot());
    s_ownMissing = !own && g.join.world.granted;
}

namespace {
proto::CheckCompanion const* OwnCheckCompanion(proto::StateCheck const& msg) {
    proto::CheckCompanion const* own = nullptr;
    for (proto::CheckCompanion const& c : msg.companions)
        if (c.slot == OwnSlot()) own = &c;
    return own;
}
}

uint32_t DifferingParts(proto::StateCheck const& msg, uint32_t* stays) {
    uint32_t mismatch = 0;
    proto::CheckCompanion const* const own = OwnCheckCompanion(msg);
    if (ClientActorsDiffer(msg.actors)) mismatch |= proto::kPartActors;
    mismatch |= ClientPlacementDiffers(msg);
    mismatch |= ClientInputDiffers(msg);
    mismatch |= galaxy::CheckDiffers(msg.map);
    mismatch |= partyselect::CheckDiffers(msg.party);
    mismatch |= screens::CheckDiffers(msg.menu, own ? own->personal : 0, own ? own->personalList : 0);
    if (hud_slots::MedigelCheckDiffers()) mismatch |= proto::kPartUi;
    if (journal::CheckDiffers(msg.journal)) ladder::Diverged("the journal's saved state or the quests' marks differ from the host's");
    if (codex::CheckDiffers(msg.codex)) ladder::Diverged("the codex's saved state or its pages' marks differ from the host's");
    if (areamap::CheckDiffers(msg.areaMap)) ladder::Diverged("the area map's destination differs from the host's");
    bool const existsDiffer = ClientExistsDiffer(msg);
    if (existsDiffer) mismatch |= proto::kPartObjects, *stays |= proto::kPartObjects;
    if (LevelNothingBringsHere()) mismatch |= proto::kPartLevels;
    if (lockstep::RequestsDifferHere()) mismatch |= proto::kPartLevels;
    return mismatch;
}

uint32_t DifferingReplays(proto::StateCheck const& msg) {
    uint32_t mismatch = 0;
    proto::CheckCompanion const* const own = OwnCheckCompanion(msg);
    ClientCheckHeldRemovals(msg.bodies);
    if (ClientStatusesDiffer(msg)) {
        mismatch |= proto::kPartStatuses;
        ladder::Diverged("a synced pawn's statuses differ from the host's", g.sync.statusPlace);
    }
    if (ClientAnimsDiffer(msg)) {
        mismatch |= proto::kPartAnim;
        ladder::Diverged("a synced pawn's anim switch flags differ from the host's", g.sync.animPlace);
    }
    if (!g.sync.knockWhy.empty()) {
        mismatch |= proto::kPartAnim;
        ladder::Diverged(g.sync.knockWhy.c_str(), g.sync.knockPlace, "a synced pawn's knockdowns differ from the host's");
    }
    if (own && own->snapshot) {
        SentWeapon const& w = g_sentWeapon[own->snapshot % kSentWeapons];
        uint8_t const action = own->action & 0x7f, slot = own->quickSlot & 0x7f;
        bool const inFlight = (own->action & 0x80) != 0 && action != w.action;
        bool const switching = (own->quickSlot & 0x80) != 0 && slot != w.slot;
        if (w.sequence == own->snapshot && ((w.slot < 4 && w.slot != slot && !switching) || (w.action < 2 && action != w.action && !inFlight))) {
            mismatch |= proto::kPartCompanion;
            Log("net join:   weapon: the host's copy of our companion has slot %u, action state %u; our snapshot %u sent slot %u, action state %u",
                slot, action, own->snapshot, w.slot, w.action);
        }
        bool const coverInFlight = own->cover != 0xFF && (own->cover & 0x80) != 0;
        if (w.sequence == own->snapshot && w.cover != 0xFF && own->cover != 0xFF && !coverInFlight) {
            bool const fields = (own->cover & 0x0F) != w.cover || own->coverAction != w.coverAction;
            bool const cylinder = std::fabs(own->radius - w.radius) > 0.01f || std::fabs(own->height - w.height) > 0.01f;
            if (fields || cylinder) {
                mismatch |= proto::kPartCompanion;
                Log("net join:   cover: the host's copy of our companion has cover 0x%x, action %u, radius %.2f, height %.2f; our snapshot %u sent "
                    "cover 0x%x, action %u, radius %.2f, height %.2f",
                    own->cover & 0x0F, own->coverAction, own->radius, own->height, own->snapshot, w.cover, w.coverAction, w.radius, w.height);
            }
        }
    }
    for (auto const& [id, a] : g.clientActors) {
        if (!a.puppet || a.markedDead || a.goneHidden || !a.cover.known || !a.cover.asking) continue;
        uint32_t newest = 0;
        if (!g.interp.Latest(id, &newest) || newest != a.cover.appliedSeq) continue;
        APawn* const pawn = a.local.Held();
        if (!pawn || IsDead(pawn)) continue;
        mismatch |= proto::kPartActors;
        if (g_coverCheckLines++ < 20)
            Log("net join:   cover: puppet id %u (%s): the game refused our apply of the host's cover (asked 0x%x, refused 0x%x)", id, PathOf(pawn).c_str(),
                a.cover.askingWhy, a.cover.refused);
    }
    if (uint8_t const ours = StoryModeCode(); ours != msg.storyMode)
        mismatch |= proto::kPartMode, Log("net join:   mode: ours %u, the host's %u (the active story modes' bits: 1 car, 2 conversation, 4 cinematic, "
                                          "8 movie, 16 galaxy map)", ours, msg.storyMode);
    g.sync.hostOptions = msg.options;
    if (UObject* profile = SessionProfile()) {
        std::string differ;
        for (auto const& o : msg.options)
            if (int ours = GetOptionOf(profile, o.option); ours != o.value)
                differ += (differ.empty() ? "" : ", ") + std::to_string(o.option) + ": ours " + std::to_string(ours) + ", the host's " + std::to_string(o.value);
        if (!differ.empty()) mismatch |= proto::kPartOptions, Log("net join:   options: %s", differ.c_str());
    }
    LevelsInFlightLines("the host's", msg.sequence);
    return mismatch;
}

void RedLines(proto::StateCheck const& msg, uint32_t mismatch) {
    Fingerprint const& f = g_fingerprint;
    Log("net join:   dead pawns: host %u, ours %u", msg.deathCount, f.deathCount);
    std::string list;
    if (mismatch & proto::kPartSquad) {
        for (std::string const& m : f.squad) list += " " + m;
        Log("net join:   our squad:%s", list.c_str());
    }
    if (mismatch & proto::kPartDeaths) {
        list.clear();
        for (std::string const& d : f.deaths) list += " " + d;
        Log("net join:   our dead pawns:%s", list.c_str());
    }
    if (mismatch & proto::kPartLevels) {
        list.clear();
        for (std::string const& l : f.levels) list += " " + l;
        Log("net join:   our levels:%s", list.c_str());
    }
    if (mismatch & proto::kPartActors)
        for (size_t i = 0; i < g.sync.actorIssues.size() && i < 20; ++i) Log("net join:   actors: %s", g.sync.actorIssues[i].c_str());
    if (mismatch & proto::kPartStatuses)
        for (size_t i = 0; i < g.sync.statusIssues.size() && i < 20; ++i) Log("net join:   statuses: %s", g.sync.statusIssues[i].c_str());
    if ((mismatch & proto::kPartAnim) && !g.sync.knockWhy.empty()) Log("net join:   anim: %s", g.sync.knockWhy.c_str());
    if (mismatch & proto::kPartAnim)
        for (size_t i = 0; i < g.sync.animIssues.size() && i < 20; ++i) Log("net join:   anim: %s", g.sync.animIssues[i].c_str());
    if (ABioWorldInfo* world = World(); mismatch & proto::kPartObjects)
        Log("net join:   our conversation: %s", world && world->m_oCurrentConversation ? PathOf(world->m_oCurrentConversation).c_str() : "none");
}

void WriteParts(uint32_t fresh) {
    if (fresh & proto::kPartProgression) ClientProgressionWrite();
    if (fresh & proto::kPartObjects) ClientCollisionWrite();
    if (UObject* profile = (fresh & proto::kPartOptions) ? SessionProfile() : nullptr)
        for (auto const& o : g.sync.hostOptions)
            if (GetOptionOf(profile, o.option) != o.value) SetOptionOf(profile, o.option, o.value);
}

UObject* NamedObject(uint32_t id, bool player, std::string const& ref) {
    if (!id && !player && ref.empty()) return nullptr;
    if (ref == "controller:player") return LocalPlayerController();
    if (ref.rfind("controller:of:", 0) == 0) {
        std::string const pawn = ref.substr(14);
        UObject* const o = pawn.rfind("#", 0) == 0 ? NamedObject(static_cast<uint32_t>(std::stoul(pawn.substr(1))), false, "")
                           : pawn == "@player"     ? NamedObject(0, true, "")
                                                   : NamedObject(0, false, pawn);
        return o && o->IsA(APawn::StaticClass()) ? kismet::MemberAt(o, "Controller") : nullptr;
    }
    if (ref.rfind("kismet:", 0) == 0) return lockstep::KismetObject(std::stoull(ref.substr(7), nullptr, 16));
    if (ref.rfind("object:", 0) == 0) return FindObjectByPath(ref.substr(7));
    if (ref.rfind("member:", 0) == 0) {
        size_t const colon = ref.find(':', 7);
        if (colon == std::string::npos) return nullptr;
        proto::ObjectRef r{proto::RefKind::MemberOf, static_cast<uint32_t>(strtoul(ref.c_str() + 7, nullptr, 10)), ref.substr(colon + 1), 0};
        return ResolveRefHere(r, r.path);
    }
    if (player && !id) return Shepard();
    if (!id) return kismet::IsExactRef(ref) ? kismet::ResolveNamedActorRef(ref) : nullptr;
    return ActorNamed(id, ref);
}

namespace {
UObject* ObjectByPath(std::string const& path);

}

check::FixResult ApplyFix(UObject* o, proto::FixItem const& item) {
    using check::FixResult;
    std::string const& text = item.text;
    switch (item.kind) {
        case proto::FixKind::Switch: {
            UBioActorBehavior* b = SwitchBehavior(o);
            if (!b) return FixResult::NotThisKind;
            uint32_t const want = static_cast<uint32_t>(item.a);
            uint32_t const before = SwitchBits(b);
            if (before == want) return FixResult::Same;
            auto* actor = static_cast<AActor*>(o);
            if (static_cast<bool>(b->bActive) != ((want & 1) != 0) && !actor->IsA(ABioArtPlaceable::StaticClass())) {
                Log("net join: the host's switched-on state of pawn %s not written (a pawn's bActive is unread): the next check decides",
                    PathOf(actor).c_str());
            } else if (static_cast<bool>(b->bActive) != ((want & 1) != 0)) {
                bool const hidden = actor->bHidden;
                uint8_t const collision = CollisionBits(actor);
                b->SetActive((want & 1) ? 1 : 0);
                if (static_cast<bool>(actor->bHidden) != hidden) {
                    alignas(16) unsigned char parms[32] = {};
                    reinterpret_cast<AActor_execSetHidden_Parms*>(parms)->bNewHidden = hidden ? 1 : 0;
                    CallSimple(actor, L"SetHidden", parms);
                }
                if (CollisionBits(actor) != collision) SetActorCollision(actor, collision);
            }
            b->m_bTargetable = (want & 2) ? 1 : 0, b->m_bTargetableOverride = (want & 4) ? 1 : 0;
            b->m_bCombatTargetable = (want & 8) ? 1 : 0, b->m_bCombatTargetableOverride = (want & 16) ? 1 : 0;
            if (b->IsA(UBioArtPlaceableBehavior::StaticClass())) {
                auto* p = static_cast<UBioArtPlaceableBehavior*>(b);
                p->m_bUseCaseOverride = (want & 32) ? 1 : 0, p->m_bPlayerOnly = (want & 64) ? 1 : 0, p->Enabled = (want & 128) ? 1 : 0;
                p->m_eUseCase = static_cast<unsigned char>((want >> 8) & 0xff), p->m_SkillDifficulty = static_cast<unsigned char>((want >> 16) & 0xff);
            }
            return SwitchBits(b) == before ? FixResult::NoWriter : FixResult::Written;
        }
        case proto::FixKind::Squad: {
            if (!o->IsA(ABioPawn::StaticClass()) || !static_cast<ABioPawn*>(o)->m_oBehavior) return FixResult::NotThisKind;
            using F = mecoop::record::SquadForm;
            auto const form = static_cast<F>(item.a);
            UObject* squad = nullptr;
            if (form == F::Player) squad = PlayerSquad();
            else if (form == F::Placed) squad = ObjectByPath(text);
            else if (form == F::Hacked) squad = MakeHackedSquad(ObjectByPath(text));
            else if (form == F::Owned) squad = MakeOwnedSquad(ClientActorId(static_cast<AActor*>(o)), 0, text.c_str());
            else if (form != F::None) return FixResult::NoWriter;
            if (form != F::None && (!squad || !squad->IsA(ABioBaseSquad::StaticClass()))) return FixResult::NoWriter;
            auto* const pawn = static_cast<APawn*>(o);
            bool const member = item.b != 0;
            auto here = [&] {
                UObject* now = static_cast<ABioPawn*>(o)->m_oBehavior->Squad;
                return now == squad && (form == F::None || InSquadMembers(now, pawn) == member);
            };
            if (here()) return FixResult::Same;
            uint32_t const id = ClientActorId(static_cast<AActor*>(o));
            if (!id) return FixResult::NoWriter;
            ApplyHostSquad(id, squad, member);
            return here() ? FixResult::Written : FixResult::NoWriter;
        }
        default: return FixResult::NotThisKind;
    }
}

namespace {

void ClientAfterReceive(link::Conn peer, double now) {
    handshake::ReadEarlyBulk(peer, now);
    if (std::optional<proto::SaveFile> const save = host_saves::TakeDue()) ClientOnSaveFile(*save);
}

void ClientHandle(link::Event const& e, double now) {
    if (e.type == link::EventType::Connect) {
        game_build::Build const& own = game_build::Current();
        proto::HelloGame ask;
        ask.gameVersion = own.version, ask.start = g.join.start, ask.environment = LocalEnvironment();
        ask.companionSlot = g.join.squadIndex == kNoCompanion ? 0xFF : static_cast<uint8_t>(g.join.squadIndex);
        ask.companionCharacter = g.join.character;
        memcpy(ask.exeSha256, own.sha256, sizeof ask.exeSha256);
        proto::Hello hello;
        hello.name = ToUtf8(names::Own());
        g.join.helloName = hello.name;
        hello.player = session::OurPlayerId();
        if (wire::Failure why; !proto::EncodeTail(ask, hello.game, why)) {
            Log("net client: WARNING our hello's game fields: field %s: %s: no hello; leaving", why.field, wire::FailText(why.cause));
            return DropPeer(e.peer, proto::DisconnectReason::Format);
        }
        copies::Start();
        host_saves::DropHeld();
        handshake::PlayerConnect(e.peer);
        SendMsg(e.peer, hello);
        Log("net client: connected, hello sent");
        LogClockPair("our connect", e.peer);
        g.join.link = session::LobbyInfo::Link::Connected;
        return;
    }
    if (e.type == link::EventType::Disconnect) {
        if (e.data >> 16 == static_cast<uint32_t>(proto::DisconnectReason::Protocol) &&
            !handshake::HostIntroRefusedUs()) {
            uint16_t const hostProtocol = static_cast<uint16_t>(e.data & 0xffff);
            Log("net client: REFUSED: the host runs ME-Coop protocol v%u (its release unknown: no intro), this game v%u",
                static_cast<unsigned>(hostProtocol), static_cast<unsigned>(OurProtocol()));
            JoinRefused(handshake::ReleaseRefusal(nullptr, hostProtocol));
        }
        bool const ours = handshake::TakeOurDisconnect(e.peer);
        LogDisconnectReason(e.data, ours, names::Host());
        Log("net client: disconnected");
        if (g.join.link == session::LobbyInfo::Link::Connecting) g.join.link = session::LobbyInfo::Link::NoAnswer;
        else if (g.join.link != session::LobbyInfo::Link::Refused) g.join.link = session::LobbyInfo::Link::Lost;
        if (g.clientWelcomed && !ours) {
            using R = proto::DisconnectReason;
            uint32_t const reason = e.data >> 16;
            bool const ownNote = reason == static_cast<uint32_t>(R::Resync) || reason == static_cast<uint32_t>(R::Repeat) ||
                                 reason == static_cast<uint32_t>(R::HostLoad) || reason == static_cast<uint32_t>(R::GameStopped) ||
                                 reason == static_cast<uint32_t>(R::Crashed) || reason == static_cast<uint32_t>(R::Format) ||
                                 reason == static_cast<uint32_t>(R::StoryEnd);
            if (!e.data || reason == static_cast<uint32_t>(R::Dropped)) PartnerEndedNotice(text::W(text::Id::PlayerLostConnection, {names::Host()}), "signaloff", names::Host());
            else if (reason == static_cast<uint32_t>(R::Format)) notice::BuildsDisagree();
            else if (!ownNote) PartnerEndedNotice(text::W(text::Id::PlayerLeft, {names::Host()}), "left", names::Host());
            ClientMainMenuOwed(!e.data || reason == static_cast<uint32_t>(R::Dropped) ? "the link to the host lost"
                               : reason == static_cast<uint32_t>(R::StoryEnd)        ? "the host's story ended"
                                                                                     : "the host ended it");
        }
        ClientSessionEnd("the host disconnected");
        g.clientWelcomed = false;
        return;
    }
    if (e.type != link::EventType::Receive) return;
    bool ordered = e.channelID == static_cast<uint8_t>(proto::Channel::Ordered);
    if (!ordered || CopiesOrderedArrived(e)) handshake::PlayerPacket(e.peer, e.channelID, e.packet.data(), e.packet.size(), now);
    if (ordered || e.channelID == static_cast<uint8_t>(proto::Channel::Copies)) CopiesDrain(e.peer, now);
    ClientAfterReceive(e.peer, now);
}

void OnMessage(proto::PlayerName const& m, Inbound const& in) {
    if (!in.host || &From(in) == &Other()) names::PartnerRenamed(m.name, in.host);
    if (in.host) From(in).who().name = ToUtf8(names::Filter(FromUtf8(m.name)));
}

std::string RosterText(RosterHere const& r, int ownSlot) {
    std::string out;
    for (RosterEntry const& p : r.players) {
        char const* const link = p.link == proto::RosterLink::InWorld ? "in our world" : p.link == proto::RosterLink::Silent ? "silent" : "joining";
        char const* const activity = p.activity == proto::PartnerActivity::Looting   ? ", looting"
                                     : p.activity == proto::PartnerActivity::Hacking ? ", hacking"
                                                                                       : "";
        out += (out.empty() ? "" : "; ") + std::string("slot ") + std::to_string(p.slot) + (p.slot == ownSlot ? " (us)" : "") + " \"" + p.name +
               "\" plays " + (p.companion.empty() ? std::string("none") : p.companion) + ", " + link + activity +
               (p.page != mecoop::record::kNoOwnPage ? ", in its own page " + std::to_string(p.page) : std::string()) +
               ", join " + std::to_string(p.join);
    }
    return out.empty() ? std::string("no players") : out;
}

RosterHere HostRoster() {
    RosterHere r;
    for (Peer const& p : g.peers) {
        if (!p.who().conn) continue;
        RosterEntry e;
        e.slot = static_cast<uint8_t>(p.slot);
        e.name = p.who().name;
        e.companion = p.remote.pawn.Get() && !p.remote.suspended ? p.character : std::string();
        e.link = link::HeardSilentMs(p.who().conn) >= 3000      ? proto::RosterLink::Silent
                 : !WithoutWorld(p) && p.load.settled ? proto::RosterLink::InWorld
                                                      : proto::RosterLink::Joining;
        e.activity = p.pause.remoteActivity;
        e.page = screens::PlayerPage(p.slot);
        e.join = p.who().joinOrder;
        r.players.push_back(std::move(e));
    }
    return r;
}

void HostSendRoster() {
    if (!HostRole()) return;
    RosterHere const here = HostRoster();
    std::vector<proto::RosterPlayer> players;
    for (RosterEntry const& e : here.players) {
        proto::RosterPlayer& out = players.emplace_back(static_cast<proto::RosterPlayer const&>(e));
        if (wire::Failure why; !proto::EncodeTail(static_cast<proto::RosterPlayerGame const&>(e), out.game, why))
            return Log("net host: WARNING slot %d's roster entry's game fields: field %s: %s: no roster sent", e.slot, why.field,
                       wire::FailText(why.cause));
    }
    roster::Send(std::move(players), [&](int slot) { return RosterText(here, slot); },
                 [](link::Conn conn, proto::Roster const& r) { return SendMsg(conn, r); });
}

void ClientJoinedNotice() {
    if (!Other().load.settled) return;
    for (RosterEntry const& p : g.join.roster.players) {
        if (p.slot < 1 || p.slot > kSlots || !g.join.joinedPending[p.slot] || p.link != proto::RosterLink::InWorld) continue;
        g.join.joinedPending[p.slot] = false;
        Log("net client: player %d joined the session and is in the host's world", p.slot + 1);
        notice::PlayerJoined(names::Slot(p.slot, p.name));
    }
}

void OnMessage(proto::Roster const& message, Inbound const& in) {
    if (!roster::SlotsOk(message)) return;
    RosterHere m;
    for (proto::RosterPlayer const& p : message.players) {
        RosterEntry& e = m.players.emplace_back();
        static_cast<proto::RosterPlayer&>(e) = p;
        e.game.clear();
        if (!ReadGameTail(p.game, static_cast<proto::RosterPlayerGame&>(e), "roster entry", in.peer)) return;
    }
    if (g.clientWelcomed && g.join.slot) {
        std::vector<proto::RosterPlayer> const was(g.join.roster.players.begin(), g.join.roster.players.end());
        roster::Changes const changes = roster::Compare(was, message, g.join.slot);
        for (roster::Left const& l : changes.left) g.join.joinedPending[l.slot] = false, notice::PartnerLeft(l.reason, names::Slot(l.slot, l.name));
        if (Other().load.settled)
            for (int const slot : changes.joined) g.join.joinedPending[slot] = true;
    }
    g.join.roster = m;
    ClientJoinedNotice();
    std::string const text = RosterText(m, g.join.slot);
    if (text == g.join.rosterText) return;
    g.join.rosterText = text;
    Log("net client: the host's roster: %s", text.c_str());
}

void OnMessage(proto::RedItems const& m, Inbound const& in) {
    check::OnRedItems(m, From(in).slot);
}
void OnMessage(proto::RedNames const& m, Inbound const&) {
    check::OnRedNames(m);
}

void OnMessage(proto::HostLoading const& m, Inbound const& in) {
    proto::HostLoadingGame where;
    if (!ReadGameTail(m.game, where, "host loading", in.peer)) return;
    g.join.hostScreen.told = true, g.join.hostScreen.waits = false;
    bool const fresh = !g_hostLoadingAtMs;
    g_hostLoadingAtMs = std::max(NowMs(), 1.0);
    if (fresh) g_hostLoadingSinceMs = g_hostLoadingAtMs;
    static unsigned lines = 0;
    if (fresh && lines++ < 20) Log("net client: the host's game blocks on a load (after its pass %u): our notice names it after a second of its silence", where.pass);
}

void ClientHostLoadDone(uint64_t echoUs) {
    if (!g_hostLoadingAtMs || static_cast<double>(echoUs) <= g_hostLoadingAtMs * 1000.0) return;
    double const ms = NowMs() - g_hostLoadingSinceMs;
    counters::Add("net client: the host's game blocked on a load", "ms", "%.0f ms", ms);
    if (ms >= 1000) Log("net client: the host's load done (%.0f ms after its first HostLoading)", ms);
    g_hostLoadingAtMs = 0;
}

void OnMessage(proto::Welcome const& welcome, Inbound const& in) {
    proto::WelcomeGame host;
    if (!ReadGameTail(welcome.game, host, "welcome", in.peer)) return;
    CompareEnvironment(host.environment, "host");
    g_existsDiffer.clear(), g_existsWhere.clear(), g_existsNewWorld = false;
    if (PlayerRole()) link::SetDeadline(link::ToHost(), silence::LinkTimeoutMs());
    ForgetHostSaves("left by an earlier session: a new welcome");
    rec::ReceiveSessionStart();
    lockstep::SessionStart();
    Other().present = {}, heartbeat::Restart(Other().slot), rec::SetHostClockOffsetUs(0);
    g.clientWasDriven = false;
    if (welcome.accepted) ClientCaptureOwnOptions();
    g.clientProgression = {};
    g.clientWelcomed = welcome.accepted;
    if (welcome.accepted) notice::DropEnded("the host welcomed us: a new session");
    if (welcome.accepted) g_mainMenu = {};
    ladder::ForgetRepeats();
    g.load.meetKnown = false;
    g.join.link = g.clientWelcomed ? session::LobbyInfo::Link::Accepted : session::LobbyInfo::Link::Refused;
    if (welcome.accepted) g.join.start = host.start, g.join.refused = {};
    if (welcome.accepted) names::SetPartner(welcome.name);
    g.join.slot = 0, g.join.roster = {}, g.join.rosterText.clear();
    if (welcome.accepted && welcome.slot >= 1 && welcome.slot <= kSlots) g.join.slot = welcome.slot;
    else if (welcome.accepted) Log("net client: WARNING the host's welcome gave us slot %u, not a player's slot", static_cast<unsigned>(welcome.slot));
    if (g.join.slot) Log("net client: we hold slot %d at the host", g.join.slot);
    if (welcome.accepted && ToUtf8(names::Own()) != g.join.helloName) {
        Log("net join: our name changed since our hello: sent to the host");
        SendOwnName();
    }
    if (welcome.accepted && PlayerRole()) reach::JoinedHost(link::RawHost(link::Connecting()), link::AddressOf(link::ToHost()).host, link::AddressOf(link::ToHost()).port);
    RefusedJoin const release = handshake::ReleaseRefusal(handshake::HostIntro(), proto::kCoreVersion);
    using GR = proto::GameRefusal;
    bool const knownGameRefusal = welcome.refusal == proto::Refusal::Game && welcome.gameRefusal >= static_cast<uint8_t>(GR::GameVersion) &&
                                  welcome.gameRefusal <= static_cast<uint8_t>(GR::UnsupportedBuild);
    GR const gameRefusal = knownGameRefusal ? static_cast<GR>(welcome.gameRefusal) : GR::None;
    Log("net client: welcome (%s)", g.clientWelcomed                                    ? "accepted"
                                    : gameRefusal == GR::UnsupportedBuild           ? "REFUSED: the host doesn't support our game build"
                                    : gameRefusal == GR::GameVersion                ? "REFUSED: the host runs another game version"
                                    : welcome.refusal == proto::Refusal::SessionFull ? "REFUSED: the host plays with another player 2"
                                    : welcome.refusal == proto::Refusal::ModRelease
                                        ? ("REFUSED: the host runs " + release.theirs + ", we run " + release.ours).c_str()
                                        : "refused");
    if (!welcome.accepted) {
        RefusedJoin r;
        using K = RefusedJoin::Kind;
        if (welcome.refusal == proto::Refusal::ModRelease) r = release;
        else if (gameRefusal != GR::None) r = handshake::GameBuildRefusal(game_build::OfRefusal(host.gameVersion), host.gameVersion);
        else if (welcome.refusal == proto::Refusal::SessionFull) r.kind = K::SessionFull;
        else r = release;
        r.name = welcome.name;
        JoinRefused(r);
    }
    Other().load.settled = false, g.load.syncPending = 0;
    Other().load.remoteMap.clear(), Other().load.remoteWorldKnown = false;
    g.join.hostScreen = {};
    Other().world.peerKnown = Other().world.newestKnown = Other().world.pendingKnown = false;
    g.join.awaitingHostLoad = g.clientWelcomed && g.join.start == proto::JoinStart::HostNextLoad;
    g.join.awaitingSave = g.clientWelcomed && g.join.start == proto::JoinStart::HostSave;
    g.join.ownWorld = g.clientWelcomed;
    g.join.newCareer = false;
    if (g.join.awaitingHostLoad) Log("net join: waiting for the host's next load (nothing synced until then)");
    else if (g.clientWelcomed && g.load.ready) SendMapReady(link::ToHost());
    if (g.clientWelcomed && g.join.active)
        conversation::SetRole(conversation::Role::Client), BlocksNewSession(), progression::NewSession(), screens::NewSession(), agree::NewSession(),
            galaxy::NewSession(), focus::NewSession(), journal::NewSession(), codex::NewSession(), areamap::NewSession(), readscreen::NewSession(), tutorialbox::NewSession();
}

template <class M>
void ClientStamped(M const& m, Inbound const& in) {
    rec::ReceivedGap(proto::RowOf<M>(), m.at.gap, m.at.kismetWorld, in.packet, 0);
    lockstep::ReceivedEffect(m.at.kismetWorld, m.at.gap, Effect{m, in.world});
}

void OnMessage(proto::ActorAnnounce const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void ClientOnAnnounce(proto::ActorAnnounce const& m) {
    ClientActor a;
    a.kind = m.kind;
    a.squadIndex = m.squadIndex;
    a.path = m.path;
    a.keyed = m.keyed, a.maker = m.maker, a.madePass = m.madePass, a.madeN = m.madeN, a.announcedGap = m.at.gap;
    a.placed = m.placed;
    if (auto it = g.clientActors.find(m.id); it != g.clientActors.end()) {
        ClientActor& known = it->second;
        known.destroyedHere = {};
        bool const another = known.kind != a.kind || known.path != a.path;
        known.kind = a.kind, known.path = a.path;
        known.squadIndex = a.squadIndex;
        known.placed = a.placed;
        if (m.keyed && !known.local.Get() && !known.keyed)
            known.keyed = true, known.maker = m.maker, known.madePass = m.madePass, known.madeN = m.madeN, known.announcedGap = m.at.gap;
        if (another || known.hostDropped) g.join.world.refused.erase(m.id);
        if (known.hostDropped) {
            known.hostDropped = known.goneHidden = false;
            if (APawn* const local = known.local.Get()) {
                known.retaken = known.puppet;
                known.handedBack = known.hostSequence;
                alignas(16) unsigned char parms[32] = {};
                CallSimple(local, L"SetHidden", parms);
            } else {
                EndAi(known);
                known.puppet = known.retaken = known.markedDead = false;
                known.passive = nullptr;
                known.keyed = m.keyed, known.maker = m.maker, known.madePass = m.madePass, known.madeN = m.madeN, known.announcedGap = m.at.gap;
                ClientResolve(m.id, known);
            }
            Log("net join: id %u is back on the host (%s)", m.id, known.path.c_str());
        }
        return;
    }
    ClientResolve(m.id, a);
    if (!a.local.Get()) a.triedLevels = kismet::LevelsSignature();
    if (APawn* const local = a.local.Get(); local && local->bHidden && a.kind == proto::ActorKind::LevelActor) {
        alignas(16) unsigned char parms[32] = {};
        CallSimple(local, L"SetHidden", parms);
        Log("net join: id %u %s shown here at its announce (hidden here until now)", m.id, PathOf(local).c_str());
    }
    if (a.kind == proto::ActorKind::Player) {
        g.join.world.shepardId = m.id;
        if (a.local.Get()) g.join.world.shepard = a.local;
    }
    g.clientActors[m.id] = a;
}

void SendHeartbeat(Peer& o, link::Conn peer, bool hosting, double now) {
    if (!peer || !heartbeat::Due(o.slot, now)) return;
    proto::Heartbeat m;
    proto::HeartbeatGame story;
    heartbeat::Fill(o.slot, hosting, rec::ClockUs64(), overlay::FrameRate(), hosting ? PingMs(peer) : 0, m);
    if (hosting) {
        story.gameTime = GameTime();
        story.hostCouldPause = PlayerCouldPause();
        uint32_t world = 0, pass = 0;
        bool inPass = false;
        if (rec::Position(&world, &pass, &inPass)) story.kismetWorld = static_cast<uint8_t>(world), story.pass = pass;
    } else {
        uint8_t world = 0;
        uint32_t pass = 0;
        float replayed = 0;
        if (lockstep::ReplayedPass(&world, &pass)) story.kismetWorld = world, story.pass = pass;
        if (lockstep::ReplayedGameTime(&replayed)) story.gameTime = replayed;
    }
    if (wire::Failure why; !proto::EncodeTail(story, m.game, why))
        return Log("net: WARNING our heartbeat's game fields: field %s: %s: not sent", why.field, wire::FailText(why.cause));
    SendMsg(peer, m);
    link::Host ours = hosting ? link::Listening() : link::Connecting();
    if (ours) link::Flush(ours);
    if (ours) heartbeat::Flushed(o.slot, peer, hosting, m.sentUs);
}
void SendHeartbeat(double now) {
    if (HostRole()) {
        for (Peer& p : g.peers)
            if (p.who().conn) SendHeartbeat(p, p.who().conn, true, now);
        return;
    }
    SendHeartbeat(g.peers[0], g.join.active && g.clientWelcomed ? link::ToHost() : nullptr, false, now);
}

void OnMessage(proto::Heartbeat const& m, Inbound const& in) {
    inbox::Current const& event = inbox::Handling();
    heartbeat::Receipt const receipt{static_cast<uint64_t>(std::max(event.releaseMs, event.atMs) * 1000.0), event.datagramsIn, event.simulatedLost, NowMs()};
    proto::HeartbeatGame story;
    if (!ReadGameTail(m.game, story, "heartbeat", in.peer)) return;
    int const slot = From(in).slot;
    Present& p = From(in).present;
    heartbeat::Came(slot, HostRole(), m, receipt);
    p.gameTime = story.gameTime, p.kismetWorld = story.kismetWorld, p.pass = story.pass;
    if (!HostRole()) p.hostCouldPause = story.hostCouldPause;
    if (HostRole()) {
        if (Peer* const owner = PeerOf(in.peer)) heartbeat::MeasureLoss(owner->slot, in.peer, m, receipt);
        return;
    }
    ClientHostLoadDone(m.echoUs);
    uint8_t world = 0;
    uint32_t pass = 0;
    if (story.kismetWorld && lockstep::ReplayedPass(&world, &pass) && world == story.kismetWorld) {
        brake::SetHost({story.gameTime, static_cast<uint8_t>(story.kismetWorld), story.pass});
    }
    if (heartbeat::PairClocks(slot, m, receipt)) rec::SetHostClockOffsetUs(heartbeat::HostClock(slot).offsetUs);
}

void OnMessage(proto::Pointing const& m, Inbound const&) {
    if (m.screen == proto::PointScreen::Wheel) conversation::HostArrow({m.arrowFrame, m.arrowIndicator});
    pointing::OnHost(m);
}

void OnMessage(proto::ClientPointer const& m, Inbound const& in) {
    pointing::OnPartner(From(in).slot, m);
}

void OnMessage(proto::ScreenRequest const& m, Inbound const& in) {
    if (!HostRole()) return;
    Peer* const from = PeerOf(in.peer);
    if (!from) return counters::Add("screens host: a request from no admitted player's connection");
    int const before = std::exchange(g.answering, from->slot);
    if (m.screen == record::Screen::PartySelect) partyselect::OnRequest(m);
    else if (m.screen == record::Screen::GalaxyMap) galaxy::OnRequest(m);
    else screens::OnRequest(m);
    g.answering = before;
}

void OnMessage(proto::ScreenAnswer const& m, Inbound const&) {
    if (!HostRole() && !partyselect::OnAnswer(m) && !galaxy::OnAnswer(m)) screens::OnAnswer(m);
}

void OnMessage(proto::MenuSound const& m, Inbound const& in) {
    menusound::OnPartner(m);
    if (Peer* const from = HostRole() ? PeerOf(in.peer) : nullptr; from && WorldLive()) SendRelay(m, *from);
}

template <class M>
bool SenderOwnsKey(M const& m, Inbound const& in, Peer** sender, char const* what) {
    Peer* const p = PeerOf(in.peer);
    *sender = p;
    if (!p || proto::CastKeySlot(m.key) == p->slot) return p && DrivenBy(*p, in.peer);
    static unsigned lines = 0;
    if (lines++ < 10) Log("net host: WARNING a %s of key %u from slot %d names slot %d: not taken", what, m.key & proto::kCastKeyCounter, p->slot, proto::CastKeySlot(m.key));
    *sender = nullptr;
    return false;
}
template <class M>
void OnCastEdge(M const& m, Inbound const& in) {
    if (HostRole()) {
        Peer* sender = nullptr;
        if (!SenderOwnsKey(m, in, &sender, "cast edge")) {
            if constexpr (std::is_same_v<M, proto::CastStart>)
                if (sender) casts::RefusePartnerStart(m);
            return counters::Add("casts host: a partner's cast edge not ours to take");
        }
        return casts::OnPartnerEdge(m);
    }
    if (!Other().load.settled) return counters::Add("casts: an edge before our sync point dropped");
    casts::OnEdge(m);
}
void OnMessage(proto::CastStart const& m, Inbound const& in) { OnCastEdge(m, in); }
void OnMessage(proto::CastRelease const& m, Inbound const& in) { OnCastEdge(m, in); }
void OnMessage(proto::CastEnd const& m, Inbound const& in) { OnCastEdge(m, in); }
void OnMessage(proto::ProjectileEnd const& m, Inbound const& in) { OnCastEdge(m, in); }
void OnMessage(proto::CastHit const& m, Inbound const& in) {
    Peer* sender = nullptr;
    if (!HostRole() || !SenderOwnsKey(m, in, &sender, "cast hit")) return counters::Add("casts host: a partner's cast hit not ours to take");
    casts::OnPartnerEdge(m);
}
template <class M>
void OnGrenadeEdge(M const& m, Inbound const& in) {
    if (HostRole()) {
        Peer* sender = nullptr;
        if (!SenderOwnsKey(m, in, &sender, "grenade edge")) return counters::Add("grenades host: a partner's grenade edge not ours to take");
        return grenades::OnPartnerEdge(m);
    }
    if (!Other().load.settled) return counters::Add("grenades: an edge before our sync point dropped");
    grenades::OnEdge(m);
}
void OnMessage(proto::GrenadeStart const& m, Inbound const& in) { OnGrenadeEdge(m, in); }
void OnMessage(proto::GrenadeLaunch const& m, Inbound const& in) { OnGrenadeEdge(m, in); }
void OnMessage(proto::GrenadeStick const& m, Inbound const& in) { OnGrenadeEdge(m, in); }
void OnMessage(proto::GrenadeExplode const& m, Inbound const& in) { OnGrenadeEdge(m, in); }
void OnMessage(proto::GrenadeEnd const& m, Inbound const& in) { OnGrenadeEdge(m, in); }
void OnMessage(proto::GrenadeAnswer const& m, Inbound const&) {
    if (!HostRole()) grenades::OnAnswer(m);
}
void OnMessage(proto::CastImpact const& m, Inbound const& in) {
    ClientStamped(m, in);
}
void OnMessage(proto::StatusPut const& m, Inbound const& in) {
    ClientStamped(m, in);
}
void OnMessage(proto::Knockdown const& m, Inbound const& in) {
    ClientStamped(m, in);
}

template <class M>
void RelayHack(M const& m, Inbound const& in) {
    if (Peer* const from = HostRole() ? PeerOf(in.peer) : nullptr; from && WorldLive()) SendRelay(m, *from);
}
void OnMessage(proto::HackOpen const& m, Inbound const& in) {
    proto::HackOpen stamped = m;
    if (HostRole()) stamped.slot = static_cast<uint8_t>(From(in).slot);
    RelayHack(stamped, in);
    hackwatch::OnMessage(stamped);
}
void OnMessage(proto::HackStart const& m, Inbound const& in) {
    RelayHack(m, in);
    hackwatch::OnMessage(m);
}
void OnMessage(proto::HackState const& m, Inbound const& in) {
    RelayHack(m, in);
    hackwatch::OnMessage(m);
}
void OnMessage(proto::HackEnd const& m, Inbound const& in) {
    RelayHack(m, in);
    hackwatch::OnMessage(m);
}
void OnMessage(proto::HackClose const& m, Inbound const& in) {
    RelayHack(m, in);
    hackwatch::OnMessage(m);
}
void OnMessage(proto::HackHover const& m, Inbound const& in) {
    RelayHack(m, in);
    hackwatch::OnMessage(m);
}

template <class M>
bool ForOurCar(M const& m, char const* dropped) {
    APlayerController* pc = LocalPlayerController();
    if (InVehicle(pc) && m.car && (HostRole() ? HostIdOf(pc->Pawn) : ClientActorId(pc->Pawn)) == m.car) return true;
    counters::Add(dropped);
    return false;
}
template <class M>
bool RelayCar(M const& m, Inbound const& in, int seat) {
    if (!HostRole()) return true;
    Peer* const from = PeerOf(in.peer);
    if (!from || from->slot != seat) return counters::Add("net host: a car message from a player not in its seat dropped"), false;
    if (WorldLive()) SendRelay(m, *from);
    return true;
}
void OnMessage(proto::CarAim const& m, Inbound const& in) {
    if (!RelayCar(m, in, mako::GunnerSlot())) return;
    if (ForOurCar(m, "net: the partner's car aim for a car we aren't in dropped")) mako::OnPartnerAim(m);
}
void OnMessage(proto::CarFire const& m, Inbound const& in) {
    if (!RelayCar(m, in, mako::GunnerSlot())) return;
    if (ForOurCar(m, "net: the partner's car buttons for a car we aren't in dropped")) mako::OnPartnerFire(m);
}
void OnMessage(proto::CarDrive const& m, Inbound const& in) {
    if (!RelayCar(m, in, mako::DriverSlot())) return;
    mako::OnPartnerDrive(m);
}
void OnMessage(proto::ShotAims const& m, Inbound const& in) {
    uint32_t const only = in.host ? From(in).remote.id : 0;
    for (proto::ShotAimEntry const& e : m.shots) {
        if (in.host && e.id != only) continue;
        if (auto it = g.shotsIn.find(e.id); it != g.shotsIn.end() && it->second.burst == e.burst) it->second.shot = e.shot, ++g_shotAimEntriesTaken;
    }
}
void OnMessage(proto::PhysicsFlight const& m, Inbound const& in) {
    if (!HostRole()) physobj::OnFlight(m, in.world & proto::kWorldGeneration);
}
void OnMessage(proto::PhysicsRest const& m, Inbound const& in) {
    if (!HostRole()) physobj::OnRest(m, in.world & proto::kWorldGeneration);
}
void OnMessage(proto::AiOutputs const& m, Inbound const&) {
    if (!HostRole()) aicosmetics::OnHost(m);
}
void OnMessage(proto::CarUse const& m, Inbound const& in) {
    if (HostRole() && in.peer == From(in).who().conn) mako::OnPartnerUse(m, From(in).slot);
}
void OnMessage(proto::CarUseAnswer const& m, Inbound const&) {
    if (!HostRole()) mako::OnUseAnswer(m);
}

void OnMessage(proto::Agree const& m, Inbound const& in) {
    if (HostRole() && in.peer == From(in).who().conn) agree::OnPartner(m, PlayerWorldTag(From(in).slot, in.world), static_cast<uint8_t>(From(in).slot));
}

void OnMessage(proto::AgreeState const& m, Inbound const&) {
    if (!HostRole()) agree::OnHost(m);
}

void OnMessage(proto::PlotState const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ActorDead const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::SpectateState const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void ClientOnSpectateState(proto::SpectateState const& m) {
    g.join.world.hostStory = m.active;
    if (g.join.world.hostStory) {
        Log("net join: host story mode began (its snapshots go on)");
    } else {
        g.join.world.hostStoryEndedMs = NowMs();
        Log("net join: host story mode ended");
    }
}

void OnMessage(proto::ForcedMove const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::SyncDone const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::Damage const& m, Inbound const& in) {
    ClientStamped(m, in);
}

constexpr size_t kHeldEquip = 256;
bool EquipWaits(proto::EquipEvents const& m, bool driven, uint8_t world, uint32_t pass) {
    if (!driven || world != m.kismetWorld) return false;
    if (pass < m.pass) return true;
    return pass == m.pass && !g.clientActors.count(m.id);
}

void OnMessage(proto::EquipEvents const& m, Inbound const&) {
    if (HostRole()) return;
    if (!Other().load.settled) return counters::Add("net join: the host's equipment events before our sync point dropped");
    uint8_t world = 0;
    uint32_t pass = 0;
    bool const driven = lockstep::ReplayedPass(&world, &pass);
    if (!EquipWaits(m, driven, world, pass) && g.join.heldEquip.empty()) return ClientOnEquipEvents(m);
    if (g.join.heldEquip.size() >= kHeldEquip) {
        static unsigned logged = 0;
        if (logged++ < 10) Log("net join: WARNING %zu of the host's equipment events waiting for our replay: the oldest made now", g.join.heldEquip.size());
        ClientOnEquipEvents(g.join.heldEquip.front()), g.join.heldEquip.pop_front();
    }
    g.join.heldEquip.push_back(m);
}

void OnMessage(proto::EquipAsk const& m, Inbound const& in) {
    if (!HostRole() || !DrivenBy(From(in), in.peer)) return counters::Add("net host: a partner's equipment events ask not ours to take");
    HostOnEquipAsk(From(in), m);
}

void ClientReleaseEquip() {
    uint8_t world = 0;
    uint32_t pass = 0;
    bool driven = lockstep::ReplayedPass(&world, &pass);
    while (!g.join.heldEquip.empty()) {
        proto::EquipEvents const& m = g.join.heldEquip.front();
        if (EquipWaits(m, driven, world, pass)) break;
        ClientOnEquipEvents(m);
        g.join.heldEquip.pop_front();
    }
}

struct {
    uint32_t interaction = 0;
    uint8_t type = 0;
} g_ownHack;

bool ClientNoOmniGelBox(uint8_t type) {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return false;
    APlayerController_execGetScaleFormManager_Parms gui;
    CallFunction(pc, L"GetScaleFormManager", &gui, true);
    if (!gui.ReturnValue || !gui.ReturnValue->IsA(UMassEffectGuiManager::StaticClass())) return false;
    UMassEffectGuiManager_execCreateMessageBox_Parms make;
    CallFunction(gui.ReturnValue, L"CreateMessageBox", &make, true);
    if (!make.ReturnValue) return false;
    UBioSFHandler_MessageBox_execDisplayMessageBox_Parms show;
    show.srMessage = type == 0 ? 159232 : 159238;
    show.stParams.srAText = 153007;
    CallFunction(make.ReturnValue, L"DisplayMessageBox", &show, true);
    return true;
}

void OnMessage(proto::UseOutcome const& m, Inbound const&) {
    if (HostRole()) return;
    using K = proto::UseOutcomeKind;
    Log("net join: use %u: the host's outcome: kind %u, omni-gel spent %d, experience %d", m.interaction, static_cast<unsigned>(m.kind), m.omniGel, m.xp);
    if (m.kind != K::NoOmniGel) return;
    if (g_ownHack.interaction != m.interaction) {
        Log("net join: WARNING use %u: the host's \"not enough omni-gel\" for a hack whose type we didn't keep (ours was use %u): the door's box shown",
            m.interaction, g_ownHack.interaction);
    }
    uint8_t const type = g_ownHack.interaction == m.interaction ? g_ownHack.type : 0;
    if (ClientNoOmniGelBox(type)) Log("net join: use %u: the game's own \"not enough omni-gel\" box shown (hack type %u)", m.interaction, type);
    else Log("net join: WARNING use %u: the game's own \"not enough omni-gel\" box couldn't be made here: player 2 isn't told", m.interaction);
}

void OnMessage(proto::UseResult const& m, Inbound const&) {
    ClientOnUseResult(m);
}

void OnMessage(proto::MenuStart const& m, Inbound const&) {
    mirror::OnHostMenuStart(m);
}

void OnMessage(proto::MenuInput const& m, Inbound const&) {
    mirror::OnHostMenuInput(m);
}

void OnMessage(proto::MenuCareer const& m, Inbound const&) {
    mirror::OnHostMenuCareer(m);
}

void OnMessage(proto::MenuTalents const& m, Inbound const&) {
    mirror::OnHostMenuTalents(m);
}

void OnMessage(proto::MenuPointer const& m, Inbound const&) {
    if (HostRole()) return;
    mirror::OnOtherMenuPointer(m);
}

void OnMessage(proto::MenuPartnerInput const& m, Inbound const& in) {
    if (!HostRole()) return;
    Peer& from = From(in);
    if (mirror::OnPartnerMenuInput(from.slot, m)) {
        proto::MenuPointer p;
        p.slot = static_cast<uint8_t>(from.slot), p.panel = m.panel, p.where = m.where;
        SendRelay(p, from);
    }
}

void OnMessage(proto::SaveFile const& m, Inbound const&) {
    if (host_saves::Hold(m)) return counters::Add("net join: the host's save ahead of its channel 1, held");
    ClientOnSaveFile(m);
}

void OnMessage(proto::ConvStart const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::StateCheck const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ScriptDetail const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ExistsDetail const& m, Inbound const&) {
    ClientOnExistsDetail(m);
}

void OnMessage(proto::ScriptFix const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ControlGrant const& m, Inbound const&) {
    JoinGranted(m);
}

void OnMessage(proto::ActorDestroyed const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ActorSpawned const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ActorPath const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ActorGone const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ActorRevived const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::PlaceableState const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::GameOptions const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::HostOptions const& m, Inbound const&) {
    if (HostRole() || !g.clientWelcomed) return;
    std::vector<proto::GameOption> changed;
    if (!ClientSetHostOptions(m.options, &changed))
        return Log("net join: WARNING the host's gameplay options at once: our profile isn't known; ours stay");
    Log("net join: the host's gameplay options at once: %s", changed.empty() ? "ours were the same" : OptionsText(changed).c_str());
}
void OnMessage(proto::Progression const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::CompanionReleased const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::ControlOffer const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::Copies const& m, Inbound const&) { copies::Take(m); }

void OnMessage(proto::Pass const& m, Inbound const& in) {
    if (auto& screen = g.join.hostScreen; screen.known && !screen.down && m.kismetWorld == screen.world && !std::exchange(screen.told, false))
        screen.down = true, screen.waits = false, screen.downAfter = m.header.pass - 1;
    rec::Received(m, in.packet);
    lockstep::Received(m, inbox::Handling().atMs);
}

void OnMessage(proto::WorldBegin const& m, Inbound const&) {
    lockstep::ReceivedWorldBegin(m);
}

void OnMessage(proto::WorldEnd const& m, Inbound const&) {
    lockstep::ReceivedWorldEnd(m);
}

void OnMessage(proto::PathAnswer const& m, Inbound const&) {
    rec::ReceivedPaths(m);
}

void OnMessage(proto::GameOver const& m, Inbound const& in) {
    ClientStamped(m, in);
}

void OnMessage(proto::Snapshot const& h, Inbound const& in) {
    ++g.received;
    if (g.lossPercent > 0 && static_cast<int>(g.rng() % 100) < g.lossPercent) {
        ++g.dropped;
        return;
    }
    Snapshot s;
    s.sequence = h.sequence;
    s.hostTimeMs = h.hostTimeMs;
    brake::SetHost({h.gameTime, static_cast<uint8_t>(h.kismetWorld), h.pass});
    s.kismetWorld = static_cast<uint8_t>(h.kismetWorld), s.pass = h.pass;
    s.healRemaining = h.healRemaining, s.healTotal = h.healTotal;
    s.actors.assign(h.actors.begin(), h.actors.end());
    g.delayed.push_back({in.now + g.latencyMs, std::move(s)});
}

void ClientNoteHostBodies(Snapshot const& s) {
    for (proto::ActorState const& st : s.actors) {
        if (st.physics == proto::kPhysicsUnknown) continue;
        auto it = g.clientActors.find(st.id);
        if (it == g.clientActors.end()) continue;
        ClientActor& a = it->second;
        a.hostSequence = s.sequence, a.hostKismetWorld = s.kismetWorld, a.hostPass = s.pass;
        a.hostAt = {st.baseKey, {st.place[0], st.place[1], st.place[2]}};
        a.hostPhysics = st.physics;
    }
}

void ClientReleaseDelayed(double now) {
    while (!g.delayed.empty() && g.delayed.front().releaseMs <= now) {
        Snapshot& s = g.delayed.front().snapshot;
        if (g.interp.Current(s.sequence)) {
            ClientNoteHostBodies(s);
            medigel::OnHostHealCooldown(s.healRemaining, s.healTotal);
        }
        g.interp.Push(std::move(s), now);
        g.delayed.pop_front();
    }
}

bool PlaceAsOtherHasIt(AActor* actor, FVector const& loc) {
    return riders::FarMove(actor, loc, false);
}

using Drove = riders::Put;

unsigned g_desiredSpeedLines = 0;
void ApplyDesiredSpeed(APawn* pawn, float desiredSpeed) {
    if (desiredSpeed < 0 || !pawn || !pawn->IsA(ABioPawn::StaticClass())) return;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!b || b->m_fDesiredMaxSpeed == desiredSpeed) return;
    if (g_desiredSpeedLines++ < 20)
        Log("net: %s's desired speed %.3f from the other game (ours %.3f)", PathOf(pawn).c_str(), desiredSpeed, b->m_fDesiredMaxSpeed);
    ABioPawn_execSetDesiredSpeed_Parms parms{};
    parms.fDesiredSpeed = desiredSpeed;
    parms.bForce = 1;
    CallFunction(pawn, L"SetDesiredSpeed", &parms, true);
}

Drove DrivePawn(APawn* pawn, Placement const& at, FRotator const& rot, FVector const& vel, float desiredSpeed, bool sprint) {
    Drove const drove = riders::Stand(pawn, at);
    if (drove == Drove::NotHere) return drove;
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AActor_execSetRotation_Parms*>(parms)->NewRotation = rot;
    CallSimple(pawn, L"SetRotation", parms);
    pawn->Velocity = vel;
    float speed = std::sqrt(vel.X * vel.X + vel.Y * vel.Y);
    if (speed > 10.0f) {
        float scale = pawn->AccelRate / speed;
        pawn->Acceleration = {vel.X * scale, vel.Y * scale, 0.0f};
    } else {
        pawn->Acceleration = {};
    }
    ApplyDesiredSpeed(pawn, desiredSpeed);
    animbranch::DrivenSprint(pawn, sprint);
    return drove;
}

bool InLoadingMovie(ABioPlayerController* pc) {
    if (!pc || !pc->GameModeManager || pc->GameModeManager->CurrentMode != 8) return false;
    auto& modes = pc->GameModeManager->GameModes;
    USFXGameModeBase* movie = modes.Count() > 8 ? modes.GetData()[8] : nullptr;
    return movie && movie->IsA(USFXGameModeMovie::StaticClass()) && static_cast<USFXGameModeMovie*>(movie)->bLoadingMovie;
}

uint8_t StoryModeCode() {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    uint8_t code = InVehicle(pc) ? proto::kStoryModeVehicle : 0;
    if (!pc || !pc->GameModeManager) return code;
    auto& modes = pc->GameModeManager->GameModes;
    auto active = [&](unsigned mode) {
        USFXGameModeBase* m = modes.Count() > mode ? modes.GetData()[mode] : nullptr;
        return m && m->bIsActive;
    };
    if (active(5)) code |= proto::kStoryModeConversation;
    if (active(6)) code |= proto::kStoryModeCinematic;
    if (active(8)) {
        USFXGameModeBase* movie = modes.GetData()[8];
        if (!movie->IsA(USFXGameModeMovie::StaticClass()) || !static_cast<USFXGameModeMovie*>(movie)->bLoadingMovie) code |= proto::kStoryModeMovie;
    }
    if (active(9)) code |= proto::kStoryModeGalaxy;
    return code;
}

bool LocalStoryMode() {
    return StoryModeCode() != 0;
}

EventActor DescribeEventActor(UObject* who) {
    EventActor d;
    if (who && who->IsA(APlayerController::StaticClass())) {
        d.ref = "controller:player";
        return d;
    }
    if (who && who->IsA(AController::StaticClass()) && static_cast<AController*>(who)->Pawn) {
        EventActor const pawn = DescribeEventActor(static_cast<AController*>(who)->Pawn);
        if (!pawn.Named()) return d;
        d.ref = "controller:of:" + (pawn.id ? "#" + std::to_string(pawn.id) : pawn.player ? std::string("@player") : pawn.ref);
        return d;
    }
    if (who && who->IsA(AController::StaticClass())) return d;
    if (!who || !who->IsA(AActor::StaticClass())) return d;
    d.id = HostActorId(static_cast<AActor*>(who));
    d.player = who->IsA(ASFXPawn_Player::StaticClass());
    if (!d.id && !d.player) d.ref = kismet::ActorRef(static_cast<AActor*>(who));
    return d;
}

bool LocalConversation() {
    APlayerController* pc = LocalPlayerController();
    return pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) &&
           static_cast<ABioWorldInfo*>(pc->WorldInfo)->m_oCurrentConversation;
}

void HostSendPointing() {
    proto::Pointing m;
    if (pointing::HostDue(g.convRun, HostRole() && link::ConnectedCount(link::Listening()) > 0, &m)) SendAll(m);
}

void ClientSendPointer(bool partner) {
    proto::ClientPointer m;
    if (pointing::ClientDue(partner, &m)) SendMsg(link::ToHost(), m);
}

UBioGlobalVariableTable* PlotTable() {
    APlayerController* pc = LocalPlayerController();
    auto* world = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return world ? world->m_oGlobalVariables : nullptr;
}

void HostSendPlotState() {
    UBioGlobalVariableTable* t = PlotTable();
    if (!t) return;
    proto::PlotState m;
    auto words = [](std::vector<uint32_t>& out, void const* data, unsigned count) {
        out.resize(count);
        if (count) memcpy(out.data(), data, 4ull * count);
    };
    words(m.bools, t->BoolVariables.GetData(), t->BoolVariables.Count());
    words(m.ints, t->IntVariables.GetData(), t->IntVariables.Count());
    words(m.floats, t->FloatVariables.GetData(), t->FloatVariables.Count());
    g_records.Stamp(m);
    Log("net host: plot state sent to compare (%zu bool words, %zu ints, %zu floats)", m.bools.size(), m.ints.size(), m.floats.size());
}

uint32_t* PlotWords(UBioGlobalVariableTable* t, int kind, unsigned* count) {
    switch (kind) {
        case 0: *count = t->BoolVariables.Count(); return reinterpret_cast<uint32_t*>(t->BoolVariables.GetData());
        case 1: *count = t->IntVariables.Count(); return reinterpret_cast<uint32_t*>(t->IntVariables.GetData());
        default: *count = t->FloatVariables.Count(); return reinterpret_cast<uint32_t*>(t->FloatVariables.GetData());
    }
}

namespace plothook {
bool Apply(int kind, int index, uint32_t raw, unsigned long evaluateAchievement);
}

uint32_t CurrentPlotValue(int kind, int index) {
    UBioGlobalVariableTable* t = PlotTable();
    if (!t || index < 0) return 0;
    if (kind == 0) {
        unsigned word = static_cast<unsigned>(index) / 32;
        return word < t->BoolVariables.Count() ? (static_cast<uint32_t>(t->BoolVariables.GetData()[word]) >> (index % 32)) & 1 : 0;
    }
    unsigned count;
    uint32_t* words = PlotWords(t, kind, &count);
    return static_cast<unsigned>(index) < count ? words[index] : 0;
}

std::string PlotName(int kind, int index) {
    return std::string(kind == 0 ? "bool" : kind == 1 ? "int" : "float") + " " + std::to_string(index);
}

wrap::Wrapped g_restoreProfile{L"Function SFXGame.BioGamerProfile.RestoreGamerProfilePlotManagerVariables"};
bool g_clearRestore = false;
void RestoreProfileWrapper(UObject* self, FFrame* stack, void* result) {
    bool block = !HostRole() && g.join.active && g.clientWelcomed && g_clearCurrentGame && stack && stack->Node == g_clearCurrentGame;
    g_clearRestore = block;
    g_restoreProfile.original(self, stack, result);
    g_clearRestore = false;
    if (block) Log("net join: ClearCurrentGame's restore of our account values blocked: the host's come with its world");
}

std::unordered_map<uintptr_t, unsigned> g_plotBlocked;
bool ClientOwnPlotWrite(int kind, int index, uint32_t raw) {
    if (g_clearRestore) return false;
    if (!lockstep::Driven() || lockstep::Applying()) return true;
    bool profile = rec::PlotWriteByProfile();
    record::Writer writer = rec::PlotWriter();
    if (!profile && (writer == record::Writer::Load || writer == record::Writer::KismetPlotOp || writer == record::Writer::PlotVariable)) return true;
    if (lockstep::InCallWrite(kind, index, raw, profile) == lockstep::CallWriteAnswer::GoesAhead) {
        static unsigned ours = 0;
        if (ours++ < 20)
            Log("net join: our plot write %s = 0x%x in the host's conversation transition, as its call made it: it goes ahead",
                PlotName(kind, index).c_str(), raw);
        return true;
    }
    void* frames[8];
    USHORT n = RtlCaptureStackBackTrace(2, 8, frames, nullptr);
    uintptr_t caller = 0;
    auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (USHORT i = 0; i < n && !caller; ++i) {
        auto at = reinterpret_cast<uintptr_t>(frames[i]);
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(at),
                               &module) &&
            reinterpret_cast<uintptr_t>(module) == exe)
            caller = at - exe;
    }
    unsigned count = ++g_plotBlocked[caller];
    if (count <= 3 || count % 100 == 0)
        Log("net join: our plot write %s = 0x%x %s blocked (caller 0x%llx, %u so far): the host's comes", PlotName(kind, index).c_str(), raw,
            profile ? "of the account's profile" : writer == record::Writer::OpCall ? "in a step's world code"
            : lockstep::InPass()                ? "in a pass"
            : lockstep::InUnit()                ? "in a performed conversation transition"
                                                : "outside a driven unit",
            static_cast<unsigned long long>(caller), count);
    return false;
}

bool OnPlotWrite(int kind, int index, uint32_t raw, unsigned long) {
    return HostRole() ? true : ClientOwnPlotWrite(kind, index, raw);
}

void ClientOnPlotState(proto::PlotState const& m) {
    UBioGlobalVariableTable* t = PlotTable();
    if (!t) return Log("net join: no plot table to compare the host's with");
    unsigned differ = 0, shown = 0;
    auto diff = [&](auto& array, std::vector<uint32_t> const& words, char kind) {
        unsigned n = std::min<unsigned>(static_cast<unsigned>(words.size()), array.Count());
        for (unsigned i = 0; i < n; ++i) {
            uint32_t host = words[i], ours;
            memcpy(&ours, &array.GetData()[i], 4);
            if (host == ours) continue;
            ++differ;
            if (shown >= 10) continue;
            ++shown;
            if (kind == 'b') {
                for (int b = 0; b < 32; ++b)
                    if (((host ^ ours) >> b) & 1) Log("net join:   plot bool %u: host %u, ours %u", i * 32 + b, (host >> b) & 1, (ours >> b) & 1);
            } else if (kind == 'i') {
                Log("net join:   plot int %u: host %d, ours %d", i, static_cast<int>(host), static_cast<int>(ours));
            } else {
                float h, o;
                memcpy(&h, &host, 4), memcpy(&o, &ours, 4);
                Log("net join:   plot float %u: host %g, ours %g", i, h, o);
            }
        }
    };
    diff(t->BoolVariables, m.bools, 'b');
    diff(t->IntVariables, m.ints, 'i');
    diff(t->FloatVariables, m.floats, 'f');
    Log("net join: the host's plot table at gap %u: %u words differ here (compared at the same place, not adopted)", m.at.gap, differ);
}

ABioTriggerStream** g_currentTrigger = nullptr;
bool g_applyingHostTrigger = false;
wrap::Wrapped g_doTouch{L"Function SFXGame.BioTriggerStream.DoTouch"};
wrap::Wrapped g_doUntouch{L"Function SFXGame.BioTriggerStream.DoUntouch"};
wrap::Wrapped g_retouch{L"Function SFXGame.BioTriggerStream.Retouch"};
wrap::Wrapped g_isPlayerPawn{L"Function Engine.Pawn.IsPlayerPawn"};
UFunction* g_triggerTouch = nullptr;
UFunction* g_triggerUntouch = nullptr;

ABioTriggerStream** FindCurrentTrigger() {
    auto* cdo = UObject::FindObject<UObject>(L"BioTriggerStream SFXGame.Default__BioTriggerStream");
    if (!cdo) return nullptr;
    auto const* code = (*reinterpret_cast<uint8_t* const* const*>(cdo))[0x860 / 8];
    static uint8_t const load[] = {0x48, 0x8b, 0x0d};
    static uint8_t const test[] = {0x48, 0x85, 0xc9, 0x74};
    static uint8_t const jump[] = {0x48, 0x8b, 0x01, 0x48, 0xff, 0xa0, 0x48, 0x08, 0x00, 0x00};
    if (memcmp(code, load, sizeof load) || memcmp(code + 7, test, sizeof test) || memcmp(code + 12, jump, sizeof jump))
        return nullptr;
    int32_t disp;
    memcpy(&disp, code + 3, sizeof disp);
    return reinterpret_cast<ABioTriggerStream**>(const_cast<uint8_t*>(code) + 7 + disp);
}

std::string CurrentTriggerKey() {
    ABioTriggerStream* t = g_currentTrigger ? *g_currentTrigger : nullptr;
    return t ? "trigger " + PathOf(t) + " state " + std::to_string(t->m_StoredStateIndex) : "";
}

bool ClientMirrorsTrigger() {
    return g_currentTrigger && !HostRole() && g.join.active && g.clientWelcomed && lockstep::Driven();
}

void AreasEnsure() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    UObject* level = world ? world->Outer : nullptr;
    if (level == g.areas.level && g.areas.pcGeneration == g.load.pcGeneration) return;
    g.areas.level = level, g.areas.pcGeneration = g.load.pcGeneration;
    g.areas.volumes.clear();
    g.areas.haveShown = false;
    if (!level || !level->IsA(ULevel::StaticClass())) return;
    auto const& actors = static_cast<ULevel*>(level)->Actors;
    for (unsigned i = 0; i < actors.Count(); ++i)
        if (AActor* a = actors.GetData()[i]; a && a->IsA(ABioTriggerStream::StaticClass()))
            g.areas.volumes.push_back(static_cast<ABioTriggerStream*>(a));
    Log("net: %zu streaming area volumes in %s", g.areas.volumes.size(), PathOf(level).c_str());
}

int AreaStateIndex(ABioTriggerStream* t) {
    ABioWorldInfo* w = World();
    for (unsigned i = 0; w && i < t->StreamingStates.Count(); ++i) {
        SFXName const& name = t->StreamingStates.GetData()[i].StateName;
        for (unsigned j = 0; j < w->m_WorldStreamingStates.Count(); ++j)
            if (w->m_WorldStreamingStates.GetData()[j].Name == name && w->m_WorldStreamingStates.GetData()[j].Enabled)
                return static_cast<int>(i);
    }
    return 0;
}

FBioStreamingState const* AreaState(ABioTriggerStream* t, int index) {
    return t && index >= 0 && static_cast<unsigned>(index) < t->StreamingStates.Count() ? &t->StreamingStates.GetData()[index] : nullptr;
}

std::string AreaName(SFXName const& n) {
    char const* s = n.GetName();
    return s && _stricmp(s, "None") ? s : "";
}

std::vector<std::string> ShownAreas(ABioTriggerStream* current) {
    std::vector<std::string> out;
    FBioStreamingState const* s = AreaState(current, current ? current->m_StoredStateIndex : -1);
    if (!s) return out;
    if (std::string in = AreaName(s->InChunkName); !in.empty()) out.push_back(in);
    for (unsigned i = 0; i < s->VisibleChunkNames.Count(); ++i)
        if (std::string v = AreaName(s->VisibleChunkNames.GetData()[i]); !v.empty()) out.push_back(v);
    return out;
}

bool AreaVisible(std::string const& area) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    for (unsigned i = 0; world && i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        if (name && levelstate::Visible(levelstate::StageOf(l)) && !_strnicmp(name, area.c_str(), area.size()) && (!name[area.size()] || name[area.size()] == '_'))
            return true;
    }
    return false;
}

enum class AreaVerdict { None, Shown, Hidden };
struct AreaHit {
    AreaVerdict verdict = AreaVerdict::None;
    std::string area;
};

std::string AreaOfVolumeAt(ABioTriggerStream* v, FVector const& p) {
    UBrushComponent* c = v->BrushComponent;
    if (!c) return "";
    FBoxSphereBounds const& b = c->Bounds;
    if (std::fabs(p.X - b.Origin.X) > b.BoxExtent.X || std::fabs(p.Y - b.Origin.Y) > b.BoxExtent.Y || std::fabs(p.Z - b.Origin.Z) > b.BoxExtent.Z)
        return "";
    alignas(16) unsigned char parms[32] = {};
    auto* in = reinterpret_cast<AVolume_execEncompassesPoint_Parms*>(parms);
    in->Loc = p;
    CallSimple(v, L"EncompassesPoint", parms);
    if (!in->ReturnValue) return "";
    FBioStreamingState const* s = AreaState(v, AreaStateIndex(v));
    return s ? AreaName(s->InChunkName) : "";
}

AreaHit AreaAt(FVector const& p, std::vector<std::string> const& shown, bool visible) {
    AreaHit hit;
    for (ABioTriggerStream* v : g.areas.volumes) {
        std::string area = AreaOfVolumeAt(v, p);
        if (area.empty()) continue;
        bool isShown = std::any_of(shown.begin(), shown.end(), [&](std::string const& a) { return !_stricmp(a.c_str(), area.c_str()); }) ||
                       (visible && AreaVisible(area));
        if (isShown) return {AreaVerdict::Shown, area};
        if (hit.verdict == AreaVerdict::None) hit = {AreaVerdict::Hidden, area};
    }
    return hit;
}

std::string JoinAreas(std::vector<std::string> const& areas) {
    std::string out;
    for (std::string const& a : areas) out += (out.empty() ? "" : " ") + a;
    return out;
}

float DistanceToShepard(APawn* pawn) {
    APawn* shepard = Shepard();
    if (!pawn || !shepard) return -1;
    float dx = pawn->Location.X - shepard->Location.X, dy = pawn->Location.Y - shepard->Location.Y;
    return std::sqrt(dx * dx + dy * dy);
}

void ClientWallTick() {
    APawn* p = g.join.world.companion.Get();
    ABioTriggerStream* current = ClientMirrorsTrigger() ? *g_currentTrigger : nullptr;
    if (!g.join.world.granted || !p || !current || g.join.world.ownStory || LocalStoryMode() || !Other().load.settled) {
        g.wall.have = false;
        return;
    }
    if (Lying(p)) return;
    AreasEnsure();
    FVector now = p->Location;
    if (!g.wall.have || g.wall.epoch != g.join.epoch) {
        g.wall.have = true, g.wall.epoch = g.join.epoch, g.wall.last = riders::Now(p), g.wall.lastHidden = false, g.wall.blocking = false;
        return;
    }
    FVector rel{}, last{};
    if (!riders::In(p, g.wall.last.baseKey, &rel) || !WorldOf(g.wall.last, &last)) {
        g.wall.last = riders::Now(p), g.wall.lastHidden = false, g.wall.blocking = false;
        return;
    }
    float const rx = rel.X - g.wall.last.place.X, ry = rel.Y - g.wall.last.place.Y, rz = rel.Z - g.wall.last.place.Z;
    if (rx * rx + ry * ry + rz * rz <= kRoundingUnits * kRoundingUnits) return;
    float const jx = now.X - last.X, jy = now.Y - last.Y, jz = now.Z - last.Z;
    if (float const jump = std::sqrt(jx * jx + jy * jy + jz * jz); jump > 300 && g.wall.jumpLines < 40) {
        ++g.wall.jumpLines;
        Log("net join: wall: our companion moved %.0f units in a frame with no writer of ours (physics %u, base %s): judged as a step",
            jump, p->Physics, FullName(p->Base).c_str());
    }
    std::vector<std::string> shown = ShownAreas(current);
    AreaHit at = AreaAt(now, shown, true);
    if (at.verdict != AreaVerdict::Hidden || AreaAt(last, shown, true).verdict == AreaVerdict::Hidden) {
        g.wall.last = riders::Now(p), g.wall.lastHidden = at.verdict == AreaVerdict::Hidden, g.wall.blocking = false;
        return;
    }
    FVector to = last, vel = p->Velocity;
    FVector alongX{now.X, last.Y, now.Z}, alongY{last.X, now.Y, now.Z};
    if (AreaAt(alongX, shown, true).verdict != AreaVerdict::Hidden) to = alongX, vel.Y = 0;
    else if (AreaAt(alongY, shown, true).verdict != AreaVerdict::Hidden) to = alongY, vel.X = 0;
    else vel.X = vel.Y = 0;
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AActor_execSetLocation_Parms*>(parms)->NewLocation = to;
    CallSimple(p, L"SetLocation", parms);
    p->Velocity = vel;
    g.wall.last = riders::Now(p);
    ++g.wall.frames;
    if (!g.wall.blocking && g.wall.stops++ < 50)
        Log("net join: wall: area %s isn't shown (the host's trigger %s shows %s); our companion stays at (%.0f, %.0f, %.0f), %.0f units from Shepard",
            at.area.c_str(), PathOf(current).c_str(), JoinAreas(shown).c_str(), p->Location.X, p->Location.Y, p->Location.Z,
            DistanceToShepard(p));
    g.wall.blocking = true;
    notice::Answer(text::W(text::GameId::AreaNotLoaded), text::W(text::GameId::AreaNotLoadedLine), notice::kShortMs, {}, "info");
}

bool SetLocationTested(APawn* pawn, FVector const& at) {
    alignas(16) unsigned char parms[32] = {};
    auto* set = reinterpret_cast<AActor_execSetLocation_Parms*>(parms);
    set->NewLocation = at;
    CallSimple(pawn, L"SetLocation", parms);
    return set->ReturnValue != 0;
}

bool PlaceNextToShepard(APawn* pawn, APawn* shepard) {
    static float const kDegrees[] = {180, 135, 225, 90, 270, 0};
    float yaw = static_cast<float>(shepard->Rotation.Yaw) * (3.14159265f / 32768.0f);
    for (float d : kDegrees) {
        float r = yaw + d * (3.14159265f / 180.0f);
        if (SetLocationTested(pawn, {shepard->Location.X + 100 * std::cos(r), shepard->Location.Y + 100 * std::sin(r), shepard->Location.Z})) {
            if (movers::KeyOf(shepard->Base)) {
                AActor_execSetBase_Parms parms;
                parms.NewBase = shepard->Base;
                parms.NewFloor = {0, 0, 1};
                CallFunction(pawn, L"SetBase", &parms, true);
            }
            return true;
        }
    }
    return false;
}

void HostCatchUpCheck(Peer& p, ABioTriggerStream* current, std::vector<std::string> const& before, std::vector<std::string> const& shown);
void HostCatchUpCheck() {
    ABioTriggerStream* current = g_currentTrigger ? *g_currentTrigger : nullptr;
    AreasEnsure();
    std::vector<std::string> shown = ShownAreas(current);
    bool had = g.areas.haveShown;
    if (!current) return;
    std::vector<std::string> before = std::move(g.areas.shown);
    g.areas.shown = shown, g.areas.haveShown = true;
    if (!had) return;
    for (Peer& p : g.peers) HostCatchUpCheck(p, current, before, shown);
}

void HostCatchUpCheck(Peer& p, ABioTriggerStream* current, std::vector<std::string> const& before, std::vector<std::string> const& shown) {
    APawn* pawn = p.remote.pawn.Get();
    if (!pawn || p.remote.suspended || !p.load.settled) return;
    if (AreaAt(pawn->Location, before, false).verdict != AreaVerdict::Shown) return;
    AreaHit after = AreaAt(pawn->Location, shown, false);
    if (after.verdict != AreaVerdict::Hidden) return;
    APawn* shepard = Shepard();
    if (!shepard) return;
    float left = DistanceToShepard(pawn);
    HostEndCopyKnockdown(p, "before it is brought to Shepard (its area hidden)");
    if (PlaceNextToShepard(pawn, shepard)) {
        ++g.areas.catchUps;
        HostSendForcedMove(p, proto::MoveReason::CatchUp);
        Log("net host: area %s hidden by trigger %s (shows %s): the client's companion, %.0f units from Shepard, brought to him",
            after.area.c_str(), PathOf(current).c_str(), JoinAreas(shown).c_str(), left);
        return;
    }
    ++g.areas.catchUpFailed;
    Log("net host: WARNING area %s hidden under the client's companion (%.0f units from Shepard): no free spot next to Shepard",
        after.area.c_str(), left);
}

bool IsDisableDoorClose(USequenceOp* op, ABioDoor** door) {
    if (!op->IsA(UBioSeqAct_ChangeAPState::StaticClass())) return false;
    auto* change = static_cast<UBioSeqAct_ChangeAPState*>(op);
    USequence* close = op->ParentSequence;
    USequence* disable = close ? close->ParentSequence : nullptr;
    auto named = [](USequence* s, char const* name) { return s && s->Name.GetName() && !strcmp(s->Name.GetName(), name); };
    if (!named(close, "CloseDoor") || !named(disable, "DisableDoor")) return false;
    if (!change->oPlaceable || !change->oPlaceable->IsA(ABioDoor::StaticClass())) return false;
    *door = static_cast<ABioDoor*>(change->oPlaceable);
    return true;
}

void HostDoorLockCheck(Peer& p, USequenceOp* op) {
    ABioDoor* door = nullptr;
    if (!IsDisableDoorClose(op, &door)) return;
    APawn* pawn = p.remote.pawn.Get();
    APawn* shepard = Shepard();
    if (!pawn || !shepard || p.remote.suspended || !p.load.settled || LocalStoryMode()) return;
    float atShepard = 0, atPawn = 0;
    int const sideShepard = doorfollow::PlaneSide(door, shepard->Location, &atShepard);
    int const sidePawn = doorfollow::PlaneSide(door, pawn->Location, &atPawn);
    static unsigned lines = 0;
    if (!sideShepard || !sidePawn || sideShepard == sidePawn) {
        ++g.areas.doorLockInside;
        if (lines++ < 100)
            Log("net host: door %s disabled (%s): the client's companion on Shepard's side (%.0f and %.0f units from its plane): stays",
                PathOf(door).c_str(), PathOf(op).c_str(), atPawn, atShepard);
        return;
    }
    float const left = DistanceToShepard(pawn);
    HostEndCopyKnockdown(p, "before it is brought to Shepard (a door locked)");
    if (PlaceNextToShepard(pawn, shepard)) {
        ++g.areas.doorLocks;
        HostSendForcedMove(p, proto::MoveReason::DoorsLocked);
        Log("net host: door %s disabled (%s) with the client's companion on its other side (%.0f units from its plane, Shepard %.0f): brought to "
            "Shepard from %.0f units",
            PathOf(door).c_str(), PathOf(op).c_str(), atPawn, atShepard, left);
        return;
    }
    ++g.areas.doorLockFailed;
    Log("net host: WARNING door %s disabled with the client's companion on its other side (%.0f units from Shepard): no free spot next to Shepard",
        PathOf(door).c_str(), left);
}

bool g_testKeepAis = false;

bool EndAi(ClientActor& a) {
    if (g_testKeepAis) return false;
    AController* ai = a.ai.Get();
    a.ai = nullptr;
    if (!ai || IsPendingKill(ai)) return false;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(ai, L"Destroy", parms);
    return true;
}

bool g_testLoadFail = false;
bool g_testNoTravel = false;
bool g_testNoPawn = false;
unsigned g_testStartDelayMs = 0;
unsigned g_testStartWaitS = 0;
unsigned g_testWaitStepMs = 0;
constexpr double kStartWaitMs = 120000;
constexpr uint32_t kSignsMs = 300000;
constexpr uint32_t kArrivedSignsMs = 75000;
unsigned g_testSignsLimitS = 0;
uint32_t SignsLimitMs() { return g_testSignsLimitS ? g_testSignsLimitS * 1000 : kSignsMs; }

unsigned g_aisSeenAtCollection = 0;

void ClientEndAisOfEndedPawns() {
    if (levelstate::Collections() == g_aisSeenAtCollection) return;
    g_aisSeenAtCollection = levelstate::Collections();
    unsigned ended = 0;
    for (auto& [id, a] : g.clientActors) {
        APawn* const local = a.local.Get();
        if (!a.ai.Kept() || (local && !IsPendingKill(local))) continue;
        ended += EndAi(a) ? 1 : 0;
    }
    if (ended) Log("net join: %u AIs ended with their puppets' pawns (a level's unload)", ended);
    EndHeldAis();
}

void ReferencersLines(UObject* target, char const* what) {
    auto levelOf = [](UObject* o) -> UObject* {
        for (; o; o = o->Outer)
            if (o->IsA(ULevel::StaticClass())) return o;
        return nullptr;
    };
    UObject* const home = levelOf(target);
    UClass* const propertyClass = UProperty::StaticClass();
    UClass* const objectClass = UObject::StaticClass();
    UClass* const objectProperty = UObjectProperty::StaticClass();
    UClass* const arrayProperty = UArrayProperty::StaticClass();
    UClass* const structProperty = UStructProperty::StaticClass();
    constexpr unsigned long long kNative = 0x1000;
    auto nameOf = [](UField* f) { return std::string(f->Name.GetName() ? f->Name.GetName() : "?"); };
    unsigned found = 0, objects = 0;
    std::function<bool(UStruct*, BYTE*, int, std::string&)> holds = [&](UStruct* s, BYTE* base, int depth, std::string& where) {
        for (UStruct* c = s; c && c != objectClass; c = static_cast<UStruct*>(c->SuperField))
            for (UField* f = c->Children; f; f = f->Next) {
                if (!f->IsA(propertyClass)) continue;
                auto* const p = static_cast<UProperty*>(f);
                if (p->PropertyFlags & kNative) continue;
                BYTE* const at = base + p->Offset;
                for (int i = 0; i < p->ArrayDim; ++i) {
                    BYTE* const v = at + i * p->ElementSize;
                    if (p->IsA(objectProperty) && *reinterpret_cast<UObject**>(v) == target) return where = nameOf(p), true;
                    if (p->IsA(arrayProperty)) {
                        UProperty* const inner = static_cast<UArrayProperty*>(p)->Inner;
                        auto const* const a = reinterpret_cast<TArray<BYTE> const*>(v);
                        if (inner && inner->IsA(objectProperty))
                            for (unsigned k = 0; k < a->Count(); ++k)
                                if (reinterpret_cast<UObject* const*>(a->GetData())[k] == target) return where = nameOf(p) + "[" + std::to_string(k) + "]", true;
                    }
                    if (depth == 0 && p->IsA(structProperty) && static_cast<UStructProperty*>(p)->Struct && holds(static_cast<UStructProperty*>(p)->Struct, v, 1, where))
                        return where = nameOf(p) + "." + where, true;
                }
            }
        return false;
    };
    auto& table = *UObject::GObjObjects;
    for (unsigned i = 0; i < table.Count() && found < 12; ++i) {
        UObject* const o = table.GetData()[i];
        if (!o || o == target || !o->Class || levelOf(o) == home) continue;
        ++objects;
        std::string where;
        if (!holds(o->Class, reinterpret_cast<BYTE*>(o), 0, where)) continue;
        ++found;
        Log("net levels:     %s is referenced by %s (its %s)", what, FullName(o).c_str(), where.c_str());
    }
    Log("net levels:     %s: %u referencers outside its level found (of %u objects outside it; native fields not read)", what, found, objects);
}

void LevelStateLines(ULevelStreaming* l, char const* why, bool scan = false) {
    levelstate::Line(l, why);
    if (HostRole()) return;
    char const* package = l->PackageName.GetName();
    size_t const length = package ? strlen(package) : 0;
    for (auto& [id, a] : g.clientActors) {
        if (!length || _strnicmp(a.path.c_str(), package, length) || a.path[length] != '.') continue;
        AController* const ai = a.ai.Get();
        bool const bio = ai && ai->IsA(ABioAiController::StaticClass());
        std::string state = "-", data = "-", latent = "-";
        int latentCount = -1;
        if (ai) {
            UObject_execGetStateName_Parms parms;
            CallFunction(ai, L"GetStateName", &parms, true);
            state = parms.ReturnValue.GetName() ? parms.ReturnValue.GetName() : "?";
            latentCount = ai->LatentActions.Count();
            if (latentCount > 0 && ai->LatentActions.GetData()[0]) latent = FullName(ai->LatentActions.GetData()[0]);
        }
        if (bio) {
            if (UObject* cache = static_cast<ABioAiController*>(ai)->m_oSeqDataCache) data = FullName(cache);
        }
        Log("net levels:   puppet id %u %s: a puppet %d, gone %d, pawn live %d; AI %s live %d, state %s, its data %s, latent actions %d, the first %s", id, a.path.c_str(), a.puppet ? 1 : 0,
            a.goneHidden ? 1 : 0, a.local.Get() ? 1 : 0, ai ? FullName(ai).c_str() : "-", ai ? 1 : 0, state.c_str(), data.c_str(), latentCount, latent.c_str());
        static unsigned scans = 0;
        if (scan && a.goneHidden && a.local.Get() && scans < 3) ++scans, ReferencersLines(a.local.Get(), a.path.c_str());
    }
}

void LevelStateTick(double now) {
    auto& w = g.levelWatch;
    bool const live = WorldLive(), starting = g.load.startPending && !g.load.clearing;
    if (!live && !starting) return;
    bool const owed = live && w.statesOwed;
    if (live) w.statesOwed = false, ClientEndAisOfEndedPawns();
    for (auto& [l, level] : w.levels) {
        bool const askedNotIn = (level.bits & 1) && !(level.bits & 4);
        bool const waited = askedNotIn || ((level.bits & 2) && !(level.bits & 8));
        if (!live) {
        } else if (owed && waited) {
            LevelStateLines(l, "the stall's WARNING");
        } else if (askedNotIn && level.askedLoadMs && !level.stateLogged && now - level.askedLoadMs > 2000) {
            level.stateLogged = true;
            LevelStateLines(l, "asked to load for over 2 s", true);
        } else if (askedNotIn && !w.stateControlled && levelstate::LoadInFlight(l)) {
            w.stateControlled = true;
            LevelStateLines(l, "the world's control: a load in flight");
        }
        bool const notIn = ((level.bits & 3) && !(level.bits & 4)) || ((level.bits & 2) && !(level.bits & 8));
        level.nothingBrings = notIn && levelstate::NeverComes(l, level.collectCallsAtAsk);
        if (!level.nothingBrings) continue;
        char const* name = l->PackageName.GetName() ? l->PackageName.GetName() : "?";
        if (!level.nothingLogged) {
            level.nothingLogged = true;
            LevelStateLines(l, live ? "nothing brings it" : "nothing brings it, before our start point");
            if (HostRole() && live) Log("net levels: WARNING level %s: nothing here brings it, and the host has no ladder", name);
        }
        if (!HostRole()) ladder::Diverged(("level " + std::string(name) + ": nothing here brings it").c_str());
        else if (!live) HostLoadFailed("a level of our new world that nothing here brings");
    }
}

bool LevelNothingBringsHere() {
    for (auto const& [l, level] : g.levelWatch.levels)
        if (level.nothingBrings) return true;
    return false;
}

struct MoverNotes {
    std::unordered_map<uint32_t, AActor*> lastBase;
    riderrule::Absences absences;
    std::unordered_set<uint32_t> heldLogged, loudLogged;
    unsigned loudLines = 0;
    unsigned lines = 0;
} g_movers;

void MoversAddLevel(UObject* level, ULevelStreaming* streaming) {
    movers::AddLevel(level, streaming, [](uint32_t key) { g_movers.absences.Came(key); });
}

bool OurKismetPosition(SampleOf* at) {
    if (HostRole()) {
        uint32_t world = 0;
        bool inPass = false;
        if (!rec::Position(&world, &at->pass, &inPass)) return false;
        at->kismetWorld = static_cast<uint8_t>(world);
        return true;
    }
    return lockstep::ReplayedPass(&at->kismetWorld, &at->pass);
}

void MoversRemoveLevel(void const* streaming) {
    SampleOf now;
    bool const known = OurKismetPosition(&now);
    movers::RemoveLevel(streaming, [&](uint32_t key) {
        if (known) g_movers.absences.Left(key, {now.kismetWorld, now.pass});
    });
}

void MoverNameLine(uint32_t id, APawn* pawn) {
    AActor* const base = pawn ? pawn->Base : nullptr;
    AActor*& last = g_movers.lastBase[id];
    if (last == base) return;
    last = base;
    if (!base || base->bStatic || g_movers.lines >= 200) return;
    ++g_movers.lines;
    movers::Index const& index = movers::All();
    auto const known = index.keyOf.find(base);
    auto const entry = known != index.keyOf.end() ? index.byKey.find(known->second) : index.byKey.end();
    if (entry != index.byKey.end() && entry->second.actor.Is(base)) Log("net movers: id %u stands on %s: named %08x", id, PathOf(base).c_str(), known->second);
    else Log("net movers: id %u stands on %s, a movable base not named: it would go as a world place", id, FullName(base).c_str());
}

void FillPlace(APawn* pawn, float place[3], uint32_t* baseKey) {
    Placement const at = riders::Now(pawn);
    place[0] = at.place.X, place[1] = at.place.Y, place[2] = at.place.Z;
    *baseKey = at.baseKey;
}

bool LevelInFlightHere() {
    for (auto const& [l, level] : g.levelWatch.levels)
        if (((level.bits & 3) && !(level.bits & 4)) || ((level.bits & 2) && !(level.bits & 8))) return true;
    return false;
}

void MoverAbsent(APawn* pawn, uint32_t key, SampleOf const& of, uint32_t id, char const* who) {
    riders::StepOff(pawn, key);
    SampleOf our;
    bool const known = OurKismetPosition(&our);
    char const* const hold = g_movers.absences.Awaited(key, {of.kismetWorld, of.pass}, {known, {our.kismetWorld, our.pass}, !HostRole(), LevelInFlightHere()});
    if (hold) {
        if (g_movers.heldLogged.insert(key).second)
            Log("net movers: %s id %u: its sample names mover %08x, not here: held (%s)", who, id, key, hold);
        return;
    }
    if (HostRole()) {
        if (g_movers.loudLogged.insert(key).second && g_movers.loudLines++ < 20)
            Log("net movers: WARNING %s id %u: its sample names mover %08x, which isn't here and nothing brings: it stands where it is", who, id, key);
        return;
    }
    ladder::Diverged("the host's sample names a mover that isn't here, and nothing brings it");
}

void RecordDrivenBase(uint32_t id, APawn* pawn, uint32_t sampledKey) {
    if (g_testNoBase && id == g_testNoBase && pawn->Base) {
        AActor_execSetBase_Parms parms;
        parms.NewBase = nullptr;
        parms.NewFloor = {0, 0, 1};
        CallFunction(pawn, L"SetBase", &parms, true);
    }
    g.join.world.driveBases[id] = {sampledKey, movers::KeyOf(pawn->Base)};
}
void DropDrivenBase(uint32_t id) { g.join.world.driveBases.erase(id); }

uint16_t ClientPlacementDiffers(proto::StateCheck const& msg) {
    bool differ = false;
    unsigned& lines = g.join.world.placementLines;
    movers::Compare(msg.movers, [&](movers::Difference const& d) {
        if (d.what == movers::Difference::What::OnlyHosts || d.what == movers::Difference::What::OnlyHere) return;
        differ = true;
        if (lines++ < 20) Log("net join:   placement: %s", movers::Text(d).c_str());
    });
    for (auto const& [id, bases] : g.join.world.driveBases)
        if (bases.first != bases.second) {
            differ = true;
            if (lines++ < 20)
                Log("net join:   placement: id %u stands on %08x here after its drive, on %08x in the host's state that drive applied", id,
                    bases.second, bases.first);
        }
    for (proto::CheckCompanion const& c : msg.companions) {
        if (c.slot != OwnSlot() || !c.baseSnapshot) continue;
        SentWeapon const& w = g_sentWeapon[c.baseSnapshot % kSentWeapons];
        if (w.sequence == c.baseSnapshot && w.baseKey != c.base) {
            differ = true;
            if (lines++ < 20)
                Log("net join:   placement: the host's copy of our companion stands on %08x after its drive, on %08x in our snapshot %u it applied",
                    c.base, w.baseKey, c.baseSnapshot);
        }
    }
    return differ ? proto::kPartPlacement : 0;
}

void LevelWatchTick() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return;
    auto const& streaming = world->StreamingLevels;
    auto& w = g.levelWatch;
    double now = NowMs();
    bool fresh = !w.world.Is(world) || g.load.pcGeneration != w.pcGeneration;
    if (fresh) {
        w.world = world, w.pcGeneration = g.load.pcGeneration;
        w.levels.clear(), w.order.clear();
        w.stateControlled = false, w.statesOwed = false;
        movers::NewWorld(), g_movers.lastBase.clear(), g_movers.absences.NewWorld();
        g_movers.heldLogged.clear(), g_movers.loudLogged.clear(), g_movers.loudLines = 0;
        g_movers.lines = 0;
        MoversAddLevel(world->Outer, nullptr);
        physobj::NewWorld();
        physobj::AddLevel(world->Outer, nullptr);
        doorfollow::NewWorld();
        ownsteps::NewWorld();
    }
    std::string asked, done;
    auto add = [](std::string& list, char const* what, char const* name, double sinceMs) {
        char item[160];
        if (sinceMs >= 0) snprintf(item, sizeof item, "%s %s (%.0f ms)", what, name, sinceMs);
        else snprintf(item, sizeof item, "%s %s", what, name);
        list += (list.empty() ? "" : ", ") + std::string(item);
    };
    auto nameOf = [](SFXName const& package) {
        char const* name = package.GetName() ? package.GetName() : "?";
        return _strnicmp(name, "BIOA_", 5) ? name : name + 5;
    };
    for (auto& [object, level] : w.levels) level.seen = false;
    bool cameOrWent = false;
    unsigned places = 0, moved = 0;
    for (unsigned i = 0; i < streaming.Count(); ++i) {
        ULevelStreaming* l = streaming.GetData()[i];
        if (!l) continue;
        if (places < w.order.size()) moved += w.order[places] != l, w.order[places] = l;
        else w.order.push_back(l);
        ++places;
        uint8_t bits = (l->bShouldBeLoaded ? 1 : 0) | (l->bShouldBeVisible ? 2 : 0) | (l->LoadedLevel ? 4 : 0) | (l->bIsVisible ? 8 : 0);
        auto [it, added] = w.levels.try_emplace(l);
        auto& level = it->second;
        if (!added && level.seen) continue;
        if (!added && (!level.self.Is(l) || !(level.package == l->PackageName))) {
            add(done, "gone", nameOf(level.package), -1);
            added = cameOrWent = true;
            MoversRemoveLevel(l);
            physobj::RemoveLevel(l);
        }
        if (added) {
            level = {l, l->PackageName, bits, 0, 0, true};
            level.collectCallsAtAsk = collect::Calls();
            if (bits & 8) MoversAddLevel(l->LoadedLevel, l), physobj::AddLevel(l->LoadedLevel, l);
            if (!fresh) add(done, "new", nameOf(l->PackageName), -1), cameOrWent = true;
            continue;
        }
        level.seen = true;
        uint8_t was = level.bits;
        level.bits = bits;
        if (bits == was) continue;
        char const* name = nameOf(l->PackageName);
        if ((bits & 1) && !(was & 1)) level.askedLoadMs = now, level.stateLogged = false, add(asked, "load", name, -1);
        if ((bits & 3) && !(was & 3)) level.collectCallsAtAsk = collect::Calls(), level.nothingLogged = false;
        if ((bits & 2) && !(was & 2)) level.askedShowMs = now, add(asked, "show", name, -1);
        if (!(bits & 2) && (was & 2)) add(asked, "hide", name, -1);
        if (!(bits & 1) && (was & 1)) add(asked, "unload", name, -1);
        if ((bits & 4) && !(was & 4)) add(done, "loaded", name, level.askedLoadMs ? now - level.askedLoadMs : -1);
        if ((bits & 8) && !(was & 8)) add(done, "shown", name, level.askedShowMs ? now - level.askedShowMs : -1), MoversAddLevel(l->LoadedLevel, l), physobj::AddLevel(l->LoadedLevel, l);
        if (!(bits & 8) && (was & 8)) add(done, "hidden", name, -1), MoversRemoveLevel(l), physobj::RemoveLevel(l);
        if (!(bits & 4) && (was & 4)) add(done, "unloaded", name, -1);
    }
    if (places != w.order.size()) w.order.resize(places), cameOrWent = true;
    for (auto it = w.levels.begin(); it != w.levels.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        add(done, "gone", nameOf(it->second.package), -1);
        MoversRemoveLevel(it->first);
        physobj::RemoveLevel(it->first);
        it = w.levels.erase(it), cameOrWent = true;
    }
    if (fresh) return Log("net levels: watching %u streaming levels", streaming.Count());
    LevelStateTick(now);
    if (moved && !cameOrWent) Log("net levels: the list's order changed (%u of %u places), the same levels", moved, places);
    if (asked.empty() && done.empty()) return;
    char tail[128] = "";
    if (HostRole()) {
        size_t at = 0;
        for (Peer const& p : g.peers)
            if (float const apart = DistanceToShepard(p.remote.pawn.Get()); apart >= 0 && at < sizeof tail)
                at += static_cast<size_t>(std::max(0, snprintf(tail + at, sizeof tail - at, " [slot %d's companion %.0f units from Shepard]", p.slot, apart)));
    } else if (float const apart = DistanceToShepard(g.join.world.companion.Get()); apart >= 0) {
        snprintf(tail, sizeof tail, " [companion %.0f units from Shepard]", apart);
    }
    if (!asked.empty()) Log("net levels: asked: %s%s", asked.c_str(), tail);
    if (!done.empty()) Log("net levels: %s%s", done.c_str(), tail);
}

struct HeldRequests {
    std::vector<std::pair<ObjRef<ULevelStreaming>, uint8_t>> levels;
    bool on = false;
};
HeldRequests HoldRequests(bool hold) {
    HeldRequests h;
    APlayerController* pc = hold ? LocalPlayerController() : nullptr;
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return h;
    h.on = true;
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = world->StreamingLevels.GetData()[i])
            h.levels.push_back({l, static_cast<uint8_t>((l->bShouldBeLoaded ? 1 : 0) | (l->bShouldBeVisible ? 2 : 0))});
    return h;
}
void RestoreRequests(HeldRequests const& h, UObject* trigger, char const* call) {
    if (!h.on) return;
    unsigned taken = 0;
    std::string names;
    for (auto const& [ref, bits] : h.levels) {
        ULevelStreaming* l = ref.Get();
        if (!l) continue;
        bool load = bits & 1, show = bits & 2;
        if (!!l->bShouldBeLoaded == load && !!l->bShouldBeVisible == show) continue;
        l->bShouldBeLoaded = load, l->bShouldBeVisible = show;
        ++taken;
        if (char const* name = l->PackageName.GetName(); name && names.size() < 200) names += std::string(names.empty() ? "" : ", ") + name;
    }
    static unsigned lines = 0;
    if (taken && lines++ < 40)
        Log("net join: our %s of %s asked %u levels otherwise: taken back, the host's Levels items decide (%s)", call, PathOf(trigger).c_str(), taken,
            names.c_str());
}
bool HoldsTriggerRequests(bool prefetch) {
    return !HostRole() && !prefetch && ClientMirrorsTrigger();
}

void TriggerWrapper(wrap::Wrapped& w, UObject* self, FFrame* stack, void* result) {
    w.original(self, stack, result);
    if (HostRole()) HostCatchUpCheck();
}
void DoTouchWrapper(UObject* self, FFrame* stack, void* result) {
    bool prefetch = !HostRole() && lockstep::PrefetchActive() && !lockstep::InUnit() && !g_applyingHostTrigger;
    rec::TouchRequests const before = rec::RequestsBeforeTouch();
    HeldRequests const held = HoldRequests(HoldsTriggerRequests(prefetch));
    TriggerWrapper(g_doTouch, self, stack, result);
    RestoreRequests(held, self, "DoTouch");
    rec::TouchMadeRequests(before);
    if (HostRole()) rec::OnHostTrigger();
    if (!prefetch) return;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return;
    unsigned loads = 0, shows = 0;
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        if (!l || !l->bShouldBeLoaded) continue;
        ++loads;
        levelstate::Stage const stage = levelstate::StageOf(l);
        if (char const* name = l->PackageName.GetName(); name && !levelstate::Visible(stage)) lockstep::NotePrefetched(name);
        if (stage == levelstate::Stage::ShowAsked) l->bShouldBeVisible = false, ++shows;
    }
    if (g_currentTrigger) *g_currentTrigger = nullptr;
    Log("net join: prefetch: our own trigger %s asked during our load: %u levels to load, %u shows taken back (world time %.3f)",
        PathOf(self).c_str(), loads, shows, world->TimeSeconds);
}
void DoUntouchWrapper(UObject* self, FFrame* stack, void* result) {
    rec::TouchRequests const before = rec::RequestsBeforeTouch();
    HeldRequests const held = HoldRequests(HoldsTriggerRequests(false));
    TriggerWrapper(g_doUntouch, self, stack, result);
    RestoreRequests(held, self, "DoUntouch");
    rec::TouchMadeRequests(before);
    if (HostRole()) rec::OnHostTrigger();
}
void RetouchWrapper(UObject* self, FFrame* stack, void* result) {
    rec::TouchRequests const before = rec::RequestsBeforeTouch();
    HeldRequests const held = HoldRequests(HoldsTriggerRequests(false));
    TriggerWrapper(g_retouch, self, stack, result);
    RestoreRequests(held, self, "Retouch");
    rec::TouchMadeRequests(before);
    ABioTriggerStream* trigger = CurrentStreamTrigger();
    rec::OnRetouched(trigger, trigger ? trigger->m_StoredStateIndex : -1);
}

wrap::Wrapped g_spawnActorFromType{L"Function SFXGame.BioActorBehavior.SpawnActorFromType"};
struct NativeSpawners {
    bool looked = false;
    mecoop::ObjRef<UFunction> beacon, barrier;
    unsigned keyed = 0;
} g_nativeSpawners;

NativeSpawners& LookUpNativeSpawners() {
    NativeSpawners& n = g_nativeSpawners;
    if (n.beacon.Get() && n.barrier.Get()) return n;
    n.beacon = static_cast<UFunction*>(EngineFindObject("SFXGameContent_Powers.BioPowerScriptDesign.SpawnBeacon"));
    n.barrier = static_cast<UFunction*>(EngineFindObject("SFXGameContent_Powers.BioPowerScriptDesign.SpawnBarrier"));
    if ((!n.beacon.Get() || !n.barrier.Get()) && !n.looked) Log("net: the powers' SpawnBeacon or SpawnBarrier not loaded yet (looked up again at their next use)");
    n.looked = true;
    return n;
}

proto::NativeSpawner NativeSpawnerOf(FFrame* stack) {
    NativeSpawners const& n = LookUpNativeSpawners();
    UObject* const node = stack ? stack->Node : nullptr;
    return node && n.beacon.Is(node) ? proto::NativeSpawner::Beacon : node && n.barrier.Is(node) ? proto::NativeSpawner::Barrier
                                                                                                  : proto::NativeSpawner{};
}

UBioActorType* ActorTypeOf(AActor* a) {
    UBioActorBehavior* b = nullptr;
    if (a->IsA(ABioPawn::StaticClass())) b = static_cast<ABioPawn*>(a)->m_oBehavior;
    else if (a->IsA(ABioArtPlaceable::StaticClass())) b = static_cast<ABioArtPlaceable*>(a)->m_oBehavior;
    return b ? b->m_oActorType : nullptr;
}

proto::ActorSpawned StampNativeSpawn(AActor* spawned, proto::NativeSpawner by, uint32_t n, UBioActorType* type) {
    proto::ActorSpawned m;
    m.n = n, m.by = by, m.type = PathOf(type);
    m.location[0] = spawned->Location.X, m.location[1] = spawned->Location.Y, m.location[2] = spawned->Location.Z;
    m.rotation[0] = spawned->Rotation.Pitch, m.rotation[1] = spawned->Rotation.Yaw, m.rotation[2] = spawned->Rotation.Roll;
    AActor* owner = spawned->Owner;
    if (owner && owner->IsA(AController::StaticClass()) && static_cast<AController*>(owner)->Pawn == spawned) owner = nullptr;
    if (owner && owner->IsA(APawn::StaticClass()))
        if (uint32_t const id = HostActorId(owner)) m.owner = {proto::RefKind::Actor, id, ""};
    if (owner && m.owner.kind == proto::RefKind::None) m.owner = {proto::RefKind::Level, 0, kismet::ActorRef(owner)};
    std::string const path = PathOf(spawned);
    m.level = path.substr(0, path.find('.'));
    g_records.Stamp(m, true);
    ++g_nativeSpawners.keyed;
    return m;
}

std::vector<std::pair<ULevel*, unsigned>> LevelActorCounts() {
    std::vector<std::pair<ULevel*, unsigned>> counts;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return counts;
    auto add = [&](UObject* l) {
        if (l && l->IsA(ULevel::StaticClass())) counts.emplace_back(static_cast<ULevel*>(l), static_cast<ULevel*>(l)->Actors.Count());
    };
    add(world->Outer);
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = world->StreamingLevels.GetData()[i]) add(l->LoadedLevel);
    return counts;
}

void SpawnActorFromTypeWrapper(UObject* self, FFrame* stack, void* result) {
    proto::NativeSpawner const by = HostRole() && !g.load.inMapLoad ? NativeSpawnerOf(stack) : proto::NativeSpawner{};
    if (by != proto::NativeSpawner{}) {
        NativeSpawnInFlight spawn;
        spawn.by = by, spawn.counts = LevelActorCounts();
        g_nativeInFlight.push_back(std::move(spawn));
    }
    g_spawnActorFromType.original(self, stack, result);
    NativeSpawnInFlight inFlight;
    if (by != proto::NativeSpawner{}) inFlight = std::move(g_nativeInFlight.back()), g_nativeInFlight.pop_back();
    AActor* const spawned = result ? *static_cast<AActor**>(result) : nullptr;
    if (!spawned && inFlight.keyed.Kept()) {
        AActor* const kept = inFlight.keyed.Held();
        Log("net host: WARNING the native spawn keyed inside its call (n %u, %s) came back None (its Destroyed event came: %d)", inFlight.n,
            kept ? PathOf(kept).c_str() : "collected", kept && HostDestroyedNow(kept) ? 1 : 0);
        return ladder::HostDiverged("a native spawn keyed inside its call came back None");
    }
    if (!HostRole() || !spawned || g.load.inMapLoad) return;
    UBioActorType* const type = by != proto::NativeSpawner{} ? ActorTypeOf(spawned) : nullptr;
    if (type) {
        bool const inside = inFlight.keyed.Kept();
        if (inside && !inFlight.keyed.Is(spawned)) {
            Log("net host: WARNING the native spawn keyed inside its call (n %u) isn't its result %s", inFlight.n, PathOf(spawned).c_str());
            ladder::HostDiverged("a native spawn keyed inside its call isn't its result");
        }
        uint32_t const n = inside ? inFlight.n : rec::NoteNativeSpawn(spawned);
        proto::ActorSpawned const m = inside ? inFlight.stamped : StampNativeSpawn(spawned, by, n, type);
        if (g.nativeSpawnLines++ < 20)
            Log("net host: %s spawned %s (%s, n %u) at (%.0f, %.0f, %.0f) in %s, owner %s, life span %.1f: the client's copy under its key%s",
                by == proto::NativeSpawner::Beacon ? "a beacon cast" : "a barrier cast", PathOf(spawned).c_str(), PathOf(type).c_str(), n,
                m.location[0], m.location[1], m.location[2], PathOf(spawned->Outer).c_str(),
                m.owner.kind == proto::RefKind::None ? "None" : m.owner.kind == proto::RefKind::Actor ? ("id " + std::to_string(m.owner.id)).c_str() : m.owner.path.c_str(),
                spawned->LifeSpan, inside ? " (keyed and stamped at its first naming inside the call)" : "");
    }
    if (!HostTableLive() || !spawned->IsA(APawn::StaticClass())) return;
    TableWrite writing;
    auto* pawn = static_cast<APawn*>(spawned);
    if (HostActor* known = HostEntryOf(pawn)) {
        if (type) {
            Log("net host: WARNING id %u (%s) got its entry inside its keyed native spawn", known->id, known->path.c_str());
            ladder::HostDiverged("a keyed native spawn got its table entry inside its call");
        }
        return;
    }
    if (HostWantsLevelPawn(pawn, World()))
        HostAddEntry(pawn, proto::ActorKind::LevelActor, 0, type ? "a power's native spawn (keyed)" : "a native typed spawn (unkeyed)");
}

void IsPlayerPawnWrapper(UObject* self, FFrame* stack, void* result) {
    g_isPlayerPawn.original(self, stack, result);
    if (result && stack && (stack->Node == g_triggerTouch || stack->Node == g_triggerUntouch) && ClientMirrorsTrigger() && !lockstep::PrefetchActive())
        *static_cast<uint32_t*>(result) = 0;
}

SFXName g_takeDamageName;
bool g_takeDamageNamed = false;
bool IsTakeDamage(UStruct* node) {
    return node && g_takeDamageNamed && node->Name == g_takeDamageName && node->IsA(UFunction::StaticClass());
}
struct Combat {
    unsigned hitsSent = 0, ownNotRun = 0, hitsApplied = 0, hitsDropped = 0, hitsUnresolved = 0, logged = 0;
    std::unordered_set<std::string> gone;
    unsigned fireSent = 0, fireApplied = 0, companionShotsZeroed = 0;
    struct FireCounts {
        unsigned sent = 0, applied = 0, overheated = 0, noInstigator = 0, notSynced = 0, noWorld = 0, notLive = 0, noPlace = 0, notTaken = 0,
                 noCopy = 0, emptyPlace = 0, relayed = 0;
        unsigned stateWritten = 0, refusedOwnOverheat = 0, heatDrift = 0, hasFiredDiffer = 0;
        float heatDriftMax = 0;
    } fire;
    bool fireOutDropped = false;
    unsigned hitsNoPlace = 0, hitsWeaponNoPlace = 0;
    std::map<uint32_t, unsigned> fireLinesById;
    bool applyingFire = false;
    bool applyingHit = false;
    std::map<AActor*, bool> fireSentState;
    std::set<std::string> damageTypesMissed;
    std::map<std::string, ObjRef<AActor>> targets;

    unsigned damageNoted = 0, damageSent = 0, damageUnplaced = 0, damageLogged = 0;
    unsigned damageReplayed = 0, damageDropped = 0, replayGuarded = 0, replayKills = 0, refMisses = 0;
    struct PendingDamage {
        ObjRef<AActor> target;
        bool pawn;
        bool car;
        float health, shield;
        proto::Damage msg;
        UObject* item = nullptr;
        uint64_t serial = 0;
        bool eventsMade = false;
    };
    std::vector<PendingDamage> pendingDamage;
    uint64_t damageSerial = 0;
    struct ImpactNote {
        AActor* target = nullptr;
        UObject* item = nullptr;
    } zeroedImpact;
    struct ImpactAnswer {
        UObject* target = nullptr;
        bool run = false;
    } itemImpact;
    struct EquipNote {
        bool open = false, run = false, send = false;
        APawn* pawn = nullptr;
        std::string path;
        bool squad = false;
        uint32_t id = 0;
        uint8_t slot = 0, oldPlace = proto::kNoWeaponPlace, newPlace = proto::kNoWeaponPlace;
        bool active = false;
        uint32_t world = 0, pass = 0;
    } equip;
    bool testNoEquipReplay = false;
    AActor* replayTarget = nullptr;
    bool replayKnocked = false;
    UObject* replayGuard = nullptr;
    unsigned hitsRecorded = 0, hitsTakenInUnit = 0, hitsAppliedLate = 0, unitDeaths = 0, unitHitsNone = 0;
    struct DeathChoice {
        UObject* behavior;
        bool animation;
    };
    std::vector<DeathChoice> deathChoices;
    unsigned deathChoicesTaken = 0;
    bool unitGuard = false;
    bool applyingLateHit = false;
    bool tellingUnitDeaths = false;
    FFrame* notRunFrame = nullptr;
    UObject* notRunSelf = nullptr;
    bool killingLocally = false;
    int replayingHit = 0;
    struct UnitHit {
        ObjRef<ABioPawn> pawn;
        AController* instigator;
        bool wasDead;
    };
    std::vector<UnitHit> unitHits;
    std::map<std::string, ObjRef<>> objects;
    std::map<std::string, uintptr_t> objectMisses;
} g_combat;

void ClientSendHit(AActor* target, AActor_eventTakeDamage_Parms const& p, int place) {
    ActorName const name = NameActor(target);
    uint32_t const id = name.id;
    std::string const& path = name.ref;
    std::string type = p.DamageType ? PathOf(p.DamageType) : "";
    char const* boneName = p.HitInfo.BoneName.GetName();
    std::string bone = boneName && strcmp(boneName, "None") ? boneName : "";
    proto::Hit m;
    m.targetId = id;
    m.damage = p.DamageAmount;
    m.hitLocation[0] = p.HitLocation.X, m.hitLocation[1] = p.HitLocation.Y, m.hitLocation[2] = p.HitLocation.Z;
    m.momentum[0] = p.Momentum.X, m.momentum[1] = p.Momentum.Y, m.momentum[2] = p.Momentum.Z;
    m.target = path, m.damageType = type, m.bone = bone;
    UObject* const weaponOfDamage = p.pDamage ? p.pDamage->Outer : nullptr;
    m.place = place >= 0 ? static_cast<uint8_t>(place) : proto::kNoWeaponPlace;
    if (place < 0 && weaponOfDamage && weaponOfDamage->IsA(ABioWeapon::StaticClass()) && g_combat.hitsWeaponNoPlace++ < 5)
        Log("net join: WARNING a hit by %s, a weapon at none of our companion's places: sent without its place", FullName(weaponOfDamage).c_str());
    SendMsg(link::ToHost(), m);
    ++g_combat.hitsSent;
    counters::Add("net join: hit", "", "%.1f", p.DamageAmount);
    if (g_combat.logged++ < 12)
        Log("net join: hit %s (id %u) for %.1f, type %s, bone %s, causer %s, pDamage %s", PathOf(target).c_str(), id, p.DamageAmount,
            type.c_str(), bone.empty() ? "-" : bone.c_str(), FullName(p.DamageCauser).c_str(), FullName(p.pDamage).c_str());
}

UFunction* g_fireOn = nullptr;
UFunction* g_fireOff = nullptr;

void SendFireState(link::Conn peer, uint32_t id, uint8_t place, bool firing, AActor* weapon) {
    proto::FireState m{id, place, firing, {}};
    ReadWeaponHeat(weapon, m.weapon);
    if (auto it = g.shotsOut.find(id); firing && it != g.shotsOut.end() && it->second.weapon == weapon) m.shot = it->second.shot;
    if (firing) m.burst = g.fireBursts[id] + 1;
    if (HostRole() && !peer) SendAll(m);
    else SendMsg(peer, m);
    ++g_combat.fireSent;
    if (g_combat.fireOutDropped) return;
    if (firing) g.fireBursts[id] = m.burst;
    shots::FireEdge(weapon, id, m.burst, firing);
}

void NoteOwnShot(uint32_t id, AActor* weapon, proto::ShotAim const* shot) {
    if (!id) return;
    if (!shot || !weapon) return void(g.shotsOut.erase(id));
    g.shotsOut[id] = {weapon, *shot};
}

void SendShotAims(link::Conn peer, std::vector<proto::ActorState> const& states) {
    proto::ShotAims m;
    for (proto::ActorState const& s : states) {
        auto const own = g.shotsOut.find(s.id);
        if (own == g.shotsOut.end()) continue;
        auto const sent = g_combat.fireSentState.find(own->second.weapon);
        if (sent != g_combat.fireSentState.end() && sent->second && m.shots.size() < proto::kMaxShotAims)
            m.shots.push_back({s.id, g.fireBursts[s.id], own->second.shot});
    }
    if (!peer) {
        unsigned players = 0;
        for (Peer const& q : g.peers) players += q.who().conn ? 1 : 0;
        for (Peer const& q : g.peers)
            if (players > 1 && q.who().conn && q.remote.id)
                if (auto it = g.shotsIn.find(q.remote.id); it != g.shotsIn.end() && m.shots.size() < proto::kMaxShotAims)
                    m.shots.push_back({it->first, it->second.burst, it->second.shot});
    }
    if (m.shots.empty()) return;
    if (peer) SendMsg(peer, m);
    else SendAll(m);
    ++g_shotAimsSent, g_shotAimEntriesSent += static_cast<unsigned>(m.shots.size());
}

}

bool ReadWeaponHeat(AActor* weapon, proto::WeaponHeat& out) {
    out = {};
    if (!weapon || !weapon->IsA(ABioWeaponRanged::StaticClass())) return false;
    auto* const w = static_cast<ABioWeaponRanged*>(weapon);
    out.known = true, out.heat = w->m_fCurrentHeat, out.overheated = w->m_bOverheated;
    UBioItemWeapon* const item = w->m_oItem;
    UBioAttributesItem* const at = item ? item->m_oAttributes : nullptr;
    if (at && at->IsA(UBioAttributesItemWeaponRanged::StaticClass())) out.hasFired = static_cast<UBioAttributesItemWeaponRanged*>(at)->m_hasFired;
    return true;
}

void WriteWeaponHeat(AActor* weapon, proto::WeaponHeat const& in) {
    if (!in.known || !weapon || !weapon->IsA(ABioWeaponRanged::StaticClass())) return;
    auto* const w = static_cast<ABioWeaponRanged*>(weapon);
    w->m_fCurrentHeat = in.heat;
    w->m_bOverheated = in.overheated ? 1 : 0;
    UBioItemWeapon* const item = w->m_oItem;
    UBioAttributesItem* const at = item ? item->m_oAttributes : nullptr;
    if (at && at->IsA(UBioAttributesItemWeaponRanged::StaticClass())) static_cast<UBioAttributesItemWeaponRanged*>(at)->m_hasFired = in.hasFired ? 1 : 0;
}

int WeaponPlaceOf(APawn* holder, AActor const* weapon) {
    if (!holder || !weapon) return -1;
    if (holder->IsA(ABioPawn::StaticClass())) {
        UBioPawnBehavior* b = static_cast<ABioPawn*>(holder)->m_oBehavior;
        if (UBioEquipment* e = b ? b->m_oEquipment : nullptr)
            for (int i = 0; i < 4; ++i)
                if (e->m_QuickSlotArray[i] == weapon) return i;
        if (b && b->SecondaryWeapon && b->SecondaryWeapon == weapon) return proto::kGrenadePlace;
    } else if (holder->IsA(ABioVehicleBase::StaticClass())) {
        if (UBioVehicleBehaviorBase* b = static_cast<ABioVehicleBase*>(holder)->m_oBehavior)
            for (unsigned i = 0; i < b->m_aVehicleWeaponInfo.Count() && i < 0x7F; ++i)
                if (b->m_aVehicleWeaponInfo.GetData()[i].oVehicleWeaponPtr == weapon) return proto::kCarWeaponPlace | static_cast<int>(i);
    }
    return -1;
}

UBioEquipment* RefEquipment(APawn* holder) {
    UBioPawnBehavior* const b = holder && holder->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(holder)->m_oBehavior : nullptr;
    return b ? b->m_oEquipment : nullptr;
}

UObject* RefItemAt(APawn* holder, uint8_t place) {
    UBioEquipment* const e = RefEquipment(holder);
    if (!e) return nullptr;
    if (place < 5) return e->m_aEquipped[place];
    if ((place & ~3) != proto::kQuickItemPlace) return nullptr;
    ABioWeapon* const w = e->m_QuickSlotArray[place & 3];
    return w ? static_cast<UObject*>(w->m_oItem) : nullptr;
}

UObject* RefModIn(UObject* item, int slot) {
    if (!item || !item->IsA(UBioItemXModdable::StaticClass())) return nullptr;
    auto* const x = static_cast<UBioItemXModdable*>(item);
    for (unsigned s = 0; s < x->m_slotSpecs.Count(); ++s) {
        FBioItemXModdableSlotSpec const& spec = x->m_slotSpecs.GetData()[s];
        if (slot < static_cast<int>(spec.m_xMods.Count())) return spec.m_xMods.GetData()[slot];
        slot -= static_cast<int>(spec.m_xMods.Count());
    }
    return nullptr;
}

UObject* RefModAt(APawn* holder, uint8_t place) {
    return RefModIn(RefItemAt(holder, place & 0x1F), place >> 5);
}

int RefItemPlace(APawn* holder, UObject const* item);

int RefModPlace(APawn* holder, UObject const* mod) {
    if (!holder || !mod) return -1;
    static_assert(proto::kQuickItemPlace == 0x10, "the places below");
    for (int place : {0, 1, 2, 3, 4, 0x10, 0x11, 0x12, 0x13})
        for (int v = 0; v < 8; ++v) {
            UObject* const at = RefModIn(RefItemAt(holder, static_cast<uint8_t>(place)), v);
            if (at == mod) return place | (v << 5);
        }
    return -1;
}

int RefItemPlace(APawn* holder, UObject const* item) {
    UBioEquipment* const e = RefEquipment(holder);
    if (!e || !item) return -1;
    for (int i = 0; i < 5; ++i)
        if (static_cast<UObject const*>(e->m_aEquipped[i]) == item) return i;
    for (int k = 0; k < 4; ++k)
        if (e->m_QuickSlotArray[k] && static_cast<UObject const*>(e->m_QuickSlotArray[k]->m_oItem) == item) return proto::kQuickItemPlace | k;
    return -1;
}

ABioGrenade* GrenadeOf(APawn* holder) {
    if (!holder || !holder->IsA(ABioPawn::StaticClass())) return nullptr;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(holder)->m_oBehavior;
    AWeapon* w = b ? b->SecondaryWeapon : nullptr;
    return w && w->IsA(ABioGrenade::StaticClass()) ? static_cast<ABioGrenade*>(w) : nullptr;
}

UObject* WeaponDamageAtPlace(APawn* holder, uint8_t place) {
    if (place == proto::kGrenadePlace) {
        ABioGrenade* g = GrenadeOf(holder);
        return g ? g->m_pDamage : nullptr;
    }
    ABioWeapon* w = WeaponAtPlace(holder, place);
    return w ? w->m_pDamage : nullptr;
}

ABioWeapon* WeaponAtPlace(APawn* holder, uint8_t place) {
    if (!holder || place == proto::kNoWeaponPlace) return nullptr;
    if (!(place & proto::kCarWeaponPlace)) {
        if (place > 3 || !holder->IsA(ABioPawn::StaticClass())) return nullptr;
        UBioPawnBehavior* b = static_cast<ABioPawn*>(holder)->m_oBehavior;
        UBioEquipment* e = b ? b->m_oEquipment : nullptr;
        return e ? e->m_QuickSlotArray[place] : nullptr;
    }
    if (!holder->IsA(ABioVehicleBase::StaticClass())) return nullptr;
    UBioVehicleBehaviorBase* b = static_cast<ABioVehicleBase*>(holder)->m_oBehavior;
    unsigned const i = place & ~proto::kCarWeaponPlace;
    return b && i < b->m_aVehicleWeaponInfo.Count() ? b->m_aVehicleWeaponInfo.GetData()[i].oVehicleWeaponPtr : nullptr;
}

namespace {

void OnFireEvent(UObject* self, bool firing) {
    if (g_combat.applyingFire || !self->IsA(ABioWeaponRanged::StaticClass())) return;
    bool const host = HostRole() && link::ConnectedCount(link::Listening()) > 0;
    bool const client = !HostRole() && g.join.active && g.clientWelcomed && g.join.world.granted;
    if (!host && !client) return;
    auto* weapon = static_cast<ABioWeaponRanged*>(self);
    APawn* pawn = weapon->Instigator;
    if (!pawn) {
        if (g_combat.fire.noInstigator++ < 5) Log("net: WARNING a fire edge of %s, which has no instigator: not sent", FullName(weapon).c_str());
        return;
    }
    if (pawn->IsA(ABioVehicleBase::StaticClass()) && pawn == mako::OurCar()) return;
    if (firing && weapon->m_bOverheated) return void(++g_combat.fire.overheated);
    uint32_t id = 0;
    link::Conn peer = nullptr;
    auto const sent = g_combat.fireSentState.find(weapon);
    bool const offOwed = !firing && sent != g_combat.fireSentState.end() && sent->second;
    if (host) {
        if (Peer const* d = DriverOf(pawn); d && !d->remote.suspended && !offOwed) return;
        for (HostActor const& a : g.hostActors)
            if (a.pawn.Is(pawn)) id = a.id;
        if (!id) return void(++g_combat.fire.notSynced);
        if (!PartnerTakes<proto::FireState>()) return void(++g_combat.fire.noWorld);
    } else if ((!g.join.world.ownStory || offOwed) && g.join.world.companion.Is(pawn)) {
        id = g.join.world.controlledId, peer = link::ToHost();
    }
    if (!id) return;
    auto it = g_combat.fireSentState.find(weapon);
    if (it != g_combat.fireSentState.end() && it->second == firing) return;
    int const place = WeaponPlaceOf(pawn, weapon);
    if (place < 0) {
        if (g_combat.fire.noPlace++ < 10)
            Log("net: WARNING a fire edge of id %u's %s, at none of its quick slots or car weapons: not sent", id, FullName(weapon).c_str());
        return;
    }
    g_combat.fireOutDropped = false;
    SendFireState(peer, id, static_cast<uint8_t>(place), firing, weapon);
    if (std::exchange(g_combat.fireOutDropped, false)) return void(++g_combat.fire.notLive);
    g_combat.fireSentState[weapon] = firing;
    ++g_combat.fire.sent;
    if (g_combat.fireLinesById[id]++ < 4)
        Log("net: fire %s of id %u (%s) at place 0x%x sent", firing ? "on" : "off", id, PathOf(pawn).c_str(), place);
}

void CombatNewWorld() {
    knockrecord::NewWorld();
    g_combat.fireSentState.clear();
    g.shotsIn.clear(), g.shotsOut.clear();
    shots::NewWorld();
    g_combat.gone.clear();
    g_combat.replayGuard = nullptr, g_combat.unitGuard = false, g_combat.unitHits.clear(), g_combat.deathChoices.clear();
    g_combat.damageLogged = 0;
    g_combat.fire = {}, g_combat.fireLinesById.clear();
    if (!g_combat.pendingDamage.empty())
        Log("net host: %zu hit(s) of the old world dropped with it (its world ended before their frame end)",
            g_combat.pendingDamage.size());
    g_combat.pendingDamage.clear();
    g_combat.zeroedImpact = {}, g_combat.itemImpact = {};
    g_combat.equip = {};
}

void CountFireGateDrop(proto::Row const& row) {
    if (row.type == proto::MsgType::FireState) ++g_combat.fire.notTaken;
}
void CountFireNotSent(proto::Row const& row) {
    if (row.type == proto::MsgType::FireState) g_combat.fireOutDropped = true;
}

void OnFireStateReceived(Peer& from, proto::FireState const& m, bool taken) {
    if (!m.firing && (!HostRole() || m.id == from.remote.id)) g.shotsIn.erase(m.id);
    if (!taken) return void(++g_combat.fire.notTaken);
    APawn* pawn = nullptr;
    if (HostRole()) {
        if (m.id == from.remote.id) pawn = from.remote.pawn.Get();
        else if (g_combat.fire.noCopy++ < 10)
            Log("net host: WARNING a fire edge of id %u, not the companion of its sender (slot %d, id %u): dropped", m.id, from.slot, from.remote.id);
    } else {
        pawn = ClientActorFor(m.id);
        if (!pawn && g_combat.fire.noCopy++ < 10) Log("net join: a fire edge of id %u, which we have no copy of: dropped", m.id);
    }
    if (!pawn) return;
    ABioWeapon* weapon = WeaponAtPlace(pawn, m.place);
    if (!weapon || !weapon->IsA(ABioWeaponRanged::StaticClass())) {
        bool const ownGear = HostRole() || g.join.world.companion.Is(pawn);
        if (g_combat.fire.emptyPlace++ < 10) {
            if (HostRole())
                Log("net host: WARNING a fire edge of id %u at place 0x%x, where our %s has %s: not applied", m.id, m.place, PathOf(pawn).c_str(),
                    weapon ? FullName(weapon).c_str() : "no ranged weapon");
            else
                Log("net join: WARNING a fire edge of id %u at place 0x%x, where our %s has %s: not applied", m.id, m.place, PathOf(pawn).c_str(),
                    weapon ? FullName(weapon).c_str() : "no ranged weapon");
        }
        if (!ownGear) Diverged("a fire edge's weapon place is empty here");
        return;
    }
    Peer const* const owner = HostRole() ? DriverOf(pawn) : nullptr;
    bool const controlledHere = HostRole() ? !owner || owner->remote.suspended : g.join.world.companion.Is(pawn) && PlayingOurCompanion();
    if (m.weapon.known && !controlledHere) {
        proto::WeaponHeat ours;
        ReadWeaponHeat(weapon, ours);
        auto& f = g_combat.fire;
        ++f.stateWritten;
        float const drift = std::fabs(ours.heat - m.weapon.heat);
        bool const refused = m.firing && ours.overheated && !m.weapon.overheated;
        if (refused) ++f.refusedOwnOverheat;
        if (drift > 1.0f) ++f.heatDrift, f.heatDriftMax = std::max(f.heatDriftMax, drift);
        if (ours.hasFired != m.weapon.hasFired) ++f.hasFiredDiffer;
        if (refused || drift > 1.0f || ours.hasFired != m.weapon.hasFired) {
            counters::Add("net: our copy's weapon state differed from its shooter's at an edge:", refused ? "would have refused an on (its own overheat)" : drift > 1.0f ? "heat" : "has-fired",
                          "id %u place 0x%x: ours heat %.1f%s%s, the shooter's %.1f%s%s", m.id, m.place, ours.heat, ours.overheated ? " overheated" : "",
                          ours.hasFired ? " fired" : "", m.weapon.heat, m.weapon.overheated ? " overheated" : "", m.weapon.hasFired ? " fired" : "");
            static unsigned lines = 0;
            if (lines++ < 20)
                Log("net: our copy's weapon at id %u place 0x%x differed from its shooter's at a fire %s: ours heat %.1f overheated %d fired %d, the shooter's "
                    "heat %.1f overheated %d fired %d: the shooter's written",
                    m.id, m.place, m.firing ? "on" : "off", ours.heat, ours.overheated ? 1 : 0, ours.hasFired ? 1 : 0, m.weapon.heat,
                    m.weapon.overheated ? 1 : 0, m.weapon.hasFired ? 1 : 0);
        }
        WriteWeaponHeat(weapon, m.weapon);
    }
    if (m.firing) g.shotsIn[m.id] = {m.shot, m.burst};
    unsigned char parms[16] = {};
    if (m.firing) shots::CopyEdge(weapon, m.id, m.burst);
    g_combat.applyingFire = true;
    CallFunction(weapon, m.firing ? L"FireOn" : L"FireOff", parms, true);
    g_combat.applyingFire = false;
    ++g_combat.fireApplied, ++g_combat.fire.applied;
    if (g_combat.fireLinesById[m.id]++ < 4) Log("net: fire %s of id %u applied to %s at place 0x%x", m.firing ? "on" : "off", m.id, FullName(weapon).c_str(), m.place);
    if (HostRole() && SendRelay(m, from)) ++g_combat.fire.relayed;
}

uint64_t HostNoteDamage(AActor* target, AActor_eventTakeDamage_Parms const& p);
void DescribeHit(AActor* target, AActor_eventTakeDamage_Parms const& p, proto::Damage& m);
uint32_t HostIdOf(AActor* actor);

UObject* ImpactItemOf(AActor_eventTakeDamage_Parms const* p) {
    UObject* const outer = p->pDamage ? p->pDamage->Outer : nullptr;
    return outer && outer->IsA(ABioWeapon::StaticClass()) ? static_cast<UObject*>(static_cast<ABioWeapon*>(outer)->m_oItem) : nullptr;
}

void NoteZeroedImpact(AActor* target, AActor_eventTakeDamage_Parms const* p) {
    g_combat.zeroedImpact = {target, ImpactItemOf(p)};
}

bool TakeNotedHit(UObject* target, UObject* item) {
    for (auto it = g_combat.pendingDamage.rbegin(); it != g_combat.pendingDamage.rend(); ++it)
        if (it->target.Raw() == target && it->item == item && !it->eventsMade) return it->eventsMade = true;
    return false;
}

void HostNotRun(FFrame* stack);
bool FromRadiusDamage(FFrame* stack);

bool HasImpulse(AActor_eventTakeDamage_Parms const& hit) {
    if (!hit.pDamage || !hit.pDamage->IsA(UBioDamageType::StaticClass())) return false;
    UBioAttributesDamage const* const attributes = static_cast<UBioDamageType*>(hit.pDamage)->m_pAttributes;
    return attributes && attributes->m_bHasImpulse;
}

void HostOnTakeDamage(AActor* self, FFrame* stack) {
    FFrame* caller = stack->PreviousFrame;
    if (caller && caller->Object == self && IsTakeDamage(caller->Node)) return;
    if (g_combat.notRunFrame) {
        counters::Add("net host: WARNING our copy's TakeDamage's skip wasn't taken (its body ran)");
        g_combat.notRunFrame = nullptr;
    }
    auto* p = reinterpret_cast<AActor_eventTakeDamage_Parms*>(stack->Locals);
    if (!g_combat.applyingHit && p->DamageAmount != 0 && (mako::OurRole() == mako::Role::Driver || mako::OurRole() == mako::Role::Rider))
        if (APawn* car = mako::OurCar()) {
            if (p->pDamage && p->pDamage->Outer && p->pDamage->Outer->IsA(ABioWeapon::StaticClass()))
                if (int const place = WeaponPlaceOf(car, static_cast<AActor*>(p->pDamage->Outer)); place >= 0 && (place & proto::kCarWeaponPlace)) {
                    counters::Add("net host: our car's own hit not run (player 2 guns):", "", "%.1f on %s", p->DamageAmount, PathOf(self).c_str());
                    NoteZeroedImpact(self, p);
                    return HostNotRun(stack);
                }
            if (self != car && (p->DamageCauser == car || (p->EventInstigator && p->EventInstigator == car->Controller))) {
                if (FromRadiusDamage(stack)) {
                    counters::Add("net host: our car's blast not run (player 2 guns):", "", "%.1f on %s, pDamage %s", p->DamageAmount, PathOf(self).c_str(),
                                  p->pDamage ? FullName(p->pDamage).c_str() : "none");
                    NoteZeroedImpact(self, p);
                    return HostNotRun(stack);
                }
                counters::Add("net host: our car's contact damage kept (the driver's; player 2 guns):", "", "%.1f on %s, pDamage %s, causer %s",
                              p->DamageAmount, PathOf(self).c_str(), p->pDamage ? FullName(p->pDamage).c_str() : "none", PathOf(p->DamageCauser).c_str());
            }
        }
    bool const copyPowerDamage = p->pDamage && !(p->pDamage->Outer && p->pDamage->Outer->IsA(ABioWeapon::StaticClass()));
    Peer const* copyOf = DriverOf(p->DamageCauser);
    if (!copyOf && p->DamageCauser) copyOf = DriverOf(p->DamageCauser->Instigator);
    bool const copyCauses = copyOf && !copyOf->remote.suspended && !g_combat.applyingHit && copyOf->remote.pawn.Kept();
    if (copyCauses && copyPowerDamage)
        counters::Add("net host: our copy's power damage kept (player 2's cast's result)", "", "%.1f on %s, pDamage %s", p->DamageAmount, PathOf(self).c_str(),
                      FullName(p->pDamage).c_str());
    else if (copyCauses) {
        if (p->DamageAmount != 0) ++g_combat.companionShotsZeroed;
        NoteZeroedImpact(self, p);
        return HostNotRun(stack);
    }
    float const momentum[3] = {p->Momentum.X, p->Momentum.Y, p->Momentum.Z};
    if (p->DamageAmount == 0) {
        knockwatch::OnZeroHit(self, stack, *p);
        if (!HasImpulse(*p)) return knockrecord::HostHit(self, stack, {}, momentum);
    }
    if (grenades::IsShownFrisbee(self) && !grenades::ShownFrisbeeHitsOff()) {
        counters::Add("grenades host: a hit on a shown frisbee zeroed (a cosmetic copy)", "", "%.1f on %s", p->DamageAmount, PathOf(self).c_str());
        p->DamageAmount = 0;
        p->Momentum = {};
        return;
    }
    if (rec::Recording()) {
        proto::Damage d{};
        DescribeHit(self, *p, d);
        mecoop::record::Hit hit{};
        hit.amount = d.damage, hit.health = d.health, hit.shield = d.shield, hit.instigatorId = d.instigatorId;
        for (int i = 0; i < 3; ++i) hit.momentum[i] = d.momentum[i], hit.location[i] = d.hitLocation[i];
        hit.hitItem = d.hitItem, hit.hitMesh = d.hitMesh, hit.damageType = d.damageType, hit.bone = d.bone;
        auto ref = [](proto::ObjectRef const& r) { return mecoop::record::HitRef{static_cast<uint8_t>(r.kind), r.id, r.path, r.place}; };
        hit.causer = ref(d.causer), hit.damageObject = ref(d.damageObject), hit.physMaterial = ref(d.physMaterial);
        if (rec::HitInput at; rec::RecordHit(self, std::move(hit), &at)) {
            knockrecord::HostHit(self, stack, {true, at.sub, at.index, 0}, momentum);
            return void(++g_combat.hitsRecorded);
        }
    }
    if (p->DamageAmount == 0) return knockrecord::HostHit(self, stack, {}, momentum);
    if (self->bDeleteMe) return;
    uint64_t const serial = HostNoteDamage(self, *p);
    knockrecord::HostHit(self, stack, {false, false, -1, serial}, momentum);
}

void ClientNotRun(FFrame* stack) {
    g_combat.notRunFrame = stack;
    g_combat.notRunSelf = stack->Object;
    ++g_combat.ownNotRun;
}

void HostNotRun(FFrame* stack) {
    g_combat.notRunFrame = stack;
    g_combat.notRunSelf = stack->Object;
}

bool FromRadiusDamage(FFrame* stack) {
    for (FFrame* f = stack ? stack->PreviousFrame : nullptr; f; f = f->PreviousFrame) {
        char const* const fn = f->Node ? f->Node->Name.GetName() : nullptr;
        if (fn && (!strcmp(fn, "TakeRadiusDamage") || !strcmp(fn, "HurtRadius"))) return true;
    }
    return false;
}

void ClientOnTakeDamage(AActor* self, FFrame* stack) {
    FFrame* caller = stack->PreviousFrame;
    if (caller && caller->Object == self && IsTakeDamage(caller->Node)) return;
    if (g_combat.notRunFrame) {
        counters::Add("net join: WARNING our own TakeDamage's skip wasn't taken (its body ran)");
        g_combat.notRunFrame = nullptr;
    }
    if (self == g_combat.replayTarget) {
        g_combat.replayTarget = nullptr;
        auto const* p = reinterpret_cast<AActor_eventTakeDamage_Parms const*>(stack->Locals);
        knockrecord::ClientHit(self, stack, g_combat.replayKnocked, p->Momentum, p->HitLocation);
        return;
    }
    auto* p = reinterpret_cast<AActor_eventTakeDamage_Parms*>(stack->Locals);
    if (casts::InReplay()) counters::Add("casts: a TakeDamage inside our replay of the host's effect calls", FullName(self), "%.1f", p->DamageAmount);
    if (g_combat.unitGuard) g_combat.replayGuard = nullptr, g_combat.unitGuard = false;
    if (lockstep::InUnit()) {
        mecoop::record::Hit hit;
        if (!(self == Shepard() && knockrecord::TestMiss()) && rec::TakeHostHit(self, &hit)) {
            if (hit.cleared) FollowHostClear("with the host's hit on Shepard");
            SetActorVitals(self, hit.health, hit.shield);
            p->DamageAmount = hit.amount;
            p->Momentum = {hit.momentum[0], hit.momentum[1], hit.momentum[2]};
            g_combat.replayGuard = hit.killed || hit.health <= 0 ? nullptr : DamageBehavior(self);
            g_combat.unitGuard = g_combat.replayGuard != nullptr;
            if (hit.killed && self->IsA(ABioPawn::StaticClass()))
                if (UObject* const behavior = DamageBehavior(self)) g_combat.deathChoices.push_back({behavior, hit.deathAnim});
            auto* bioPawn = self->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(self) : nullptr;
            auto listed = bioPawn ? std::find_if(g_combat.unitHits.begin(), g_combat.unitHits.end(), [&](auto const& h) { return h.pawn.Get() == bioPawn; })
                                  : g_combat.unitHits.end();
            if (listed != g_combat.unitHits.end()) listed->instigator = p->EventInstigator;
            else if (bioPawn)
                g_combat.unitHits.push_back({bioPawn, p->EventInstigator, bioPawn->m_oBehavior && bioPawn->m_oBehavior->m_bIsDead});
            ++g_combat.hitsTakenInUnit;
            knockrecord::ClientHit(self, stack, hit.knockedDown, p->Momentum, p->HitLocation);
            return;
        }
        ++g_combat.unitHitsNone;
        return ClientNotRun(stack);
    }
    if (mako::OurRole() == mako::Role::Gunner && p->pDamage && p->DamageAmount > 0)
        if (APawn* car = mako::OurCar(); car && self != car && p->pDamage->Outer && p->pDamage->Outer->IsA(ABioWeapon::StaticClass()))
            if (int const place = WeaponPlaceOf(car, static_cast<AActor*>(p->pDamage->Outer)); place >= 0 && (place & proto::kCarWeaponPlace)) {
                ClientSendHit(self, *p, place);
                counters::Add("net join: our car's hit sent:", "", "%.1f on %s at place 0x%x", p->DamageAmount, PathOf(self).c_str(), place);
                return ClientNotRun(stack);
            }
    APlayerController* pc = LocalPlayerController();
    APawn* companion = g.join.world.granted && !g.join.world.ownStory ? g.join.world.companion.Get() : nullptr;
    bool fromCompanion = companion && p->DamageAmount > 0 &&
                         ((pc && p->EventInstigator == pc && pc->Pawn == companion) || (p->DamageCauser && p->DamageCauser->Instigator == companion));
    bool const weaponShot = p->pDamage && p->pDamage->Outer && p->pDamage->Outer->IsA(ABioWeapon::StaticClass());
    bool const grenadeBlast = fromCompanion && p->pDamage && grenades::OurLauncherDamage(companion, p->pDamage);
    if (fromCompanion && p->pDamage && !weaponShot && !grenadeBlast)
        counters::Add("net join: our companion's power damage not sent: the host's result", "", "%.1f on %s, pDamage %s", p->DamageAmount, PathOf(self).c_str(),
                      FullName(p->pDamage).c_str());
    bool ours = fromCompanion && (weaponShot || grenadeBlast);
    if (fromCompanion && !p->pDamage && self != companion) {
        static std::map<classkey::Key, unsigned> refused;
        if (refused.size() <= 16 && refused[classkey::Of(p->DamageType)]++ < 3)
            Log("net join: our companion's damage on %s not sent: no damage object (type %s: the engine's own, the host's result)",
                PathOf(self).c_str(), p->DamageType ? PathOf(p->DamageType).c_str() : "None");
    }
    bool const selfHit = grenadeBlast && self == companion;
    if (selfHit && !grenades::SelfHitsSent()) counters::Add("grenades: test: our blast's hit on our own companion not sent");
    if (ours && (self != companion || (selfHit && grenades::SelfHitsSent()))) {
        UObject* const weaponOfDamage = p->pDamage->Outer;
        int const place = grenadeBlast ? proto::kGrenadePlace
                          : weaponOfDamage && weaponOfDamage->IsA(ABioWeapon::StaticClass()) ? WeaponPlaceOf(companion, static_cast<AActor*>(weaponOfDamage))
                                                                                                : -1;
        if (grenadeBlast) counters::Add("grenades: our blast's hit sent", "", "%.1f on %s", p->DamageAmount, PathOf(self).c_str());
        ClientSendHit(self, *p, place);
    }
    ClientNotRun(stack);
}

void ClientOnBehaviorTakeDamage(UObject* self, FFrame* stack) {
    FFrame* const caller = stack->PreviousFrame;
    if ((caller && IsTakeDamage(caller->Node)) || g_combat.replayingHit || g_combat.replayTarget) return;
    if (g_combat.notRunFrame) {
        counters::Add("net join: WARNING our own TakeDamage's skip wasn't taken (its body ran)");
        g_combat.notRunFrame = nullptr;
    }
    AActor* const owner = static_cast<UBioActorBehavior*>(self)->Owner;
    static unsigned lines = 0;
    counters::Add("net join: a behaviour's TakeDamage of our own not run (not from its actor's)");
    if (lines++ < 10)
        Log("net join: a behaviour's TakeDamage of our own on %s not run (called by %s, not its actor's TakeDamage): the host's result comes",
            PathOf(owner).c_str(), caller && caller->Node ? FullName(caller->Node).c_str() : "native code");
    ClientNotRun(stack);
}

UClass* DamageTypeByPath(std::string const& type) {
    if (type.empty()) return nullptr;
    UObject* const found = EngineFindObject(type);
    if (found && found->IsA(UClass::StaticClass())) return static_cast<UClass*>(found);
    if (g_combat.damageTypesMissed.insert(type).second) Log("net: WARNING damage type %s not found", type.c_str());
    return nullptr;
}

void HostOnHit(link::Conn peer, proto::Hit const& msg) {
    Peer& from = PeerOf(peer) ? *PeerOf(peer) : Other();
    proto::Hit const* m = &msg;
    std::string const &path = m->target, &type = m->damageType, &bone = m->bone;
    bool const carHit = m->place != proto::kNoWeaponPlace && (m->place & proto::kCarWeaponPlace);
    APawn* const car = carHit && (mako::OurRole() == mako::Role::Driver || mako::OurRole() == mako::Role::Rider) && mako::GunnerSlot() == from.slot
                           ? mako::OurCar() : nullptr;
    if (carHit && (!DrivenBy(from, peer) || !car)) {
        counters::Add("net host: player 2's car hit dropped: we aren't in the car it guns");
        return void(++g_combat.hitsDropped);
    }
    APawn* companion = from.remote.pawn.Get();
    if (!carHit && (!DrivenBy(from, peer) || !companion || from.remote.suspended)) return void(++g_combat.hitsDropped);
    APawn* const holder = carHit ? car : companion;
    AActor* target = nullptr;
    if (path.rfind("path:", 0) == 0 && !m->targetId) {
        auto it = g_combat.targets.find(path);
        if (it == g_combat.targets.end() || !it->second.Get()) {
            it = g_combat.targets.insert_or_assign(path, ObjRef<AActor>(kismet::ResolveActorRef(path))).first;
        }
        target = it->second.Get();
    } else {
        target = ActorNamed(m->targetId, path);
    }
    if (!target && g_combat.gone.count(m->targetId ? "id " + std::to_string(m->targetId) : path)) {
        counters::Add("net host: player 2's hit on a target dead or removed here already: dropped");
        return void(++g_combat.hitsDropped);
    }
    if (!target) {
        if (g_combat.hitsUnresolved++ < 20)
            Log("net host: WARNING the client's hit on %s not found here: dropped", m->targetId ? ("id " + std::to_string(m->targetId)).c_str() : path.c_str());
        return void(++g_combat.hitsDropped);
    }
    if (target->IsA(APawn::StaticClass()) && IsDead(static_cast<APawn*>(target))) return void(++g_combat.hitsDropped);
    UClass* damageType = DamageTypeByPath(type);
    AActor_eventTakeDamage_Parms parms{};
    parms.DamageAmount = m->damage;
    parms.EventInstigator = holder->Controller;
    parms.HitLocation = {m->hitLocation[0], m->hitLocation[1], m->hitLocation[2]};
    parms.Momentum = {m->momentum[0], m->momentum[1], m->momentum[2]};
    parms.DamageType = damageType;
    parms.HitInfo.BoneName = MakeName(bone);
    parms.DamageCauser = holder;
    uint8_t const place = m->place;
    if (place == proto::kNoWeaponPlace) {
        ++g_combat.hitsNoPlace;
        if (g_combat.logged++ < 12) Log("net host: WARNING the client's hit on %s has no weapon's place (a Hit is a weapon shot since v154): dropped", path.c_str());
        return void(++g_combat.hitsDropped);
    }
    parms.pDamage = static_cast<UDamageType*>(WeaponDamageAtPlace(holder, place));
    if (!parms.pDamage && g_combat.logged < 12)
        Log("net host: WARNING the client's %s has no weapon damage object at place 0x%x here (%s)", carHit ? "car" : "companion", place,
            place == proto::kGrenadePlace ? FullName(GrenadeOf(holder)).c_str() : FullName(WeaponAtPlace(holder, place)).c_str());
    g_combat.applyingHit = true;
    CallFunction(target, L"TakeDamage", &parms, true);
    g_combat.applyingHit = false;
    ++g_combat.hitsApplied;
    if (place != proto::kGrenadePlace)
        if (ABioWeapon* const weapon = WeaponAtPlace(holder, place); weapon && !target->bDeleteMe && impact::EventsFollow(weapon, target)) {
            if (!impact::MakeEvents(weapon, target))
                counters::Add("net host: WARNING player 2's hit's impact events not made (no item or holder's behaviour here)", "", "%s on %s",
                              FullName(weapon).c_str(), PathOf(target).c_str());
            else
                counters::Add(TakeNotedHit(target, weapon->m_oItem) ? "net host: player 2's hit's impact events made"
                                                                    : "net host: player 2's hit's impact events made, no hit noted for them (a killing hit's)");
        }
    counters::Add("net host: client's hit applied:", type, "%.1f on %s, pDamage %s", m->damage, PathOf(target).c_str(), FullName(parms.pDamage).c_str());
    if (g_combat.logged++ < 12)
        Log("net host: client's hit on %s for %.1f (%s, bone %s, pDamage %s) applied", PathOf(target).c_str(), m->damage, type.c_str(),
            bone.empty() ? "-" : bone.c_str(), FullName(parms.pDamage).c_str());
}

uint32_t HostIdOf(AActor* actor) {
    if (!actor) return 0;
    for (HostActor const& a : g.hostActors)
        if (a.pawn.Is(actor) && a.pawn.Get()) return a.id;
    return 0;
}

std::set<std::string> g_contentSaid;
void NoteContent(UObject* o, char const* what) {
    if (!o) return;
    bool const loaded = kismet::IsLoadedActor(o);
    std::string const cls = kismet::ClassShortName(o);
    counters::Add(loaded ? "net host: content sent by its path, its load flags set" : "net host: content sent by its path, its load flags clear", cls, "%s: %s", what,
                  PathOf(o).c_str());
    if (!loaded && g_contentSaid.insert(cls).second)
        Log("net host: %s %s sent by its path as content with its load flags clear (run-time? the audit's finding 6, measured)", what, PathOf(o).c_str());
}

std::set<std::string> g_notExactSaid;
void NoteNotExact(AActor* a, char const* what) {
    std::string const cls = kismet::ClassShortName(a);
    if (g_notExactSaid.insert(cls).second) Log("net host: WARNING %s names %s by its class and tag (no exact name)", what, PathOf(a).c_str());
}

void SplitMember(std::string const& path, std::string* chain, std::string* holderRef) {
    size_t const space = path.find(' ');
    *chain = path.substr(0, space);
    *holderRef = space == std::string::npos ? std::string() : path.substr(space + 1);
}

std::set<std::string> g_memberMissSaid;
bool DescribeMember(UObject* o, proto::ObjectRef& ref) {
    if (kismet::IsLoadedActor(o)) return false;
    AActor* holder = nullptr;
    std::string chain;
    bool const reached = kismet::MemberChain(o, &holder, &chain);
    if (!holder) return false;
    ActorName const name = reached ? NameHolder(holder, "a member") : ActorName{};
    if (reached && (name.id || !name.ref.empty())) {
        ref.kind = proto::RefKind::MemberOf, ref.id = name.id, ref.path = name.id ? chain : chain + " " + name.ref;
        return true;
    }
    {
        std::string const cls = o->Class && o->Class->Name.GetName() ? o->Class->Name.GetName() : "?";
        counters::Add("net host: WARNING a run-time object below an actor named by its path (player 2 can't find it)", cls, "%s", PathOf(o).c_str());
        if (g_memberMissSaid.insert(cls).second)
            Log("net host: WARNING %s below %s: %s, named by its path, which player 2's game names otherwise", PathOf(o).c_str(), PathOf(holder).c_str(),
                reached ? "its holder has no name player 2 knows" : "no object field of its outers holds it");
    }
    return false;
}

void DescribeRef(UObject* o, proto::ObjectRef& ref) {
    ref = {};
    std::string& path = ref.path;
    if (!o) return;
    auto* actor = o->IsA(AActor::StaticClass()) ? static_cast<AActor*>(o) : nullptr;
    ActorName const self = actor ? NameActor(actor) : ActorName{};
    if (self.id) {
        ref.kind = proto::RefKind::Actor, ref.id = self.id;
        return;
    }
    UObject* weapon = nullptr;
    if (o->IsA(AWeapon::StaticClass())) weapon = o;
    else if (o->Outer && o->Outer->IsA(ABioWeapon::StaticClass()) && static_cast<UObject*>(static_cast<ABioWeapon*>(o->Outer)->m_pDamage) == o)
        weapon = o->Outer;
    else if (o->Outer && o->Outer->IsA(ABioGrenade::StaticClass()) && static_cast<UObject*>(static_cast<ABioGrenade*>(o->Outer)->m_pDamage) == o)
        weapon = o->Outer;
    APawn* owner = weapon ? static_cast<AActor*>(weapon)->Instigator : nullptr;
    if (weapon && !owner && weapon->IsA(ABioGrenade::StaticClass())) {
        AActor* const by = static_cast<AActor*>(weapon)->Owner;
        owner = by && by->IsA(APawn::StaticClass()) ? static_cast<APawn*>(by) : nullptr;
    }
    if (int const place = WeaponPlaceOf(owner, static_cast<AActor*>(weapon)); place >= 0) {
        proto::RefKind kind = weapon == o ? proto::RefKind::WeaponOf : proto::RefKind::WeaponDamageOf;
        ActorName const holder = NameHolder(owner, "a weapon");
        ref.kind = kind, ref.id = holder.id, path = holder.ref, ref.place = static_cast<uint8_t>(place);
        return;
    }
    if (!self.ref.empty()) {
        if (!kismet::IsExactRef(self.ref)) NoteNotExact(actor, "a reference");
        ref.kind = proto::RefKind::Level, path = self.ref;
        return;
    }
    if (!actor && DescribeMember(o, ref)) return;
    if (!actor) NoteContent(o, "a reference");
    path = PathOf(o);
    ref.kind = proto::RefKind::Path;
}

void DescribeTarget(AActor* a, proto::ObjectRef& ref) {
    ref = {};
    ActorName const name = NameActor(a);
    if (name.id) ref.kind = proto::RefKind::Actor, ref.id = name.id;
    else if (!name.ref.empty()) ref.kind = proto::RefKind::Level, ref.path = name.ref;
}

void DescribeHit(AActor* target, AActor_eventTakeDamage_Parms const& p, proto::Damage& m) {
    m.instigatorId = p.EventInstigator ? HostIdOf(p.EventInstigator->Pawn) : 0;
    m.damage = p.DamageAmount;
    ActorVitals(target, m.health, m.shield);
    m.hitLocation[0] = p.HitLocation.X, m.hitLocation[1] = p.HitLocation.Y, m.hitLocation[2] = p.HitLocation.Z;
    m.momentum[0] = p.Momentum.X, m.momentum[1] = p.Momentum.Y, m.momentum[2] = p.Momentum.Z;
    m.hitItem = p.HitInfo.Item;
    UObject* mesh = target->IsA(APawn::StaticClass()) ? static_cast<UObject*>(static_cast<APawn*>(target)->Mesh)
                                                      : static_cast<UObject*>(target->CollisionComponent);
    m.hitMesh = p.HitInfo.HitComponent && static_cast<UObject*>(p.HitInfo.HitComponent) == mesh;
    m.damageType = p.DamageType ? PathOf(p.DamageType) : "";
    char const* boneName = p.HitInfo.BoneName.GetName();
    m.bone = boneName && strcmp(boneName, "None") ? boneName : "";
    DescribeRef(p.DamageCauser, m.causer);
    DescribeRef(p.pDamage, m.damageObject);
    DescribeRef(p.HitInfo.PhysMaterial, m.physMaterial);
}

uint64_t HostNoteDamage(AActor* target, AActor_eventTakeDamage_Parms const& p) {
    proto::Damage m{};
    DescribeTarget(target, m.target);
    if (m.target.kind == proto::RefKind::None) return 0;
    if (!PartnerTakes<proto::Damage>()) return 0;
    DescribeHit(target, p, m);
    Combat::PendingDamage d{target, target->IsA(APawn::StaticClass()), target->IsA(ABioVehicleBase::StaticClass()), m.health, m.shield, {}};
    d.msg = std::move(m);
    d.item = ImpactItemOf(&p);
    d.serial = ++g_combat.damageSerial;
    g_combat.pendingDamage.push_back(std::move(d));
    ++g_combat.damageNoted;
    return g_combat.damageSerial;
}

void HostFlushDamage(AActor* which, bool died, std::vector<uint64_t> const& running) {
    auto& pending = g_combat.pendingDamage;
    if (pending.empty()) return;
    size_t last = pending.size();
    auto byFrameEnd = [](Combat::PendingDamage const& d) { return !d.pawn || d.car; };
    std::unordered_map<AActor*, size_t> lastAliveOf;
    for (size_t i = 0; i < pending.size(); ++i) {
        if (which && !pending[i].target.Is(which)) continue;
        if (died) last = i;
        else if (byFrameEnd(pending[i]) && pending[i].health > 0) lastAliveOf[pending[i].target.Raw()] = i;
    }
    std::vector<Combat::PendingDamage> keep, out;
    for (size_t i = 0; i < pending.size(); ++i) {
        Combat::PendingDamage& d = pending[i];
        if ((which && !d.target.Is(which)) || std::find(running.begin(), running.end(), d.serial) != running.end()) {
            keep.push_back(std::move(d));
            continue;
        }
        proto::Damage* m = &d.msg;
        if (died) {
            m->killed = i == last;
        } else if (auto alive = lastAliveOf.find(d.target.Raw()); byFrameEnd(d) && alive != lastAliveOf.end() && alive->second == i) {
            AActor* const target = d.target.Get();
            float health = -1, shield;
            if (target) ActorVitals(target, health, shield);
            m->killed = !target || which || health <= 0;
        }
        out.push_back(std::move(d));
    }
    pending.swap(keep);
    for (Combat::PendingDamage& d : out) {
        proto::Damage* m = &d.msg;
        uint32_t const world = g_records.Stamp(*m);
        if (!world) {
            ++g_combat.damageUnplaced;
            counters::Add("net host: damage not stamped (no record stream to place it in)", "", "%.1f", m->damage);
            continue;
        }
        ++g_combat.damageSent;
        if (m->target.kind == proto::RefKind::Actor) counters::Add("net host: damage sent", "", "%.1f on id %u", m->damage, m->target.id);
        else counters::Add("net host: damage sent", "", "%.1f on %s", m->damage, m->target.path.c_str());
        if (g_combat.damageLogged++ < 20) {
            Log("net host: damage %.1f on %s (health %.0f shield %.0f before%s) by id %u, causer %u/%u, damage object %u/%u stamped (Kismet world %u)", m->damage,
                m->target.kind == proto::RefKind::Actor ? ("id " + std::to_string(m->target.id)).c_str() : m->target.path.c_str(),
                m->health, m->shield, m->killed ? ", killed" : "", m->instigatorId, static_cast<unsigned>(m->causer.kind), m->causer.id,
                static_cast<unsigned>(m->damageObject.kind), m->damageObject.id, world);
        }
    }
}

UObject* FindObjectByPath(std::string const& path) {
    UObject* o = EngineFindObject(path);
    return o && PathOf(o) == path ? o : nullptr;
}

bool LoadClassOfDefault(std::string const& path) {
    size_t d = path.find(".Default__");
    if (d == std::string::npos) return false;
    size_t end = path.find('.', d + 1);
    std::string cls = path.substr(0, d) + "." + path.substr(d + 10, end == std::string::npos ? std::string::npos : end - (d + 10));
    APlayerController* pc = LocalPlayerController();
    if (!pc) return false;
    std::wstring wide(cls.begin(), cls.end());
    UObject_execDynamicLoadObject_Parms p;
    new (&p.ObjectName) FString(wide.c_str());
    p.ObjectClass = UClass::StaticClass();
    p.MayFail = 1;
    CallFunction(pc, L"DynamicLoadObject", &p, true);
    p.ObjectName.~FString();
    Log("net join: class %s loaded for %s: %s", cls.c_str(), path.c_str(), p.ReturnValue ? "ok" : "not found");
    return p.ReturnValue != nullptr;
}

UObject* ObjectByPath(std::string const& path) {
    auto it = g_combat.objects.find(path);
    if (it != g_combat.objects.end())
        if (UObject* o = it->second.Get()) return o;
    uintptr_t levels = kismet::LevelsSignature();
    if (auto miss = g_combat.objectMisses.find(path); miss != g_combat.objectMisses.end() && miss->second == levels) return nullptr;
    UObject* o = FindObjectByPath(path);
    if (!o && LoadClassOfDefault(path)) o = FindObjectByPath(path);
    if (!o) {
        g_combat.objectMisses[path] = levels;
        return nullptr;
    }
    g_combat.objectMisses.erase(path);
    g_combat.objects[path] = o;
    return o;
}

UObject* ResolveRefHere(proto::ObjectRef const& ref, std::string const& path) {
    UObject* o = nullptr;
    APawn* pawn = nullptr;
    if (ref.kind == proto::RefKind::Actor || ref.kind == proto::RefKind::WeaponOf || ref.kind == proto::RefKind::WeaponDamageOf ||
        ref.kind == proto::RefKind::ItemOf || ref.kind == proto::RefKind::ControllerOf || ref.kind == proto::RefKind::ModOf) {
        AActor* holder = ref.kind == proto::RefKind::Actor ? ActorNamed(ref.id, path) : HolderNamed(ref.id, path);
        pawn = holder && holder->IsA(APawn::StaticClass()) ? static_cast<APawn*>(holder) : nullptr;
    }
    switch (ref.kind) {
        case proto::RefKind::None: return nullptr;
        case proto::RefKind::Actor: o = pawn; break;
        case proto::RefKind::Level: o = kismet::ResolveActorRef(path); break;
        case proto::RefKind::WeaponOf:
            o = ref.place == proto::kGrenadePlace ? static_cast<UObject*>(GrenadeOf(pawn)) : static_cast<UObject*>(WeaponAtPlace(pawn, ref.place));
            break;
        case proto::RefKind::WeaponDamageOf: o = WeaponDamageAtPlace(pawn, ref.place); break;
        case proto::RefKind::Path: o = ObjectByPath(path); break;
        case proto::RefKind::ItemOf: o = RefItemAt(pawn, ref.place); break;
        case proto::RefKind::ControllerOf: o = pawn ? pawn->Controller : nullptr; break;
        case proto::RefKind::ModOf: o = RefModAt(pawn, ref.place); break;
        case proto::RefKind::MemberOf: {
            std::string chain, holderRef;
            SplitMember(path, &chain, &holderRef);
            if (AActor* const holder = HolderNamed(ref.id, holderRef)) o = kismet::MemberAt(holder, chain);
            break;
        }
        case proto::RefKind::RetiredMadeDamage: break;
    }
    return o;
}

UObject* ClientResolveRef(proto::ObjectRef const& ref, std::string const& path, char const* what) {
    UObject* const o = ResolveRefHere(ref, path);
    if (!o && ref.kind != proto::RefKind::None && g_combat.refMisses++ < 20)
        Log("net join: damage %s not found here (ref %u id %u %s place 0x%x)", what, static_cast<unsigned>(ref.kind), ref.id, path.c_str(),
            ref.place);
    return o;
}

void NotifySquadOfDeath(APawn* pawn, AController* killer) {
    if (pawn->Controller && pawn->Controller->IsA(ABioAiController::StaticClass())) return;
    auto* behavior = pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
    if (!behavior || !behavior->Squad) return;
    alignas(16) unsigned char parms[32] = {};
    auto* p = reinterpret_cast<ABioBaseSquad_eventOnDeath_Parms*>(parms);
    p->oMember = pawn;
    p->oKiller = killer;
    CallFunction(behavior->Squad, L"OnDeath", parms, true);
}

void ReplayDamageOn(AActor* target, proto::Damage const& msg);

void ClientOnDamage(proto::Damage const& msg) {
    proto::Damage const* m = &msg;
    std::string const& targetRef = m->target.path;
    AActor* target = nullptr;
    if (m->target.kind == proto::RefKind::Actor) {
        auto it = g.clientActors.find(m->target.id);
        if (it != g.clientActors.end() && !it->second.markedDead) target = ClientActorFor(m->target.id);
    } else if (m->target.kind == proto::RefKind::Level) {
        target = kismet::ResolveActorRef(targetRef);
    }
    if (!target || target->bDeleteMe) {
        bool known = m->target.kind == proto::RefKind::Actor && g.clientActors.count(m->target.id) && g.clientActors[m->target.id].markedDead;
        if (!target && !known && g_combat.refMisses++ < 20)
            Log("net join: WARNING the host's damage to %s: not found here, dropped",
                m->target.kind == proto::RefKind::Level ? targetRef.c_str() : ("id " + std::to_string(m->target.id)).c_str());
        if (m->target.kind == proto::RefKind::Actor) knockrecord::ClientHitNotRun(m->target.id, nullptr, m->knockedDown);
        return void(++g_combat.damageDropped);
    }
    ReplayDamageOn(target, *m);
}

void ReplayDamageOn(AActor* target, proto::Damage const& msg) {
    proto::Damage const* m = &msg;
    std::string const &type = m->damageType, &bone = m->bone, &targetRef = m->target.path, &causerPath = m->causer.path,
                      &objectPath = m->damageObject.path, &physPath = m->physMaterial.path;
    auto* pawn = target->IsA(APawn::StaticClass()) ? static_cast<APawn*>(target) : nullptr;
    if (pawn && IsDead(pawn)) {
        if (m->target.kind == proto::RefKind::Actor) knockrecord::ClientHitNotRun(m->target.id, pawn, m->knockedDown);
        return void(++g_combat.damageDropped);
    }
    float health, shield;
    ActorVitals(target, health, shield);
    if (!pawn && m->health > 0 && health <= 0) {
        if (g_combat.refMisses++ < 20) Log("net join: WARNING the host's damage to %s: ours is already broken, the host's isn't", targetRef.c_str());
        return void(++g_combat.damageDropped);
    }
    SetActorVitals(target, m->health, m->shield);
    std::string who = m->target.kind == proto::RefKind::Actor ? "id " + std::to_string(m->target.id) : targetRef;

    AActor_eventTakeDamage_Parms parms{};
    parms.DamageAmount = m->damage;
    APawn* instigator = m->instigatorId ? ClientActorFor(m->instigatorId) : nullptr;
    parms.EventInstigator = instigator ? instigator->Controller : nullptr;
    parms.HitLocation = {m->hitLocation[0], m->hitLocation[1], m->hitLocation[2]};
    parms.Momentum = {m->momentum[0], m->momentum[1], m->momentum[2]};
    parms.DamageType = DamageTypeByPath(type);
    parms.HitInfo.BoneName = MakeName(bone);
    parms.HitInfo.Item = m->hitItem;
    if (m->hitMesh) parms.HitInfo.HitComponent = pawn ? pawn->Mesh : target->CollisionComponent;
    UObject* phys = ClientResolveRef(m->physMaterial, physPath, "physical material");
    if (phys && phys->IsA(UPhysicalMaterial::StaticClass())) parms.HitInfo.PhysMaterial = static_cast<UPhysicalMaterial*>(phys);
    UObject* causer = ClientResolveRef(m->causer, causerPath, "causer");
    if (causer && causer->IsA(AActor::StaticClass())) parms.DamageCauser = static_cast<AActor*>(causer);
    UObject* object = ClientResolveRef(m->damageObject, objectPath, "damage object");
    if (object && parms.DamageType && object->IsA(parms.DamageType)) parms.pDamage = static_cast<UDamageType*>(object);
    else if (object && g_combat.refMisses++ < 20)
        Log("net join: damage object %s is no %s here: replayed without it", FullName(object).c_str(), type.c_str());

    bool ours = m->target.kind == proto::RefKind::Actor && (m->target.id == g.join.world.controlledId || m->target.id == g.join.world.shepardId);
    bool mayDie = m->killed && !ours;
    auto* bioPawn = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn) : nullptr;
    bool wasDead = bioPawn && bioPawn->m_oBehavior && bioPawn->m_oBehavior->m_bIsDead;
    g_combat.replayTarget = target;
    g_combat.replayKnocked = m->knockedDown;
    size_t const choices = g_combat.deathChoices.size();
    if (mayDie && m->knockedDown && bioPawn && bioPawn->m_oBehavior) g_combat.deathChoices.push_back({bioPawn->m_oBehavior, false});
    if (m->knockedDown && knockrecord::TestNoObject()) parms.pDamage = nullptr;
    g_combat.unitGuard = false;
    g_combat.replayGuard = mayDie || m->health <= 0 ? nullptr : DamageBehavior(target);
    ++g_combat.replayingHit;
    CallFunction(target, L"TakeDamage", &parms, true);
    --g_combat.replayingHit;
    if (g_combat.deathChoices.size() > choices) g_combat.deathChoices.resize(choices);
    g_combat.replayTarget = nullptr;
    g_combat.replayGuard = nullptr;
    ++g_combat.damageReplayed;
    bool died = bioPawn && bioPawn->m_oBehavior && !wasDead && bioPawn->m_oBehavior->m_bIsDead;
    if (died) {
        ++g_combat.replayKills;
        NotifySquadOfDeath(pawn, parms.EventInstigator);
        std::erase_if(g_combat.unitHits, [&](auto const& h) { return h.pawn.Get() == bioPawn; });
    }
    counters::Add("net join: host's damage replayed", m->target.kind == proto::RefKind::Actor ? "on an id" : "on a path", "%.1f on %s", m->damage, who.c_str());
    if (g_combat.damageLogged++ < 20) {
        ActorVitals(target, health, shield);
        Log("net join: host's damage %.1f on %s replayed (instigator %s, pDamage %s): health %.0f shield %.0f%s", m->damage, who.c_str(),
            FullName(parms.EventInstigator).c_str(), FullName(parms.pDamage).c_str(), health, shield,
            died ? ", died" : m->killed ? ", killed on the host" : "");
    }
}

}

void AfterUnitHits() {
    g_combat.deathChoices.clear();
    if (g_combat.unitGuard) g_combat.replayGuard = nullptr, g_combat.unitGuard = false;
    if (g_combat.unitHits.empty()) return;
    auto hits = std::move(g_combat.unitHits);
    g_combat.unitHits.clear();
    for (auto const& h : hits) {
        ABioPawn* pawn = h.pawn.Get();
        if (!pawn || h.wasDead || !pawn->m_oBehavior || !pawn->m_oBehavior->m_bIsDead) continue;
        ++g_combat.replayKills, ++g_combat.unitDeaths;
        g_combat.tellingUnitDeaths = true;
        NotifySquadOfDeath(pawn, h.instigator);
        g_combat.tellingUnitDeaths = false;
        if (g_combat.damageLogged++ < 20) Log("net join: %s died in the host's hit at its place: its squad told at the unit's end", PathOf(pawn).c_str());
    }
}

bool ReplayingHostHit() {
    return g_combat.replayTarget != nullptr || g_combat.applyingLateHit || g_combat.tellingUnitDeaths || knockrecord::Performing();
}

bool HitKilled(AActor* target, bool wasDestroyed) {
    if (!target || (target->bDeleteMe && !wasDestroyed)) return true;
    if (target->IsA(APawn::StaticClass())) return IsDead(static_cast<APawn*>(target));
    float health = -1, shield = -1;
    ActorVitals(target, health, shield);
    return health <= 0;
}

bool HitPlaysDeathAnim(AActor* target) {
    if (!target || !target->IsA(ABioPawn::StaticClass())) return false;
    UBioPawnBehavior* const b = static_cast<ABioPawn*>(target)->m_oBehavior;
    return b && b->m_bPlayDieAnimation;
}

void ApplyHostHit(AActor* target, mecoop::record::Hit const& hit, char const* why) {
    if (hit.cleared) FollowHostClear("with the host's hit on Shepard, at the pass's end");
    if (!target || target->bDeleteMe) return;
    proto::Damage m{};
    uint32_t const id = ClientActorId(target);
    m.target = id ? proto::ObjectRef{proto::RefKind::Actor, id, ""} : proto::ObjectRef{proto::RefKind::Level, 0, PathOf(target)};
    m.instigatorId = hit.instigatorId, m.damage = hit.amount, m.health = hit.health, m.shield = hit.shield, m.killed = hit.killed, m.knockedDown = hit.knockedDown;
    for (int i = 0; i < 3; ++i) m.hitLocation[i] = hit.location[i], m.momentum[i] = hit.momentum[i];
    m.hitItem = hit.hitItem, m.hitMesh = hit.hitMesh, m.damageType = hit.damageType, m.bone = hit.bone;
    auto ref = [](mecoop::record::HitRef const& r) { return proto::ObjectRef{static_cast<proto::RefKind>(r.kind), r.id, r.path, r.place}; };
    m.causer = ref(hit.causer), m.damageObject = ref(hit.damageObject), m.physMaterial = ref(hit.physMaterial);
    g_combat.applyingLateHit = true;
    ReplayDamageOn(target, m);
    g_combat.applyingLateHit = false;
    ++g_combat.hitsAppliedLate;
    float health = -1, shield = -1;
    ActorVitals(target, health, shield);
    Log("net join: the host's hit %.1f on %s applied at the pass's end (%s): health %.0f%s", hit.amount, PathOf(target).c_str(), why, health,
        hit.killed ? ", killed on the host" : "");
}

namespace {

UFunction* g_isMin1Health = nullptr;
UFunction* g_canPlayDeathAnimation = nullptr;
UFunction* g_getBaseAimRotation = nullptr;
DrivenAim const* CurrentDrivenAim(APawn* pawn) {
    if (g.drivenAim.empty()) return nullptr;
    auto it = g.drivenAim.find(pawn);
    if (it == g.drivenAim.end()) return nullptr;
    if (it->second.frame + 2 < g.frames) {
        g.drivenAim.erase(it);
        return nullptr;
    }
    return &it->second;
}

UFunction* g_getAdjustedAim = nullptr;
struct ShotAnswers {
    unsigned answered = 0, world = 0, noAim = 0, notHere = 0, baseline = 0, carNoAim = 0;
} g_shotAnswers;

bool ShotAimAnswer(UObject* self, FFrame* stack, void* result) {
    if (!g_getAdjustedAim || stack->Node != g_getAdjustedAim || !result || !stack->Locals) return false;
    shots::Aimed(nullptr, {}, {}, nullptr, {}, false);
    auto* const weapon = static_cast<ABioWeaponRanged*>(self);
    APawn* const shooter = weapon->Instigator;
    if (!shooter) return false;
    proto::ShotAim aim;
    bool const car = mako::PartnerShot(shooter, weapon, &aim);
    if (!car) {
        if (!CurrentDrivenAim(shooter)) return false;
        auto const it = g.shotsIn.find(IsHost() ? HostIdOf(shooter) : QuietActorId(shooter));
        if (it == g.shotsIn.end()) return ++g_shotAnswers.noAim, false;
        aim = it->second.shot;
    }
    if (aim.target == proto::kShotNone) {
        if (car && g_shotAnswers.carNoAim++ < 5)
            Log("net shots: WARNING the gunner's CarAim names no aim (its machine gun not found there): our copy of the car's gun fires along our own view");
        return ++g_shotAnswers.noAim, false;
    }
    FVector point{aim.point[0], aim.point[1], aim.point[2]};
    AActor* target = nullptr;
    if (aim.target) {
        if (HostRole()) {
            target = ActorNamed(aim.target, {});
        } else if (auto it = g.clientActors.find(aim.target); it != g.clientActors.end()) {
            target = it->second.local.Get();
        }
        if (!target) return ++g_shotAnswers.notHere, false;
        placement::Axes const axes = placement::AxesOf(target->Rotation.Pitch, target->Rotation.Yaw, target->Rotation.Roll);
        float world[3];
        placement::FromFrame(axes, aim.point, world);
        point = {target->Location.X + world[0], target->Location.Y + world[1], target->Location.Z + world[2]};
    }
    FVector const start = *reinterpret_cast<FVector const*>(stack->Locals);
    float rel[3];
    placement::FromFrame(placement::AxesOf(shooter->Rotation.Pitch, shooter->Rotation.Yaw, shooter->Rotation.Roll), aim.start, rel);
    FVector const from{shooter->Location.X + rel[0], shooter->Location.Y + rel[1], shooter->Location.Z + rel[2]};
    FRotator const rot = RotatorTo(point.X - from.X, point.Y - from.Y, point.Z - from.Z);
    bool const baseline = shots::Baseline();
    shots::Aimed(weapon, start, from, target, point, !baseline);
    if (baseline) return ++g_shotAnswers.baseline, false;
    *static_cast<FRotator*>(result) = rot;
    ++(target ? g_shotAnswers.answered : g_shotAnswers.world);
    if (car) counters::Add("mako: gunner: our car weapon's shot aimed at the gunner's point");
    return true;
}

bool AimScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (ShotAimAnswer(self, stack, result)) return true;
    if (!g_getBaseAimRotation || stack->Node != g_getBaseAimRotation || !result) return false;
    DrivenAim const* driven = CurrentDrivenAim(static_cast<APawn*>(self));
    if (!driven) return false;
    *static_cast<FRotator*>(result) = driven->aim;
    ++g_aimAnswered;
    return true;
}

APawn* g_aimNodePawn = nullptr;
AActor* g_aimNodeOwner = nullptr;
int g_aimNodeDepth = 0;
unsigned g_aimPoses = 0;

bool OwnTakeDamageNotRun(UObject* self, FFrame* stack, void*) {
    if (!g_combat.notRunFrame || stack != g_combat.notRunFrame || self != g_combat.notRunSelf || !IsTakeDamage(stack->Node)) return false;
    g_combat.notRunFrame = nullptr, g_combat.notRunSelf = nullptr;
    return true;
}

bool ReplayScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!g_combat.replayGuard || self != g_combat.replayGuard || !g_isMin1Health || stack->Node != g_isMin1Health || !result) return false;
    *static_cast<uint32_t*>(result) = 1;
    ++g_combat.replayGuarded;
    static unsigned carLines = 0;
    if (self->IsA(UBioVehicleBehaviorBase::StaticClass())) counters::Add("net join: the replay's guard answered true for the car's behavior");
    if (self->IsA(UBioVehicleBehaviorBase::StaticClass()) && carLines++ < 20)
        Log("net join: the replay's guard: IsMin1Health answered true for the car's behavior %s (the host's hit didn't kill it, or its message "
            "didn't say so)", FullName(self).c_str());
    return true;
}

bool DeathChoiceScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (g_combat.deathChoices.empty() || !g_canPlayDeathAnimation || stack->Node != g_canPlayDeathAnimation || !result) return false;
    auto const it = std::find_if(g_combat.deathChoices.begin(), g_combat.deathChoices.end(), [&](auto const& c) { return c.behavior == self; });
    if (it == g_combat.deathChoices.end()) return false;
    bool const animation = it->animation;
    g_combat.deathChoices.erase(it);
    *static_cast<uint32_t*>(result) = animation ? 1 : 0;
    if (g_combat.deathChoicesTaken++ < 20)
        Log("net join: %s dies as on the host: %s", FullName(self).c_str(), animation ? "its death animation" : "no death animation (thrown)");
    return true;
}

AController* FreeHenchmanAi(APawn* pawn) {
    auto idle = [](AController* c) { return c && !c->bDeleteMe && !c->Pawn; };
    for (auto const& [id, a] : g.clientActors) {
        AController* const ai = a.ai.Get();
        if (a.local.Is(pawn) && idle(ai) && ai->IsA(ABioAiController::StaticClass())) return ai;
    }
    ABioWorldInfo* world = World();
    ABioPlayerSquad* squad = PlayerSquad();
    for (AController* c = world ? world->ControllerList : nullptr; c; c = c->NextController) {
        if (!c->IsA(ABioAI_Henchman::StaticClass()) || !idle(c) || (squad && c == squad->m_pController)) continue;
        bool reserved = false;
        for (auto const& [id, a] : g.clientActors) reserved = reserved || (a.puppet && a.ai.Is(c) && !a.local.Is(pawn));
        if (!reserved) return c;
    }
    return nullptr;
}

int g_handover = 0;
bool g_modeChangedInHandover = false;
void ModeChangedAfterHandover();
struct Handover {
    Handover() { ++g_handover; }
    ~Handover() {
        if (--g_handover == 0 && g_modeChangedInHandover) g_modeChangedInHandover = false, ModeChangedAfterHandover();
    }
};

UClass* PassiveControllerClass() {
    return AAIController::StaticClass();
}

bool IsPassiveController(AController* c) {
    return c && c->Class && c->Class == PassiveControllerClass();
}

AController* SpawnPassiveController(APawn* at) {
    UClass* cls = PassiveControllerClass();
    if (!cls) return nullptr;
    AActor_execSpawn_Parms spawn;
    spawn.SpawnClass = cls;
    spawn.SpawnLocation = at->Location;
    spawn.bNoCollisionFail = 1;
    CallFunction(at, L"Spawn", &spawn, true);
    return spawn.ReturnValue && spawn.ReturnValue->IsA(AController::StaticClass()) ? static_cast<AController*>(spawn.ReturnValue) : nullptr;
}

void ClientEnsureForm() {
    auto& w = g.join.world;
    if (HostRole() || !g.join.active || !g.clientWelcomed || !Other().load.settled || g.resync.clientPhase != State::Resync::ClientPhase::None ||
        !w.granted || !w.taken || w.form.Get())
        return;
    APawn* const companion = w.companion.Get();
    APlayerController* const pc = LocalPlayerController();
    if (!companion || companion->bDeleteMe || !pc || pc->Pawn != companion) return;
    AController* const form = SpawnPassiveController(companion);
    w.form = form;
    static unsigned lines = 0, failed = 0;
    if (!form) {
        if (failed++ < 5) Log("net join: WARNING no controller for our companion's form (spawn failed): our Kismet's units can't show the host's picture");
        return;
    }
    if (lines++ < 20) Log("net join: our companion's form controller for our Kismet's units: %s (the host's copy's kind)", FullName(form).c_str());
}

ObjRef<APawn> g_testKnockNoEndSaid;
bool InGetUp(ABioPawn const* p) { return p->m_eRagdollRecoverState != 0 || p->m_bRagdollRecoveryDisabledAIAbilities; }
bool Lying(APawn const* p) { return p->Physics == proto::kPhysicsRigidBody || p->Physics == proto::kPhysicsSoftBody; }

unsigned g_leftDownLogged = 0;
bool LeftDown(APawn* pawn, char const* where, bool* said = nullptr) {
    bool const down = pawn && Lying(pawn) && pawn->IsA(ABioPawn::StaticClass()) && !pawn->IsA(AVehicle::StaticClass()) && !IsDead(pawn);
    if (down && !(said && *said) && g_leftDownLogged++ < 100)
        Log("net: %s lies knocked down at %s: its physics %u left to its get-up; %s", PathOf(pawn).c_str(), where, pawn->Physics,
            KnockdownState(pawn).c_str());
    if (said) *said = down;
    return down;
}

unsigned g_getUpLogged = 0;
void EndKnockdown(APawn* pawn, char const* who, uint32_t id, char const* why, bool* warned = nullptr) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || pawn->IsA(AVehicle::StaticClass()) || IsDead(pawn)) return;
    auto* const p = static_cast<ABioPawn*>(pawn);
    auto on = [p] { return Lying(p) || InGetUp(p); };
    if (!p->m_oBehavior || !on()) return;
    if (g_testKnockNoEnd) {
        if (!g_testKnockNoEndSaid.Is(p)) g_testKnockNoEndSaid = ObjRef<APawn>(p), Log("net test: %s id %u's knockdown not ended %s", who, id, why);
        return;
    }
    std::string const before = KnockdownState(p);
    UBioPawnBehavior_execHardResetActionAndAnimationState_Parms parms;
    knockwatch::Site const named("EndKnockdown", __LINE__);
    CallFunction(p->m_oBehavior, L"HardResetActionAndAnimationState", &parms, true);
    if (on()) {
        if (!(warned && *warned))
            Log("net: WARNING %s id %u's get-up still on after HardResetActionAndAnimationState %s: before %s; after %s", who, id, why,
                before.c_str(), KnockdownState(p).c_str());
        if (warned) *warned = true;
        return;
    }
    if (g_getUpLogged++ < 100)
        Log("net: %s id %u's get-up ended the game's way (HardResetActionAndAnimationState) %s: before %s; after %s", who, id, why,
            before.c_str(), KnockdownState(p).c_str());
}

unsigned g_holdFindsLogged = 0;
constexpr unsigned kHoldFindsLogged = 400;
unsigned g_copyWatchLogged = 0;
constexpr unsigned kCopyWatchLogged = 300;
bool HoldDriven(APawn* pawn, DrivenHold& h, uint32_t id, char const* who, uint8_t truth, ClientActor const* state) {
    if (!pawn) return false;
    h.found = pawn->Physics;
    if (pawn->Physics == proto::kPhysicsFalling) h.fellAt = GameTime();
    auto* const bio = pawn->IsA(ABioPawn::StaticClass()) && !pawn->IsA(AVehicle::StaticClass()) ? static_cast<ABioPawn*>(pawn) : nullptr;
    bool const lies = bio && Lying(bio);
    bool const getsUp = bio && !lies && bio->m_eRagdollRecoverState > kRecoverStarted;
    uint8_t const why = IsDead(pawn) ? 1 : pawn->Physics == 7 && truth == 7 ? 2 : lies ? 3 : getsUp ? 4 : 0;
    if (why != 4) h.getUpAt = -1;
    else if (h.getUpAt < 0 || GameTime() < h.getUpAt) h.getUpAt = GameTime();
    else if (!h.getUpWarned && GameTime() - h.getUpAt > 5)
        h.getUpWarned = true, Log("net: WARNING %s id %u's get-up hasn't ended 5 s out of its ragdoll; %s", who, id, KnockdownState(pawn).c_str());
    if (why) {
        if (why >= 3) h.ragdollSkipped = true;
        h.easing = false;
        if (h.skipLined != why)
            h.skipLined = why, Log("net: %s id %u not held or driven (%s, physics %u, the other game's %u); %s", who, id,
                                   why == 1 ? "dead" : why == 2 ? "a matinee has it, the other game's too or ours on the host"
                                   : why == 3 ? "it lies knocked down" : "it gets up",
                                   pawn->Physics, truth, KnockdownState(pawn).c_str());
        return false;
    }
    if (bio && bio->m_eRagdollRecoverState != 0 && !h.strandedWarned)
        h.strandedWarned = true, Log("net: WARNING %s id %u is driven stranded in its get-up's first state (physics %u); %s", who, id, pawn->Physics,
                                     KnockdownState(pawn).c_str());
    h.skipLined = 0;
    if (std::exchange(h.ragdollSkipped, false)) {
        if (state) h.easeOwed = true;
        h.found = 0;
        Log("net: %s id %u driven again after its knockdown (physics %u); %s", who, id, pawn->Physics, KnockdownState(pawn).c_str());
    } else if (h.held && pawn->Physics != 0) {
        ++h.physicsFound;
        uint8_t world = 0;
        uint32_t pass = 0;
        lockstep::ReplayedPass(&world, &pass);
        if (g_holdFindsLogged++ < kHoldFindsLogged)
            Log("net: our game set physics %u on %s id %u since its last drive (find %u of this hold): held again (our replay at %u/%u, the host's state from %u/%u); %s",
                pawn->Physics, who, id, h.physicsFound, world, pass, state ? state->hostKismetWorld : 0, state ? state->hostPass : 0,
                KnockdownState(pawn).c_str());
    }
    if (!std::exchange(h.held, true)) Log("net: %s id %u held for its drive: physics %u before; %s", who, id, pawn->Physics, KnockdownState(pawn).c_str());
    if (pawn->Physics != 0) {
        alignas(16) unsigned char parms[32] = {};
        CallSimple(pawn, L"SetPhysics", parms);
    }
    return true;
}

constexpr float kGetUpEaseMinUnits = 8.0f;
constexpr double kGetUpEaseUnitsPerS = 600.0;
constexpr double kGetUpEaseMinMs = 250, kGetUpEaseMaxMs = 1000;
unsigned g_getUpEaseLogged = 0;
void PuppetGetUpEase(APawn* pawn, DrivenHold& h, uint32_t id, char const* who, Placement& at) {
    if (h.easeOwed) {
        h.easeOwed = false, h.easing = false;
        FVector const& target = at.place;
        FVector const off{pawn->Location.X - target.X, pawn->Location.Y - target.Y, pawn->Location.Z - target.Z};
        float const dist = std::sqrt(off.X * off.X + off.Y * off.Y + off.Z * off.Z);
        bool const ease = !at.baseKey && dist >= kGetUpEaseMinUnits;
        if (ease) {
            h.easing = true, h.easeOffset = off, h.easeStartMs = NowMs();
            h.easeMs = std::clamp(dist / kGetUpEaseUnitsPerS * 1000.0, kGetUpEaseMinMs, kGetUpEaseMaxMs);
        }
        if (g_getUpEaseLogged++ < 200)
            Log("net join: %s id %u's drive after its ragdoll starts %.0f units from the host's place (dz %.0f): %s %.0f ms", who, id, dist, off.Z,
                ease ? "eased over" : at.baseKey ? "on a mover, at once," : "near, at once,", ease ? h.easeMs : 0.0);
    }
    if (!h.easing) return;
    double const s = (NowMs() - h.easeStartMs) / h.easeMs;
    if (s >= 1.0 || at.baseKey) {
        h.easing = false;
        return;
    }
    double const left = 1.0 - s * s * (3.0 - 2.0 * s);
    at.place.X += static_cast<float>(h.easeOffset.X * left);
    at.place.Y += static_cast<float>(h.easeOffset.Y * left);
    at.place.Z += static_cast<float>(h.easeOffset.Z * left);
}

bool SceneHolds(APawn* pawn, DrivenHold& h, Placement const& at, SampleOf const& of) {
    FVector there;
    if (!WorldOf(at, &there) || !staged::Holds(pawn, of.from, there)) return false;
    h.easing = false;
    return true;
}

ClientActor const* ShepardHostState() {
    auto it = g.clientActors.find(g.join.world.shepardId);
    return it != g.clientActors.end() && it->second.hostSequence ? &it->second : nullptr;
}
uint8_t ShepardHostPhysics() {
    auto const* const state = ShepardHostState();
    return state ? state->hostPhysics : proto::kPhysicsUnknown;
}

void EndHold(DrivenHold& h) {
    h = {};
}

void PossessWith(AController* c, APawn* pawn) {
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AController_eventPossess_Parms*>(parms)->inPawn = pawn;
    CallSimple(c, L"Possess", parms);
}

ObjRef<AController> g_netController[kSlots];
ObjRef<AController>& NetControllerOf(Peer const& p) { return g_netController[static_cast<size_t>(p.slot - 1)]; }
void DropAi(APawn* pawn);

bool IsNetController(AController* c) {
    if (!c) return false;
    for (ObjRef<AController>& n : g_netController)
        if (c == n.Raw() && n.Get()) return true;
    return false;
}

int g_ownPossess = 0;
UFunction* g_possessedBy = nullptr;

void PossessedByNote(UObject* self, FFrame* stack) {
    if (!g_possessedBy || stack->Node != g_possessedBy || g_ownPossess || g_handover || !stack->Locals) return;
    APawn* ours = g.join.world.companion.Get();
    if (HostRole()) {
        ours = nullptr;
        for (Peer& p : g.peers)
            if (p.remote.pawn.Get() == self) ours = p.remote.pawn.Get();
    }
    if (!ours || self != ours) return;
    UObject* controller = *reinterpret_cast<UObject**>(stack->Locals);
    FFrame* caller = stack->PreviousFrame;
    static unsigned lines = 0;
    if (lines++ < 20)
        Log("net: %s possessed by %s outside our own handover (caller %s)", PathOf(ours).c_str(), FullName(controller).c_str(),
            caller && caller->Node ? PathOf(caller->Node).c_str() : "native");
}

void HostAttachNetController(Peer& p, APawn* pawn) {
    if (!pawn || IsNetController(pawn->Controller)) return;
    struct Own {
        Own() { ++g_ownPossess; }
        ~Own() { --g_ownPossess; }
    } own;
    AController* controller = NetControllerOf(p).Get();
    if (!controller) {
        controller = SpawnPassiveController(pawn);
        NetControllerOf(p) = controller;
        if (!controller) return Log("net host: WARNING no network controller (spawn failed)");
        Log("net host: network controller %s (slot %d)", FullName(controller).c_str(), p.slot);
    }
    DropAi(pawn);
    PossessWith(controller, pawn);
    if (pawn->Controller != controller) Log("net host: WARNING %s didn't take the network controller", PathOf(pawn).c_str());
}

struct {
    unsigned taken = 0, lines = 0;
} g_hostStasis;

void ForgetKeptRagdoll(APawn* p) {
    if (!p->bTickIsDisabled || p->bStatic || !p->IsA(ABioPawn::StaticClass()) || p->IsA(AVehicle::StaticClass())) return;
    if (Lying(p) || InGetUp(static_cast<ABioPawn*>(p))) return;
    if (p->PreStasisPhysicsState == proto::kPhysicsRigidBody || p->PreStasisPhysicsState == proto::kPhysicsSoftBody) p->PreStasisPhysicsState = 0;
}

void HostStasisTick(Peer& pl) {
    if (pl.remote.suspended) return;
    APawn* const p = pl.remote.pawn.Get();
    if (!p || p->bDeleteMe || !p->bTickIsDisabled || p->bStatic || !IsNetController(p->Controller)) return;
    HostEndCopyKnockdown(pl, "out of the game's streaming stasis");
    ForgetKeptRagdoll(p);
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AActor_execSetTickIsDisabled_Parms*>(parms)->bInDisabled = 0;
    CallSimple(p, L"SetTickIsDisabled", parms);
    ++g_hostStasis.taken;
    if (g_hostStasis.lines++ < 20)
        Log("net host: our copy of player 2's companion (id %u) was in the game's streaming stasis (our network controller isn't a player's): taken out "
            "(its tick on again; physics %u, kept as None by us)", pl.remote.id, static_cast<unsigned>(p->Physics));
}
void HostStasisTick() {
    if (!HostRole()) return;
    for (Peer& p : g.peers)
        if (p.who().conn) HostStasisTick(p);
}

std::string HostCopyText() {
    std::string out;
    for (Peer const& pl : g.peers) {
        APawn* const p = pl.remote.pawn.Get();
        if (!p) continue;
        char text[160];
        snprintf(text, sizeof text, ", tick off %d, physics %u (before a stasis %u), controller ", p->bTickIsDisabled ? 1 : 0, static_cast<unsigned>(p->Physics),
                 static_cast<unsigned>(p->PreStasisPhysicsState));
        char tail[96];
        snprintf(tail, sizeof tail, ", suspended %d", pl.remote.suspended ? 1 : 0);
        out += (out.empty() ? "" : "; ") + std::string("slot ") + std::to_string(pl.slot) + ": id " + std::to_string(pl.remote.id) + " " + PathOf(p) + text +
               FullName(p->Controller) + (IsNetController(p->Controller) ? " (ours)" : "") + tail;
    }
    if (out.empty()) return "host copy: none";
    return "host copy: " + out + ", stasis take-outs " + std::to_string(g_hostStasis.taken);
}

void AttachPassive(ClientActor& a) {
    APawn* pawn = a.local.Raw();
    if (pawn->Controller) return;
    AController* c = a.passive.Get();
    if (!c || c->Pawn) c = SpawnPassiveController(pawn);
    if (!c) {
        if (a.passiveFailed++ == 0) Log("net join: WARNING no passive controller for %s (spawn failed)", PathOf(pawn).c_str());
        return;
    }
    a.passive = c;
    PossessWith(c, pawn);
}

void DetachPassive(ClientActor& a, bool destroy) {
    alignas(16) unsigned char parms[32] = {};
    APawn* const local = a.local.Get();
    AController* current = local && IsPassiveController(local->Controller) ? local->Controller : nullptr;
    if (current) CallSimple(current, L"UnPossess", parms);
    if (!destroy) return;
    for (AController* c : {a.passive.Get() != current ? a.passive.Get() : nullptr, current}) {
        if (!c) continue;
        memset(parms, 0, sizeof parms);
        CallSimple(c, L"Destroy", parms);
    }
    a.passive = nullptr;
}

void HostDetachNetController(APawn* pawn) {
    if (!pawn || !IsNetController(pawn->Controller)) return;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(pawn->Controller, L"UnPossess", parms);
}

bool HoldAi(APawn* pawn) {
    HostDetachNetController(pawn);
    AController* c = pawn->Controller;
    if (c && !c->IsA(ABioAiController::StaticClass())) return false;
    alignas(16) unsigned char parms[32] = {};
    if (!c) {
        AController* ai = FreeHenchmanAi(pawn);
        if (ai) {
            reinterpret_cast<AController_eventPossess_Parms*>(parms)->inPawn = pawn;
            CallSimple(ai, L"Possess", parms);
            Log("net: %s now held by %s", PathOf(pawn).c_str(), FullName(pawn->Controller).c_str());
        } else {
            SpawnDefaultAi(pawn);
        }
        c = pawn->Controller;
        if (!c || !c->IsA(ABioAiController::StaticClass())) return false;
    }
    memset(parms, 0, sizeof parms);
    CallSimple(c, L"IsControllerPaused", parms);
    if (!reinterpret_cast<ABioAiController_eventIsControllerPaused_Parms*>(parms)->ReturnValue) {
        memset(parms, 0, sizeof parms);
        CallSimple(c, L"PauseController", parms);
    }
    return true;
}

void UnholdAi(APawn* pawn) {
    if (!pawn->Controller || !pawn->Controller->IsA(ABioAiController::StaticClass())) return;
    AController* const c = pawn->Controller;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(c, L"UnPauseController", parms);
    memset(parms, 0, sizeof parms);
    CallSimple(c, L"IsControllerPaused", parms);
    bool const paused = reinterpret_cast<ABioAiController_eventIsControllerPaused_Parms*>(parms)->ReturnValue != 0;
    char const* const state = c->StateFrame && c->StateFrame->StateNode && c->StateFrame->StateNode->Name.GetName() ? c->StateFrame->StateNode->Name.GetName() : "?";
    counters::Add(paused ? "net host: WARNING an AI left paused after its unhold" : "net host: an AI unheld (running)", PathOf(pawn), "%s in state %s", FullName(c).c_str(), state);
    Log("net host: %s's AI %s unheld: paused %d, state %s", PathOf(pawn).c_str(), FullName(c).c_str(), paused ? 1 : 0, state);
}

void DropAi(APawn* pawn) {
    if (!pawn->Controller || pawn->Controller->IsA(APlayerController::StaticClass())) return;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(pawn->Controller, L"UnPossess", parms);
}

void HostReleaseRemote(Peer& p, char const* why) {
    HostUseReset(p, why);
    if (!p.remote.pawn.Kept()) return;
    APawn* pawn = p.remote.pawn.Get();
    AController* game = pawn && pawn->Controller && pawn->Controller->IsA(ABioAiController::StaticClass()) ? pawn->Controller : nullptr;
    if (game) {
        Log("net host: id %u left with the game's controller %s (%s)", p.remote.id, FullName(game).c_str(), why);
    } else if (pawn) {
        CoverGiveBack(pawn, p.remote.cover, why);
        alignas(16) unsigned char parms[32] = {};
        if (pawn->Physics != proto::kPhysicsInterpolating && !LeftDown(pawn, "its release to our AI")) {
            reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 1;
            CallSimple(pawn, L"SetPhysics", parms);
            pawn->Velocity = {};
            pawn->Acceleration = {};
        }
        EndHold(p.remote.hold);
        if (!HoldAi(pawn))
            Log("net host: WARNING id %u has no AI to go back to (%s): it stands without a controller", p.remote.id, why);
        UnholdAi(pawn);
        Log("net host: id %u released to AI (%s), controller %s", p.remote.id, why, FullName(pawn->Controller).c_str());
    }
    p.remote = {};
}

void HostSendScene(bool scene);

void HostControlRequest(Peer& p, uint32_t id) {
    HostActor const* actor = nullptr;
    for (HostActor const& a : g.hostActors)
        if (a.id == id) actor = &a;
    char const* refusal = nullptr;
    APawn* const asked = actor ? actor->pawn.Get() : nullptr;
    if (!actor || actor->kind != proto::ActorKind::SquadMember || !asked)
        refusal = "not a squad member";
    else if (id != p.offered)
        refusal = "not the companion we offered";
    else if (OtherPlayerDrives(p, asked))
        refusal = "another client controls a companion";
    else if (asked->Controller && asked->Controller->IsA(APlayerController::StaticClass()))
        refusal = "possessed by the local player";
    if (!refusal && p.remote.pawn.Kept() && p.remote.id != id) HostReleaseRemote(p, "switching companion");
    APawn* pawn = refusal ? nullptr : asked;
    bool const picked = pawn && p.picked && actor->tag == p.character;
    if (pawn) p.picked = false, p.offerTurnedDown = false;
    if (pawn) p.character = actor->tag, p.chosen.clear(), p.chosenBefore.clear();
    if (pawn && p.remote.pawn.Get() != pawn) p.remote.hold = {}, p.remote.down = {};
    if (pawn && LocalStoryMode() && !IsNetController(pawn->Controller)) {
        p.remote.id = id;
        p.remote.pawn = pawn;
        p.remote.suspended = true;
        Log("net host: id %u (%s) granted during our scene: %s, our squad[%u]: the game keeps it until the scene ends (controller %s, physics %u; slot %d)",
            id, PathOf(pawn).c_str(), SquadTag(pawn).c_str(), actor->squadIndex, FullName(pawn->Controller).c_str(), pawn->Physics, p.slot);
    } else if (pawn) {
        alignas(16) unsigned char parms[32] = {};
        HostAttachNetController(p, pawn);
        APawn* shepard = Shepard();
        if (shepard && !LocalStoryMode()) {
            float dx = pawn->Location.X - shepard->Location.X, dy = pawn->Location.Y - shepard->Location.Y;
            if (dx * dx + dy * dy > kCompanionFarUnits * kCompanionFarUnits) {
                float const was = std::sqrt(dx * dx + dy * dy);
                EndKnockdown(pawn, "the client's companion", id, "before its move next to Shepard");
                if (PlaceNextToShepard(pawn, shepard)) Log("net host: id %u was %.0f units from Shepard; placed next to him", id, was);
                else Log("net host: WARNING id %u is %.0f units from Shepard, and no spot next to him took it", id, was);
            }
        }
        if (!LeftDown(pawn, "its grant")) CallSimple(pawn, L"SetPhysics", parms);
        p.remote.id = id;
        p.remote.pawn = pawn;
        p.remote.forceNext = true, p.remote.forceWhy = " (asked: the grant)";
        HostDrivenAt(p, pawn);
        Log("net host: id %u (%s) now controlled by the client: %s, our squad[%u], slot %d", id, PathOf(pawn).c_str(), SquadTag(pawn).c_str(), actor->squadIndex,
            p.slot);
    } else {
        Log("net host: control of id %u refused: %s (slot %d)", id, refusal, p.slot);
        if (id == p.offered) p.offerTurnedDown = true;
    }
    SendMsg(p.who().conn, proto::ControlGrant{id, !refusal, picked});
}

void LogMatineeCast(char const* who) {
    kismet::ForEachLoadedOp([&](USequenceOp* o) {
        if (!o->IsA(USeqAct_Interp::StaticClass())) return true;
        auto* interp = static_cast<USeqAct_Interp*>(o);
        if (!interp->bIsPlaying) return true;
        std::string cast;
        for (unsigned k = 0; k < interp->GroupInst.Count(); ++k) {
            UInterpGroupInst* gi = interp->GroupInst.GetData()[k];
            if (!gi || !gi->GroupActor || !gi->GroupActor->IsA(APawn::StaticClass())) continue;
            char const* group = gi->Group ? gi->Group->GroupName.GetName() : nullptr;
            cast += std::string(" ") + (group ? group : "?") + "=" + PathOf(gi->GroupActor);
        }
        Log("net %s: matinee %s at %.1f s, pawns:%s", who, PathOf(o).c_str(), interp->Position, cast.empty() ? " none" : cast.c_str());
        return true;
    });
}

void LogSquadAtScene(char const* who) {
    LogMatineeCast(who);
    g.castLogMs = NowMs() + 2000;
    ABioPlayerSquad* squad = PlayerSquad();
    if (!squad) return;
    for (unsigned m = 0; m < squad->Members.Count(); ++m) {
        APawn* p = squad->Members.GetData()[m].SquadMember;
        if (!p) continue;
        char const* tag = p->Tag.GetName();
        Log("net %s: scene start, squad[%u] %s at (%.0f, %.0f, %.0f) hidden %d physics %u collide %d/%d controller %s", who, m,
            tag ? tag : "?", p->Location.X, p->Location.Y, p->Location.Z, p->bHidden, p->Physics, p->bCollideWorld,
            p->bCollideActors, FullName(p->Controller).c_str());
    }
}

void LogRemoteState(Peer& pl, char const* when) {
    APawn* p = pl.remote.pawn.Raw();
    APawn* shepard = Shepard();
    Log("net host: companion %s: at (%.0f, %.0f, %.0f) hidden %d physics %u collide %d/%d controller %s; Shepard at (%.0f, %.0f, %.0f)",
        when, p->Location.X, p->Location.Y, p->Location.Z, p->bHidden, p->Physics, p->bCollideWorld, p->bCollideActors,
        FullName(p->Controller).c_str(), shepard ? shepard->Location.X : 0, shepard ? shepard->Location.Y : 0,
        shepard ? shepard->Location.Z : 0);
}

void HostSendScene(bool scene) {
    if (scene == g.hostSceneSent) return;
    g.hostSceneSent = scene;
    g_records.Stamp(proto::SpectateState{scene});
    if (scene) Log("net host: scene began (snapshot %u; they go on through it)", g.sequence);
    else Log("net host: scene over");
    if (scene) LogSquadAtScene("host");
}

void HostSetStory(Peer& p, bool story) {
    Handover guard;
    APawn* pawn = p.remote.pawn.Raw();
    p.remote.suspended = story;
    alignas(16) unsigned char parms[32] = {};
    if (story) {
        if (!LeftDown(pawn, "a scene's start")) {
            reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 1;
            CallSimple(pawn, L"SetPhysics", parms);
            pawn->Velocity = {}, pawn->Acceleration = {};
        }
        EndHold(p.remote.hold);
        p.remote.down = {};
        CoverGiveBack(pawn, p.remote.cover, "a scene's start");
        if (!HoldAi(pawn)) Log("net host: WARNING id %u has no AI for the scene: it stands without a controller", p.remote.id);
        UnholdAi(pawn);
    } else {
        HostAttachNetController(p, pawn);
        if (!LeftDown(pawn, "a scene's end")) CallSimple(pawn, L"SetPhysics", parms);
        p.remote.forceNext = true, p.remote.forceWhy = " (asked: a scene's end)";
        HostDrivenAt(p, pawn);
    }
    HostSendScene(story);
    Log("net host: story mode %s, companion id %u %s (controller %s)", story ? "began" : "ended", p.remote.id,
        story ? "given to its AI" : "taken back", FullName(pawn->Controller).c_str());
    if (story) {
        LogRemoteState(p, "at the scene's start");
        p.remote.storyCheckMs = NowMs() + 2000;
    }
}

void HostSendForcedMove(Peer& p, proto::MoveReason reason) {
    APawn* pawn = p.remote.pawn.Raw();
    ++p.remote.epoch;
    ++p.remote.forcedMoves;
    proto::ForcedMove msg;
    msg.id = p.remote.id, msg.epoch = p.remote.epoch, msg.yaw = pawn->Rotation.Yaw, msg.reason = reason;
    FillPlace(pawn, msg.place, &msg.baseKey);
    if (msg.baseKey) msg.moverPath = PathOf(movers::Here(msg.baseKey));
    if (HostActor* a = HostActorById(p.remote.id)) HostEnsureAnnounced(*a);
    g_records.Stamp(msg);
    p.remote.interp = Interp{};
    HostDrivenAt(p, pawn);
}

void WatchCopyKnockdown(Peer& pl, APawn* pawn) {
    UObject const*& lastPawn = pl.remote.knockWatch.pawn;
    int(&last)[6] = pl.remote.knockWatch.last;
    if (!pawn->IsA(ABioPawn::StaticClass())) return;
    auto* p = static_cast<ABioPawn*>(pawn);
    UBioPawnBehavior* const b = p->m_oBehavior;
    int const now[6] = {b ? b->m_nALLEnabled : -99, b ? b->m_nQueueEnabled : -99, b ? b->m_nStackEnabled : -99, b ? b->m_nPowersEnabled : -99,
                        p->m_eRagdollRecoverState, static_cast<int>(p->m_bRagdollRecoveryDisabledAIAbilities)};
    if (lastPawn == pawn && std::memcmp(now, last, sizeof now) == 0) return;
    bool const first = lastPawn != pawn;
    lastPawn = pawn, std::memcpy(last, now, sizeof now);
    if (g_copyWatchLogged++ < kCopyWatchLogged)
        Log("net host: the client's companion id %u's knockdown state %s: %s", pl.remote.id, first ? "(its watch's first)" : "changed",
            KnockdownState(pawn).c_str());
}

void HostEndCopyKnockdown(Peer& p, char const* why) {
    APawn* const pawn = p.remote.pawn.Get();
    if (!pawn || p.remote.suspended || !IsNetController(pawn->Controller)) return;
    if (!pawn->IsA(ABioPawn::StaticClass()) || !(Lying(pawn) || InGetUp(static_cast<ABioPawn*>(pawn)))) return;
    bool const teleported = pawn->bJustTeleported;
    EndKnockdown(pawn, "the client's companion", p.remote.id, why, &p.remote.hold.endWarned);
    pawn->bJustTeleported = teleported ? 1 : 0;
}

constexpr float kCopyDownLateS = 10;
void HostCopyDown(Peer& p, APawn* pawn, proto::ActorState const* own) {
    auto& w = p.remote.down;
    ABioWorldInfo* const world = World();
    if (!Lying(pawn) || IsDead(pawn) || !pawn->IsA(ABioPawn::StaticClass()) || pawn->IsA(AVehicle::StaticClass()) || !world) {
        if (w.sinceMs != 0) Log("net host: the client's companion id %u's wait on the ground over after %.0f ms: %s", p.remote.id, NowMs() - w.sinceMs, KnockdownState(pawn).c_str());
        w = {};
        return;
    }
    double const now = NowMs();
    if (w.sinceMs == 0) {
        w.sinceMs = now;
        Log("net host: the client's companion id %u fell here: it stays down until player %d's own is up (their state's physics %d); %s", p.remote.id, p.slot + 1,
            own ? own->physics : -1, KnockdownState(pawn).c_str());
    }
    uint32_t const knocks = knockrecord::Knocks(p.remote.id);
    if (w.knocks != knocks) w.knocks = knocks, w.placed = w.saidUp = false;
    if (!w.placed)
        if (SampleOf at; OurKismetPosition(&at)) w.world = at.kismetWorld, w.pass = at.pass, w.placed = true;
    bool const had = knockrecord::PartnerHadAll(p.slot, p.remote.id);
    bool const up = own && own->physics != proto::kPhysicsRigidBody && own->physics != proto::kPhysicsSoftBody;
    if (had && w.hadMs == 0) w.hadMs = now;
    if ((had && up) || g_testKnockNoStay) {
        if (!std::exchange(w.saidUp, true))
            Log("net host: the client's companion id %u stands up with player %d's own: down here %.0f ms, their fall known after %.0f ms", p.remote.id, p.slot + 1,
                now - w.sinceMs, w.hadMs != 0 ? w.hadMs - w.sinceMs : -1.0);
        HostEndCopyKnockdown(p, "as its player's is up");
        if (!Lying(pawn)) w = {};
        return;
    }
    static_cast<ABioPawn*>(pawn)->m_fRagdollStartTime = world->GameTimeSeconds + 1.0f;
    bool const missing = !had && up && w.placed && p.remote.seenWorld == w.world && p.remote.seenPass > w.pass + 1;
    if (!missing) w.missingAt = -1;
    else if (w.missingAt < 0) w.missingAt = GameTime();
    if (missing && GameTime() - w.missingAt > kCopyDownLateS && !std::exchange(w.warned, true)) {
        Log("net host: WARNING the client's companion id %u lies here for %.0f s and player %d's own stands: a knockdown of ours it never had (ours %u, theirs at pass %u, "
            "ours fell at %u)", p.remote.id, (now - w.sinceMs) / 1000, p.slot + 1, knocks, p.remote.seenPass, w.pass);
        DivergedHere("a player's companion lies on the host and stands in its player's game");
    }
}

void HostApplyRemote(Peer& pl, double now) {
    if (!pl.remote.pawn.Kept()) return;
    APawn* const pawn = pl.remote.pawn.Get();
    if (pl.remote.releaseOwed || !pawn) {
        if (!pawn && !pl.remote.releaseOwed) Log("net host: the client's companion id %u is gone with its world", pl.remote.id);
        return HostReleaseRemote(pl, pawn ? "no longer in our squad" : "its pawn is gone");
    }
    WatchCopyKnockdown(pl, pawn);
    bool story = LocalStoryMode();
    if (!story && !pl.remote.suspended && !IsNetController(pawn->Controller)) {
        if (!pl.remote.restoreTried) {
            pl.remote.restoreTried = true;
            std::string const was = FullName(pawn->Controller);
            HostAttachNetController(pl, pawn);
            if (IsNetController(pawn->Controller)) Log("net host: companion id %u had controller %s, not the network one: ours again", pl.remote.id, was.c_str());
            else Log("net host: WARNING companion id %u has controller %s, and the network controller couldn't take it", pl.remote.id, was.c_str());
        }
    } else if (IsNetController(pawn->Controller)) {
        pl.remote.restoreTried = false;
    }
    if (pl.remote.suspended) {
        if (pl.remote.storyCheckMs && now >= pl.remote.storyCheckMs) {
            pl.remote.storyCheckMs = 0;
            LogRemoteState(pl, "2 s into the scene");
        }
        return;
    }
    proto::ActorState const* own = pl.remote.interp.Latest(pl.remote.id);
    uint8_t const truth = pawn->Physics == 7 ? 7 : own ? own->physics : proto::kPhysicsUnknown;
    HostCopyDown(pl, pawn, own);
    if (!HoldDriven(pawn, pl.remote.hold, pl.remote.id, "the client's companion", truth, nullptr)) {
        pl.remote.baseRecord = pl.remote.baseRecordSnapshot = 0;
        pl.remote.cover.asking = true;
        if (proto::ActorState const* st = pl.remote.interp.Latest(pl.remote.id, &pl.remote.weaponSnapshot))
            ApplyWeaponState(pawn, *st, pl.remote.requestedSlot, pl.remote.requestedAction), ApplyAim(pawn, *st);
        return;
    }
    bool const byOurGame = pawn->bJustTeleported || pl.remote.hold.found != 0;
    FVector placeNow{};
    bool const placed = pl.remote.haveDriven && riders::In(pawn, pl.remote.lastDriven.baseKey, &placeNow);
    float const dx = placed ? placeNow.X - pl.remote.lastDriven.place.X : 0, dy = placed ? placeNow.Y - pl.remote.lastDriven.place.Y : 0,
                dz = placed ? placeNow.Z - pl.remote.lastDriven.place.Z : 0;
    float const off = std::sqrt(dx * dx + dy * dy + dz * dz);
    bool const moved = placed && off > kRoundingUnits;
    bool const moverGone = pl.remote.haveDriven && !placed;
    if (pl.remote.forceNext || (byOurGame && (moved || moverGone))) {
        char const* const why = pl.remote.forceNext ? pl.remote.forceWhy : moverGone ? " (its last drive's mover is gone: no distance)" : "";
        bool const teleported = pawn->bJustTeleported;
        pl.remote.forceNext = false, pl.remote.forceWhy = "", pl.remote.inSweep = false;
        uint32_t const drivenKey = pl.remote.lastDriven.baseKey;
        HostSendForcedMove(pl, proto::MoveReason::Game);
        SampleOf pos{};
        bool const havePos = OurKismetPosition(&pos);
        Log("net host: id %u moved by the game %.2f units%s -> forced move, epoch %u, at (%.0f, %.0f, %.0f): physics found %u, "
            "bJustTeleported %u, base %s (the drive's key %08x), pass %u of world %u",
            pl.remote.id, off, why, pl.remote.epoch, pawn->Location.X, pawn->Location.Y, pawn->Location.Z, pl.remote.hold.found,
            teleported ? 1u : 0u, FullName(pawn->Base).c_str(), drivenKey, havePos ? pos.pass : 0u,
            havePos ? static_cast<unsigned>(pos.kismetWorld) : 0u);
        if (AController* c = pawn->Controller) {
            alignas(16) unsigned char parms[32] = {};
            bool paused = false;
            if (c->IsA(ABioAiController::StaticClass())) {
                CallSimple(c, L"IsControllerPaused", parms);
                paused = reinterpret_cast<ABioAiController_eventIsControllerPaused_Parms*>(parms)->ReturnValue != 0;
            }
            APawn* shepard = Shepard();
            float sx = shepard ? pawn->Location.X - shepard->Location.X : 0, sy = shepard ? pawn->Location.Y - shepard->Location.Y : 0;
            Log("net host:   controller %s state %s paused %d, physics %u (before our hold), %.0f units from Shepard", FullName(c).c_str(),
                c->GetStateName().GetName(), paused, pl.remote.hold.found, std::sqrt(sx * sx + sy * sy));
        }
        return;
    }
    bool const sweep = moved;
    Placement at;
    FVector vel;
    FRotator rot;
    SampleOf of;
    if (!pl.remote.interp.Sample(pl.remote.id, now, &at, &rot, &vel, nullptr, &of)) return;
    if (sweep) {
        if (!pl.remote.inSweep) {
            ++pl.remote.sweeps;
            if (pl.remote.sweepLines++ < 20)
                Log("net host: id %u %.1f units off our last drive with no teleport of ours since (physics found %u): a sweep (a blocked "
                    "carry, a push), not a move of our game's, driven back", pl.remote.id, off, pl.remote.hold.found);
        }
        ++pl.remote.sweepFrames;
    }
    pl.remote.inSweep = sweep;
    if (proto::ActorState const* st = pl.remote.interp.Latest(pl.remote.id); st && !cover::CopyApplyOff()) ApplyCoverState(pawn, *st, pl.remote.cover);
    Drove const drove = DrivePawn(pawn, at, rot, vel, of.desiredSpeed, of.sprint);
    if (drove == Drove::NotHere) MoverAbsent(pawn, at.baseKey, of, pl.remote.id, "the client's companion");
    else if (drove == Drove::Failed) ++g.setLocationFailed;
    if (proto::ActorState const* st = pl.remote.interp.Latest(pl.remote.id, &pl.remote.weaponSnapshot))
        ApplyWeaponState(pawn, *st, pl.remote.requestedSlot, pl.remote.requestedAction);
    if (proto::ActorState const* st = pl.remote.interp.Latest(pl.remote.id)) ApplyAim(pawn, *st);
    HostDrivenAt(pl, pawn);
    if (drove != Drove::NotHere)
        pl.remote.baseRecord = movers::KeyOf(pawn->Base), pl.remote.baseRecordSnapshot = of.snapshot;
    pl.remote.lastSpeed = std::sqrt(vel.X * vel.X + vel.Y * vel.Y);
    ++pl.remote.applied;
}

bool JoinInScene();
void JoinSetStory(bool ownStory);

bool g_testPossessFail = false;

void JoinGranted(proto::ControlGrant const& grant) {
    if (!g.join.active || grant.id != g.join.world.controlledId) return;
    if (!Other().load.settled)
        return Log("net join: control of id %u %s during our load: dropped (we ask again in our new world)", grant.id,
                   grant.granted ? "granted" : "refused");
    if (!grant.granted) {
        Log("net join: host refused control of id %u; spectating", grant.id);
        g.join.world.refused.insert(grant.id);
        g.join.world.requested = false;
        g.join.world.controlledId = 0;
        return;
    }
    APawn* shepard = Shepard();
    auto granted = g.clientActors.find(grant.id);
    APawn* pawn = granted != g.clientActors.end() ? ClientActorFor(grant.id) : nullptr;
    bool scene = JoinInScene();
    bool const testRefused = g_testPossessFail && !scene && pawn && shepard && g_possessPawn;
    if (testRefused) g_testPossessFail = false;
    if (!g_possessPawn || !pawn || !shepard || (!scene && (testRefused || !g_possessPawn(pawn)))) {
        SendMsg(link::ToHost(), proto::ControlReturn{grant.id});
        g.join.world.requested = false, g.join.world.controlledId = 0;
        if (pawn) g.join.world.refused.insert(grant.id);
        char const* cause = !pawn ? "its pawn isn't here (gone since our request)" : !shepard ? "no Shepard here"
                            : !g_possessPawn ? "no possess function" : testRefused ? "the game's possess refused it (net test possessfail)"
                                                                                 : "the game's possess refused it";
        return Log("net join: WARNING local possess of id %u (%s) failed: %s; handed back to the host's AI, asked again %s", grant.id,
                   granted != g.clientActors.end() ? granted->second.path.c_str() : "?", cause,
                   pawn ? "at the host's next offer of it or a new world" : "once our squad has the member the host offers");
    }
    g.join.epoch = 0;
    if (g.join.character != granted->second.path)
        Log("net join: we now play %s (we played %s)", granted->second.path.c_str(), g.join.character.empty() ? "nobody yet" : g.join.character.c_str());
    g.join.character = granted->second.path;
    if (granted->second.kind == proto::ActorKind::SquadMember) {
        bool const askedFor = granted->second.path == g.join.asked;
        g.join.asked.clear();
        if (grant.picked || askedFor) RememberCompanion(granted->second.path);
        else Log("net join: our companion %s not remembered: the host's rule gave it, not player 2's pick", granted->second.path.c_str());
    }
    APlayerController* pc = LocalPlayerController();
    g.join.world.companion = scene ? pawn : (pc ? pc->Pawn : nullptr);
    g.join.world.taken = !scene;
    g.join.world.repossessTried = false;
    g.join.world.shepard = shepard;
    alignas(16) unsigned char parms[32] = {};
    if (!scene && !LeftDown(shepard, "our grant")) CallSimple(shepard, L"SetPhysics", parms);
    g.join.world.granted = true;
    g.join.world.grantScreens = partyselect::Confirmed();
    g.join.world.grantTag = SquadTag(pawn), g.join.world.grantName = CompanionName(pawn);
    g.join.world.spectateScene = false;
    for (auto const& [id, a] : g.clientActors)
        if (a.kind == proto::ActorKind::Player) g.join.world.shepardId = id;
    if (scene) {
        Log("net join: control of id %u (%s) granted during a scene: possessed when it ends", grant.id, PathOf(pawn).c_str());
        if (!g.join.world.ownStory) JoinSetStory(true);
        return;
    }
    Log("net join: controlling id %u = %s; Shepard id %u is a puppet", grant.id, FullName(g.join.world.companion.Held()).c_str(),
        g.join.world.shepardId);
    animbranch::WatchOwnAfter("our grant's possess", g.join.world.companion.Get());
    ControlsWatch("our grant's possess");
}

enum class Destination {
    Shown,
    Coming,
    Never,
};

Destination DestinationAt(FVector const& spot, std::string* waiting) {
    waiting->clear();
    AreasEnsure();
    std::vector<std::string> areas;
    for (ABioTriggerStream* v : g.areas.volumes)
        if (std::string a = AreaOfVolumeAt(v, spot); !a.empty() && std::none_of(areas.begin(), areas.end(), [&](std::string const& b) { return !_stricmp(a.c_str(), b.c_str()); }))
            areas.push_back(a);
    if (areas.empty()) return Destination::Shown;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    bool anyVisible = false, lost = false;
    for (unsigned i = 0; world && i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        if (!name) continue;
        bool const ofArea = std::any_of(areas.begin(), areas.end(), [&](std::string const& a) {
            return !_strnicmp(name, a.c_str(), a.size()) && (!name[a.size()] || name[a.size()] == '_');
        });
        if (!ofArea) continue;
        if (levelstate::Visible(levelstate::StageOf(l))) {
            anyVisible = true;
            continue;
        }
        bool known = false;
        if (!lockstep::HostAsksShow(name, &known)) continue;
        bool completed = false;
        if (lockstep::HostShowsSetUp(name, &known) && !lockstep::OurShowComing(name)) completed = true, lost = true;
        *waiting += std::string(waiting->empty() ? "" : " ") + name + (completed ? " (the host's show completed, ours not asked here)" : "");
    }
    if (lost) return Destination::Never;
    if (!waiting->empty()) return Destination::Coming;
    return anyVisible ? Destination::Shown : Destination::Never;
}

void EndHeldMove(char const* why) {
    auto& h = g.join.world.heldMove;
    if (!h.on) return;
    h.on = false;
    APawn* p = h.pawn.Get();
    bool const down = LeftDown(p, "the end of a held forced move");
    if (p && !down) {
        alignas(16) unsigned char parms[32] = {};
        reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = h.physics;
        CallSimple(p, L"SetPhysics", parms);
    }
    Log("net join: the held forced move epoch %u ended after %.0f ms (%s): %s", h.msg.epoch, NowMs() - h.sinceMs, why,
        !p ? "its companion is gone" : down ? "its companion lies knocked down" : "its companion's physics given back");
    h.pawn = nullptr;
}

void HoldForcedMove(proto::ForcedMove const& msg, APawn* p, std::string const& waiting, FVector const& spotAt) {
    auto& h = g.join.world.heldMove;
    if (!h.on) {
        EndKnockdown(p, "our companion", msg.id, "before the wait for the host's forced move");
        h.pawn = p, h.physics = p->Physics, h.sinceMs = NowMs();
        alignas(16) unsigned char parms[32] = {};
        reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 0;
        CallSimple(p, L"SetPhysics", parms);
    }
    bool const logged = h.on && h.waiting == waiting;
    h.on = true, h.msg = msg, h.waiting = waiting;
    counters::Add("net join: the host's forced move held: its destination's level still coming here", waiting);
    if (!logged)
        Log("net join: forced move epoch %u at gap %u to (%.0f, %.0f, %.0f) held: its levels %s are asked shown by the host and not visible here "
            "yet (our show follows the host's completion); our companion waits with its physics off",
            msg.epoch, msg.at.gap, spotAt.X, spotAt.Y, spotAt.Z, waiting.c_str());
}

void ApplyForcedMove(proto::ForcedMove const& msg, APawn* p, Placement const& at, FVector const& spotAt);

void ClientHeldMoveTick() {
    auto& w = g.join.world;
    auto& h = w.heldMove;
    if (!h.on) return;
    APawn* p = w.companion.Get();
    if (!w.granted || !p || p != h.pawn.Get() || h.msg.id != w.controlledId)
        return EndHeldMove(!w.granted ? "we no longer control a companion" : !p ? "our companion is gone" : "we control another companion");
    if (!lockstep::Driven()) return;
    Placement const at{h.msg.baseKey, {h.msg.place[0], h.msg.place[1], h.msg.place[2]}};
    FVector spotAt;
    proto::ForcedMove const msg = h.msg;
    if (!WorldOf(at, &spotAt)) {
        EndHeldMove("its mover left our world");
        return ClientOnForcedMove(msg);
    }
    std::string waiting;
    Destination const d = DestinationAt(spotAt, &waiting);
    if (d == Destination::Coming) return;
    EndHeldMove(d == Destination::Shown ? "its destination is shown here" : "its destination never shows here");
    if (d == Destination::Never) {
        ladder::Diverged("the held forced move's destination never shows here");
        Log("net join: the held forced move epoch %u at gap %u: its spot (%.0f, %.0f, %.0f) never shows here (%s): applied", msg.epoch, msg.at.gap,
            spotAt.X, spotAt.Y, spotAt.Z, waiting.empty() ? "none of the host's asks shows it" : waiting.c_str());
    }
    ApplyForcedMove(msg, p, at, spotAt);
}

void ClientOnForcedMove(proto::ForcedMove const& msg) {
    auto& w = g.join.world;
    APawn* p = w.companion.Get();
    if (!w.granted || msg.id != w.controlledId || !p)
        return Log("net join: forced move epoch %u for id %u at gap %u dropped: %s", msg.epoch, msg.id, msg.at.gap,
                   w.granted && msg.id == w.controlledId ? "our companion is gone" : "we don't control that companion");
    Placement const at{msg.baseKey, {msg.place[0], msg.place[1], msg.place[2]}};
    FVector spotAt;
    if (!WorldOf(at, &spotAt)) {
        EndHeldMove("superseded by a move onto a mover that isn't here");
        ladder::Diverged("the host's forced move names a mover that isn't here");
        return Log("net join: forced move epoch %u at gap %u onto %s (%08x): that mover isn't here", msg.epoch, msg.at.gap, msg.moverPath.c_str(), msg.baseKey);
    }
    std::string waiting;
    Destination const d = DestinationAt(spotAt, &waiting);
    if (d == Destination::Coming) return HoldForcedMove(msg, p, waiting, spotAt);
    if (d == Destination::Never) {
        ladder::Diverged("the host's forced move goes into an area that doesn't show here");
        Log("net join: forced move epoch %u at gap %u: its spot (%.0f, %.0f, %.0f) never shows here (%s): applied", msg.epoch, msg.at.gap, spotAt.X,
            spotAt.Y, spotAt.Z, waiting.empty() ? "none of the host's asks shows it" : waiting.c_str());
    }
    if (w.heldMove.on) {
        Log("net join: the held forced move epoch %u superseded by epoch %u", w.heldMove.msg.epoch, msg.epoch);
        EndHeldMove("superseded");
    }
    ApplyForcedMove(msg, p, at, spotAt);
}

void ApplyForcedMove(proto::ForcedMove const& msg, APawn* p, Placement const& at, FVector const& spotAt) {
    auto& w = g.join.world;
    if (w.ownStory) Log("net join: forced move epoch %u at gap %u applies in our own scene (the host's had ended)", msg.epoch, msg.at.gap);
    FVector was = p->Location;
    EndKnockdown(p, "our companion", msg.id, "before the host's forced move");
    FRotator rot = p->Rotation;
    rot.Yaw = msg.yaw;
    DrivePawn(p, at, rot, {}, -1, false);
    if (APlayerController* pc = LocalPlayerController()) pc->Rotation.Yaw = msg.yaw;
    g.join.epoch = msg.epoch;
    ++g.join.forcedMoves;
    g.join.world.haveStood = false;
    bool const catchUp = msg.reason == proto::MoveReason::CatchUp, locked = msg.reason == proto::MoveReason::DoorsLocked;
    if (catchUp) notice::Info(text::W(text::GameId::TeleportedToShepard), text::W(text::Id::TeleportedAreaUnloaded), notice::kShortMs);
    if (locked) notice::Info(text::W(text::GameId::TeleportedToShepard), text::W(text::GameId::TeleportedDoorsLocked), notice::kShortMs);
    Log("net join: forced move to (%.0f, %.0f, %.0f)%s%s, epoch %u%s at gap %u (our companion was at (%.0f, %.0f, %.0f))", spotAt.X, spotAt.Y, spotAt.Z,
        msg.baseKey ? " on " : "", msg.baseKey ? msg.moverPath.c_str() : "", msg.epoch,
        catchUp ? " (left behind: brought to Shepard)" : locked ? " (shut out by a locked door: brought to Shepard)" : "", msg.at.gap, was.X, was.Y,
        was.Z);
    ControlsWatch("the host's forced move");
}

UFunction* g_fellOutOfWorld = nullptr;
UFunction* g_outsideWorldBounds[2] = {};

bool OutOfWorldNow(APawn* p, float* killZ = nullptr) {
    constexpr float kHalfWorld = 262144.0f;
    APlayerController* pc = LocalPlayerController();
    float const kz = pc && pc->WorldInfo ? pc->WorldInfo->KillZ : -kHalfWorld;
    if (killZ) *killZ = kz;
    if (p->Location.Z < kz) return true;
    FVector o = p->Location, e{};
    if (UPrimitiveComponent* c = p->CollisionComponent) o = c->Bounds.Origin, e = c->Bounds.BoxExtent;
    return std::fabs(o.X) + e.X > kHalfWorld || std::fabs(o.Y) + e.Y > kHalfWorld || std::fabs(o.Z) + e.Z > kHalfWorld;
}

bool HostVoidScriptOverride(Peer& p, UObject* self, UStruct* node) {
    APawn* const copy = p.remote.pawn.Get();
    if (!copy || self != copy || !IsNetController(copy->Controller)) return false;
    bool const fell = node == g_fellOutOfWorld;
    auto& f = p.remote.fell;
    if (!f.pending) {
        f.pending = true;
        f.collision = CollisionBits(copy);
    }
    static unsigned lines = 0;
    counters::Add("net host: the client's companion's copy", fell ? "FellOutOfWorld swallowed" : "OutsideWorldBounds swallowed");
    if (lines++ < 20) {
        float killZ = 0;
        bool const out = OutOfWorldNow(copy, &killZ);
        Log("net host: the client's companion's copy: %s at (%.0f, %.0f, %.0f), physics %u, its body %s the world now "
            "(KillZ %.0f): swallowed, the client's game answers its falls and our copy follows its states",
            fell ? "FellOutOfWorld" : "OutsideWorldBounds", copy->Location.X, copy->Location.Y, copy->Location.Z, copy->Physics,
            out ? "outside" : "inside", killZ);
    }
    return true;
}

bool ClientCarVoidScriptOverride(UObject* self, UStruct* node) {
    mako::Role const role = mako::OurRole();
    if (role == mako::Role::None || !self || self != mako::OurCar()) return false;
    auto* car = static_cast<APawn*>(self);
    char const* const event = node == g_fellOutOfWorld ? "FellOutOfWorld swallowed" : "OutsideWorldBounds swallowed";
    if (role == mako::Role::Driver) {
        counters::Add("net join: our driven car", event);
        static unsigned driven = 0;
        if (driven++ < 20)
            Log("net join: WARNING our driven car %s: %s at (%.0f, %.0f, %.0f): the host's car decides, ours left the world alone",
                PathOf(car).c_str(), event, car->Location.X, car->Location.Y, car->Location.Z);
        ladder::Diverged("our driven car left the world on its own");
        return true;
    }
    counters::Add("net join: our copy of the host's car", event);
    static unsigned lines = 0;
    if (lines++ < 20) {
        float killZ = 0;
        bool const out = OutOfWorldNow(car, &killZ);
        Log("net join: WARNING our copy of the host's car %s: %s at (%.0f, %.0f, %.0f), physics %u, its body %s the world (KillZ %.0f): the "
            "host's car decides, ours left the world alone",
            PathOf(car).c_str(), event, car->Location.X, car->Location.Y, car->Location.Z, static_cast<unsigned>(car->Physics),
            out ? "outside" : "inside", killZ);
    }
    ladder::Diverged("our copy of the host's car left the world on its own");
    return true;
}

struct PuppetFall {
    ObjRef<APawn> pawn;
    uint8_t collision = 0;
    bool fell = false;
    FVector at{};
    unsigned events = 0;
};
std::vector<PuppetFall> g_puppetFalls;
unsigned g_puppetFallLines = 0;

bool ClientPuppetVoidScriptOverride(UObject* self, UStruct* node) {
    if (!self || !self->IsA(APawn::StaticClass())) return false;
    auto* const p = static_cast<APawn*>(self);
    if (p->Controller && p->Controller->IsA(APlayerController::StaticClass())) return false;
    if (p == g.join.world.companion.Get() && g.join.world.fell.gaveUp) return false;
    auto it = std::find_if(g_puppetFalls.begin(), g_puppetFalls.end(), [&](PuppetFall const& f) { return f.pawn.Is(p); });
    if (it == g_puppetFalls.end()) {
        g_puppetFalls.push_back({});
        it = std::prev(g_puppetFalls.end());
        it->pawn = p, it->collision = CollisionBits(p), it->fell = node == g_fellOutOfWorld, it->at = p->Location;
    }
    ++it->events;
    counters::Add("net join: a pawn whose life is the host's left our world:", node == g_fellOutOfWorld ? "FellOutOfWorld swallowed" : "OutsideWorldBounds swallowed",
                  "%s", PathOf(p).c_str());
    return true;
}

void ClientPuppetFallTick() {
    if (g_puppetFalls.empty()) return;
    std::vector<PuppetFall> falls;
    falls.swap(g_puppetFalls);
    if (HostRole() || !ClientInSession()) return;
    alignas(16) unsigned char parms[32] = {};
    for (PuppetFall const& f : falls) {
        APawn* const p = f.pawn.Get();
        if (!p || p->bDeleteMe || IsPendingKill(p)) continue;
        bool const dead = IsDead(p);
        uint32_t id = 0;
        ClientActor* a = nullptr;
        for (auto& [i, e] : g.clientActors)
            if (e.local.Get() == p) id = i, a = &e;
        DrivenHold* const hold = !a ? nullptr : id == g.join.world.shepardId ? &g.join.world.shepardHold : &a->hold;
        char const* where = "where it is (a body: our game's own)";
        FVector to = p->Location;
        bool place = false;
        if (!dead) {
            EndKnockdown(p, "puppet", id, "before the host's place, out of our world");
            ForgetKeptRagdoll(p);
            if (a && a->hostSequence && WorldOf(a->hostAt, &to)) place = true, where = "at the host's newest place";
            else if (auto h = std::find_if(g_held.begin(), g_held.end(), [&](HeldPawn const& x) { return x.pawn.Is(p); }); h != g_held.end())
                to = h->at, place = true, where = "at its place when held (no host's place: not in its table)";
            else {
                where = "where it is (no host's place: not in its table)";
                counters::Add("net join: WARNING a living pawn left out of our world with no host's place:", "", "%s", PathOf(p).c_str());
            }
        }
        if (p->Physics != 0) {
            memset(parms, 0, sizeof parms);
            CallSimple(p, L"SetPhysics", parms);
        }
        PutCollisionBack(p, f.collision);
        bool const moved = place && PlaceAsOtherHasIt(p, to);
        if (hold) {
            hold->ragdollSkipped = hold->easeOwed = hold->easing = false;
        }
        if (g_puppetFallLines++ < 40)
            Log("net join: %s (id %u%s) left our world on its own (%s at (%.0f, %.0f, %.0f), %u event(s)): swallowed, the host decides its death "
                "and removal; held %s (%.0f, %.0f, %.0f)%s",
                PathOf(p).c_str(), id, dead ? ", dead" : "", f.fell ? "FellOutOfWorld" : "OutsideWorldBounds", f.at.X, f.at.Y, f.at.Z, f.events,
                where, p->Location.X, p->Location.Y, p->Location.Z, place && !moved ? ", the move refused" : "");
    }
}

void ClientPuppetStasisTick() {
    if (!ClientInSession()) return;
    for (auto& [id, a] : g.clientActors) {
        APawn* const p = a.local.Get();
        if (!p || !p->bTickIsDisabled || p->bStatic || p->bDeleteMe || id == g.join.world.controlledId || !p->IsA(ABioPawn::StaticClass()) ||
            p->IsA(AVehicle::StaticClass()) || IsDead(p))
            continue;
        auto* const bio = static_cast<ABioPawn*>(p);
        if (Lying(bio) || InGetUp(bio)) EndKnockdown(p, "puppet", id, "in the game's streaming stasis", &a.hold.endWarned);
        ForgetKeptRagdoll(p);
    }
}

bool VoidScriptOverride(UObject* self, FFrame* stack, void*) {
    UStruct* node = stack->Node;
    if (!node || (node != g_fellOutOfWorld && node != g_outsideWorldBounds[0] && node != g_outsideWorldBounds[1])) return false;
    if (HostRole()) {
        for (Peer& p : g.peers)
            if (HostVoidScriptOverride(p, self, node)) return true;
        return false;
    }
    if (!g.join.active || !g.clientWelcomed) return false;
    if (ClientCarVoidScriptOverride(self, node)) return true;
    auto& w = g.join.world;
    APlayerController* pc = LocalPlayerController();
    APawn* const p = w.companion.Get();
    if (!p || self != p || !w.granted || w.ownStory || w.fell.gaveUp || !pc || pc->Pawn != p) return ClientPuppetVoidScriptOverride(self, node);
    auto& f = w.fell;
    float killZ = 0;
    bool const out = OutOfWorldNow(p, &killZ);
    if (out && !f.haveCollision) {
        f.haveCollision = true;
        f.collision = CollisionBits(p);
    }
    static unsigned lines = 0;
    counters::Add("net join: our companion's", out ? "out-of-world event swallowed" : "stale out-of-world event");
    if (lines++ < 20)
        Log("net join: our companion's %s at (%.0f, %.0f, %.0f), its body %s the world (KillZ %.0f, its mark %u): swallowed (the host "
            "decides its death; the frame start puts it back if it is out of the world or falls with nothing below)",
            node == g_fellOutOfWorld ? "FellOutOfWorld" : "OutsideWorldBounds", p->Location.X, p->Location.Y, p->Location.Z,
            out ? "outside" : "inside", killZ, p->bComponentOutsideWorld ? 1u : 0u);
    return true;
}

UFunction* g_actorTrace = nullptr;

bool GroundBelow(APawn* p, FVector const& from, float killZ) {
    AActor_execTrace_Parms t;
    t.TraceStart = from;
    t.TraceEnd = {from.X, from.Y, killZ};
    t.bTraceActors = 1;
    float const e = p->CylinderComponent ? p->CylinderComponent->CollisionRadius * 0.25f : 0;
    t.Extent = {e > 1 ? e : 1, e > 1 ? e : 1, e > 1 ? e : 1};
    ProcessEventAny(p, g_actorTrace, &t);
    return t.ReturnValue != nullptr;
}

bool FloorComing(FVector const& at, std::string* level, levelstate::Stage* stage) {
    AreasEnsure();
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return false;
    for (ABioTriggerStream* v : g.areas.volumes) {
        UBrushComponent* c = v->BrushComponent;
        if (!c) continue;
        FBoxSphereBounds const& b = c->Bounds;
        if (std::fabs(at.X - b.Origin.X) > b.BoxExtent.X || std::fabs(at.Y - b.Origin.Y) > b.BoxExtent.Y ||
            std::fabs(at.Z - b.Origin.Z) > b.BoxExtent.Z)
            continue;
        alignas(16) unsigned char parms[32] = {};
        auto* in = reinterpret_cast<AVolume_execEncompassesPoint_Parms*>(parms);
        in->Loc = at;
        CallSimple(v, L"EncompassesPoint", parms);
        if (!in->ReturnValue) continue;
        FBioStreamingState const* s = AreaState(v, AreaStateIndex(v));
        std::string const area = s ? AreaName(s->InChunkName) : "";
        if (area.empty()) continue;
        for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
            ULevelStreaming* l = world->StreamingLevels.GetData()[i];
            char const* name = l ? l->PackageName.GetName() : nullptr;
            if (!name || _strnicmp(name, area.c_str(), area.size()) || (name[area.size()] && name[area.size()] != '_')) continue;
            levelstate::Stage const st = levelstate::StageOf(l);
            if (st != levelstate::Stage::ShowAsked) continue;
            *level = name, *stage = st;
            return true;
        }
    }
    return false;
}

constexpr float kNothingBelowS = 0.5f;
void ClientVoidDetect() {
    auto& w = g.join.world;
    auto& f = w.fell;
    APlayerController* pc = LocalPlayerController();
    APawn* const p = w.companion.Get();
    if (f.pending || !p || !w.granted || w.ownStory || f.gaveUp || !pc || pc->Pawn != p || !pc->WorldInfo || !g_actorTrace) {
        f.missSince = -1;
        f.falling = false;
        return;
    }
    float killZ = 0;
    char const* why = nullptr;
    float const now = pc->WorldInfo->TimeSeconds;
    bool const out = OutOfWorldNow(p, &killZ);
    if (!out && f.tries && p->Physics == 1 && GroundBelow(p, p->Location, killZ)) {
        if (f.tries > 1) Log("net join: our companion stands again after %u put-backs of one fall", f.tries);
        f.tries = 0;
    }
    if (out) {
        why = p->Location.Z < killZ ? "below the world's KillZ" : "outside the world's box";
        f.missFor = 0;
    } else {
        f.haveCollision = false;
        bool const falling = p->Physics == 2;
        if (falling && !f.falling) f.fallFrom = p->Location, f.comingLogged = false;
        f.falling = falling;
        if (!falling || GroundBelow(p, p->Location, killZ)) {
            f.missSince = -1;
            return;
        }
        std::string level;
        levelstate::Stage stage{};
        if (FloorComing(f.fallFrom, &level, &stage) || FloorComing(p->Location, &level, &stage)) {
            f.missSince = -1;
            counters::Add("net join: our companion's fall held: its floor's level still coming here", level);
            if (!f.comingLogged) {
                f.comingLogged = true;
                Log("net join: our companion falls with nothing below at (%.0f, %.0f, %.0f), but its floor's level %s is still coming here "
                    "(%s): no put-back while it comes",
                    p->Location.X, p->Location.Y, p->Location.Z, level.c_str(), levelstate::StageName(stage));
            }
            return;
        }
        if (f.missSince < 0) f.missSince = now;
        if (now - f.missSince < kNothingBelowS) return;
        why = "falling with nothing below";
        f.missFor = now - f.missSince;
    }
    f.missSince = -1;
    f.pending = true;
    f.why = why;
    f.at = p->Location;
    f.physics = p->Physics;
}

void ClientVoidTick() {
    ClientVoidDetect();
    auto& w = g.join.world;
    auto& f = w.fell;
    if (!f.pending) return;
    f.pending = false;
    bool const haveCollision = f.haveCollision;
    f.haveCollision = false;
    APawn* p = w.companion.Get();
    if (!w.granted || !p)
        return Log("net join: our companion fell out of the world (%s) but is no longer ours to put back", f.why);
    unsigned const markBefore = p->bComponentOutsideWorld ? 1u : 0u;
    alignas(16) unsigned char parms[32] = {};
    if (haveCollision) PutCollisionBack(p, f.collision);
    EndKnockdown(p, "our companion", w.controlledId, "before it is put back");
    char const* how = nullptr;
    bool whereStood = false;
    bool fellFromPutBack = f.havePutAt && std::fabs(w.stood.X - f.putAt.X) < 1 && std::fabs(w.stood.Y - f.putAt.Y) < 1 &&
                           std::fabs(w.stood.Z - f.putAt.Z) < 1;
    if (w.haveStood && !fellFromPutBack) {
        AreasEnsure();
        APlayerController* pc = LocalPlayerController();
        float const killZ = pc && pc->WorldInfo ? pc->WorldInfo->KillZ : -262144.0f;
        if (AreaAt(w.stood, {}, true).verdict != AreaVerdict::Hidden && GroundBelow(p, w.stood, killZ) && SetLocationTested(p, w.stood))
            how = "where it last stood", whereStood = true;
    }
    APawn* shepard = Shepard();
    if (!how && shepard && PlaceNextToShepard(p, shepard)) how = "next to Shepard";
    if (!how && shepard) {
        float yaw = static_cast<float>(shepard->Rotation.Yaw) * (3.14159265f / 32768.0f);
        if (PlaceAsOtherHasIt(p, {shepard->Location.X - 100 * std::cos(yaw), shepard->Location.Y - 100 * std::sin(yaw), shepard->Location.Z}))
            how = "behind Shepard (no free spot: without our world's tests)";
    }
    if (!how) {
        f.gaveUp = true;
        return Log("net join: WARNING our companion fell out of the world (%s at (%.0f, %.0f, %.0f)): no place to put it back; the game's "
                   "own handling (it dies here)",
                   f.why, f.at.X, f.at.Y, f.at.Z);
    }
    p->Velocity = {}, p->Acceleration = {};
    if (p->Physics == 0) {
        reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 2;
        CallSimple(p, L"SetPhysics", parms);
    }
    f.putAt = p->Location, f.havePutAt = true;
    f.falling = false;
    if (g.wall.have) g.wall.last = riders::Now(p);
    ++g.areas.voidPutBacks;
    unsigned const tryNo = ++f.tries;
    if (tryNo == 1)
        notice::Info(text::W(text::GameId::FellOutOfWorld), whereStood ? text::W(text::GameId::PutBackWhereStood) : text::W(text::GameId::PutBackNextToShepard), notice::kShortMs);
    counters::Add("net join: our companion put back", tryNo == 1 ? "a fall's first" : "again in the same fall");
    if (tryNo > 5) return;
    Log("net join: WARNING our companion fell out of the world (%s at (%.0f, %.0f, %.0f), physics was %u, nothing below for %.2f s): put "
        "back %s at (%.0f, %.0f, %.0f), not killed here (the host decides its death); the engine's mark %u before, %u after; try %u "
        "of this fall%s",
        f.why, f.at.X, f.at.Y, f.at.Z, f.physics, f.missFor, how, p->Location.X, p->Location.Y, p->Location.Z, markBefore,
        p->bComponentOutsideWorld ? 1u : 0u, tryNo, tryNo == 1 ? "" : " (no notice: the same fall)");
}

void SetActorCollision(AActor* actor, uint8_t bits) {
    alignas(16) unsigned char parms[32] = {};
    auto* c = reinterpret_cast<AActor_execSetCollision_Parms*>(parms);
    c->bNewColActors = (bits & proto::kCollideActors) ? 1 : 0;
    c->bNewBlockActors = (bits & proto::kBlockActors) ? 1 : 0;
    c->bNewIgnoreEncroachers = (bits & proto::kIgnoreEncroachers) ? 1 : 0;
    CallSimple(actor, L"SetCollision", parms);
}

constexpr uint8_t kActorCollision = proto::kCollideActors | proto::kBlockActors | proto::kIgnoreEncroachers;

bool PutCollisionBack(APawn* p, uint8_t before) {
    uint8_t const now = CollisionBits(p);
    if (now == before) return false;
    if ((now & kActorCollision) != (before & kActorCollision)) SetActorCollision(p, before);
    p->bCollideWorld = (before & proto::kCollideWorld) ? 1 : 0;
    return true;
}

void HostVoidTick(Peer& p) {
    auto& f = p.remote.fell;
    if (!f.pending) return;
    f.pending = false;
    APawn* const copy = p.remote.pawn.Get();
    if (!copy || !IsNetController(copy->Controller)) return;
    HostEndCopyKnockdown(p, "out of the world");
    uint8_t const now = CollisionBits(copy);
    if (!PutCollisionBack(copy, f.collision)) return;
    Log("net host: the client's companion's copy: its collision put back after the engine's out-of-world switch (%s to %s)",
        CollisionText(now).c_str(), CollisionText(f.collision).c_str());
}

void PuppetTakesHostCollision(uint32_t id, ClientActor& a, char const* when) {
    APawn* pawn = a.local.Get();
    if (id == g.join.world.controlledId) return;
    if (!pawn || (!a.puppet && !a.collisionOn.Is(pawn) && !rec::IsNativeSpawn(pawn)) || !a.collisionKnown) return;
    if (a.markedDead || IsDead(pawn)) return;
    uint8_t const ours = CollisionBits(pawn), host = a.hostCollision & (kActorCollision | proto::kCollideWorld);
    if (ours == host) return;
    pawn->bCollideWorld = (host & proto::kCollideWorld) ? 1 : 0;
    if ((ours & kActorCollision) != (host & kActorCollision)) SetActorCollision(pawn, host);
    static unsigned lines = 0;
    counters::Add("net join: puppet collision as the host's:", CollisionText(host) + " " + when, "id %u", id);
    if (lines++ < 40) Log("net join: puppet id %u's collision %s as the host's %s (ours was %s)", id, CollisionText(host).c_str(), when,
                          CollisionText(ours).c_str());
}

void ApplyHostCollisionHere(uint32_t id, uint8_t bits) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return Diverged("the host's collision for a pawn we don't know");
    ClientActor& a = it->second;
    a.hostCollision = bits, a.collisionKnown = true;
    APawn* const pawn = ClientActorFor(id);
    a.collisionOn = pawn && id != g.join.world.controlledId && !a.markedDead && !IsDead(pawn) ? pawn : nullptr;
    PuppetTakesHostCollision(id, a, "at its item");
}

void ClientCollisionWrite() {
    for (auto& [id, a] : g.clientActors) PuppetTakesHostCollision(id, a, "(the check's repair)");
}

AController* TakeHeld(APawn* pawn, uint32_t id, ClientActor& a) {
    auto it = std::find_if(g_held.begin(), g_held.end(), [&](HeldPawn const& h) { return h.pawn.Is(pawn); });
    if (it == g_held.end()) return nullptr;
    AController* const ai = it->ai.Get();
    if (AController* const passive = it->passive.Get()) {
        if (passive->Pawn == pawn && !a.passive.Get()) a.passive = passive;
        else if (!passive->Pawn) {
            alignas(16) unsigned char parms[32] = {};
            CallSimple(passive, L"Destroy", parms);
        }
    }
    Log("net join: id %u (%s), held until the host named it, a puppet now: its held AI %s (regained %u, physics set again %u)", id,
        PathOf(pawn).c_str(), FullName(ai).c_str(), it->regained, it->physicsSet);
    g_held.erase(it);
    return ai && !IsPendingKill(ai) ? ai : nullptr;
}

void MakePuppet(uint32_t id, ClientActor& a) {
    a.hold = {};
    APawn* pawn = a.local.Raw();
    bool hidden = pawn->bHidden;
    uint8_t physics = pawn->Physics, collision = CollisionBits(pawn);
    FVector host = pawn->Location;
    WorldOf(a.hostAt, &host);
    float dx = pawn->Location.X - host.X, dy = pawn->Location.Y - host.Y, dz = pawn->Location.Z - host.Z;
    a.puppet = true;
    AController* const was = pawn->Controller;
    AController* own = was && !IsPassiveController(was) && !was->IsA(APlayerController::StaticClass()) ? was : nullptr;
    if (AController* const held = TakeHeld(pawn, id, a)) {
        if (!own) own = held;
        else if (held != own) {
            alignas(16) unsigned char destroy[32] = {};
            CallSimple(held, L"Destroy", destroy);
        }
    }
    if (!a.retaken || own) a.ai = own;
    a.retaken = false;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(pawn, L"OnStreamingLevelLeavingStasis", parms);
    DropAi(pawn);
    AttachPassive(a);
    if (!a.collisionOn.Is(a.local.Get())) PuppetTakesHostCollision(id, a, "at its make");
    bool const ourCar = pawn->Controller && pawn->Controller == LocalPlayerController() && pawn->IsA(ABioVehicleBase::StaticClass());
    memset(parms, 0, sizeof parms);
    if (!ourCar && !LeftDown(pawn, "its make as a puppet")) CallSimple(pawn, L"SetPhysics", parms);
    Log("net join: puppet id %u %s (was: controller %s, its AI %s, hidden %d, physics %u, collision %s, %.0f units from the host's place (Z %+.0f); "
        "the host's (snapshot %u): physics %u, collision %s; now %s)",
        id, PathOf(pawn).c_str(), FullName(was).c_str(), FullName(a.ai.Held()).c_str(), hidden, physics, CollisionText(collision).c_str(),
        std::sqrt(dx * dx + dy * dy + dz * dz), dz, a.hostSequence, a.hostPhysics, CollisionText(a.hostCollision).c_str(),
        FullName(pawn->Controller).c_str());
}

bool GiveBackPhysics(uint32_t id, APawn* pawn, uint8_t physics) {
    if (LeftDown(pawn, "its give-back to our game")) return false;
    if (pawn->Physics == proto::kPhysicsInterpolating) return true;
    if (physics == proto::kPhysicsInterpolating) {
        Log("net join: id %u: the host's matinee held it at its release: given back walking", id);
        physics = 1;
    }
    if (physics == proto::kPhysicsRigidBody && pawn->IsA(ASVehicle::StaticClass())) {
        Log("net join: id %u: a car, given back its rigid body (SetPhysics(10), as the game's seat sets it)", id);
    } else if (physics == proto::kPhysicsRigidBody || physics == proto::kPhysicsSoftBody) {
        Log("net join: WARNING id %u: the host's physics %u can't be set here; given back falling", id, physics);
        physics = 2;
    }
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = physics;
    CallSimple(pawn, L"SetPhysics", parms);
    return true;
}

void RestorePuppet(uint32_t id, ClientActor& a) {
    if (!a.puppet) return;
    a.puppet = a.retaken = false;
    a.haveDriven = false;
    a.handedBack = a.hostSequence;
    APawn* pawn = a.local.Get();
    if (!pawn) return;
    if (!a.markedDead && !IsDead(pawn)) CoverGiveBack(pawn, a.cover, "a puppet given back");
    else a.cover.asking = false, a.cover.askingWhy = 0;
    if (a.markedDead) return;
    if (IsDead(pawn)) return Log("net join: id %u died here before the host's word of it: stays as its death left it", id);
    uint8_t puppetCollision = CollisionBits(pawn);
    bool hidden = a.goneHidden && a.goneReason == proto::GoneReason::Hidden;
    uint8_t physics = a.hostPhysics, collision = a.hostCollision;
    if (!a.collisionKnown) collision = puppetCollision;
    pawn->bCollideWorld = (collision & proto::kCollideWorld) ? 1 : 0;
    SetActorCollision(pawn, collision);
    alignas(16) unsigned char parms[32] = {};
    if (GiveBackPhysics(id, pawn, physics)) pawn->Velocity = {}, pawn->Acceleration = {};
    DetachPassive(a, true);
    if (AController* const ai = a.ai.Get(); ai && !pawn->Controller) {
        memset(parms, 0, sizeof parms);
        reinterpret_cast<AController_eventPossess_Parms*>(parms)->inPawn = pawn;
        CallSimple(ai, L"Possess", parms);
    }
    Log("net join: id %u given back %swith the host's physics %u, collision %s (now physics %u, collision %s; as a puppet: collision %s; "
        "applied %u; our game interfered: repossessed %u, physics %u)",
        id, hidden ? "hidden (the host hid it), " : "", physics, CollisionText(collision).c_str(), pawn->Physics,
        CollisionText(CollisionBits(pawn)).c_str(), CollisionText(puppetCollision).c_str(), a.applied, a.repossessed,
        a.hold.physicsFound);
}

void ClientHoldUnnamed() {
    if (HostRole() || !g.join.active || !g.clientWelcomed || !Other().load.settled || g_handover || !WorldLive()) return;
    if (g.resync.clientPhase != State::Resync::ClientPhase::None) return;
    if (g_testKeepAis) return;
    std::unordered_map<APawn*, ClientActor*> named;
    for (auto& [id, a] : g.clientActors)
        if (APawn* const p = ClientActorFor(id)) named[p] = &a;
    unsigned& lines = g_holdLines;
    alignas(16) unsigned char parms[32] = {};
    ForEachPawn([&](APawn* p) {
        if (p->bDeleteMe || IsPendingKill(p) || IsDead(p)) return;
        auto const n = named.find(p);
        ClientActor* const a = n == named.end() ? nullptr : n->second;
        if (a && (!a->goneHidden || a->markedDead)) return;
        AController* const c = p->Controller;
        if (c && c->IsA(APlayerController::StaticClass())) return;
        if (p->Physics == proto::kPhysicsInterpolating) return;
        if (a && a->puppet) {
            if (c && !IsPassiveController(c)) {
                if (a->repossessed++ == 0 && lines++ < 40)
                    Log("net join: our game gave the dropped puppet %s a controller: %s (off it: held until the host names it again)", PathOf(p).c_str(),
                        FullName(c).c_str());
                memset(parms, 0, sizeof parms);
                CallSimple(c, L"UnPossess", parms);
            }
            if (!p->Controller) AttachPassive(*a);
            if (!LeftDown(p, "its hold as a dropped puppet", &a->hold.leftDown) && p->Physics != 0) {
                if (a->hold.physicsFound++ == 0 && lines++ < 40)
                    Log("net join: the dropped puppet %s had physics %u: none again (held until the host names it again)", PathOf(p).c_str(), p->Physics);
                memset(parms, 0, sizeof parms);
                CallSimple(p, L"SetPhysics", parms);
            }
            return;
        }
        auto it = std::find_if(g_held.begin(), g_held.end(), [&](HeldPawn const& h) { return h.pawn.Is(p); });
        bool const fresh = it == g_held.end();
        if (fresh && !c && !p->bRunPhysicsWithNoController) return;
        if (fresh) {
            g_held.push_back({});
            it = std::prev(g_held.end());
            it->pawn = p, it->physics = p->Physics, it->at = p->Location;
        }
        HeldPawn& h = *it;
        AController* const passive = h.passive.Get();
        if (c && c != passive) {
            if (IsPassiveController(c)) {
                memset(parms, 0, sizeof parms);
                CallSimple(c, L"UnPossess", parms);
                memset(parms, 0, sizeof parms);
                CallSimple(c, L"Destroy", parms);
            } else {
                AController* const kept = h.ai.Get();
                if (kept && kept != c && !IsPendingKill(kept)) {
                    memset(parms, 0, sizeof parms);
                    CallSimple(kept, L"Destroy", parms);
                }
                h.ai = c;
                if (!fresh) ++h.regained;
                if ((fresh || h.regained <= 3) && lines++ < 60)
                    Log("net join: %s %s, not in the host's table: its AI %s off it, held still until the host names it (physics %u, hidden %d)",
                        fresh ? "holding" : "holding again", PathOf(p).c_str(), FullName(c).c_str(), p->Physics, p->bHidden ? 1 : 0);
                counters::Add("net join: held still until the host names it:", fresh ? "held" : "held again", "%s", PathOf(p).c_str());
                DropAi(p);
            }
        }
        if (!p->Controller) {
            AController* own = passive && !passive->Pawn ? passive : SpawnPassiveController(p);
            if (own) h.passive = own, PossessWith(own, p);
            else if (h.passiveFailed++ == 0) Log("net join: WARNING no passive controller for the held %s (spawn failed)", PathOf(p).c_str());
        }
        if (!LeftDown(p, "its hold until the host names it", &h.leftDown) && p->Physics != 0) {
            if (!fresh && h.physicsSet++ < 3 && lines++ < 60)
                Log("net join: the held %s had physics %u again: none (held until the host names it)", PathOf(p).c_str(), p->Physics);
            memset(parms, 0, sizeof parms);
            CallSimple(p, L"SetPhysics", parms);
        }
    });
}

void ReleaseHeld(char const* why) {
    if (g_held.empty()) return;
    unsigned given = 0;
    for (HeldPawn& h : g_held) {
        APawn* const p = h.pawn.Get();
        AController* const ai = h.ai.Get();
        alignas(16) unsigned char parms[32] = {};
        bool const gone = !p || IsPendingKill(p);
        if (gone || IsDead(p)) {
            if (ai && !IsPendingKill(ai) && !g_testKeepAis) CallSimple(ai, L"Destroy", parms);
            if (AController* const passive = h.passive.Get(); gone && passive) memset(parms, 0, sizeof parms), CallSimple(passive, L"Destroy", parms);
            continue;
        }
        if (AController* const passive = h.passive.Get()) {
            if (passive->Pawn == p) CallSimple(passive, L"UnPossess", parms);
            memset(parms, 0, sizeof parms);
            CallSimple(passive, L"Destroy", parms);
        }
        if (GiveBackPhysics(0, p, h.physics)) p->Velocity = {}, p->Acceleration = {};
        if (ai && !IsPendingKill(ai) && !p->Controller) PossessWith(ai, p);
        ++given;
    }
    Log("net join: %u of %zu held pawns given back to our game with their own AI and physics (%s)", given, g_held.size(), why);
    g_held.clear();
}

void EndHeldAis() {
    unsigned ended = 0;
    std::erase_if(g_held, [&](HeldPawn& h) {
        APawn* const p = h.pawn.Get();
        if (p && !IsPendingKill(p)) return false;
        if (AController* const ai = h.ai.Get(); ai && !IsPendingKill(ai) && !g_testKeepAis) {
            alignas(16) unsigned char parms[32] = {};
            CallSimple(ai, L"Destroy", parms);
            ++ended;
        }
        return true;
    });
    if (ended) Log("net join: %u AIs ended with their held pawns (a level's unload)", ended);
}

}

void HeldLevelUnloadAsked(std::string const& package) {
    if (HostRole() || g_held.empty() || g_testKeepAis) return;
    for (HeldPawn& h : g_held) {
        APawn* const p = h.pawn.Get();
        AController* const ai = h.ai.Get();
        if (!p || !ai || IsPendingKill(ai)) continue;
        std::string const path = PathOf(p);
        if (path.size() <= package.size() || path[package.size()] != '.' || _strnicmp(path.c_str(), package.c_str(), package.size())) continue;
        alignas(16) unsigned char parms[32] = {};
        CallSimple(ai, L"Destroy", parms);
        h.ai = nullptr;
        Log("net join: the held %s's AI ended at its level's unload ask", path.c_str());
    }
}

namespace {

std::vector<ObjRef<APawn>> g_ragdollAfterMatinee;

bool KillLocally(APawn* pawn, bool ragdollIfDead) {
    std::vector<uint8_t> places = {0, 1, 2, 3};
    if (pawn->IsA(ABioVehicleBase::StaticClass()))
        if (UBioVehicleBehaviorBase* b = static_cast<ABioVehicleBase*>(pawn)->m_oBehavior)
            for (unsigned i = 0; i < b->m_aVehicleWeaponInfo.Count() && i < 0x7F; ++i) places.push_back(static_cast<uint8_t>(proto::kCarWeaponPlace | i));
    for (uint8_t place : places) {
        ABioWeapon* w = WeaponAtPlace(pawn, place);
        if (!w || !w->IsA(ABioWeaponRanged::StaticClass()) || !static_cast<ABioWeaponRanged*>(w)->m_isFiring) continue;
        unsigned char off[16] = {};
        g_combat.applyingFire = true;
        CallFunction(w, L"FireOff", off, true);
        g_combat.applyingFire = false;
        Log("net join: %s died firing; its weapon at place 0x%x stopped", PathOf(pawn).c_str(), static_cast<unsigned>(place));
    }
    if (!pawn->IsA(ABioPawn::StaticClass())) return false;
    auto* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!behavior) return false;
    bool killed = false;
    if (!behavior->m_bIsDead) {
        alignas(16) unsigned char parms[256] = {};
        auto* p = reinterpret_cast<UBioPawnBehavior_execReactToDeath_Parms*>(parms);
        p->Damage = 1000.0f, p->fDeathDamage = 1000.0f;
        p->HitLocation = pawn->Location;
        bool const outer = std::exchange(g_combat.killingLocally, true);
        CallFunction(behavior, L"ReactToDeath", parms, true);
        g_combat.killingLocally = outer;
        NotifySquadOfDeath(pawn, nullptr);
        killed = behavior->m_bIsDead != 0;
    }
    if (behavior->m_bIsDead && (killed || ragdollIfDead) && !behavior->m_bPlayDieAnimation && pawn->Physics != 10) {
        if (pawn->Physics == proto::kPhysicsInterpolating) {
            g_ragdollAfterMatinee.push_back(pawn);
            Log("net join: %s died while our matinee holds it: its ragdoll at the matinee's end", PathOf(pawn).c_str());
            return killed;
        }
        UBioPawnBehavior_eventOnDeathAnimationFinished_Parms finished;
        CallFunction(behavior, L"OnDeathAnimationFinished", &finished, true);
    }
    return killed;
}

void RagdollAfterMatinees() {
    std::erase_if(g_ragdollAfterMatinee, [](ObjRef<APawn> const& r) {
        APawn* pawn = r.Get();
        if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return true;
        if (pawn->Physics == proto::kPhysicsInterpolating) return false;
        auto* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
        if (behavior && behavior->m_bIsDead && pawn->Physics != 10) {
            UBioPawnBehavior_eventOnDeathAnimationFinished_Parms finished;
            CallFunction(behavior, L"OnDeathAnimationFinished", &finished, true);
            Log("net join: %s: its deferred ragdoll after its matinee", PathOf(pawn).c_str());
        }
        return true;
    });
}

void ClientActorGone(uint32_t id, proto::GoneReason reason, std::string const& deadRef) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return;
    ClientActor& a = it->second;
    if (id == g.join.world.controlledId && reason == proto::GoneReason::Dead) {
        APawn* const companion = g.join.world.companion.Get();
        bool const killed = companion && KillLocally(companion, true);
        a.markedDead = true;
        Log("net join: our companion (id %u) died on the host -> %s; the host's game over follows", id,
            killed ? "killed here" : companion ? "was already dead" : "not here");
        return;
    }
    if (a.kind == proto::ActorKind::Player && reason == proto::GoneReason::Dead) {
        APawn* const pawn = ClientActorFor(id);
        bool const killed = pawn && KillLocally(pawn, true);
        a.markedDead = true;
        Log("net join: Shepard (id %u) died on the host -> %s; the host's game over follows", id,
            killed ? "killed here" : pawn ? "was already dead" : "not here");
        return;
    }
    if (APawn* const pawn = a.local.Get(); pawn && a.puppet && !a.goneHidden) {
        if (reason == proto::GoneReason::Dead) {
            bool killed = KillLocally(pawn, true);
            a.markedDead = true;
            a.goneHidden = true, a.goneReason = reason;
            a.hostDropped = a.kind == proto::ActorKind::LevelActor;
            Log("net join: id %u died on the host -> %s (%s)", id, killed ? "killed here" : "was already dead", PathOf(pawn).c_str());
            return;
        }
        if (reason == proto::GoneReason::Hidden) {
            alignas(16) unsigned char parms[32] = {};
            reinterpret_cast<AActor_execSetHidden_Parms*>(parms)->bNewHidden = 1;
            CallSimple(pawn, L"SetHidden", parms);
        }
        a.collisionKnown = false;
        a.goneHidden = true, a.goneReason = reason;
        a.hostDropped = true;
        if (reason == proto::GoneReason::Removed && LevelUnloadAsked(pawn) && EndAi(a))
            Log("net join: id %u's AI ended at the host's removal with its level's unload (%s)", id, PathOf(pawn).c_str());
        Log("net join: id %u gone on the host (%s)%s (%s)", id, reason == proto::GoneReason::Dead ? "dead" : reason == proto::GoneReason::Hidden ? "hidden" : "removed",
            reason == proto::GoneReason::Hidden ? (" -> hidden, our collision " + CollisionText(CollisionBits(pawn))).c_str() : "", PathOf(pawn).c_str());
        return;
    }
    if (reason == proto::GoneReason::Dead && a.kind == proto::ActorKind::LevelActor && !a.markedDead) {
        Log("net join: id %u died on the host before we had it", id);
        ClientActorDead(deadRef);
    }
    if (!a.puppet || !a.local.Get()) {
        if (a.puppet) EndAi(a);
        g.clientActors.erase(it);
    }
}

bool LevelUnloadAsked(AActor* pawn) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    std::string const path = PathOf(pawn);
    std::string const package = path.substr(0, path.find('.'));
    for (unsigned k = 0; world && k < world->StreamingLevels.Count(); ++k) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[k];
        char const* name = l ? l->PackageName.GetName() : nullptr;
        if (name && _stricmp(name, package.c_str()) == 0) return !l->bShouldBeLoaded;
    }
    return false;
}

bool g_applyingHostRevive = false;

void ClientOnRevived(uint32_t id) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return;
    ClientActor& a = it->second;
    APawn* pawn = a.local.Get();
    if (!pawn) return;
    bool revived = false;
    if (pawn->IsA(ABioPawn::StaticClass()) && IsDead(pawn)) {
        ABioPawn_execResurrect_Parms p;
        auto* behavior = static_cast<ABioPawn*>(pawn)->m_oBehavior;
        auto* squad = behavior && behavior->Squad && behavior->Squad->IsA(ABioPlayerSquad::StaticClass()) ? static_cast<ABioPlayerSquad*>(behavior->Squad) : nullptr;
        p.fPercentOfHealthRegained = squad ? squad->m_fPercentHealthOnResurrection : 0.2f;
        p.bIsInstantaneous = 0;
        g_applyingHostRevive = true;
        CallFunction(pawn, L"Resurrect", &p, true);
        g_applyingHostRevive = false;
        revived = !IsDead(pawn);
    }
    a.markedDead = false, a.hostDropped = false;
    a.goneHidden = false, a.goneReason = proto::GoneReason::Removed;
    Log("net join: id %u revived on the host -> %s (%s)", id, revived ? "revived here" : "alive here", PathOf(pawn).c_str());
}

void ClientOnGameOver(int32_t text) {
    ABioWorldInfo* world = World();
    if (!world || world->bTriggeredGameOver) return void(Log("net join: the host's game over (ours had ended already)"));
    ABioWorldInfo_execEndGame_Parms p{};
    p.srGameOverString = text;
    g_applyingGameOver = true;
    CallFunction(world, L"EndGame", &p, true);
    g_applyingGameOver = false;
    Log("net join: the host's game over: ours ends too (string %d)", text);
}

APawn* DeadPawnByRef(std::string const& ref) {
    AActor* a = kismet::ResolveActorRef(ref);
    return a && a->IsA(APawn::StaticClass()) ? static_cast<APawn*>(a) : nullptr;
}

void ClientActorDead(std::string const& path) {
    g.deathRecord.insert(DeathKeyOf(path));
    APawn* pawn = DeadPawnByRef(path);
    if (AActor* destroyed = pawn ? nullptr : kismet::ResolveNamedActorRef(path); destroyed && destroyed->bDeleteMe) {
        g.join.world.pendingDeaths.erase(path);
        if (g.destroyedDeathLines++ < 20) Log("net join: %s is dead on the host -> destroyed here already: nothing to kill", path.c_str());
        return;
    }
    if (!pawn) {
        g.join.world.pendingDeaths.insert(path);
        return Log("net join: dead actor %s not here (yet): killed once its level is", path.c_str());
    }
    g.join.world.pendingDeaths.erase(path);
    alignas(16) unsigned char parms[32] = {};
    if (pawn->Controller) CallSimple(pawn->Controller, L"UnPossess", parms);
    bool killed = KillLocally(pawn, false);
    Log("net join: %s is dead on the host -> %s", path.c_str(), killed ? "killed here" : "already dead here");
}

void ClientApplyPendingDeaths() {
    if (g.join.world.pendingDeaths.empty()) return;
    uintptr_t levels = kismet::LevelsSignature();
    if (levels == g.join.world.pendingDeathsLevels) return;
    g.join.world.pendingDeathsLevels = levels;
    std::vector<std::string> due;
    for (std::string const& path : g.join.world.pendingDeaths) {
        APawn* const pawn = DeadPawnByRef(path);
        AActor* const named = pawn ? nullptr : kismet::ResolveNamedActorRef(path);
        if (pawn || (named && named->bDeleteMe)) due.push_back(path);
    }
    for (std::string const& path : due) ClientActorDead(path);
}

void ClientApplySquad(uint32_t id, ClientActor& a);

}

UObject* OurPlayerSquad() {
    return PlayerSquad();
}

bool ClientPawnHasSquad(uint32_t id) {
    APawn* pawn = ClientActorFor(id);
    auto* b = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
    return b && b->Squad;
}

UObject* MakeOwnedSquad(uint32_t id, uint64_t nameHash, char const* className) {
    APawn* const pawn = ClientActorFor(id);
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || !static_cast<ABioPawn*>(pawn)->m_oBehavior) return nullptr;
    auto wanted = [&](UClass* c) {
        if (!c) return false;
        if (className) return kismet::ClassShortName(c->ClassDefaultObject) == className;
        auto* def = static_cast<AActor*>(c->ClassDefaultObject);
        char const* tag = def ? def->Tag.GetName() : nullptr;
        std::string const name = c->Name.GetName() ? c->Name.GetName() : "?";
        std::string const spawned = tag && strcmp(tag, "None") != 0 ? tag : name;
        return mecoop::record::PathHash(name + ":" + spawned) == nameHash;
    };
    if (UObject* ours = static_cast<ABioPawn*>(pawn)->m_oBehavior->Squad;
        ours && ours->IsA(AActor::StaticClass()) && static_cast<AActor*>(ours)->Owner == pawn && wanted(ours->Class))
        return ours;
    for (UClass* c : {ABioSquadProxMine::StaticClass(), ABioSquadBeacon::StaticClass()}) {
        if (!wanted(c)) continue;
        AActor_execSpawn_Parms spawn;
        spawn.SpawnClass = c;
        spawn.SpawnOwner = pawn;
        spawn.SpawnLocation = pawn->Location;
        spawn.bNoCollisionFail = 1;
        CallFunction(pawn, L"Spawn", &spawn, true);
        Log("net join: id %u's own squad %s made here, as the host's beacon's%s", id, c->Name.GetName(), spawn.ReturnValue ? "" : ": FAILED");
        return spawn.ReturnValue;
    }
    return nullptr;
}

AController* OurCompanionForm(APawn** companion) {
    if (companion) *companion = nullptr;
    if (HostRole() || !g.join.active) return nullptr;
    AController* const form = g.join.world.form.Get();
    APawn* const pawn = g.join.world.companion.Get();
    if (!form || form->bDeleteMe || !pawn) return nullptr;
    if (companion) *companion = pawn;
    return form;
}

UObject* MakeHackedSquad(UObject* source) {
    if (!source || !source->IsA(ABioBaseSquad::StaticClass())) return nullptr;
    if (UObject* made = static_cast<ABioBaseSquad*>(source)->m_pHackedSquad) return made;
    ABioBaseSquad_execMakeHackable_Parms parms;
    CallFunction(source, L"MakeHackable", &parms);
    return parms.ReturnValue;
}

void ApplyHostCollision(uint32_t id, uint8_t bits) {
    ApplyHostCollisionHere(id, bits);
}

void ApplyHostSquad(uint32_t id, UObject* squad, bool member) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return Diverged("the host's squad for a pawn we don't know");
    ClientActor& a = it->second;
    a.squadTold = true, a.squad = squad, a.squadMember = member, a.squadPath = squad ? PathOf(squad) : "None";
    if (ClientActorFor(id)) ClientApplySquad(id, a);
}

namespace {

void ClientApplySquad(uint32_t id, ClientActor& a) {
    APawn* const pawn = a.local.Raw();
    if (!a.squadTold || !pawn->IsA(ABioPawn::StaticClass())) return;
    UBioPawnBehavior* b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!b || !b->m_oSquadInterface) return;
    UObject* const squad = a.squad.Get();
    if (a.squad.Kept() && !squad) {
        if (a.squadChanges++ == 0) Log("net join: WARNING id %u: the host's squad %s is gone here", id, a.squadPath.c_str());
        return;
    }
    if (!squad && !b->Squad) return;
    if (!squad) return;
    if (static_cast<UObject*>(b->Squad) == squad && InSquadMembers(squad, pawn) == a.squadMember) return;
    std::string was = PathOf(b->Squad);
    if (squad && (static_cast<UObject*>(b->Squad) != squad || !InSquadMembers(squad, pawn))) {
        UBioPawnSquadInterface_eventChangeSquads_Parms parms;
        parms.NewSquad = static_cast<ABioBaseSquad*>(squad);
        CallFunction(b->m_oSquadInterface, L"ChangeSquads", &parms, true);
    }
    if (!a.squadMember && InSquadMembers(b->Squad, pawn)) CallFunction(b->m_oSquadInterface, L"LeaveSquad", nullptr, true);
    if (squad && squad->IsA(ABioPlayerSquad::StaticClass())) {
        static unsigned lines = 0;
        if (lines++ < 5) Log("net join: id %u joins our player's squad as on the host (ChangeSquads; the game's AddToParty's rest not run)", id);
    }
    if (a.squadChanges++ < 3)
        Log("net join: id %u to squad %s%s as on the host (was %s): now %s", id, a.squadPath.c_str(), a.squadMember ? "" : ", not in its member list",
            was.c_str(), PathOf(b->Squad).c_str());
}

void RagdollAfterMatinees();

void JoinApplyPuppets(double now) {
    RagdollAfterMatinees();
    for (auto& [id, a] : g.clientActors) {
        if (id == g.join.world.controlledId || id == g.join.world.shepardId || a.kind == proto::ActorKind::Player) continue;
        APawn* const pawn = ClientActorFor(id);
        if (!pawn) continue;
        if (IsPendingKill(pawn)) continue;
        if (a.goneHidden || IsDead(pawn)) continue;
        if (pawn->Physics == proto::kPhysicsInterpolating) {
            if (proto::ActorState const* st = a.puppet ? g.interp.Latest(id) : nullptr) {
                ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction);
                ClientApplyVitals(pawn, *st);
            }
            continue;
        }
        bool make = !a.puppet || a.retaken;
        if (make && a.hostSequence <= a.handedBack) continue;
        if (make) MakePuppet(id, a), ClientApplySquad(id, a);
        staged::Watch(pawn);
        if (APawn* car = pawn->Base && pawn->bHardAttach && pawn->Base->IsA(ABioVehicleBase::StaticClass()) ? static_cast<APawn*>(pawn->Base) : nullptr;
            car && car->Controller && car->Controller == LocalPlayerController()) {
            if (proto::ActorState const* st = a.puppet ? g.interp.Latest(id) : nullptr) {
                ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction);
                ClientApplyVitals(pawn, *st);
            }
            continue;
        }
        if (pawn->Controller && pawn->Controller == LocalPlayerController() && pawn->IsA(ABioVehicleBase::StaticClass())) {
            if (!mako::SeatedByGame(pawn) && !a.seatWarned) {
                a.seatWarned = true;
                Log("net join: WARNING our player controller is in puppet id %u (%s), not by the game's own call through our seat wrap: left "
                    "seated until the reload",
                    id, PathOf(pawn).c_str());
                Diverged("our player controller is in the host's car by a seat change of its own");
            }
            DropDrivenBase(id);
            if (proto::ActorState const* st = g.interp.Latest(id)) ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction), ClientApplyVitals(pawn, *st);
            continue;
        } else if (pawn->Controller && !IsPassiveController(pawn->Controller)) {
            bool const player = pawn->Controller->IsA(APlayerController::StaticClass());
            if (a.repossessed++ == 0 || player)
                Log("net join: %sour game gave puppet id %u a controller: %s", player ? "WARNING " : "", id, FullName(pawn->Controller).c_str());
            alignas(16) unsigned char parms[32] = {};
            CallSimple(pawn->Controller, L"UnPossess", parms);
        }
        if (!pawn->Controller) AttachPassive(a);
        if (!HoldDriven(pawn, a.hold, id, "puppet", a.hostPhysics, &a)) {
            DropDrivenBase(id);
            if (proto::ActorState const* st = g.interp.Latest(id)) ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction), ClientApplyVitals(pawn, *st);
            continue;
        }
        Placement at;
        FVector vel;
        FRotator rot;
        uint8_t hostPhysics = 0;
        SampleOf of;
        if (g.interp.Sample(id, now, &at, &rot, &vel, &hostPhysics, &of)) {
            if (hostPhysics == proto::kPhysicsInterpolating) {
                DropDrivenBase(id);
                if (a.originHeld++ == 0)
                    Log("net join: id %u: the host's matinee holds it (its state at %.0f, %.0f, %.0f, mover %08x): not driven until it lets it go", id,
                        at.place.X, at.place.Y, at.place.Z, at.baseKey);
                if (proto::ActorState const* st = g.interp.Latest(id)) {
                    ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction);
                    ClientApplyVitals(pawn, *st);
                }
                continue;
            }
            FVector loc;
            if (!WorldOf(at, &loc)) {
                MoverAbsent(pawn, at.baseKey, of, id, "puppet");
                DropDrivenBase(id);
                uint32_t seq = 0;
                if (proto::ActorState const* st = g.interp.Latest(id, &seq)) {
                    ApplyCoverState(pawn, *st, a.cover), ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction), ClientApplyVitals(pawn, *st);
                    a.cover.appliedSeq = seq;
                    if (g_testCoverRefused && a.cover.known) --g_testCoverRefused, a.cover.asking = true, a.cover.askingWhy |= 1;
                }
                continue;
            }
            FVector placeNow;
            if (a.haveDriven && riders::In(pawn, a.lastDriven.baseKey, &placeNow)) {
                float const dx = placeNow.X - a.lastDriven.place.X, dy = placeNow.Y - a.lastDriven.place.Y, dz = placeNow.Z - a.lastDriven.place.Z;
                float const moved = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (moved > 0.1f) {
                    static unsigned lines = 0;
                    if (a.ownMoves++ < 3 && lines++ < 60) {
                        float const tx = loc.X - pawn->Location.X, ty = loc.Y - pawn->Location.Y, tz = loc.Z - pawn->Location.Z;
                        uint8_t world = 0;
                        uint32_t replayed = 0;
                        lockstep::ReplayedPass(&world, &replayed);
                        Log("net join: measure: our game moved puppet id %u by %.1f units (yaw %d) since its last drive; the drive's target %.1f "
                            "units from where it left it (our replayed pass %u, the host's newest %u)%s",
                            id, moved, (pawn->Rotation.Yaw - a.lastYaw) & 0xffff, std::sqrt(tx * tx + ty * ty + tz * tz), replayed, a.hostPass,
                            LocalStoryMode() ? ", in a story mode" : "");
                    }
                }
            }
            uint32_t seq = 0;
            if (proto::ActorState const* st = g.interp.Latest(id, &seq)) {
                ApplyCoverState(pawn, *st, a.cover);
                a.cover.appliedSeq = seq;
                if (g_testCoverRefused && a.cover.known) --g_testCoverRefused, a.cover.asking = true, a.cover.askingWhy |= 1;
            }
            if (SceneHolds(pawn, a.hold, at, of)) {
                DropDrivenBase(id);
            } else {
                PuppetGetUpEase(pawn, a.hold, id, "puppet", at);
                if (DrivePawn(pawn, at, rot, vel, of.desiredSpeed, of.sprint) != Drove::Moved) ++g.setLocationFailed;
                RecordDrivenBase(id, pawn, at.baseKey);
            }
            a.lastDriven = riders::Now(pawn), a.lastYaw = pawn->Rotation.Yaw, a.haveDriven = true;
            ++a.applied;
            if (proto::ActorState const* st = g.interp.Latest(id)) {
                ApplyWeaponState(pawn, *st, a.requestedSlot, a.requestedAction);
                ClientApplyVitals(pawn, *st);
                ApplyAim(pawn, *st);
            }
        }
    }
}

APawn* OurTakenCompanion() {
    return g.join.active && g.join.world.granted && g.join.world.taken ? g.join.world.companion.Get() : nullptr;
}

void JoinRelease(char const* why, bool everyPuppet) {
    EndHeldMove(why);
    animbranch::CancelOwnWatch();
    if (!g.join.world.granted) {
        Handover guard;
        for (auto& [id, a] : g.clientActors) RestorePuppet(id, a);
        if (everyPuppet) ReleaseHeld(why);
        return;
    }
    Handover guard;
    if (APawn* const s = g.join.world.shepard.Get()) {
        alignas(16) unsigned char parms[32] = {};
        if (!LeftDown(s, "his release to our player")) {
            reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 1;
            CallSimple(s, L"SetPhysics", parms);
            s->Velocity = {};
            s->Acceleration = {};
        }
        EndHold(g.join.world.shepardHold);
    }
    if (everyPuppet) {
        for (auto& [id, a] : g.clientActors) RestorePuppet(id, a);
        ReleaseHeld(why);
    }
    if (g_release) g_release(OurTakenCompanion());
    Log("net join: released (%s)", why);
    g.join.world.granted = false;
    g.join.world.taken = false;
    g.join.world.companion = g.join.world.shepard = nullptr;
}

void JoinSetStory(bool ownStory) {
    Handover guard;
    g.join.world.ownStory = ownStory;
    g.join.world.repossessTried = false;
    alignas(16) unsigned char parms[32] = {};
    if (ownStory) {
        LogSquadAtScene("join");
        animbranch::NoteSceneStart(g.join.world.companion.Get());
        constexpr uint8_t kInterpolating = 7;
        APawn* companion = g.join.world.companion.Get();
        bool shepardInScene = false, companionInScene = companion && companion->Physics == kInterpolating;
        if (APawn* const s = g.join.world.shepard.Get()) {
            Log("net join: Shepard before the scene at (%.0f, %.0f, %.0f) physics %u hidden %d collide %d/%d", s->Location.X, s->Location.Y,
                s->Location.Z, s->Physics, s->bHidden, s->bCollideWorld, s->bCollideActors);
            shepardInScene = s->Physics == kInterpolating;
            bool const shepardInCar = s->Base && s->bHardAttach && s->Base->IsA(ABioVehicleBase::StaticClass());
            EndHold(g.join.world.shepardHold);
            if (!shepardInScene && !shepardInCar && !LeftDown(s, "our scene's start")) {
                reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = 1;
                CallSimple(s, L"SetPhysics", parms);
                s->Velocity = {}, s->Acceleration = {};
            }
        }
        APlayerController* viewPc = LocalPlayerController();
        AActor* sceneCamera = viewPc && viewPc->ViewTarget && viewPc->ViewTarget->IsA(ACameraActor::StaticClass()) ? viewPc->ViewTarget : nullptr;
        bool released = !g_release || g_release(OurTakenCompanion());
        if (!released)
            Log("net join: WARNING our own story mode began without the game's picture: our controller's pawn %s, our companion %s with controller %s",
                PathOf(viewPc ? viewPc->Pawn : nullptr).c_str(), PathOf(companion).c_str(), FullName(companion ? companion->Controller : nullptr).c_str());
        if (sceneCamera && viewPc->ViewTarget != sceneCamera) {
            std::string was = PathOf(viewPc->ViewTarget);
            APlayerController_execSetViewTarget_Parms view;
            view.NewViewTarget = sceneCamera;
            CallFunction(viewPc, L"SetViewTarget", &view, true);
            Log("net join: the cutscene's camera %s back after the handover (it was on %s)", PathOf(sceneCamera).c_str(), was.c_str());
        }
        for (auto [pawn, inScene, who] : {std::tuple{g.join.world.shepard.Get(), shepardInScene, "Shepard"}, {companion, companionInScene, "companion"}}) {
            if (!inScene || !pawn || pawn->Physics == kInterpolating) continue;
            memset(parms, 0, sizeof parms);
            reinterpret_cast<AActor_execSetPhysics_Parms*>(parms)->newPhysics = kInterpolating;
            CallSimple(pawn, L"SetPhysics", parms);
            Log("net join: WARNING handover after the cutscene had taken the %s; matinee physics restored", who);
        }
        if (released) Log("net join: our own story mode began: we are Shepard for the scene, companion with its AI");
        else Log("net join: our own story mode began, short of the game's picture (the WARNING above)");
    } else {
        APawn* companion = g.join.world.companion.Get();
        bool const left = companion && !JoinCompanionInSquad();
        if (left)
            Log("net join: our own story mode ended with our companion %s out of our squad: not taken again, released at the next frame start",
                PathOf(companion).c_str());
        bool possessed = companion && !left && g_possessPawn && g_possessPawn(companion);
        APlayerController* pc = LocalPlayerController();
        if (possessed) {
            g.join.world.companion = pc ? pc->Pawn : nullptr;
            g.join.world.taken = true;
        } else if (companion && !left) {
            Log("net join: WARNING our own story mode ended, but our companion %s wasn't possessed again (our controller's pawn %s)",
                PathOf(companion).c_str(), PathOf(pc ? pc->Pawn : nullptr).c_str());
        }
        if (APawn* const s = g.join.world.shepard.Get(); s && !LeftDown(s, "our scene's end")) CallSimple(s, L"SetPhysics", parms);
        if (possessed) {
            Log("net join: our own story mode ended: companion possessed again, Shepard a puppet");
            animbranch::WatchOwnAfter("our scene's end", g.join.world.companion.Get());
            ControlsWatch("our scene's end");
        }
        else if (!companion) Log("net join: our own story mode ended: our companion is gone (asked for again), Shepard a puppet");
    }
}

void ClientApplyShepardCover(APawn* shepard) {
    if (IsDead(shepard)) return;
    auto it = g.clientActors.find(g.join.world.shepardId);
    proto::ActorState const* st = g.interp.Latest(g.join.world.shepardId);
    if (it != g.clientActors.end() && st) ApplyCoverState(shepard, *st, it->second.cover);
}

void ClientApplyShepardWeapon(APawn* shepard) {
    if (IsDead(shepard)) return;
    auto it = g.clientActors.find(g.join.world.shepardId);
    proto::ActorState const* st = g.interp.Latest(g.join.world.shepardId);
    if (it != g.clientActors.end() && st) ApplyWeaponState(shepard, *st, it->second.requestedSlot, it->second.requestedAction);
    if (st) ClientApplyVitals(shepard, *st);
    if (st) ApplyAim(shepard, *st);
}

bool JoinInScene() {
    return LocalStoryMode();
}

void JoinSpectateScene(bool scene) {
    if (scene == g.join.world.spectateScene) return;
    Handover guard;
    g.join.world.spectateScene = scene;
    if (scene) EndHold(g.join.world.shepardHold);
    if (scene) LogSquadAtScene("join");
    Log("net join: %s", scene ? "scene while spectating: Shepard our scene's, the puppets the host's" : "scene over while spectating");
}

void JoinSpectate(double now) {
    bool scene = JoinInScene();
    JoinSpectateScene(scene);
    if (scene) staged::Watch(g.join.world.shepardId ? Shepard() : nullptr);
    if (scene) return JoinApplyPuppets(now);
    ++g.join.spectatePasses;
    if (APawn* shepard = g.join.world.shepardId ? Shepard() : nullptr) {
        Placement at;
        FVector vel;
        FRotator rot;
        uint8_t hostPhysics = 0;
        SampleOf of;
        if (!HoldDriven(shepard, g.join.world.shepardHold, g.join.world.shepardId, "Shepard", ShepardHostPhysics(), ShepardHostState())) {
            DropDrivenBase(g.join.world.shepardId);
            ClientApplyShepardWeapon(shepard);
        } else if (g.interp.Sample(g.join.world.shepardId, now, &at, &rot, &vel, &hostPhysics, &of) && hostPhysics != proto::kPhysicsInterpolating) {
            ClientApplyShepardCover(shepard);
            if (SceneHolds(shepard, g.join.world.shepardHold, at, of)) return ++g.join.spectateDriven, DropDrivenBase(g.join.world.shepardId), ClientApplyShepardWeapon(shepard), JoinApplyPuppets(now);
            PuppetGetUpEase(shepard, g.join.world.shepardHold, g.join.world.shepardId, "Shepard", at);
            Drove const drove = DrivePawn(shepard, at, rot, vel, of.desiredSpeed, of.sprint);
            if (drove == Drove::NotHere) MoverAbsent(shepard, at.baseKey, of, g.join.world.shepardId, "Shepard"), DropDrivenBase(g.join.world.shepardId);
            else RecordDrivenBase(g.join.world.shepardId, shepard, at.baseKey);
            if (drove == Drove::Failed) ++g.setLocationFailed;
            ClientApplyShepardWeapon(shepard);
            ++g.join.spectateDriven;
        } else {
            ++g.join.spectateNoSample;
        }
    } else {
        ++g.join.spectateNoShepard;
    }
    JoinApplyPuppets(now);
}

void JoinOnModeChanged() {
    if (g_handover) {
        g_modeChangedInHandover = true;
        return;
    }
    if (!g.clientWelcomed || !Other().load.settled || !LocalStoryMode()) return;
    if (g.join.world.granted) {
        if (!g.join.world.ownStory) JoinSetStory(true);
    } else {
        JoinSpectateScene(true);
    }
}

void ModeChangedAfterHandover() {
    if (HostRole()) HostOnModeChanged();
    else if (g.join.active) JoinOnModeChanged();
}

void HandOverForGameCall() {
    Handover guard;
    if (g.join.active && g.join.world.granted && !g.join.world.ownStory && g.clientWelcomed && Other().load.settled) return JoinSetStory(true);
    APawn* ours = g.join.active ? OurTakenCompanion() : nullptr;
    if (g_release && !g_release(ours))
        Log("net: WARNING the scene's handover for the game's possession change didn't reach the game's picture (our companion %s)", PathOf(ours).c_str());
}

bool InOurSquad(APawn* pawn) {
    ABioPlayerSquad* squad = PlayerSquad();
    for (unsigned m = 0; pawn && squad && m < squad->Members.Count(); ++m)
        if (squad->Members.GetData()[m].SquadMember == pawn) return true;
    return false;
}

void ClientOnControlOffer(proto::ControlOffer const& m) {
    if (m.slot != OwnSlot()) return Log("net join: the host offers the other player (slot %u) %u at gap %u: not ours", static_cast<unsigned>(m.slot), m.id, m.at.gap);
    g.join.world.offered = m.id, g.join.world.offerKnown = true;
    g.join.world.refused.erase(m.id);
    Log("net join: the host offers us %s at gap %u", m.id ? ("id " + std::to_string(m.id)).c_str() : "no companion", m.at.gap);
    if (APawn* offered = m.id ? ClientActorFor(m.id) : nullptr; offered && offered->IsA(AVehicle::StaticClass())) {
        Log("net join: WARNING the host offers id %u at gap %u, a vehicle (%s): not asked for", m.id, m.at.gap, PathOf(offered).c_str());
        Diverged("the host's offered companion is a vehicle");
        g.join.world.refused.insert(m.id);
        return;
    }
    if (!m.id || InOurSquad(ClientActorFor(m.id))) return;
    static unsigned lines = 0;
    if (lines++ < 10) Log("net join: WARNING the host offers id %u at gap %u, %s", m.id, m.at.gap, ClientActorFor(m.id) ? "not in our squad here" : "not found here");
    Diverged("the host's offered companion isn't in our squad here");
    g.join.world.refused.insert(m.id);
}

uint32_t JoinOffered() {
    if (!g.join.world.offerKnown || !g.join.world.offered || g.join.world.refused.count(g.join.world.offered)) return 0;
    uint32_t const id = g.join.world.offered;
    return InOurSquad(ClientActorFor(id)) ? id : 0;
}

std::wstring CompanionName(APawn* pawn) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass()) || !static_cast<ABioPawn*>(pawn)->m_oBehavior) return {};
    UBioActorBehavior_eventGetActorGameName_Parms parms;
    bool const called = CallFunction(static_cast<ABioPawn*>(pawn)->m_oBehavior, L"GetActorGameName", &parms, true);
    std::wstring name = called && parms.ReturnValue.Length() ? std::wstring(parms.ReturnValue.Chars(), parms.ReturnValue.Length()) : std::wstring();
    parms.ReturnValue.~FString();
    return name;
}

void JoinLeftNotice() {
    auto& w = g.join.world;
    if (w.leftTag.empty() || LocalStoryMode()) return;
    std::wstring line;
    if (w.granted) {
        APawn* const now = w.companion.Get();
        if (!now) return;
        std::string const tag = SquadTag(now);
        if (tag == w.leftTag) Log("net join: our squadmate %s is back in the squad: no notice", tag.c_str());
        else line = text::W(text::Id::NowPlayingAs, {w.grantName});
    } else if (w.offerKnown && !w.requested && (!w.offered || w.refused.count(w.offered))) {
        line = text::W(text::Id::WatchingUntilSquadmate);
    } else {
        return;
    }
    if (!line.empty()) {
        bool const named = !w.leftName.empty() && (!w.granted || !w.grantName.empty());
        if (named) notice::Info(text::W(text::Id::LeftTheSquad, {w.leftName}), std::move(line), notice::kAfterLoadMs, {}, w.granted ? "info" : "eye", true);
        if (!named) Log("net join: WARNING the leave's notice for %s has no name from the game: not shown", w.leftTag.c_str());
        else if (w.granted) Log("net join: the leave's notice: %s left, we play %s", w.leftTag.c_str(), w.grantTag.c_str());
        else Log("net join: the leave's notice: %s left, no squadmate for us: we watch", w.leftTag.c_str());
    }
    w.leftTag.clear(), w.leftName.clear();
}

bool JoinCompanionInSquad() {
    if (!g.clientActors.count(g.join.world.controlledId) || g.join.world.hostLetGo) return false;
    if (!g.join.world.companion.Get()) return false;
    ABioPlayerSquad* squad = PlayerSquad();
    if (!squad) return true;
    for (unsigned m = 0; m < squad->Members.Count(); ++m)
        if (g.join.world.companion.Is(squad->Members.GetData()[m].SquadMember)) return true;
    return false;
}

void JoinTick(double now) {
    if (!g.join.active || !g.clientWelcomed) return;
    if (!Other().load.settled) return;
    ClientApplyPendingDeaths();
    JoinLeftNotice();
    if (!g.join.world.requested && Other().load.settled && g.join.squadIndex != kNoCompanion) {
        if (uint32_t id = JoinOffered()) {
            ClientActor& a = g.clientActors[id];
            a.collisionOn = nullptr;
            g.join.world.controlledId = id;
            g.join.world.requested = true;
            if (a.puppet) RestorePuppet(id, a);
            SendMsg(link::ToHost(), proto::ControlRequest{id});
            Log("net join: requesting control of id %u (%s, the host's squad[%u]): the host's offer", id, a.path.c_str(), a.squadIndex);
        }
    }
    if (!g.join.world.granted) return JoinSpectate(now);
    if (!g.join.world.ownStory && !JoinCompanionInSquad()) {
        auto& w = g.join.world;
        bool const byScreen = partyselect::Confirmed() != w.grantScreens;
        if (!byScreen) w.leftTag = w.grantTag, w.leftName = w.grantName;
        Log("net join: our squadmate %s left the squad (%s)", w.grantTag.c_str(),
            byScreen ? "a squad screen's confirm since our grant: no notice" : "its notice owed");
        JoinRelease("our companion left the squad", false);
        g.join.world.requested = false;
        g.join.world.controlledId = 0;
        g.join.world.hostLetGo = false;
        return;
    }

    if (!g.join.world.settleSceneChecked) {
        g.join.world.settleSceneChecked = true;
        if (LocalStoryMode() && !g.join.world.ownStory) Log("net join: a scene of ours that began before our load settled: its handover now"), JoinSetStory(true);
    }
    static bool sceneMissWarned = false;
    if (LocalStoryMode() && !g.join.world.ownStory) {
        if (!sceneMissWarned) sceneMissWarned = true, Log("net join: WARNING a scene of ours began that the game mode hook didn't report: no handover for it");
    } else {
        sceneMissWarned = false;
    }
    if (g.join.world.ownStory) return JoinApplyPuppets(now);
    APawn* const companion = g.join.world.companion.Raw();
    if (APlayerController* pc = LocalPlayerController(); pc && pc->Pawn != companion && !IsDead(companion)) {
        if (!g.join.world.repossessTried) {
            g.join.world.repossessTried = true;
            std::string was = PathOf(pc->Pawn);
            Handover guard;
            if (g_possessPawn && g_possessPawn(companion)) {
                g.join.world.taken = true;
                Log("net join: our controller was on %s outside a scene, not on our companion: possessed it again", was.c_str());
                animbranch::WatchOwnAfter("our possess again outside a scene", companion);
            } else {
                uint32_t const id = g.join.world.controlledId;
                Log("net join: WARNING our controller is on %s outside a scene, and our companion %s couldn't be possessed again: handed "
                    "back to the host's AI, asked again at the host's next offer of it or a new world",
                    was.c_str(), PathOf(companion).c_str());
                JoinRelease("our companion couldn't be possessed", false);
                SendMsg(link::ToHost(), proto::ControlReturn{id});
                g.join.world.requested = false, g.join.world.controlledId = 0, g.join.world.hostLetGo = false;
                g.join.world.refused.insert(id);
                return;
            }
        }
    } else if (pc) {
        g.join.world.repossessTried = false;
    }
    if (companion->Physics == 1 && !movers::KeyOf(companion->Base) && !OutOfWorldNow(companion))
        g.join.world.stood = companion->Location, g.join.world.haveStood = true;
    if (!g.join.world.hostStory && now >= g.join.nextSendMs) {
        g.join.nextSendMs = now + kSnapshotIntervalMs;
        APawn* p = companion;
        proto::ClientSnapshot h;
        h.sequence = ++g.join.sequence;
        h.hostTimeMs = static_cast<uint32_t>(now - g.startMs);
        h.epoch = g.join.epoch;
        lockstep::ReplayedPass(&h.kismetWorld, &h.pass);
        proto::ActorState* st = &h.actors.emplace_back();
        st->id = g.join.world.controlledId;
        h.knocks = knockrecord::Handled(st->id);
        FillPlace(p, st->place, &st->baseKey);
        st->rotation[0] = p->Rotation.Pitch, st->rotation[1] = p->Rotation.Yaw, st->rotation[2] = p->Rotation.Roll;
        st->velocity[0] = p->Velocity.X, st->velocity[1] = p->Velocity.Y, st->velocity[2] = p->Velocity.Z;
        FillPawnState(p, *st, true);
        SendMsg(link::ToHost(), h);
        SendShotAims(link::ToHost(), h.actors);
        ++g.join.sent;
        UCylinderComponent const* const cyl = p->CylinderComponent;
        g_sentWeapon[h.sequence % kSentWeapons] = {h.sequence, st->weaponSlot, st->actionState, st->baseKey, static_cast<uint8_t>(st->cover & 0x0F),
                                                   static_cast<uint8_t>(st->coverAction == 0xFF ? 0xFF : st->coverAction & 0x0F),
                                                   cyl ? cyl->CollisionRadius : 0, cyl ? cyl->CollisionHeight : 0};
    }
    if (proto::ActorState const* st = g.interp.Latest(g.join.world.controlledId)) ClientApplyVitals(companion, *st);

    if (g.join.world.shepardId && !g.join.world.shepard.Get()) ClientActorFor(g.join.world.shepardId);
    if (APawn* const s = g.join.world.shepardId ? g.join.world.shepard.Get() : nullptr) {
        Placement at;
        FVector vel;
        FRotator rot;
        uint8_t hostPhysics = 0;
        SampleOf of;
        if (!HoldDriven(s, g.join.world.shepardHold, g.join.world.shepardId, "Shepard", ShepardHostPhysics(), ShepardHostState())) {
            DropDrivenBase(g.join.world.shepardId);
            ClientApplyShepardWeapon(s);
        } else if (g.interp.Sample(g.join.world.shepardId, now, &at, &rot, &vel, &hostPhysics, &of) && hostPhysics != proto::kPhysicsInterpolating) {
            ClientApplyShepardCover(s);
            ClientApplyShepardWeapon(s);
            if (SceneHolds(s, g.join.world.shepardHold, at, of)) return ++g.join.shepardApplied, DropDrivenBase(g.join.world.shepardId), JoinApplyPuppets(now);
            PuppetGetUpEase(s, g.join.world.shepardHold, g.join.world.shepardId, "Shepard", at);
            Drove const drove = DrivePawn(s, at, rot, vel, of.desiredSpeed, of.sprint);
            if (drove != Drove::NotHere) RecordDrivenBase(g.join.world.shepardId, s, at.baseKey);
            if (drove == Drove::NotHere) {
                MoverAbsent(s, at.baseKey, of, g.join.world.shepardId, "Shepard");
                DropDrivenBase(g.join.world.shepardId);
            } else if (drove == Drove::Failed) {
                ++g.setLocationFailed;
                if (now >= g.join.nextShepardFailLog) {
                    g.join.nextShepardFailLog = now + 2000;
                    Log("net join: Shepard SetLocation (%.0f, %.0f, %.0f, mover %08x) failed; at (%.0f, %.0f, %.0f) physics %u hidden %d",
                        at.place.X, at.place.Y, at.place.Z, at.baseKey, s->Location.X, s->Location.Y, s->Location.Z, s->Physics, s->bHidden);
                }
            }
            ++g.join.shepardApplied;
        }
    }
    JoinApplyPuppets(now);
}

char const* ActivityName(proto::PartnerActivity a) {
    return a == proto::PartnerActivity::Looting   ? "looting"
           : a == proto::PartnerActivity::Hacking ? "hacking"
                                                  : "none";
}

void PauseReceived(Peer& p, proto::PauseState const& msg) {
    bool brake = msg.paused && msg.panel == "CatchingUp";
    if (HostRole() && brake && !(p.pause.remote && p.pause.remotePanel == "CatchingUp")) {
        double now = NowMs();
        if (p.brakes.Began(now)) Log("net brake: the client's %zu brakes within a minute: its game can't keep up", p.brakes.starts.size());
    }
    if (msg.activity != p.pause.remoteActivity)
        Log("net pause: the %s's activity now %s", HostRole() ? "client" : "host", ActivityName(msg.activity));
    p.pause.remoteActivity = msg.activity;
    bool const wheelChanged = msg.wheel != p.pause.remoteWheel || (msg.wheel && msg.mode != p.pause.remoteWheelMode);
    p.pause.remoteWheel = msg.wheel, p.pause.remoteWheelMode = msg.wheel ? msg.mode : 0;
    if (wheelChanged)
        Log("net pause: the %s's menu %s (mode %u)", HostRole() ? "client" : "host", msg.wheel ? "open" : "closed", static_cast<unsigned>(msg.mode));
    if (msg.paused == p.pause.remote && !msg.paused) return void(++g.pause.received);
    if (msg.paused && p.pause.remote && msg.mode == p.pause.remoteMode && msg.panel == p.pause.remotePanel && msg.unit == p.pause.remoteUnit &&
        (msg.unit != proto::PausedUnit::Menu || msg.opener == p.pause.remoteOpener) && msg.kismetWorld == p.pause.remoteKismetWorld &&
        msg.pass == p.pause.remotePass && (HostRole() || msg.by == p.pause.remoteBy))
        return void(++g.pause.received);
    p.pause.remote = msg.paused;
    p.pause.remoteMode = p.pause.remote ? msg.mode : 0;
    p.pause.remotePanel = p.pause.remote ? msg.panel : std::string();
    p.pause.remoteKismetWorld = msg.kismetWorld, p.pause.remotePass = msg.pass;
    p.pause.remoteUnit = p.pause.remote ? msg.unit : proto::PausedUnit::None;
    p.pause.remoteOpener = p.pause.remoteUnit == proto::PausedUnit::Menu ? msg.opener : 0;
    p.pause.remoteBy = !HostRole() && p.pause.remote ? msg.by : 0;
    p.pause.remoteCountdownTickMs = p.pause.remoteBy && msg.countdownMs ? GetTickCount64() + msg.countdownMs : 0;
    g.pause.unitLogged.clear(), g.pause.unitDiverged = false;
    g.pause.waitingLogged = false;
    ++g.pause.received;
    if (p.pause.remoteBy) Log("net pause: the host's pause is player %d's, relayed", p.pause.remoteBy + 1);
    Log("net pause: %s %s%s, after its pass %u of Kismet world %u%s%s", HostRole() ? "client" : "host", p.pause.remote ? "paused" : "resumed",
        p.pause.remote ? (" (mode " + std::to_string(msg.mode) + ", panel " + (p.pause.remotePanel.empty() ? "-" : p.pause.remotePanel) + ")").c_str() : "",
        msg.pass, msg.kismetWorld, p.pause.remoteUnit == proto::PausedUnit::Box ? ", its paused unit (a box)" : p.pause.remoteUnit == proto::PausedUnit::Screen ? ", its paused unit (the squad screen)" : p.pause.remoteUnit == proto::PausedUnit::Menu ? ", its followed menu, opener " : "",
        p.pause.remoteUnit == proto::PausedUnit::Menu ? std::to_string(p.pause.remoteOpener).c_str() : "");
}

void SendMapReady(link::Conn peer, int secondsLeft) {
    proto::MapReady const m{g.load.startResync, g.load.map, g.load.meetWorld, g.load.meetKnown, static_cast<uint8_t>(secondsLeft)};
    if (HostRole() && !peer) SendAll(m);
    else SendMsg(peer, m);
}

bool PeerHere(Peer const& p) {
    return g.load.meetKnown && p.load.remoteWorldKnown && p.load.remoteWorld == g.load.meetWorld;
}

bool OtherSideHere() {
    if (!HostRole()) return PeerHere(g.peers[0]);
    int waited = 0;
    for (Peer const& p : g.peers) {
        if (!SyncWaitsFor(p)) continue;
        if (!PeerHere(p) || p.load.waitLoading) return false;
        ++waited;
    }
    return waited > 0;
}

Peer const* PeerNotHere() {
    for (Peer const& p : g.peers)
        if (SyncWaitsFor(p) && (!PeerHere(p) || p.load.waitLoading)) return &p;
    return nullptr;
}

void TellWhoIsHere(std::array<int, kSlots + 1>& told, int left) {
    if (!PeerNotHere()) return;
    for (Peer const& p : g.peers) {
        bool const here = SyncWaitsFor(p) && PeerHere(p) && !p.load.waitLoading;
        int const now = !here ? 0 : left ? 2 : 1;
        if (now > told[p.slot]) SendMapReady(p.who().conn, left);
        told[p.slot] = now;
    }
}

void SayWhoMisses(std::wstring const& name, int left) {
    bool const named = std::exchange(g.load.waitLineFor, name) != name;
    int const before = std::exchange(g.load.waitLineLeft, left);
    if (!named && before == left) return;
    std::wstring line = names::Strip(text::W(text::Id::WaitingFor, {name}));
    if (left) line = L"(" + std::to_wstring(left) + L") " + line;
    loadscreen::WaitLine(line, !named && before && left);
}

constexpr int kCountFromS = 60;
int SecondsShown(double leftMs) {
    if (g_testWaitStepMs) return 1 + static_cast<int>(static_cast<uint64_t>(NowMs()) / g_testWaitStepMs % kCountFromS);
    int const left = leftMs > 0 ? static_cast<int>(std::ceil(leftMs / 1000)) : 0;
    return left <= kCountFromS ? left : 0;
}

void ClientNamesWait() {
    auto const& screen = g.join.hostScreen;
    if (HostRole() || !g.clientWelcomed || g.load.startPending || !g.load.ready || !loadscreen::MapLoadScreenUp()) return;
    if (!screen.known || !g.load.meetKnown || screen.world != g.load.meetWorld) return;
    if (!screen.waits) {
        if (!g.load.waitLineFor.empty()) SayWhoMisses(names::Other(), 0);
        return;
    }
    for (RosterEntry const& r : g.join.roster.players)
        if (r.slot && r.slot != g.join.slot) return SayWhoMisses(SlotName(r.slot), screen.dropAtMs ? SecondsShown(screen.dropAtMs - NowMs()) : 0);
}

void OnMapReady(Peer& p, proto::MapReady const& m) {
    if (HostRole() && p.load.waitLoading) Log("net host: the client's map ready from before its load of our save");
    p.load.remoteMap = m.map;
    p.load.remoteResync = m.resync;
    p.load.remoteWorld = m.hostWorld, p.load.remoteWorldKnown = m.hostWorldKnown;
    Log("net: the other side's map %s is ready (resync %u, the host's Kismet world %s)", p.load.remoteMap.c_str(), m.resync,
        m.hostWorldKnown ? std::to_string(m.hostWorld).c_str() : "not known yet");
    if (HostRole() && session::Admitted() > 1) Log("net host: that map ready is player %d's", p.slot + 1);
    if (PeerHere(p) && (m.map != g.load.map || m.resync != g.load.startResync))
        Log("net: WARNING the other side's world runs the host's Kismet world %u as ours does, on map %s (resync %u), ours %s (resync %u)", m.hostWorld,
            m.map.c_str(), m.resync, g.load.map.c_str(), g.load.startResync);
}

void ClientNewWorld();
void HostZoneSaveDue(std::string const& map);
void HostGameAutoSaveStep();

bool MenuMap(std::string const& map) {
    return _stricmp(map.c_str(), "EntryMenu") == 0;
}

void BeginWorld(std::string const& map, uint32_t resync, bool otherComes) {
    if (!HostRole() && g.join.active) ClientNewWorld();
    if (HostRole()) HostLootNewWorld();
    if (HostRole()) g.zoneSave = {};
    for (Peer& p : g.peers) p.pause.remoteActivity = proto::PartnerActivity::None;
    if (HostRole())
        for (Peer& p : g.peers)
            if (p.world.peerKnown) p.world.stalePeer = p.world.peer, p.world.stalePeerKnown = true, p.world.peerKnown = false, p.world.droppedStalePeer = 0;
    g.load.ready = false;
    for (Peer& p : g.peers) p.load.settled = false, p.load.syncFrom = 0;
    g.load.syncSent = false, g.load.syncPending = 0;
    g.load.sinceMs = NowMs();
    g.load.startPending = true, g.load.startResync = resync, g.load.startWait = otherComes, g.load.minStepDue = false, g.load.lateLogged = false, g.load.noPawnLogged = false,
    g.load.hostLoadFailed = false;
    g.load.startCancel.clear(), g.load.waitLineFor.clear(), g.load.waitLineLeft = 0;
    if (HostRole()) g.load.meetWorld = static_cast<uint8_t>(rec::KismetWorld()), g.load.meetKnown = true;
    Log("net: %s: a new world (resync %u)%s", map.c_str(), resync, otherComes ? "; the other side's comes to the same start point" : "");
}

bool MapLoaded(AWorldInfo* world, APlayerController* pc) {
    if (!pc->Pawn) return false;
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        if (!l) continue;
        if (levelstate::Coming(levelstate::StageOf(l))) return false;
    }
    return true;
}

void HostSendSync() {
    g.world.syncing = true;
    HostBuildTable("the sync point");
    if (g.hostTableBuilt) {
        TableWrite writing;
        HostScanHidden();
    }
    g.hostSceneSent = LocalStoryMode();
    g_records.Stamp(proto::SpectateState{g.hostSceneSent});
    for (HostActor& a : g.hostActors) {
        a.squadKnown = false, a.collisionKnown = false;
        HostAnnounce(a);
    }
    for (Peer& p : g.peers) p.offerSent = false;
    HostOffer("the sync point");
    std::set<std::string> dead(g.deadPaths.begin(), g.deadPaths.end());
    ForEachLevelActor([&](AActor* a) {
        if (a->IsA(APawn::StaticClass()) && !a->bDeleteMe && IsDead(static_cast<APawn*>(a)) && kismet::IsLoadedActor(a)) dead.insert(kismet::ActorRef(a));
    });
    for (std::string const& path : dead) HostSendDead(path), g.deathRecord.insert(DeathKeyOf(path));
    proto::SyncDone done{++g.load.syncSequence, g.load.map};
    g_records.Stamp(done);
    for (Peer& p : g.peers)
        if (SyncWaitsFor(p) && !p.load.settled && !p.load.syncFrom) p.load.syncFrom = done.sequence;
    g.world.syncing = false;
    g.load.syncSent = true, g.load.syncSentMs = NowMs();
    Log("net host: sync %u sent for %s (%zu actors, %zu dead)", done.sequence, g.load.map.c_str(), g.hostActors.size(), dead.size());
}

void ClientOnSyncDone(proto::SyncDone const& m, uint8_t world) {
    std::string const& map = m.map;
    if (!map.empty() && map != g.load.map) {
        Log("net join: WARNING sync %u for %s, but we are on %s", m.sequence, map.c_str(), g.load.map.c_str());
        return Diverged("the host's sync point names another map");
    }
    g.load.syncPending = m.sequence;
    Other().world.pendingPeer = world & proto::kWorldGeneration, Other().world.pendingKnown = true;
    Log("net join: sync %u received (the host's world %u)", m.sequence, Other().world.pendingPeer);
}

void ClientApplySync() {
    unsigned resolved = 0, total = 0;
    std::string missing;
    for (auto& [id, a] : g.clientActors) {
        if (a.puppet || a.hostDropped || id == g.join.world.controlledId) {
            ++total, ++resolved;
            continue;
        }
        if (!a.destroyedHere.Kept()) ClientResolve(id, a, true);
        ++total;
        if (a.local.Get()) ++resolved;
        else missing += " " + std::to_string(id) + (a.path.empty() ? "" : "=" + a.path);
        if (a.kind == proto::ActorKind::Player && id == g.join.world.shepardId && a.local.Get())
            g.join.world.shepard = a.local;
    }
    if (Peer::World& w = Other().world; w.pendingKnown) w.peer = w.pendingPeer, w.peerKnown = true, w.pendingKnown = false;
    SendMsg(link::ToHost(), proto::SyncAck{g.load.syncPending});
    Log("net join: sync %u applied: %u of %u actors here%s%s", g.load.syncPending, resolved, total,
        missing.empty() ? "" : lockstep::Driven() ? ", not here yet (our replay behind the host's passes):" : ", WARNING not here:", missing.c_str());
    g.load.syncPending = 0;
    Other().load.settled = true;
    g.pause.activityOwed = true;
    AfterLoadNotice();
    ClientJoinedNotice();
}

USFXEngine* SaveEngine();

void LoadTick(double now) {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (g.load.newWorld && pc && world) {
        g.load.newWorld = false;
        g.load.clearing = false;
        std::string worldPath = PathOf(world);
        std::string worldMap = worldPath.substr(0, worldPath.find('.'));
        bool sameMap = worldMap == g.load.map, hosting = HostRole() && link::ConnectedCount(link::Listening()) > 0;
        using C = proto::WorldCause;
        C cause = g.load.cause;
        Log("net: a new player controller on %s (our map %s; %s)", worldMap.c_str(), g.load.map.c_str(), CauseText(cause));
        if (cause == C::MapChange || cause == C::NewCareer) ladder::ForgetRepeats();
        if (sameMap) {
            g.deadPaths.clear();
            g.deathRecord.clear();
        }
        bool connected = HostRole() ? hosting && Other().who().conn && !PartnerWithoutWorld()
                                : g.clientWelcomed && !g.join.awaitingSave && !g.join.awaitingHostLoad;
        if (hosting && cause == C::Resync) {
            if (g.resync.hostLoadIssued) g.resync.hostLoaded = true;
            else Log("net host: our load of a given-up resync's save landed during resync %u: the fresh resync loads its own", g.resync.sequence);
            std::string const& loaded = !g.resync.ownName.empty() ? g.resync.ownName : !g.resync.issuedLoad.empty() ? g.resync.issuedLoad : g.resync.name;
            Log("net host: resync %u: our load of %s is done (%.0f ms)", g.resync.sequence, loaded.c_str(), NowMs() - g.resync.hostLoadMs);
            BeginWorld(worldMap, g.resync.sequence, true);
        } else if (cause == C::Unshared && hosting && Other().who().conn && !PartnerWithoutWorld() && !MenuMap(worldMap)) {
            BeginWorld(worldMap, 0, false);
            HostResyncStart("our game loaded a save", false, true);
        } else if (!HostRole() && cause == C::Resync) {
            if (!g.resync.loadAnswersLadder && ladder::RepeatKnown()) {
                Log("net join: resync %u isn't the answer to our ladder ask (the host's own load, a join's or an asked one's): a later divergence repeats none before it",
                    g.resync.sequence);
                ladder::ForgetRepeats();
            }
            ClientSaveLoaded();
            BeginWorld(worldMap, g.resync.sequence, true);
        } else {
            bool const meet = connected && (cause == C::MapChange || cause == C::NewCareer) && (g.resync.phase == State::Resync::Phase::None || HostFirstCheckFirst());
            BeginWorld(worldMap, 0, meet);
            if (HostRole() && meet && cause == C::MapChange && !MenuMap(worldMap)) HostZoneSaveDue(worldMap);
        }
    }
    static APlayerController* lastPc = nullptr;
    if (pc != lastPc) {
        std::string busy = SaveSystemBusy();
        USFXEngine* engine = SaveEngine();
        float played = 0;
        if (engine) {
            USFXEngine_execGetPlayTimeSeconds_Parms t;
            CallFunction(engine, L"GetPlayTimeSeconds", &t, true);
            played = t.ReturnValue;
        }
        Log("net: player controller %s (save system: %s; current save game %s, last seconds played %.1f, play time %.1f)", PathOf(pc).c_str(),
            busy.empty() ? "idle" : busy.c_str(), engine ? FullName(engine->CurrentSaveGame).c_str() : "-", engine ? engine->LastSecondsPlayed : 0.f,
            played);
        lastPc = pc;
    }
    if (!world) return;
    std::string path = PathOf(world);
    std::string map = path.substr(0, path.find('.'));
    if (map != g.load.map) {
        g.load.map = map;
        g.deathRecord.clear();
        g.deadPaths.clear();
        g.load.clearing = false;
        Log("net: map %s loading", map.c_str());
    }
    bool connected = HostRole() ? Other().who().conn != nullptr : g.clientWelcomed;
    if (!g.load.ready && !g.load.startPending && MapLoaded(world, pc)) {
        g.load.ready = true;
        Log("net: map %s ready", map.c_str());
        if (connected) SendMapReady(HostRole() ? nullptr : link::ToHost());
    }
    if (connected && (HostRole() ? AnyUnsettled() : !Other().load.settled) && g.load.ready) {
        bool ownLoadDue = g.resync.phase == State::Resync::Phase::Sent && !g.resync.hostLoaded;
        if (HostRole() && !g.load.syncSent && OtherSideHere() && !ownLoadDue) HostSendSync();
        if (!HostRole() && g.load.syncPending) ClientApplySync();
    }
    bool unsettled = !HostRole() && !Other().load.settled;
    if (HostRole())
        for (Peer const& p : g.peers) unsettled |= p.who().conn && !p.load.settled && !p.awaitsLoad;
    bool hold = connected && pc->Pawn && unsettled && !g.join.awaitingHostLoad;
    if (hold && !g.load.holding) g.load.holdSinceMs = now;
    if (hold != g.load.holding)
        Log("net: %s", hold                ? "waiting for the other side (sync point)"
                       : !unsettled ? ("sync point done after " + std::to_string(static_cast<int>(now - g.load.holdSinceMs)) + " ms, going on").c_str()
                                        : "not holding (no pawn yet, or no partner)");
    g.load.holding = hold;
}

struct OurMenu {
    uint8_t current = 0;
    uint8_t covered = 0;
};
USFXGameModeManager* OurModeManager(APlayerController* pc) {
    return pc && pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc)->GameModeManager : nullptr;
}
bool MenuMode(unsigned mode) {
    return mode == 2 || mode == 3 || mode == 4;
}
OurMenu ReadOurMenu(APlayerController* pc) {
    OurMenu m;
    USFXGameModeManager* manager = OurModeManager(pc);
    if (!manager) return m;
    unsigned const current = manager->CurrentMode;
    if (MenuMode(current)) m.current = static_cast<uint8_t>(current);
    for (unsigned mode : {4u, 2u, 3u})
        if (mode != current && mode < manager->GameModes.Count())
            if (USFXGameModeBase* gm = manager->GameModes.GetData()[mode]; gm && gm->bIsActive && !m.covered) m.covered = static_cast<uint8_t>(mode);
    return m;
}

char const* MenuName(unsigned mode) {
    return mode == 4 ? "command menu" : mode == 2 ? "power wheel" : mode == 3 ? "weapon wheel" : "menu";
}

char const* CloseMenuNow(char const* why) {
    APlayerController* pc = LocalPlayerController();
    USFXGameModeManager* manager = OurModeManager(pc);
    if (!manager) return nullptr;
    unsigned const before = manager->CurrentMode;
    char const* closed = nullptr;
    for (unsigned mode : {4u, 2u, 3u}) {
        if (mode >= manager->GameModes.Count()) continue;
        USFXGameModeBase* gm = manager->GameModes.GetData()[mode];
        if (!gm || !gm->bIsActive) continue;
        USFXGameModeManager_eventDisableMode_Parms p{};
        p.Mode = static_cast<unsigned char>(mode);
        CallFunction(manager, L"DisableMode", &p);
        closed = MenuName(mode);
        Log("net pause: our %s closed by the game's own exit (%s): mode %u -> %u, players-only %d", closed, why, before,
            static_cast<unsigned>(manager->CurrentMode), pc->WorldInfo ? static_cast<int>(pc->WorldInfo->bPlayersOnly) : -1);
    }
    g.pause.wasCovered = false;
    return closed;
}

bool PauseLoading() {
    return !g.load.ready || (!HostRole() && g.resync.clientPhase == State::Resync::ClientPhase::Loading) ||
           (HostRole() && g.resync.hostLoadIssued && !g.resync.hostLoaded);
}

char const* HostPartnerPauseNotYet(Peer const& p) {
    bool brake = _stricmp(p.pause.remotePanel.c_str(), "CatchingUp") == 0;
    if (!heldleave::Stands() && !PlayerCouldPause()) return "our player couldn't pause here";
    if (!p.load.settled) return "a load or sync point here";
    if (brake && g.resync.phase != State::Resync::Phase::None) return "a resync (it releases the brake)";
    return nullptr;
}

Peer& PauseHolder() {
    if (HostRole()) {
        for (Peer& p : g.peers)
            if (p.who().conn && p.pause.remote && !HostPartnerPauseNotYet(p)) return p;
        for (Peer& p : g.peers)
            if (p.who().conn && p.pause.remote) return p;
    }
    return Other();
}

bool PauseConnected() {
    return HostRole() ? link::ConnectedCount(link::Listening()) > 0 : g.clientWelcomed;
}

bool ReplayAtHostPause() {
    uint8_t replayedWorld = 0;
    uint32_t replayed = 0;
    return lockstep::ReplayedPass(&replayedWorld, &replayed) && replayedWorld == Other().pause.remoteKismetWorld && replayed >= Other().pause.remotePass;
}

bool AllPlayersMenuOrWatching() {
    for (Peer const& p : g.peers)
        if (p.who().conn && !(p.remote.id == 0 || p.pause.remoteWheel)) return false;
    return true;
}

bool MenuDue(bool open) {
    if (!open) return false;
    if (!PauseConnected()) return true;
    if (HostRole())
        return AllPlayersMenuOrWatching() || std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& p) { return p.who().conn && p.pause.partnerHolds; });
    return Other().pause.remote && Other().pause.remoteUnit == proto::PausedUnit::Wheels && lockstep::Driven() && ReplayAtHostPause() && !lockstep::Stalled();
}

struct MenuPauseFns {
    UFunction* pauseGame = nullptr;
    UStruct* callers[6] = {};
} g_menuPause;
unsigned g_menuPauseLines = 0;

bool MenuPauseResolve() {
    static char const* const paths[6] = {"SFXGame.SFXGameModeCommand.Activated",    "SFXGame.SFXGameModeCommand.Deactivated",
                                         "SFXGame.SFXGameModePowerWheel.Activated", "SFXGame.SFXGameModePowerWheel.Deactivated",
                                         "SFXGame.SFXGameModeWeaponWheel.Activated", "SFXGame.SFXGameModeWeaponWheel.Deactivated"};
    g_menuPause = {};
    UObject* pause = EngineFindObject("Engine.WorldInfo.PauseGame");
    if (!pause || !pause->IsA(UFunction::StaticClass())) return Log("net pause: WARNING Engine.WorldInfo.PauseGame not found"), false;
    for (int i = 0; i < 6; ++i) {
        UObject* f = EngineFindObject(paths[i]);
        if (!f || !f->IsA(UFunction::StaticClass())) return Log("net pause: WARNING %s not found", paths[i]), false;
        g_menuPause.callers[i] = static_cast<UStruct*>(f);
    }
    g_menuPause.pauseGame = static_cast<UFunction*>(pause);
    return true;
}

bool MenuPauseScriptOverride(UObject* self, FFrame* stack, void*  ) {
    if (!g_menuPause.pauseGame || stack->Node != g_menuPause.pauseGame) return false;
    if ((!HostRole() && !PlayerRole()) || !stack->Locals || !self->IsA(AWorldInfo::StaticClass())) return false;
    UStruct* caller = stack->PreviousFrame ? stack->PreviousFrame->Node : nullptr;
    int which = -1;
    for (int i = 0; i < 6 && caller; ++i)
        if (g_menuPause.callers[i] == caller) which = i;
    if (which < 0) return false;
    auto* world = static_cast<AWorldInfo*>(self);
    bool const pause = reinterpret_cast<AWorldInfo_execPauseGame_Parms*>(stack->Locals)->bPause != 0;
    char const* const menu = which < 2 ? "command menu" : which < 4 ? "power wheel" : "weapon wheel";
    bool due = false;
    if (pause) {
        due = MenuDue(true);
        if (due && !world->bPlayersOnly) world->bPlayersOnly = 1, g.pause.ours = true;
    } else if (g.pause.ours) {
        APlayerController* pc = LocalPlayerController();
        if (HostRole() && g.pause.applied && g.pause.form == State::Pause::Form::Menu && pc) {
            world->Pauser = pc->PlayerReplicationInfo, g.pause.form = State::Pause::Form::Pauser;
            Log("net pause: the client's pause goes on as Pauser at our %s's close", menu);
        }
        world->bPlayersOnly = 0, g.pause.ours = false;
    }
    if (g_menuPauseLines++ < 300)
        Log("net pause: the menu's pause call answered (%s %s, %s, due %s): players-only %d, ours %d", menu, which % 2 ? "Deactivated" : "Activated",
            pause ? "TRUE" : "FALSE", pause ? (due ? "yes" : "no") : "-", static_cast<int>(world->bPlayersOnly), static_cast<int>(g.pause.ours));
    return true;
}

void PauseReason(APlayerController* pc, uint8_t* mode, std::string* panel) {
    if (pc->IsA(ABioPlayerController::StaticClass()) && static_cast<ABioPlayerController*>(pc)->GameModeManager)
        *mode = static_cast<ABioPlayerController*>(pc)->GameModeManager->CurrentMode;
    if (pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) && static_cast<ABioWorldInfo*>(pc->WorldInfo)->m_bPausedByFocusLoss)
        return void(*panel = "FocusLost");
    APlayerController_execGetScaleFormManager_Parms gui;
    CallFunction(pc, L"GetScaleFormManager", &gui, true);
    if (gui.ReturnValue && gui.ReturnValue->m_FocusPanel)
        if (char const* tag = gui.ReturnValue->m_FocusPanel->nmTag.GetName()) *panel = tag;
}

proto::PauseState HostReportFor(Peer const& q, proto::PauseState const& own, bool stallHolds);
bool SameReport(proto::PauseState const& a, proto::PauseState const& b);
void LogPauseSent(proto::PauseState const& m, char const* to, char const* relay);

void HostSendPauses(proto::PauseState const& own, bool owed) {
    bool const several = PlayersIn() > 1;
    for (Peer& q : g.peers) {
        if (!q.who().conn) continue;
        proto::PauseState m = HostReportFor(q, own, g.pause.stallApplied || heldleave::Stands());
        if (SameReport(m, q.pause.sent) && !owed) continue;
        if (m.paused && q.pause.sent.paused) {
            proto::PauseState a = m;
            a.activity = q.pause.sent.activity;
            if (SameReport(a, q.pause.sent)) m.kismetWorld = q.pause.sent.kismetWorld, m.pass = q.pause.sent.pass;
        }
        SendMsg(q.who().conn, m);
        q.pause.sent = m;
        ++g.pause.sent;
        std::string const to = several ? " to player " + std::to_string(q.slot + 1) : std::string();
        std::string const relay = m.by ? ", player " + std::to_string(m.by + 1) + "'s pause relayed" : std::string();
        LogPauseSent(m, to.c_str(), relay.c_str());
    }
}

void LogPauseSent(proto::PauseState const& m, char const* to, char const* relay) {
    bool const sendPaused = m.paused, wheel = m.wheel;
    Log("net pause: sent %s%s%s%s%s%s%s", sendPaused ? "paused" : "resumed", wheel ? ", our menu open" : "",
        sendPaused ? (" (mode " + std::to_string(m.mode) + ", panel " + (m.panel.empty() ? "-" : m.panel) + ")").c_str() : wheel ? (" (mode " + std::to_string(m.mode) + ")").c_str() : "",
        m.unit == proto::PausedUnit::Box ? ", our pass's paused unit (a box)" : m.unit == proto::PausedUnit::Screen ? ", our pass's paused unit (the squad screen)" : m.unit == proto::PausedUnit::Menu ? ", our followed menu, opener " : m.unit == proto::PausedUnit::Wheels ? ", both menus open (our menu's hold)" : "",
        m.unit == proto::PausedUnit::Menu ? std::to_string(m.opener).c_str() : "", relay, to);
}

bool SameReport(proto::PauseState const& a, proto::PauseState const& b) {
    if (a.paused != b.paused || a.wheel != b.wheel || a.activity != b.activity || a.by != b.by) return false;
    if ((a.paused || a.wheel) && a.mode != b.mode) return false;
    if (!a.paused) return true;
    if (a.panel != b.panel || a.unit != b.unit || a.opener != b.opener) return false;
    return a.unit == proto::PausedUnit::None || a.unit == proto::PausedUnit::Wheels || (a.kismetWorld == b.kismetWorld && a.pass == b.pass);
}

proto::PauseState HostReportFor(Peer const& q, proto::PauseState const& own, bool stallHolds) {
    proto::PauseState m = own;
    if (own.paused) {
        if (m.unit == proto::PausedUnit::Wheels && !q.pause.remoteWheel) m.unit = proto::PausedUnit::None;
        return m;
    }
    for (Peer const& p : g.peers) {
        if (&p == &q || !p.who().conn) continue;
        bool const holds = p.pause.partnerHolds, silent = stallHolds && silence::Of(p.slot).held;
        if (!holds && !silent) continue;
        m.paused = true, m.by = static_cast<uint8_t>(p.slot), m.unit = proto::PausedUnit::None, m.opener = 0;
        m.mode = holds ? p.pause.remoteMode : 0;
        m.panel = holds ? p.pause.remotePanel : "NotResponding";
        if (!holds && silence::Of(p.slot).deadlineMs > NowMs()) m.countdownMs = static_cast<uint32_t>(silence::Of(p.slot).deadlineMs - NowMs());
        return m;
    }
    return m;
}

void PauseTick() {
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return;
    bool connected = PauseConnected();

    if (!HostRole() && Other().pause.remote && Other().pause.remoteUnit == proto::PausedUnit::Menu) screens::HostMenuUp(Other().pause.remoteOpener, Other().pause.remotePanel.c_str());
    if (!HostRole() && Other().pause.remote && Other().pause.remoteUnit == proto::PausedUnit::Screen) screens::HostMenuUp(0, "PartySelect");

    bool const session = HostRole() || PlayerRole();
    if (g.pause.ours && !world->bPlayersOnly) {
        g.pause.ours = false;
        Log("net pause: our menu's hold was cleared by another writer (players-only 0 with ours set): ours dropped, the rule applies anew");
    }
    OurMenu menu = ReadOurMenu(pc);
    if (menu.covered) g.pause.wasCovered = true;
    if (menu.current && g.pause.wasCovered) {
        CloseMenuNow("current again after the mode that covered it");
        menu = ReadOurMenu(pc);
    }
    if (!menu.current && !menu.covered) g.pause.wasCovered = false;
    if (!HostRole() && connected && Other().pause.remote && Other().pause.remoteUnit != proto::PausedUnit::Wheels && menu.current) {
        if (char const* closed = CloseMenuNow("the host's pause")) Log("net pause: our %s closed at the host's pause", closed);
        menu = ReadOurMenu(pc);
    }
    if (connected && AnyStallHeld() && !g.pause.stallApplied && menu.current) {
        if (char const* closed = CloseMenuNow("the partner isn't responding")) Log("net pause: our %s closed at the silent-partner pause", closed);
        menu = ReadOurMenu(pc);
    }
    if (!HostRole() && Other().pause.remote && Other().pause.remoteUnit == proto::PausedUnit::Wheels && !menu.current && !g.pause.wheelsIgnoredLogged) {
        g.pause.wheelsIgnoredLogged = true;
        Log("net pause: the host's both-menus hold ignored: our menu isn't open");
    }
    if (!(Other().pause.remote && Other().pause.remoteUnit == proto::PausedUnit::Wheels)) g.pause.wheelsIgnoredLogged = false;
    if (session && menu.current && world->bPlayersOnly && !g.pause.ours && !(!HostRole() && (lockstep::PlayersOnlyByReplay() || screens::HoldsUs()))) {
        g.pause.ours = true;
        Log("net pause: our open %s's players-only from before the session adopted as our hold", MenuName(menu.current));
    }
    if (HostRole())
        for (Peer& p : g.peers) p.pause.partnerHolds = connected && p.who().conn && p.pause.remote && !PauseLoading() && !HostPartnerPauseNotYet(p);
    if (session) {
        bool const due = MenuDue(menu.current != 0);
        if (due && !world->bPlayersOnly) {
            world->bPlayersOnly = 1, g.pause.ours = true;
            uint8_t replayedWorld = 0;
            uint32_t replayed = 0;
            if (!HostRole()) lockstep::ReplayedPass(&replayedWorld, &replayed);
            uint32_t kismetWorld = 0, pass = 0;
            bool inPass = false;
            if (HostRole()) rec::Position(&kismetWorld, &pass, &inPass);
            Log("net pause: our %s holds the world now (%s): our pass %u of world %u, the host's %u of world %u", MenuName(menu.current),
                !connected ? "alone" : !HostRole() ? "both menus open: at the host's pass" : AllPlayersMenuOrWatching() ? "every player's menu open or watching" : "a player's pause",
                HostRole() ? pass : replayed, HostRole() ? kismetWorld : static_cast<uint32_t>(replayedWorld), HostRole() ? pass : Other().pause.remotePass,
                HostRole() ? kismetWorld : static_cast<uint32_t>(Other().pause.remoteKismetWorld));
        } else if (g.pause.ours && !due) {
            world->bPlayersOnly = 0, g.pause.ours = false;
            Log("net pause: our %s's hold lifted (the rule no longer holds the world)", MenuName(menu.current));
        }
    }

    bool const asking = heldleave::Holds();
    bool local = world->bPlayersOnly && !g.pause.ours && !asking && !(HostRole() && AnyUseFroze()) &&
                 !(!HostRole() && (lockstep::PlayersOnlyByReplay() || screens::HoldsUs()));
    uint8_t mode = 0;
    std::string panel;
    if (local) PauseReason(pc, &mode, &panel);
    bool ownGameOver = local && !HostRole() && _stricmp(panel.c_str(), "GameOver") == 0;
    if (ownGameOver) local = false, mode = 0, panel.clear();
    bool sendPaused = local;
    if (HostRole() && kismetbox::CreditsRunning()) sendPaused = false, mode = 0, panel.clear();
    brake::Tick();
    if (!HostRole() && brake::Now().asking && !local) sendPaused = true, mode = 0, panel = "CatchingUp";
    bool ownLoadHold = HostRole() && g.resync.ownLoad &&
                       (g.resync.phase == State::Resync::Phase::WaitAble || g.resync.phase == State::Resync::Phase::Saving);
    if (ownLoadHold && !local) sendPaused = true, mode = 0, panel = "Resync";
    uint8_t unitWorld = 0;
    uint32_t unitPass = 0, unitOpener = 0;
    proto::PausedUnit unit = HostRole() && local ? screens::HostPausedUnit(&unitWorld, &unitPass, &unitOpener) : proto::PausedUnit::None;
    if (HostRole() && g.pause.ours && !local && AllPlayersMenuOrWatching()) {
        sendPaused = true;
        PauseReason(pc, &mode, &panel);
        if (std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& p) { return p.who().conn && p.pause.remoteWheel; })) unit = proto::PausedUnit::Wheels;
    }
    if (HostRole() && local && unit == proto::PausedUnit::None) unit = kismetbox::HostPausedUnit(&unitWorld, &unitPass);
    if (unit == proto::PausedUnit::None) unitWorld = 0, unitPass = 0;
    if (unit == proto::PausedUnit::Menu)
        if (UBioSFPanel* top = screens::HostPanel(); top && top->nmTag.GetName()) panel = top->nmTag.GetName();
    if (unit == proto::PausedUnit::Menu && screens::HostScriptLoot()) panel = "LootScreen";
    if (unit == proto::PausedUnit::Menu && screens::HostShop()) panel = "ShopScreen";
    if (unit == proto::PausedUnit::Menu && screens::HostLocker()) panel = "LockerScreen";
    if (unit == proto::PausedUnit::Menu && screens::HostSpecialization()) panel = "SpecializationScreen";
    bool const wheel = menu.current != 0;
    if (wheel && !sendPaused) mode = menu.current;
    proto::PartnerActivity const activity = hackwatch::OwnPanelUp() ? proto::PartnerActivity::Hacking
                                            : loot::OwnScreenUp()   ? proto::PartnerActivity::Looting
                                                                    : proto::PartnerActivity::None;
    if (HostRole() && g_testPauseSkip && kismetbox::HostBoxAnswers() != g_testPauseSkipAnswers) {
        g_testPauseSkipLeft = std::exchange(g_testPauseSkip, 0u);
        Log("net test: our box answered: our next %u pause ticks send no report", g_testPauseSkipLeft);
    }
    bool const skipReport = g_testPauseSkipLeft && (--g_testPauseSkipLeft, true);
    if (g.pause.activityOwed && activity == proto::PartnerActivity::None && g.pause.localActivity == activity) g.pause.activityOwed = false;
    bool const pauseChanged = sendPaused != g.pause.localSent || wheel != g.pause.localWheel || (wheel && mode != g.pause.localMode) ||
                              (sendPaused && (mode != g.pause.localMode || panel != g.pause.localPanel || unit != g.pause.localUnit ||
                                              unitOpener != g.pause.localOpener || unitWorld != g.pause.localUnitWorld || unitPass != g.pause.localUnitPass));
    bool const ownDue = pauseChanged || activity != g.pause.localActivity || g.pause.activityOwed;
    if (connected && !skipReport && (ownDue || HostRole())) {
        bool const owed = g.pause.activityOwed;
        if (ownDue) {
            g.pause.localSent = sendPaused, g.pause.localMode = mode, g.pause.localPanel = panel, g.pause.localUnit = unit, g.pause.localOpener = unitOpener;
            g.pause.localUnitWorld = unitWorld, g.pause.localUnitPass = unitPass;
            g.pause.localWheel = wheel;
            if (activity != g.pause.localActivity) Log("net pause: our activity now %s", ActivityName(activity));
            g.pause.localActivity = activity, g.pause.activityOwed = false;
        }
        proto::PauseState m{sendPaused, mode, panel};
        m.wheel = wheel;
        m.activity = activity;
        m.unit = sendPaused ? unit : proto::PausedUnit::None;
        m.opener = m.unit == proto::PausedUnit::Menu ? unitOpener : 0;
        uint32_t kismetWorld = 0;
        if (bool inPass = false; HostRole() && rec::Position(&kismetWorld, &m.pass, &inPass)) m.kismetWorld = static_cast<uint8_t>(kismetWorld);
        if (m.unit != proto::PausedUnit::None && m.unit != proto::PausedUnit::Wheels) m.kismetWorld = unitWorld, m.pass = unitPass;
        if (HostRole()) {
            HostSendPauses(m, owed);
        } else {
            lockstep::ReplayedPass(&m.kismetWorld, &m.pass);
            if (!pauseChanged && sendPaused) m.kismetWorld = g.pause.sentKismetWorld, m.pass = g.pause.sentPass;
            g.pause.sentKismetWorld = m.kismetWorld, g.pause.sentPass = m.pass;
            SendMsg(link::ToHost(), m);
            ++g.pause.sent;
            LogPauseSent(m, "", "");
            if (pauseChanged && !sendPaused) ControlsWatch("our pause's end");
        }
    }

    bool loading = PauseLoading();
    char const* notYet = nullptr;
    Peer& pp = PauseHolder();
    bool const wheels = pp.pause.remote && !HostRole() && pp.pause.remoteUnit == proto::PausedUnit::Wheels;
    bool const unitPause = pp.pause.remote && !HostRole() && pp.pause.remoteUnit != proto::PausedUnit::None && !wheels && lockstep::Driven();
    bool unitHold = false;
    if (unitPause) {
        uint8_t replayedWorld = 0;
        uint32_t replayed = 0;
        bool const there =
            lockstep::ReplayedPass(&replayedWorld, &replayed) && replayedWorld == pp.pause.remoteKismetWorld && replayed >= pp.pause.remotePass;
        kismetbox::Copy const copy = kismetbox::CopyOf(pp.pause.remoteKismetWorld, pp.pause.remotePass, pp.pause.remoteUnit, pp.pause.remoteOpener);
        bool const menu = pp.pause.remoteUnit == proto::PausedUnit::Menu;
        bool const pending = menu && copy == kismetbox::Copy::None;
        std::string why = !there ? "our replay runs on to it" : pending ? "its opener still to run here" : kismetbox::CopyName(copy);
        unitHold = there && copy != kismetbox::Copy::Held && copy != kismetbox::Copy::Closed && !pending;
        if (why != g.pause.unitLogged) {
            g.pause.unitLogged = why;
            Log("net pause: the host's pause is its pass %u's paused unit (%s): %s here, %s", pp.pause.remotePass,
                pp.pause.remoteUnit == proto::PausedUnit::Box ? "a box" : menu ? "its followed menu" : "the squad screen", unitHold ? "applied" : "not applied", why.c_str());
        }
        if (there && ((copy == kismetbox::Copy::None && !pending) || copy == kismetbox::Copy::Missing) && !g.pause.unitDiverged) {
            g.pause.unitDiverged = true;
            Log("net pause: WARNING the host's pause is its pass %u's paused unit of Kismet world %u, and our replay of it %s", pp.pause.remotePass,
                pp.pause.remoteKismetWorld, kismetbox::CopyName(copy));
            if (pp.pause.remoteUnit == proto::PausedUnit::Box)
                kismetbox::NoCopy(pp.pause.remoteKismetWorld, pp.pause.remotePass, "our replay of the host's pass brought no copy of its box");
            Diverged("the host's paused unit isn't held here by a copy of its UI");
        }
    }
    g.pause.unitHold = unitHold;
    if (pp.pause.remote && !HostRole() && lockstep::Driven() && !unitPause && !wheels) {
        uint8_t replayedWorld = 0;
        uint32_t replayed = 0;
        bool there = lockstep::ReplayedPass(&replayedWorld, &replayed) && replayedWorld == pp.pause.remoteKismetWorld && replayed >= pp.pause.remotePass;
        bool const relayedBrake = pp.pause.remoteBy != 0 && _stricmp(pp.pause.remotePanel.c_str(), "CatchingUp") == 0;
        if (relayedBrake ? (!there || brake::Now().asking) : (!there && !lockstep::Stalled())) notYet = "our replay hasn't run the host's pass yet";
    }
    if (pp.pause.remote && HostRole()) notYet = HostPartnerPauseNotYet(pp);
    if (pp.pause.remote && notYet && !g.pause.waitingLogged) {
        g.pause.waitingLogged = true;
        Log("net pause: the %s's pause not applied yet: %s", HostRole() ? "client" : "host", notYet);
    }
    bool want = connected && !loading && pp.pause.remote && !local && !asking && !ownGameOver && !wheels && (unitPause ? unitHold : !notYet) &&
                !(!HostRole() && screens::HoldsUs());
    bool const menuForm = want && HostRole() && menu.current && g.pause.ours;
    if (menuForm) {
        if (!g.pause.applied || g.pause.form != State::Pause::Form::Menu) {
            if (g.pause.applied && world->Pauser == pc->PlayerReplicationInfo) world->Pauser = nullptr;
            g.pause.applied = true, g.pause.form = State::Pause::Form::Menu;
            Log("net pause: the client's pause applied here as our open %s's players-only", MenuName(menu.current));
        }
    } else if (want && (!world->Pauser || (!g.pause.applied && g.pause.stallApplied && world->Pauser == pc->PlayerReplicationInfo))) {
        g.pause.form = State::Pause::Form::Pauser;
        world->Pauser = pc->PlayerReplicationInfo;
        g.pause.applied = true;
        uint8_t replayedWorld = 0;
        uint32_t replayed = 0;
        if (!HostRole() && lockstep::ReplayedPass(&replayedWorld, &replayed))
            Log("net pause: the host's pause applied here at our replayed pass %u of world %u (the host paused after pass %u of world %u)", replayed,
                replayedWorld, pp.pause.remotePass, pp.pause.remoteKismetWorld);
        else Log("net pause: the %s's pause applied here", HostRole() ? "client" : "host");
    } else if (want && g.pause.applied && g.pause.form == State::Pause::Form::Menu) {
        g.pause.form = State::Pause::Form::Pauser;
    } else if (!want && g.pause.applied) {
        if (g.pause.form == State::Pause::Form::Pauser && world->Pauser == pc->PlayerReplicationInfo && !g.pause.stallApplied) world->Pauser = nullptr;
        g.pause.applied = false;
        Log("net pause: the %s's pause lifted here", HostRole() ? "client" : "host");
    }

    constexpr bool kStallInScenes = true;
    bool const stallWant = AnyStallHeld() && connected && !loading && !local && !asking && !ownGameOver && !(!HostRole() && screens::HoldsUs()) &&
                           (kStallInScenes || !InTalkOrCutscene());
    if (stallWant && !g.pause.stallApplied) {
        bool const already = world->Pauser != nullptr;
        if (!already) world->Pauser = pc->PlayerReplicationInfo;
        g.pause.stallApplied = true;
        Log("net pause: the silent-partner pause applied here%s (stock Pauser, %s)", already ? " (the Pauser already set: the partner's pause holds us too)" : "",
            InTalkOrCutscene() ? "in a scene" : "in play");
    } else if (!stallWant && g.pause.stallApplied) {
        g.pause.stallApplied = false;
        bool const cleared = !g.pause.applied && world->Pauser == pc->PlayerReplicationInfo;
        if (cleared) world->Pauser = nullptr;
        Log("net pause: the silent-partner pause lifted here (%s)%s", !connected ? "the session ended" : AnyStallHeld() ? "its gates closed" : "the partner answers",
            cleared ? "" : ": the Pauser stays, the partner's pause holds us");
    }
}

unsigned g_sceneHoldFrames = 0;

unsigned SceneHoldFor(link::Host h, link::Event const& e) {
    if (!g_sceneHoldFrames || h != link::Connecting() || e.type != link::EventType::Receive || e.channelID != static_cast<uint8_t>(proto::Channel::Ordered) ||
        !e.packet)
        return 0;
    proto::EnvelopeReader envelope(e.packet.data(), e.packet.size());
    uint8_t kind = 0;
    uint8_t const* payload = nullptr;
    size_t length = 0;
    proto::SpectateState m;
    wire::Failure why;
    if (envelope.Read(kind, payload, length) != proto::EnvelopeReader::Next::Message || kind != static_cast<uint8_t>(proto::MsgType::SpectateState) ||
        !proto::Decode(payload, length, m, why) || !m.active || (envelope.World() & proto::kWorldSyncPoint))
        return 0;
    unsigned frames = g_sceneHoldFrames;
    g_sceneHoldFrames = 0;
    Log("net hold: the host's story mode held for %u of our frame starts once it is due; what follows it on the ordered channel waits behind it", frames);
    return frames;
}

unsigned PingMs(link::Conn peer) { return inbox::RoundTripMs(peer); }

struct LinkWatch {
    link::Conn peer = nullptr;
    double sinceMs = 0;
    uint32_t epoch = 0, sent = 0, lost = 0;
    uint64_t sentCommands = 0, resends = 0, resendsTotal = 0;
    uint32_t lowestThrottle = link::kThrottleScale, worstRtt = 0;
    uint32_t datagramsOut = 0, datagramsIn = 0;
    unsigned snapshotsOut = 0, snapshotsIn = 0;
    double lastServiceMs = 0, longestGapMs = 0;
    double passQueuedMs = 0;
    std::vector<float> sendWaitMs;
    double nextLineMs = 0;
    double heldSinceMs = 0;
    size_t heldMost = 0;
};
LinkWatch g_hostLink, g_clientLink;
constexpr size_t kHeldQueue = 50;

LinkWatch& LinkOf(link::Host h) {
    return h == link::Listening() ? g_hostLink : g_clientLink;
}
void LinkSnapshotOut(link::Host h) {
    ++LinkOf(h).snapshotsOut;
}
void LinkPassQueued() {
    if (!g_hostLink.passQueuedMs) g_hostLink.passQueuedMs = NowMs();
}
void LinkPassFlushed() {
    LinkWatch& w = g_hostLink;
    if (w.passQueuedMs) w.sendWaitMs.push_back(static_cast<float>(NowMs() - w.passQueuedMs)), w.passQueuedMs = 0;
}

bool CopiesOrderedArrived(link::Event const& e) {
    copies::Arrived const a = copies::Original(e.packet.data(), e.packet.size(), NowMs());
    if (a.diverged) ladder::Diverged(a.diverged);
    return a.handle;
}

void CopiesDrain(link::Conn peer, double now) {
    std::vector<uint8_t> bytes;
    while (copies::Next(bytes, NowMs())) handshake::PlayerPacket(peer, static_cast<uint8_t>(proto::Channel::Ordered), bytes.data(), bytes.size(), now);
}

link::Conn LinkPeer(link::Host h) {
    link::Conn peer = h == link::Listening() ? Other().who().conn : h == link::Connecting() ? link::ToHost() : nullptr;
    return peer && link::Connected(peer) ? peer : nullptr;
}

void LinkSample(link::Host h, double now) {
    LinkWatch& w = LinkOf(h);
    link::Conn peer = LinkPeer(h);
    if (peer != w.peer) {
        uint64_t total = w.resendsTotal;
        w = {};
        w.resendsTotal = total, w.peer = peer, w.sinceMs = now, w.nextLineMs = now + 1000;
        if (peer) {
            link::PeerStats const ps = link::StatsOf(peer);
            w.epoch = ps.lossEpoch, w.sent = ps.packetsSent, w.lost = ps.packetsLost;
        }
        link::HostStats const hs = link::StatsOf(h);
        w.datagramsOut = hs.datagramsOut, w.datagramsIn = hs.datagramsIn, w.lastServiceMs = now;
        w.passQueuedMs = 0;
        return;
    }
    if (!peer) return;
    link::PeerStats const ps = link::StatsOf(peer);
    bool folded = w.epoch && ps.lossEpoch != w.epoch;
    uint32_t sent = folded ? ps.packetsSent : ps.packetsSent - w.sent, lost = folded ? ps.packetsLost : ps.packetsLost - w.lost;
    w.sentCommands += sent, w.resends += lost, w.resendsTotal += lost;
    w.epoch = ps.lossEpoch, w.sent = ps.packetsSent, w.lost = ps.packetsLost;
    w.lowestThrottle = std::min(w.lowestThrottle, ps.throttle);
    if (now - w.sinceMs >= 1000) w.worstRtt = std::max(w.worstRtt, ps.rttMs);
}

void LinkLine(link::Host h, double now) {
    LinkWatch& w = LinkOf(h);
    link::Conn peer = w.peer;
    if (!peer || now < w.nextLineMs) return;
    w.nextLineMs = now + 1000;
    link::PeerStats const ps = link::StatsOf(peer);
    link::HostStats const hs = link::StatsOf(h);
    uint32_t const window = ps.windowBytes;
    std::vector<float>& waits = w.sendWaitMs;
    std::sort(waits.begin(), waits.end());
    float waitP50 = waits.empty() ? 0 : waits[waits.size() / 2], waitMax = waits.empty() ? 0 : waits.back();
    Log("net link (%s): rtt %u±%u ms (worst %u), throttle %u/32 (lowest %u), resends %llu of %llu commands (%llu in all), loss %.2f %%, "
        "in flight %u of %u B in %zu commands, queued %zu reliable %zu other, datagrams out %u in %u, snapshots out %u in %u, "
        "longest service gap %.0f ms, %zu passes' records waited for our service p50 %.1f ms max %.1f",
        h == link::Listening() ? "the host's of the client" : "the client's of the host", ps.rttMs, ps.rttVarianceMs, w.worstRtt,
        ps.throttle, w.lowestThrottle, static_cast<unsigned long long>(w.resends), static_cast<unsigned long long>(w.sentCommands),
        static_cast<unsigned long long>(w.resendsTotal), ps.lossPercent, ps.inFlightBytes, window, ps.inFlightCommands, ps.queuedReliable,
        ps.queuedOther, hs.datagramsOut - w.datagramsOut, hs.datagramsIn - w.datagramsIn, w.snapshotsOut, w.snapshotsIn, w.longestGapMs,
        waits.size(), waitP50, waitMax);
    waits.clear();
    size_t queued = ps.queuedReliable;
    if (h == link::Listening() && queued >= kHeldQueue) {
        if (!w.heldSinceMs) {
            if (ps.throttle < link::kThrottleScale)
                Log("net host: WARNING the client's stream held by ENet's throttle: %zu reliable commands queued (throttle %u/32, %u of %u B in "
                    "flight)",
                    queued, ps.throttle, ps.inFlightBytes, window);
            else
                Log("net host: the client's stream queued behind ENet's window: %zu reliable commands (%u of %u B in flight)", queued,
                    ps.inFlightBytes, window);
            w.heldSinceMs = now;
        }
        w.heldMost = std::max(w.heldMost, queued);
    } else if (h == link::Listening() && w.heldSinceMs) {
        Log("net host: the client's stream flows again after %.1f s (at most %zu reliable commands queued)", (now - w.heldSinceMs) / 1000,
            w.heldMost);
        w.heldSinceMs = 0, w.heldMost = 0;
    }
    if (h == link::Listening()) copies::LogHostLine();
    if (h == link::Connecting()) copies::LogClientLine();
    w.sentCommands = w.resends = 0;
    w.lowestThrottle = ps.throttle, w.worstRtt = now - w.sinceMs >= 1000 ? ps.rttMs : 0;
    w.datagramsOut = hs.datagramsOut, w.datagramsIn = hs.datagramsIn;
    w.snapshotsOut = w.snapshotsIn = 0;
    w.longestGapMs = 0;
}

class InboxGame final : public inbox::Game {
    double NowMs() override { return OurClockMs(); }
    void Servicing(link::Host h, double now) override {
        LinkWatch& w = LinkOf(h);
        if (w.lastServiceMs) w.longestGapMs = std::max(w.longestGapMs, now - w.lastServiceMs);
        w.lastServiceMs = now;
        if (w.passQueuedMs) w.sendWaitMs.push_back(static_cast<float>(now - w.passQueuedMs)), w.passQueuedMs = 0;
        LinkSample(h, now);
        if (h == link::Listening()) copies::SendDue(now, [](link::Conn to, proto::Copies const& m) { return SendMsg(to, m); });
    }
    void Sample(link::Host h, double now) override { LinkSample(h, now); }
    void Snapshot(link::Host h) override { ++LinkOf(h).snapshotsIn; }
    void Serviced(link::Host h, double now) override { LinkLine(h, now); }
    bool HoldArmed() override { return g_sceneHoldFrames != 0; }
    unsigned HoldFrames(link::Host h, link::Event const& e) override { return SceneHoldFor(h, e); }
    unsigned FrameStarts() override { return g.frameStarts; }
    void HoldEnds(unsigned dueAtStart, double sinceItCameMs) override {
        Log("net hold: the host's story mode handled at our frame start %u (due at %u, %.0f ms after it came)", g.frameStarts, dueAtStart, sinceItCameMs);
    }
    void Handle(bool host, link::Event& e, double now) override {
        if (host) HostHandle(e);
        else ClientHandle(e, now);
    }
} g_inboxGame;
[[maybe_unused]] bool const g_inboxGameSet = (inbox::SetGame(&g_inboxGame), true);

}

namespace {

struct Blocks {
    UFunction* skipCinematic = nullptr;
    UFunction* cinematicFF = nullptr;
    UFunction* skipMovie = nullptr;
    UFunction* autoSave = nullptr;
    UFunction* saveCharacter = nullptr;
    UFunction* quickSave = nullptr;
    UFunction* quickLoad = nullptr;
    UFunction* applyOptions = nullptr;
    UFunction* optionsEvent = nullptr;
    UFunction* areaTouch = nullptr;
    UFunction* endGame = nullptr;
    UFunction* setGameSpeed = nullptr;
    UFunction* lootCorpse = nullptr;
    UFunction* miniGame = nullptr;
    UFunction* grantExperience = nullptr;
    UFunction* showSquadGui = nullptr;
    UFunction* showEquipmentGui = nullptr;
    bool looked = false;
    unsigned logged[22] = {};
    bool saveCharacterOff = false;
    ObjRef<UBioSaveGame> autoSaveOff;
} g_blocks;

void BlocksNewSession() {
    for (unsigned& n : g_blocks.logged) n = 0;
}

void ClientBlockAutoSave(bool session) {
    Blocks& b = g_blocks;
    UBioSaveGame* game = World() ? World()->CurrentGame : nullptr;
    if (!session) {
        if (b.autoSaveOff.Is(game)) game->m_bDissableAutoSave = 0;
        b.autoSaveOff = nullptr;
        return;
    }
    if (!game || b.autoSaveOff.Is(game)) return;
    if (game->m_bDissableAutoSave) {
        static bool logged = false;
        if (!logged) logged = true, Log("net join: our timed autosave is off already (the game's config)");
        b.autoSaveOff = nullptr;
        return;
    }
    game->m_bDissableAutoSave = 1;
    b.autoSaveOff = game;
    Log("net join: our timed autosave off for this session's world (saves are the host's)");
}
bool g_applyingGameOver = false;

ABioWorldInfo* g_tutorialsOffWorld = nullptr;
unsigned g_ownTutorialsHidden = 0;
wrap::Wrapped g_showTutorial{L"Function SFXGame.BioWorldInfo.ShowTutorial"};

void ClientTutorialsGate(bool session) {
    ABioWorldInfo* world = World();
    if (g_tutorialsOffWorld && (!session || world != g_tutorialsOffWorld)) {
        if (world == g_tutorialsOffWorld) world->m_bForceDisableTutorials = 0;
        g_tutorialsOffWorld = nullptr;
        if (!session) Log("net join: our own tutorials back (the session ended; %u of our UI's not shown)", g_ownTutorialsHidden);
    }
    if (session && world && world == g_tutorialsOffWorld && !world->m_bForceDisableTutorials) world->m_bForceDisableTutorials = 1;
    if (!session || !world || g_tutorialsOffWorld || world->m_bForceDisableTutorials || !g_showTutorial.function) return;
    world->m_bForceDisableTutorials = 1, g_tutorialsOffWorld = world;
    g_ownTutorialsHidden = 0;
    Log("net join: our own UI's tutorials off for this world (the host's Kismet tutorials still show)");
}

void ShowTutorialWrapper(UObject* self, FFrame* stack, void* result) {
    auto* world = static_cast<ABioWorldInfo*>(self);
    bool ours = g_tutorialsOffWorld && self == g_tutorialsOffWorld;
    bool replayed = ours && lockstep::InUnit();
    if (replayed && std::string_view(profileread::SlotText()) != "ours") {
        static unsigned logged = 0;
        if (logged++ < 5)
            Log("net join: WARNING a replayed tutorial step with the profile's GetOption slot not ours (%s): our profile would answer its gate",
                profileread::SlotText());
        Diverged("a replayed tutorial step without our wrap of the profile's option read");
    }
    if (replayed) world->m_bForceDisableTutorials = 0;
    std::string const opened = tutorialbox::NameOf(stack);
    g_showTutorial.original(self, stack, result);
    tutorialbox::HostShown(opened, result && *static_cast<uint32_t const*>(result));
    if (replayed) world->m_bForceDisableTutorials = 1;
    else if (ours && g_ownTutorialsHidden++ < 3)
        Log("net join: our own UI's tutorial not shown (%s; the host's tutorials only in a session)", stack && stack->Node ? PathOf(stack->Node).c_str() : "?");
}

bool BlocksInstall() {
    Blocks& b = g_blocks;
    {
        b.looked = true;
        b.skipCinematic = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeCinematic.SkipCinematic");
        b.cinematicFF = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeCinematic.CinematicFF");
        b.skipMovie = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeMovie.SkipMovie");
        b.autoSave = UObject::FindObject<UFunction>(L"Function SFXGame.BioSeqAct_AutoSave.Activated");
        b.saveCharacter = UObject::FindObject<UFunction>(L"Function SFXGame.BioSeqAct_SaveCharacter.Activated");
        b.quickSave = UObject::FindObject<UFunction>(L"Function SFXGame.BioBasePlayerController.QuickSave");
        b.quickLoad = UObject::FindObject<UFunction>(L"Function SFXGame.BioBasePlayerController.QuickLoad");
        b.applyOptions = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_PCOptions.ApplyChanges");
        b.optionsEvent = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_PCOptions.HandleEvent");
        b.areaTouch = UObject::FindObject<UFunction>(L"Function SFXGame.BioAreaTransition.Touch");
        b.endGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.EndGame");
        b.setGameSpeed = UObject::FindObject<UFunction>(L"Function Engine.GameInfo.SetGameSpeed");
        b.lootCorpse = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawnBehavior.LootCorpse");
        b.miniGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioSeqAct_MiniGame.Activated");
        b.grantExperience = UObject::FindObject<UFunction>(L"Function SFXGame.BioPlayerSquad.GrantExperience");
        b.showSquadGui = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeBase.ShowSquadGui");
        b.showEquipmentGui = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeBase.ShowEquipmentGui");
        Log("net join: blocks: skip %d, fast-forward %d, movie skip %d, autosave step %d, character save step %d, quick save %d, quick load %d, "
            "area touch %d, game over %d, game speed %d, options apply %d, options command %d, corpse loot %d, minigame step %d, XP grant %d, "
            "character screen key %d, inventory key %d",
            b.skipCinematic != nullptr, b.cinematicFF != nullptr, b.skipMovie != nullptr, b.autoSave != nullptr, b.saveCharacter != nullptr,
            b.quickSave != nullptr, b.quickLoad != nullptr, b.areaTouch != nullptr, b.endGame != nullptr, b.setGameSpeed != nullptr,
            b.applyOptions != nullptr, b.optionsEvent != nullptr, b.lootCorpse != nullptr, b.miniGame != nullptr, b.grantExperience != nullptr, b.showSquadGui != nullptr,
            b.showEquipmentGui != nullptr);
    }
    return b.skipCinematic && b.cinematicFF && b.skipMovie && b.autoSave && b.saveCharacter && b.quickSave && b.quickLoad && b.applyOptions && b.optionsEvent && b.areaTouch &&
           b.endGame && b.setGameSpeed && b.lootCorpse && b.miniGame && b.grantExperience && b.showSquadGui && b.showEquipmentGui;
}

bool GameWouldSkip(UObject* self, UFunction* f) {
    if (!self->IsA(USFXGameModeCinematic::StaticClass())) return true;
    auto* mode = static_cast<USFXGameModeCinematic*>(self);
    if (f == g_blocks.cinematicFF) return mode->bCineFastForwardEnabled;
    APlayerController* pc = LocalPlayerController();
    auto* bwi = pc && pc->WorldInfo && pc->WorldInfo->IsA(ABioWorldInfo::StaticClass()) ? static_cast<ABioWorldInfo*>(pc->WorldInfo) : nullptr;
    return mode->bEnableCinematicSkip && bwi && !bwi->m_bDisableCinematicSkip &&
           pc->WorldInfo->TimeSeconds - bwi->m_fCinematicStartTime >= mode->CinematicSkipDelay;
}

constexpr uintptr_t kProfileVtableRva = 0x122cac0, kSetProfilePlotRva = 0xa0a320;
constexpr size_t kSetProfilePlotSlot = 0x2c0 / 8;
using SetProfilePlotFn = uint32_t (*)(void* profile, void* a, void* b, void* c);
SetProfilePlotFn g_setProfilePlot = nullptr;
void** g_profileSlot = nullptr;
unsigned g_profileSavesBlocked = 0;

bool ClientWorldIsHosts() {
    return g_hostWorldKept || (!HostRole() && g.join.active && g.clientWelcomed);
}

bool g_profileSaveOwed = false;
unsigned g_profileSavesSkipped = 0;
std::vector<FFrame*> g_optionsApplies;

bool ProfileSaveAnswer(int argument) {
    if (!ClientWorldIsHosts()) return true;
    g_profileSaveOwed = true;
    if (g_profileSavesSkipped++ < 5)
        Log("net: our account profile's save (argument %d) answered done, nothing written: a session, or the host's world after it (%u so far)",
            argument, g_profileSavesSkipped);
    if (g_profileSavesSkipped <= 5)
        Log("net: that profile save was %s: no note", g_optionsApplies.empty() ? "not our Options screen's (an achievement's, a landing's or a save's)"
                                                                               : "our Options screen's apply");
    return false;
}

void OwnGameTick() {
    if (!g_ownGame.known || ClientWorldIsHosts() || ClientLoading() || !EngineReady()) return;
    ABioWorldInfo* world = World();
    if (!world || !world->CurrentGame) return;
    g_ownGame.known = false;
    std::string path = PathOf(world);
    if (!MenuMap(path.substr(0, path.find('.')))) return;
    FString& id = world->CurrentGame->m_sCharacterID;
    if (TextOf(id) == g_ownGame.id) return;
    Log("net: our save object's career back to ours at our main menu: '%s' (the session's '%s')", ToUtf8(g_ownGame.id).c_str(), ToUtf8(TextOf(id)).c_str());
    SetText(id, g_ownGame.id);
}

void OwedProfileTick() {
    if (!g_profileSaveOwed || ClientWorldIsHosts() || ClientLoading() || !EngineReady()) return;
    g_profileSaveOwed = false;
    static MECoopLoaderSaveProfileFn* save = nullptr;
    if (!save)
        if (HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE))
            save = reinterpret_cast<MECoopLoaderSaveProfileFn*>(GetProcAddress(loader, MECOOP_LOADER_SAVEPROFILE));
    bool done = save && save();
    Log("net: our account profile's save owed since the session: %s", done ? "done" : save ? "WARNING it failed" : "WARNING the loader can't (an older loader)");
}

using UpdateCharacterFn = uint32_t (*)(void* profile, FString const* career, void* pawn, int hours, int minutes, int seconds, uint32_t firstName);
UpdateCharacterFn g_updateCharacter = nullptr;
void** g_updateCharacterSlot = nullptr;
uint32_t UpdateCharacterHook(void* profile, FString const* career, void* pawn, int hours, int minutes, int seconds, uint32_t firstName) {
    loaderguard::Frame frame;
    if (ClientWorldIsHosts()) return 0;
    return g_updateCharacter(profile, career, pawn, hours, minutes, seconds, firstName);
}

uint32_t SetProfilePlotHook(void* profile, void* a, void* b, void* c) {
    loaderguard::Frame frame;
    if (ClientWorldIsHosts()) {
        if (g_profileSavesBlocked++ < 5)
            Log("net: our account profile's save blocked: a session, or the host's world after it (%u so far)", g_profileSavesBlocked);
        return 0;
    }
    return g_setProfilePlot(profile, a, b, c);
}

bool WriteVtableSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

void** HookSlot(uintptr_t slotRva, uintptr_t expectedRva, void* hook, void** original, char const* what) {
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto** slot = reinterpret_cast<void**>(base + slotRva);
    if (reinterpret_cast<uintptr_t>(*slot) != base + expectedRva)
        return Log("net: WARNING %s isn't the supported build's: not hooked", what), nullptr;
    *original = *slot;
    return WriteVtableSlot(slot, hook) ? slot : nullptr;
}

bool ProfileGuardInstall() {
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto** slot = reinterpret_cast<void**>(base + kProfileVtableRva) + kSetProfilePlotSlot;
    if (reinterpret_cast<uintptr_t>(*slot) != base + kSetProfilePlotRva) return false;
    g_setProfilePlot = reinterpret_cast<SetProfilePlotFn>(*slot);
    if (WriteVtableSlot(slot, reinterpret_cast<void*>(&SetProfilePlotHook))) g_profileSlot = slot;
    g_updateCharacterSlot = HookSlot(kProfileVtableRva + 0x388, 0xa0bb80, reinterpret_cast<void*>(&UpdateCharacterHook),
                                     reinterpret_cast<void**>(&g_updateCharacter), "the account profile's UpdateCharacterProfilePawnData");
    return g_profileSlot && g_updateCharacterSlot;
}

void ProfileGuardUninstall() {
    if (g_profileSlot) WriteVtableSlot(g_profileSlot, reinterpret_cast<void*>(g_setProfilePlot));
    g_profileSlot = nullptr;
    if (g_updateCharacterSlot) WriteVtableSlot(g_updateCharacterSlot, reinterpret_cast<void*>(g_updateCharacter));
    g_updateCharacterSlot = nullptr;
}

constexpr uintptr_t kWorldInfoAbleSlotRva = 0x1297208, kIsAbleToSaveRva = 0xb604c0;
constexpr uintptr_t kLoadHandlerSlotRva = 0x1263b90, kLoadHandleEventRva = 0xad62e0;
using IsAbleToSaveFn = uint32_t (*)(void* world, FString* reason);
using HandleEventFn = void (*)(void* handler, uint8_t command, void* arguments);
IsAbleToSaveFn g_isAbleToSave = nullptr;
HandleEventFn g_loadHandleEvent = nullptr;
void** g_ableSlot = nullptr;
void** g_loadSlot = nullptr;
unsigned g_saveBlocks = 0, g_loadBlocks = 0;

uint32_t IsAbleToSaveHook(void* world, FString* reason) {
    loaderguard::Frame frame;
    bool const session = !HostRole() && g.join.active && g.clientWelcomed;
    if (!session && (HostRole() || !g_hostWorldKept)) return g_isAbleToSave(world, reason);
    if (session && reason) {
        std::wstring const why = names::Strip(text::W(text::Id::OnlyHostSaves, {names::Host()}));
        reason->~FString(), new (reason) FString(why.c_str());
    }
    if (g_saveBlocks++ < 3) Log("net: our game can't save: %s (saves are the host's)", g.join.active ? "a session" : "the host's world after its session");
    return 0;
}

void LoadHandleEventHook(void* handler, uint8_t command, void* arguments) {
    loaderguard::Frame frame;
    if (!HostRole() && g.join.active && g.clientWelcomed && (command == 3 || command == 4 || command == 8)) {
        if (g_loadBlocks++ < 3)
            Log("net join: our load screen's %s blocked: only Shepard's player loads in a session", command == 3 ? "load" : "delete");
        if (command == 3) notice::Answer(text::W(text::Id::CantLoadSave), text::W(text::Id::OnlyHostLoads, {names::Host()}), notice::kShortMs);
        else notice::Answer(text::W(text::GameId::CantDeleteSave), text::W(text::GameId::NotDuringSession), notice::kShortMs);
        return;
    }
    g_loadHandleEvent(handler, command, arguments);
}

bool SaveScreensInstall() {
    g_setOptionSlot = HookSlot(kProfileSetOptionSlotRva, kProfileSetOptionRva, reinterpret_cast<void*>(&SetOptionHook),
                               reinterpret_cast<void**>(&g_setOption), "BioGamerProfile's SetOption slot (the host's options at their apply)");
    g_ableSlot = HookSlot(kWorldInfoAbleSlotRva, kIsAbleToSaveRva, reinterpret_cast<void*>(&IsAbleToSaveHook),
                          reinterpret_cast<void**>(&g_isAbleToSave), "BioWorldInfo's IsAbleToSave slot (B's saves in a session)");
    g_loadSlot = HookSlot(kLoadHandlerSlotRva, kLoadHandleEventRva, reinterpret_cast<void*>(&LoadHandleEventHook),
                          reinterpret_cast<void**>(&g_loadHandleEvent), "the load screen's command slot (B's loads in a session)");
    return g_setOptionSlot && g_ableSlot && g_loadSlot;
}

void SaveScreensUninstall() {
    if (g_setOptionSlot) WriteVtableSlot(g_setOptionSlot, reinterpret_cast<void*>(g_setOption));
    g_setOptionSlot = nullptr;
    if (g_ableSlot) WriteVtableSlot(g_ableSlot, reinterpret_cast<void*>(g_isAbleToSave));
    if (g_loadSlot) WriteVtableSlot(g_loadSlot, reinterpret_cast<void*>(g_loadHandleEvent));
    g_ableSlot = g_loadSlot = nullptr;
}

bool BlockScriptOverride(UObject* self, FFrame* stack, void*) {
    if (HostRole() && stack->Node && g_blocks.looked && stack->Node == g_blocks.autoSave) HostGameAutoSaveStep();
    if (HostRole() || !stack->Node || !g_blocks.looked) return false;
    Blocks& b = g_blocks;
    UFunction* f = static_cast<UFunction*>(stack->Node);
    bool const saveStep = f == b.autoSave || (f == b.saveCharacter && !b.saveCharacterOff);
    if (!g.join.active || !g.clientWelcomed) {
        if (!g_hostWorldKept || (!saveStep && f != b.quickSave)) return false;
        if (b.logged[8]++ < 3)
            Log("net: our %s blocked: the host's world after its session", f == b.autoSave ? "autosave step" : f == b.quickSave ? "quick save" : "character save step");
        return true;
    }
    if ((f == b.skipCinematic || f == b.cinematicFF) && !GameWouldSkip(self, f)) {
        if (b.logged[f == b.skipCinematic ? 0 : 1]++ < 3)
            Log("net join: our %s refused by the game itself (its config: nobody skips), not blocked", f == b.skipCinematic ? "cinematic skip" : "fast-forward");
        return false;
    }
    auto once = [&](int kind, char const* what) {
        if (b.logged[kind]++ < 3) Log("net join: our %s blocked (%u so far): %s", what, b.logged[kind], PathOf(self).c_str());
    };
    if (f == b.skipCinematic || f == b.cinematicFF || f == b.skipMovie) {
        once(f == b.skipCinematic ? 0 : f == b.cinematicFF ? 1 : 2,
             f == b.skipCinematic ? "cinematic skip: Shepard's player skips (no note)" : f == b.cinematicFF ? "fast-forward: Shepard's player skips (no note)"
                                                                                       : "movie skip: Shepard's player skips (no note)");
        return true;
    }
    if (saveStep) {
        if (f == b.saveCharacter) return once(21, "character save step (our saves stay ours; the step ends with the host's)"), true;
        return once(3, "autosave step (our saves stay ours; the step ends with the host's)"), true;
    }
    if (f == b.lootCorpse) return once(11, "corpse's loot (the host's roll is the one)"), true;
    if (f == b.grantExperience) return once(13, "XP grant (the host's XP and level come as its progression)"), true;
    if ((f == b.showSquadGui || f == b.showEquipmentGui) && screens::Applying()) return false;
    if (f == b.showSquadGui && stack->Locals && reinterpret_cast<USFXGameModeBase_execShowSquadGui_Parms*>(stack->Locals)->bShow) {
        once(14, "character screen (its key: a request for the host's opener)");
        screens::AsksOpen();
        return true;
    }
    if (f == b.showEquipmentGui && stack->Locals && reinterpret_cast<USFXGameModeBase_execShowEquipmentGui_Parms*>(stack->Locals)->bShow) {
        once(15, "inventory (its key: a request for the host's opener)");
        screens::AsksOpenInventory();
        return true;
    }
    if (f == b.showEquipmentGui && screens::AsksCloseInventory()) return once(20, "own close of the host's inventory (its key: a request to the host)"), true;
    if (screens::CharacterCopyUp()) {
        if ((f == b.showSquadGui || f == b.showEquipmentGui) && screens::AsksClose())
            return once(f == b.showSquadGui ? 19 : 17, f == b.showSquadGui ? "own close of the host's character screen (its key: a request to the host)"
                                                                            : "inventory key over the host's character screen (a close request to the host)"),
                   true;
        if (f == b.showSquadGui || f == b.showEquipmentGui)
            return once(16, "own key over the host's character screen, not shared here (nothing)"), true;
    }
    if (f == b.miniGame && !ownsteps::PlaysHere(self)) {
        auto* op = static_cast<USequenceOp*>(self);
        bool start = op->InputLinks.Count() > 0 && op->InputLinks.GetData()[0].bHasImpulse;
        bool stop = !start && op->InputLinks.Count() > 1 && op->InputLinks.GetData()[1].bHasImpulse;
        if (b.logged[12]++ < 20)
            Log("net join: our minigame %s blocked (the host plays it): %s", start ? "start" : stop ? "stop" : "step", PathOf(op).c_str());
        return true;
    }
    if (f == b.quickSave) {
        once(7, "quick save (only Shepard's player saves)");
        notice::Answer(text::W(text::Id::CantSaveGame), text::W(text::Id::OnlyHostSaves, {names::Host()}), notice::kShortMs);
        return true;
    }
    if (f == b.quickLoad) {
        once(9, "quick load (only Shepard's player loads in a session)");
        notice::Answer(text::W(text::Id::CantLoadSave), text::W(text::Id::OnlyHostLoads, {names::Host()}), notice::kShortMs);
        return true;
    }
    constexpr unsigned char kOptionsGuiCharacterCreation = 2;
    if (f == b.applyOptions && stack->Locals && *reinterpret_cast<int const*>(stack->Locals) == 6 &&
        static_cast<UBioSFHandler_PCOptions*>(self)->m_nGuiMode != kOptionsGuiCharacterCreation) {
        KeepHostOptions(static_cast<UBioSFHandler_PCOptions*>(self));
        return false;
    }
    if (f == b.optionsEvent && stack->Locals && *reinterpret_cast<uint8_t const*>(stack->Locals) == 39 &&
        static_cast<UBioSFHandler_PCOptions*>(self)->m_nGuiMode != kOptionsGuiCharacterCreation) {
        once(10, "Options page's tutorials reset (Shepard's player sets the tutorials)");
        notice::Answer(text::W(text::GameId::CantChangeTutorials), text::W(text::GameId::OnlyHostChangesThem, {names::Host()}), notice::kShortMs);
        return true;
    }
    if (f == b.areaTouch) return once(4, "touch of an area transition (the host travels; map changes: stage 5)"), true;
    if (f == b.endGame && !g_applyingGameOver && !lockstep::InUnit()) return once(5, "game over (the host's GameOver item decides)"), true;
    float host = 1;
    if (f == b.setGameSpeed && !lockstep::InPass() && lockstep::HostTimeDilation(&host) && stack->Locals &&
        memcmp(stack->Locals, &host, sizeof host) != 0)
        return once(6, "game speed other than the host's (its TimeDilation, its Clock item)"), true;
    return false;
}

}

bool ScriptOverride(UObject* self, FFrame* stack, void* result) {
    return ownsteps::ScriptOverride(self, stack, result) || OwnTakeDamageNotRun(self, stack, result) || MenuPauseScriptOverride(self, stack, result) || BlockScriptOverride(self, stack, result) ||
           ReplayScriptOverride(self, stack, result) || DeathChoiceScriptOverride(self, stack, result) ||
           AimScriptOverride(self, stack, result) ||
           InteractionScriptOverride(self, stack, result) || VoidScriptOverride(self, stack, result);
}

bool SpawnDefaultAi(APawn* pawn) {
    if (!pawn || pawn->bDeleteMe || pawn->Controller || !pawn->IsA(ABioPawn::StaticClass())) return false;
    alignas(16) unsigned char parms[32] = {};
    CallSimple(pawn, L"SpawnDefaultController", parms);
    bool ok = pawn->Controller && pawn->Controller->IsA(ABioAiController::StaticClass());
    if (ok) Log("net: %s given its default AI by the game (no free henchman AI): %s", PathOf(pawn).c_str(), FullName(pawn->Controller).c_str());
    else Log("net: %s got no Bio AI from the game's default either (no free henchman AI; its controller now %s)", PathOf(pawn).c_str(),
             FullName(pawn->Controller).c_str());
    return ok;
}

AController* FreeAi(APawn* pawn) {
    return FreeHenchmanAi(pawn);
}

void AimNode(UObject* node, bool after) {
    if (after) {
        if (--g_aimNodeDepth == 0 && g_aimNodePawn) g_aimNodePawn->Owner = g_aimNodeOwner, g_aimNodePawn = nullptr;
        return;
    }
    if (g_aimNodeDepth++ > 0 || g.drivenAim.empty()) return;
    USkeletalMeshComponent* mesh = static_cast<UAnimObject*>(node)->SkelComponent;
    AActor* owner = mesh ? mesh->Owner : nullptr;
    if (!owner || !owner->IsA(APawn::StaticClass()) || !CurrentDrivenAim(static_cast<APawn*>(owner))) return;
    APlayerController* pc = LocalPlayerController();
    if (!pc || owner->Owner == pc) return;
    g_aimNodePawn = static_cast<APawn*>(owner);
    g_aimNodeOwner = owner->Owner;
    owner->Owner = pc;
    ++g_aimPoses;
}

namespace {

bool CreateHost() {
    link::SetFirstLook(reach::OnDatagram);
    if (!link::Listen(g.port, g.anyInterface, 8, proto::kChannelCount))
        return Log("net: cannot listen on port %u (or ENet or the link's seal didn't start: the line before)", g.port), false;
    loading::Off("a session starts");
    signs::SetLimit(SignsLimitMs());
    g.running = true;
    g.startMs = NowMs();
    return true;
}

}

session::StartError g_startError = session::StartError::None;

session::StartError LastStartError() {
    return g_startError;
}

bool StartRefused(session::StartError why, text::Id line, text::Id hint = text::Id::Count) {
    g_startError = why;
    if (!MainMenuUp())
        notice::Ended(text::W(text::Id::CoopCouldntStart), text::W(line), notice::kEndedMs, hint == text::Id::Count ? std::wstring() : text::W(hint), "warn");
    return false;
}

bool LoaderHooksHere() {
    HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE);
    auto* hooks = loader ? reinterpret_cast<MECoopLoaderHooksFn*>(GetProcAddress(loader, MECOOP_LOADER_HOOKS)) : nullptr;
    if (!hooks) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader reports no hook status (older than this mod?): no session"), false;
    }
    auto* grenade = reinterpret_cast<MECoopLoaderGrenadeTargetFn*>(GetProcAddress(loader, MECOOP_LOADER_GRENADETARGET));
    if (!grenade || grenade() != 1) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader doesn't answer the grenade's interface (older than this mod, or its hook refused: loader.log): no session"),
               false;
    }
    auto* motionBlur = reinterpret_cast<MECoopLoaderMotionBlurScaleFn*>(GetProcAddress(loader, MECOOP_LOADER_MOTIONBLURSCALE));
    if (!motionBlur || motionBlur() != 1) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader doesn't report its motion blur scale (older than this mod, or its hook refused: loader.log): no session"),
               false;
    }
    auto* propertyAdd = reinterpret_cast<MECoopLoaderPropertyAddFn*>(GetProcAddress(loader, MECOOP_LOADER_PROPERTYADD));
    if (!propertyAdd || propertyAdd() != 2) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader doesn't report the property add's and unapply's detours (older than this mod, or its hook refused: loader.log): no session"),
               false;
    }
    auto* destroyGate = reinterpret_cast<MECoopLoaderDestroyGateFn*>(GetProcAddress(loader, MECOOP_LOADER_DESTROYGATE));
    if (!destroyGate || destroyGate() != 1) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader doesn't report its removal gate (older than this mod, or its hook refused: loader.log): no session"), false;
    }
    if (!GetProcAddress(loader, MECOOP_LOADER_COLLECTGATE)) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader has no collection gate (older than this mod?): no session"), false;
    }
    uint32_t have = hooks();
    static char const* const kNames[] = {"ActivateEvent", "StartConversation", "EndConversation", "PlayerVariable", "RandomInt", "RandomFloat",
                                         "AimNode",       "LoadGame",          "MovieEvent",      "Rand",           "ClientTick", "FrameEnd",
                                         "LoadingMovie",  "SequenceUpdate",    "MapLoad",         "KismetClock", "LevelVisibility", "GarbageCollect",
                                         "ProfileSave",   "InPlaceLoad",       "Resurrect",       "SquadLoops",     "FindByTag",  "FindByTagList",
                                         "ConversationTest", "ReviveCopy",       "ActorHidden",     "MovieSkip",      "LoadGameReturn", "ScriptEnd",
                                         "StartCheck",       "PortArmsLeader"};
    static_assert((uint64_t{MECOOP_HOOKS_REQUIRED} >> std::size(kNames)) == 0, "a required hook without a name here wouldn't be checked");
    std::string missing;
    for (unsigned i = 0; i < std::size(kNames); ++i)
        if ((MECOOP_HOOKS_REQUIRED & (1u << i)) && !(have & (1u << i))) missing += std::string(missing.empty() ? "" : ", ") + kNames[i];
    if (!missing.empty()) {
        StartRefused(session::StartError::LoaderOld, text::Id::LoaderOlder, text::Id::TryRestarting);
        return Log("net: WARNING the loader's hooks %s aren't installed (loader.log): no session", missing.c_str()), false;
    }
    return true;
}

bool SupportedBuildHere() {
    game_build::Build const& build = game_build::Current();
    if (build.supported) return true;
    Log("net: REFUSED: this MassEffect1.exe (%s, sha256 %s) is not a game build ME-Coop supports", game_build::VersionText(build.version).c_str(),
        build.hashed ? game_build::Hex(build.sha256).c_str() : "not readable");
    g_startError = session::StartError::UnsupportedBuild;
    if (!MainMenuUp()) notice::GameBuildRefused();
    return false;
}

namespace {
std::string (*g_hookInstaller)() = nullptr;
}
void SetHookInstaller(std::string (*install)()) {
    g_hookInstaller = install;
}
bool ModuleHooksHere() {
    std::string missing = g_hookInstaller ? g_hookInstaller() : "all (no installer)";
    if (missing.empty()) return true;
    StartRefused(session::StartError::HooksMissing, text::Id::GamePartUnexpected, text::Id::AnotherModChangedIt);
    return Log("net: REFUSED: the mod's hooks of %s aren't installed: no session", missing.c_str()), false;
}

namespace {
void ServiceClosingHosts(bool now);
}

bool StartHost(bool anyInterface, uint16_t port) {
    if (g.running) Stop();
    names::NewSession(true);
    if (APlayerController* pc = LocalPlayerController(); pc && pc->WorldInfo) {
        std::string const path = PathOf(pc->WorldInfo);
        if (!MenuMap(path.substr(0, path.find('.')))) names::FixOwn("we host from a world");
    }
    ServiceClosingHosts(true);
    g_startError = session::StartError::None;
    if (!SupportedBuildHere() || !LoaderHooksHere() || !ModuleHooksHere()) return false;
    g.anyInterface = anyInterface;
    g.port = port;
    if (!CreateHost()) return StartRefused(session::StartError::NoSocket, text::Id::PortInUse, text::Id::AnotherProgramUsesIt);
    conversation::SetRole(conversation::Role::Host);
    screens::NewSession();
    agree::NewSession();
    galaxy::NewSession();
    journal::NewSession();
    codex::NewSession();
    areamap::NewSession();
    tutorialbox::NewSession();
    readscreen::NewSession();
    focus::NewSession();
    Log("net: host started (protocol v%u, game protocol v%u) on %s:%u, waiting for clients%s", proto::kCoreVersion, proto::kVersion,
        anyInterface ? "every interface" : "127.0.0.1", g.port, Shepard() ? "" : " (no world yet: a client starts from our next load)");
    if (anyInterface) reach::HostStarted(link::RawHost(link::Listening()), g.port);
    return true;
}

namespace {

std::wstring CompanionFile() {
    return DataDir() + L"companion.txt";
}

std::string ReadCompanionFile(bool* present) {
    *present = false;
    FILE* f = _wfopen(CompanionFile().c_str(), L"r");
    if (!f) return {};
    *present = true;
    char line[80] = {};
    bool const read = fgets(line, sizeof line, f) != nullptr;
    fclose(f);
    std::string tag = read ? line : "";
    while (!tag.empty() && (tag.back() == '\n' || tag.back() == '\r' || tag.back() == ' ')) tag.pop_back();
    bool const valid = !tag.empty() && tag.size() < 64 &&
                       std::all_of(tag.begin(), tag.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
    return valid ? tag : std::string();
}

void RememberCompanion(std::string const& tag) {
    bool present = false;
    std::string const before = ReadCompanionFile(&present);
    if (tag.empty() || tag == before) return;
    FILE* f = _wfopen(CompanionFile().c_str(), L"w");
    if (!f) return Log("net join: WARNING our companion %s couldn't be remembered (companion.txt not writable)", tag.c_str());
    bool const ok = fprintf(f, "%s\n", tag.c_str()) > 0;
    if (fclose(f) != 0 || !ok) return Log("net join: WARNING our companion %s couldn't be remembered (companion.txt write failed)", tag.c_str());
    Log("net join: remembered companion now %s (was %s)", tag.c_str(), before.empty() ? "none" : before.c_str());
}

}

std::string RememberedCompanion() {
    bool present = false;
    std::string const tag = ReadCompanionFile(&present);
    if (!tag.empty()) Log("net: our remembered companion: %s", tag.c_str());
    else Log("net: no remembered companion (%s): we ask for the host's squad[1]", present ? "companion.txt unreadable" : "no companion.txt yet");
    return tag;
}

constexpr game_build::Known kSupportedBuilds[] = {
    {"13be26ecc292eb62b9f3cbee7edb2743f1e64efe88aea09d7e1289a1c33c1031", game_build::Version(2, 0, 0, 48602), "the Steam and EA app copy, buildid 10352613"},
};
[[maybe_unused]] bool const g_supportedBuildsSet = (game_build::SetSupported(kSupportedBuilds), true);

[[maybe_unused]] bool const g_reachGameSet = (reach::SetGame({OurRelease, OurProtocol}), true);
[[maybe_unused]] bool const g_namesGameSet = (names::SetGame({OwnSlot, SendOwnName, Lobby}), true);

bool StartJoin(std::string const& hostAddress, int squadIndex, std::string const& character, proto::JoinStart start, uint16_t port, ENetHost* via) {
    if (g.running) Stop();
    names::NewSession(false);
    g_startError = session::StartError::None;
    if (!SupportedBuildHere() || !LoaderHooksHere() || !ModuleHooksHere()) return (via ? link::CloseJoinHost(via) : void()), false;
    link::SetFirstLook(reach::OnDatagram);
    switch (link::Connect(hostAddress, port, proto::kChannelCount, proto::ConnectDataOf(OurProtocol()), via)) {
        case link::ConnectResult::Ok: break;
        case link::ConnectResult::NoSocket:
            return Log("net: cannot create client host (or ENet or the link's seal didn't start: the line before)"),
                   StartRefused(session::StartError::NoSocket, text::Id::NoNetworkConnection);
        case link::ConnectResult::BadAddress:
            return Log("net: bad host address '%s'", hostAddress.c_str()), StartRefused(session::StartError::BadAddress, text::Id::CantFindAddress);
        case link::ConnectResult::NoConnection:
            return Log("net: cannot connect to the host (ENet gave no connection)"), StartRefused(session::StartError::NoSocket, text::Id::NoNetworkConnection);
    }
    g.port = port;
    loading::Off("a session starts");
    signs::SetLimit(SignsLimitMs());
    g.running = true;
    g.startMs = NowMs();
    g.join.active = true;
    g.join.address = hostAddress;
    g.join.byCode = via != nullptr;
    g.join.helloName.clear();
    g.join.link = session::LobbyInfo::Link::Connecting;
    g.join.squadIndex = squadIndex;
    g.join.character = character;
    g.join.asked = character;
    g.join.start = start;
    if (via) Log("net: joining by code through the punched socket");
    else Log("net: WARNING joining by address: the link is encrypted but not authenticated (a join by code is both)");
    Log("net: joining %s:%u (protocol v%u), will control %s", hostAddress.c_str(), g.port, static_cast<unsigned>(OurProtocol()),
        squadIndex == kNoCompanion ? "nobody (we spectate)" : character.empty() ? ("the host's squad[" + std::to_string(squadIndex) + "]").c_str() : character.c_str());
    if (start == proto::JoinStart::HostNextLoad) Log("net: joining for the host's next load (nextload): we load the save it loads");
    return true;
}

void SetPossession(bool (*possessPawn)(APawn* pawn), bool (*release)(APawn* ours)) {
    g_possessPawn = possessPawn;
    g_release = release;
}

bool PawnInListNow(std::string const& path) {
    return FindPawnByPath(path) != nullptr;
}

bool InStoryMode() {
    return LocalStoryMode();
}

namespace {
bool g_testVanish = false;

void CloseHost(link::Host h, char const* role, proto::DisconnectReason why = proto::DisconnectReason::End) {
    if (!h) return;
    bool const vanish = g_testVanish && h == link::Connecting();
    if (vanish) Log("net: test: our %s's link ends without a word (net test vanish)", role);
    link::Close(h, role, proto::DisconnectData(why), vanish);
}

void ServiceClosingHosts(bool now) {
    link::ServiceClosing(now, proto::DisconnectData(proto::DisconnectReason::End));
}
}

void TellEndOf(link::Host h, proto::DisconnectReason why, double waitMs, char const* what) {
    link::TellEnd(h, proto::DisconnectData(why), waitMs, what);
}

void GameStopped(char const* why) {
    link::Host const h = HostRole() ? link::Listening() : link::Connecting();
    Log("net: our game stops (%s): %s", why, h ? "our partner told why" : "no session to tell");
    if (h) TellEndOf(h, proto::DisconnectReason::GameStopped, 2000, "stop");
}

void FlushNow() {
    if (link::Host const h = HostRole() ? link::Listening() : link::Connecting()) link::Flush(h);
}

size_t TellHostLoading(uint32_t pass) {
    proto::HostLoading m;
    if (wire::Failure why; !proto::EncodeTail(proto::HostLoadingGame{pass}, m.game, why)) {
        Log("net host: WARNING our host loading's game fields: field %s: %s: not sent", why.field, wire::FailText(why.cause));
        return 0;
    }
    return SendAll(m);
}

void HostBlocksOnLoad(uint32_t pass) {
    if (!HostRole() || link::ConnectedCount(link::Listening()) == 0 || !g.running) return;
    static double lastMs = 0;
    double const now = NowMs();
    if (now - lastMs < 1000) return;
    lastMs = now;
    size_t const sent = TellHostLoading(pass);
    link::Flush(link::Listening());
    if (sent) counters::Add("net host: our game blocked on a load, the players told");
}

void GameExit() {
    bool const session = g.running || HostRole() || PlayerRole();
    Log("net: our game exits: %s", session ? "we leave the session first" : "no session to leave");
    if (session) Stop();
    if (!link::Closing()) return;
    double const since = NowMs();
    while (link::Closing()) {
        ServiceClosingHosts(false);
        if (link::Closing()) Sleep(5);
    }
    Log("net: our leave at the game's exit done in %.0f ms", NowMs() - since);
}

void GameCrashed() {
    link::Host const h = HostRole() ? link::Listening() : link::Connecting();
    Log("net: our game crashed: %s", h ? "our partner told why" : "no session to tell");
    if (h) TellEndOf(h, proto::DisconnectReason::Crashed, 1500, "crash");
}

namespace {
void ClientSessionEnd(char const* why) {
    g.load.noteOwed = false;
    g_hostLoadingAtMs = 0;
    if (HostRole() || !PlayerRole()) return;
    ForgetHostSaves(why);
    if (g.clientWelcomed && (lockstep::Driven() || g.clientWasDriven)) g_hostWorldKept = true;
    Other().pause.remote = false, Other().pause.remoteWheel = false, Other().pause.remoteActivity = proto::PartnerActivity::None;
    for (Peer& p : g.peers) silence::Clear(p.slot);
    JoinRelease(why);
    if (AController* form = g.join.world.form.Get(); form && !form->Pawn) {
        alignas(16) unsigned char parms[32] = {};
        CallSimple(form, L"Destroy", parms);
    }
    g.join.world.form = nullptr;
    lockstep::SessionEnd(why);
    kismet::SuppressEvents(false);
    conversation::SetRole(conversation::Role::None);
    g.gapStarts.clear();
    ClientUseHostGone();
    g.join.world.refused.clear();
    g.join.world.hostStory = false;
    g.join.awaitingSave = g.join.awaitingHostLoad = g.join.newCareer = g.join.ownWorld = false;
    if (g.resync.clientPhase == State::Resync::ClientPhase::WaitRecord) g.resync.clientPhase = State::Resync::ClientPhase::None;
}
}

void StopWith(proto::DisconnectReason why) {
    if (!g.running && !HostRole() && !PlayerRole()) return;
    loading::Off("the session ends");
    rec::SetHostClockOffsetUs(0);
    ClientTutorialsGate(false);
    ClientSessionEnd("net stop");
    if (HostRole() || !PlayerRole()) {
        JoinRelease("net stop");
        lockstep::SessionEnd("net stop");
        kismet::SuppressEvents(false);
        conversation::SetRole(conversation::Role::None);
        for (Peer& p : g.peers) p.pause.remote = false, p.pause.remoteWheel = false, p.pause.remoteActivity = proto::PartnerActivity::None;
    }
    PauseTick();
    for (Peer& p : g.peers) HostReleaseRemote(p, "net stop");
    g_records.End("net stop");
    inbox::DropAll();
    notice::DropInLobby(0, "the session stopped");
    reach::HostStopping(link::RawHost(link::Listening()));
    CloseHost(link::Connecting(), "client", why);
    CloseHost(link::Listening(), "host", why);
    if (APlayerController* pc = LocalPlayerController(); pc && pc->WorldInfo && ReadOurMenu(pc).current && !pc->WorldInfo->bPlayersOnly) {
        pc->WorldInfo->bPlayersOnly = 1;
        Log("net pause: our open %s holds the world as the game alone would (the session ended)", MenuName(ReadOurMenu(pc).current));
    }
    g.pause.ours = g.pause.wasCovered = false;
    LogStats();
    SwapLogsNewSession();
    g_companionGameOverOwed = false;
    g = State{};
    ladder::Reset(), brake::Reset(), check::Reset();
    session::Reset();
    link::Reset();
    CombatNewWorld();
    animbranch::Reset();
    steps::NewSession();
    g_combat.logged = 0, g_combat.hitsUnresolved = 0, g_combat.refMisses = 0, g_combat.hitsWeaponNoPlace = 0;
    Log("net: stopped");
}

void Stop() {
    StopWith(proto::DisconnectReason::End);
}

struct {
    bool owed = false;
    bool noteAgain = false;
} g_storyEnd;

void HostStoryEndLeave() {
    g_storyEnd.owed = false;
    if (!HostRole() || !g.running) return;
    Log("net host: the story's end: our script travels to the main menu after the credits: we leave the session before it");
    notice::Ended(text::W(text::GameId::StoryComplete), text::W(text::GameId::SessionEndedWithCredits), notice::kEndedMs, text::W(text::GameId::ThanksForPlaying), "info");
    StopWith(proto::DisconnectReason::StoryEnd);
    g_storyEnd.noteAgain = true;
}

void StoryEndTravel(std::string const& area) {
    if (!HostRole() || !g.running || !MenuMap(area)) return;
    g_storyEnd.owed = true;
    Log("net host: our script's MoveToArea goes to the main menu (%s) while we host: the story's end, we leave at this frame's end", area.c_str());
}

void HostStoryEndTick() {
    if (!g_storyEnd.noteAgain || !MainMenuUp()) return;
    g_storyEnd.noteAgain = false;
    notice::EndedAgain(8000, "our main menu is up after the story's end");
    Log("net: our main menu is up after the story's end");
}

void TestVanish() {
    if (HostRole() || !PlayerRole()) return Log("net: test: vanish is player 2's in a session: nothing done");
    g_testVanish = true;
    Stop();
    g_testVanish = false;
}

void TestFormat() {
    link::Conn peer = HostRole() ? Other().who().conn : (g.clientWelcomed ? link::ToHost() : nullptr);
    if (!peer) return Log("net: test: format needs a session: nothing done");
    Log("net: test: our end of the session as for a message we can't read (net test format)");
    DropPeer(peer, proto::DisconnectReason::Format);
}

void RequestForcedMove() {
    for (Peer& p : g.peers) p.remote.forceNext = p.remote.pawn.Kept(), p.remote.forceWhy = " (asked: a summon)";
}

void OnProcessEvent(UObject* self, UFunction* function) {
    if (!g.running || !self) return;
    static SFXName const kDestroyed("Destroyed", 0);
    if (HostTableLive() && function && self->IsA(APawn::StaticClass()))
        if (function->Name == kDestroyed) HostPawnDestroyed(static_cast<APawn*>(self));
    if (!HostRole() && !g.load.inMapLoad && function && function->Name == kDestroyed && self->IsA(APawn::StaticClass()))
        if (uint32_t const id = ClientActorId(static_cast<AActor*>(self))) g.clientActors[id].destroyedHere = static_cast<APawn*>(self);
    static SFXName const kBeginAnim("BeginAnimControl", 0), kFinishAnim("FinishAnimControl", 0);
    if (function && (function->Name == kBeginAnim || function->Name == kFinishAnim) && self->IsA(APawn::StaticClass())) {
        uint32_t const id = HostRole() ? HostIdOf(static_cast<AActor*>(self)) : ClientActorId(static_cast<AActor*>(self));
        if (id && !HostRole() && function->Name == kBeginAnim) knockrecord::MatineeTook(id);
        if (id) Log("anim: %s id %u (%s) %s", HostRole() ? "host" : "join", id, PathOf(self).c_str(), function->Name == kBeginAnim ? "BeginAnimControl" : "FinishAnimControl");
    }
    bool const hostCopy = HostRole() && DriverOf(static_cast<AActor*>(self));
    if (!hostCopy && !g.join.world.shepard.Is(self) && !g.join.world.companion.Is(self)) return;
    char const* name = function->Name.GetName();
    if (!name) return;
    static char const* const kWatched[] = {"Destroyed", "FellOutOfWorld", "OutsideWorldBounds", "Died", "PlayDying",
                                           "TornOff", "UnPossessed", "PossessedBy", "SetSquad", "Suicide"};
    auto* pawn = static_cast<APawn*>(self);
    for (char const* w : kWatched)
        if (strcmp(name, w) == 0 && hostCopy && g.hostCopyWatchLines++ < 20)
            Log("net host: the client's companion's copy %s.%s (controller %s) at (%.0f, %.0f, %.0f) physics %u collide %d/%d", PathOf(self).c_str(),
                name, FullName(pawn->Controller).c_str(), pawn->Location.X, pawn->Location.Y, pawn->Location.Z, pawn->Physics,
                pawn->bCollideWorld, pawn->bCollideActors);
        else if (strcmp(name, w) == 0 && !hostCopy)
            Log("net join: %s %s.%s (controller %s) at (%.0f, %.0f, %.0f) physics %u collide %d/%d", g.join.world.shepard.Is(self) ? "Shepard" : "companion",
                PathOf(self).c_str(), name, FullName(pawn->Controller).c_str(), pawn->Location.X, pawn->Location.Y, pawn->Location.Z,
                pawn->Physics, pawn->bCollideWorld, pawn->bCollideActors);
}

void HostOnDeath(APawn* pawn) {
    TableWrite writing;
    HostFlushDamage(pawn, true);
    bool tracked = false;
    for (HostActor const& a : g.hostActors) tracked = tracked || a.pawn.Is(pawn);
    if (!tracked) {
        std::string ref = kismet::ActorRef(pawn);
        g.deadPaths.push_back(ref);
        HostSendDead(ref);
        Log("net host: %s died (not synced)", ref.c_str());
        return;
    }
    for (size_t i = 0; i < g.hostActors.size(); ++i) {
        HostActor& a = g.hostActors[i];
        if (!a.pawn.Is(pawn)) continue;
        HostEnsureAnnounced(a);
        g_records.Stamp(proto::ActorGone{a.id, proto::GoneReason::Dead, kismet::ActorRef(pawn)});
        ++g.gone;
        Log("net host: id %u died (%s)", a.id, a.path.c_str());
        if (a.kind == proto::ActorKind::Player) {
            a.dead = true;
            return;
        }
        if (a.kind == proto::ActorKind::SquadMember) {
            a.dead = true;
            if (Peer const* d = DriverOf(pawn); d && d->remote.id == a.id && IsNetController(pawn->Controller))
                g_companionGameOverOwed = true, g_companionGameOverSlot = d->slot;
            return;
        }
        g.deadPaths.push_back(kismet::ActorRef(pawn));
        HostNoteCorpse(pawn, a.id);
        g_combat.gone.insert("id " + std::to_string(a.id));
        g.hostActors.erase(g.hostActors.begin() + static_cast<long>(i));
        return;
    }
}

bool AllowResurrect(UObject* pawn, uintptr_t callerRva) {
    if (HostRole() && g.running) {
        if (g.reviveLines++ < 40)
            Log("net host: the game revives %s (caller rva 0x%llx; %s)", PathOf(pawn).c_str(), static_cast<unsigned long long>(callerRva),
                pawn && pawn->IsA(APawn::StaticClass()) && IsDead(static_cast<APawn*>(pawn)) ? "dead" : "alive");
    }
    if (HostRole() || !ClientInSession() || g_applyingHostRevive || lockstep::InUnit()) return true;
    static unsigned lines = 0;
    counters::Add("net join: our own revive refused");
    if (lines++ < 20)
        Log("net join: our own revive of %s refused (caller rva 0x%llx): the host's revive comes as its own", PathOf(pawn).c_str(),
            static_cast<unsigned long long>(callerRva));
    return false;
}

void OnResurrect(UObject* revived) {
    if (!HostRole() || !revived || !revived->IsA(APawn::StaticClass()) || g.load.inMapLoad) return;
    TableWrite writing;
    auto* pawn = static_cast<APawn*>(revived);
    if (IsDead(pawn)) return;
    if (HostActor* a = HostEntryOf(pawn)) {
        if (!a->dead) return;
        a->dead = false;
        HostEnsureAnnounced(*a);
        g_records.Stamp(proto::ActorRevived{a->id});
        Log("net host: id %u revived (%s)", a->id, a->path.c_str());
        return;
    }
    std::string const ref = kismet::ActorRef(pawn);
    g.deadPaths.erase(std::remove(g.deadPaths.begin(), g.deadPaths.end(), ref), g.deadPaths.end());
    HostForgetCorpse(pawn);
    if (!g.hostTableBuilt || !HostWantsLevelPawn(pawn, World())) return;
    HostActor const added = HostAddEntry(pawn, proto::ActorKind::LevelActor, 0, "revived");
    g_records.Stamp(proto::ActorRevived{added.id});
    Log("net host: id %u revived (%s): back in our table", added.id, added.path.c_str());
}

void HostOnEndGame(UObject* self, FFrame* stack) {
    if (!self->IsA(ABioWorldInfo::StaticClass()) || static_cast<ABioWorldInfo*>(self)->bTriggeredGameOver) return;
    if (!HostRole() || link::ConnectedCount(link::Listening()) == 0 || !stack->Locals) return;
    int32_t text = *reinterpret_cast<int32_t const*>(stack->Locals);
    g_records.Stamp(proto::GameOver{text});
    auto state = [](int slot) {
        APawn* const companion = SlotPeer(slot).remote.pawn.Get();
        return !companion ? "none" : IsDead(companion) ? "dead" : "alive";
    };
    Log("net host: our game ends (game over, string %d; the players' companions: slot 1's %s, slot 2's %s): every player's ends too", text, state(1),
        state(2));
}

void HostCompanionGameOverTick() {
    if (!g_companionGameOverOwed) return;
    g_companionGameOverOwed = false;
    ABioWorldInfo* world = World();
    if (!HostRole() || !world || world->bTriggeredGameOver) return;
    Log("net host: the client's companion died: game over (slot %d's; as for Shepard; at the frame start after its death)", g_companionGameOverSlot);
    alignas(16) unsigned char parms[16] = {};
    CallFunction(world, L"OnPlayerSquadDeath", parms, true);
}

void HostOnModeChanged() {
    if (g_handover) {
        g_modeChangedInHandover = true;
        return;
    }
    if (!LocalStoryMode() || g.hostSceneSent) return;
    bool handed = false;
    for (Peer& p : g.peers)
        if (p.remote.pawn.Get() && !p.remote.suspended) HostSetStory(p, true), handed = true;
    if (!handed) HostSendScene(true);
}

namespace {

UFunction* g_onArtPlaceableUsed = nullptr;
UFunction* g_used = nullptr;
UFunction* g_tapAction = nullptr;
UFunction* g_stormOn = nullptr;
UFunction* g_showSkillGame = nullptr;
UFunction* g_onSkillGameSucceeded = nullptr;
UFunction* g_endSkillGame = nullptr;
UFunction* g_initSkillGameData = nullptr;
UClass* g_activeUseArtPlaceable = nullptr;
UObject* g_skillGameHandlerDefault = nullptr;

ABioArtPlaceable* g_hostUseEnding = nullptr;
uint32_t g_hostUseEndingInteraction = 0;
int g_hostUseEndingSlot = 0;
void HostOweLoot(Peer& player, ABioArtPlaceable* object, uint32_t interaction);

ObjRef<> g_hostMissionWithoutHack;

void HostUseClear(Peer& p) {
    if (UObject* const handler = p.use.handler.Get()) SetRooted(handler, false);
    if (p.use.froze) {
        if (ABioWorldInfo* w = World()) w->bPlayersOnly = p.use.frozeWas;
        Log("net host: client's use %u: the hack's freeze lifted (players-only %d)", p.use.interaction, p.use.frozeWas ? 1 : 0);
        UBioSFManager* const m = flash::Manager();
        if (m && m->IsA(UMassEffectGuiManager::StaticClass()) && !p.use.frozeWas && !p.use.savedWas) {
            auto* const gui = static_cast<UMassEffectGuiManager*>(m);
            if (gui->m_bGameWasPaused) {
                gui->m_bGameWasPaused = 0;
                Log("net host: client's use %u: a screen opened under the hack's freeze saved its players-only: its saved value put back to 0",
                    p.use.interaction);
            }
        }
    }
    p.use = {};
}

struct {
    bool armed = false;
    ABioArtPlaceable* object = nullptr;
    bool hidden = false;
} g_testUseOff;

void TestUseSetActive(ABioArtPlaceable* object, bool on) {
    UBioActorBehavior_execSetActive_Parms active;
    active.bSetActive = on;
    CallFunction(object->m_oBehavior, L"SetActive", &active, true);
    Log("net test: %s switched %s", PathOf(object).c_str(), on ? "on again" : "off right after the use's start");
}

void TestUseOff(ABioArtPlaceable* object) {
    if (!g_testUseOff.armed) return;
    g_testUseOff.armed = false, g_testUseOff.object = object, g_testUseOff.hidden = object->bHidden;
    TestUseSetActive(object, false);
}

void TestUseOn(ABioArtPlaceable* object) {
    if (g_testUseOff.object != object) return;
    g_testUseOff.object = nullptr;
    TestUseSetActive(object, true);
    AActor_execSetHidden_Parms hidden;
    hidden.bNewHidden = g_testUseOff.hidden;
    CallFunction(object, L"SetHidden", &hidden, true);
}

bool UseObjectCanRun(ABioArtPlaceable* object) {
    if (!object || !object->m_oBehavior || !object->m_oBehavior->bActive || object->m_oBehavior->m_bInActionStation || object->bTickIsDisabled)
        return false;
    check::StartWalk();
    return !OutOfWorld(object);
}

constexpr char const* kUseActiveEnded = "the active ended without using it";

char const* StartedUseWontRun(StartedUse const& u) {
    UBioPawnBehavior* const user = u.user.Raw();
    if (user->m_oCurrentModalActive != u.active) return kUseActiveEnded;
    if (user->Owner && user->Owner->bTickIsDisabled) return "its user went off";
    auto const* use = static_cast<UBioActiveUseArtPlaceable*>(u.active);
    if (!use->Reactive && use->m_fDelay < 0) return "the active got no reactive";
    if (!UseObjectCanRun(u.object.Get())) return "the object went off, out of the world or into a station";
    if (use->Reactive && !u.object.Is(use->Reactive->Owner)) return "the active took another object";
    return nullptr;
}

void EndStartedUse(StartedUse const& u) {
    ABioArtPlaceable* const object = u.object.Get();
    UBioPawnBehavior* const user = u.user.Get();
    AActor* sitsOn = object;
    if (user && u.active && user->m_oCurrentModalActive == u.active) {
        auto* use = static_cast<UBioActiveUseArtPlaceable*>(u.active);
        if (object && use->Reactive) sitsOn = use->Reactive->Owner;
        if (use->Reactive) {
            UBioActorBehavior_execReleaseActive_Parms release;
            CallFunction(user, L"ReleaseActive", &release, true);
        } else {
            use->m_bDone = 1;
        }
    }
    auto* placeable = sitsOn && sitsOn->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(sitsOn) : nullptr;
    if (placeable && placeable->m_oBehavior) {
        auto const& pending = placeable->m_oBehavior->m_aPendingReactive;
        for (unsigned i = 0; i < pending.Count(); ++i) {
            UBioReactive* reactive = pending.GetData()[i];
            if (!reactive || !reactive->IsA(UBioReactiveUseArtPlaceable::StaticClass()) || static_cast<UBioReactiveUseArtPlaceable*>(reactive)->Active != u.active) continue;
            UBioActorBehavior_execReleasePendingReactive_Parms release;
            release.oReactive = reactive;
            CallFunction(placeable->m_oBehavior, L"ReleasePendingReactive", &release, true);
            break;
        }
    }
    if (object) TestUseOn(object);
}

char const* RefusalName(proto::UseRefusal r) {
    switch (r) {
        case proto::UseRefusal::Busy: return "busy (another use runs there)";
        case proto::UseRefusal::NotFound: return "object or companion not there";
        case proto::UseRefusal::NotUsable: return "not usable there (state or range)";
        case proto::UseRefusal::Scene: return "the host is in a scene";
        case proto::UseRefusal::PlayerOnly:
            return "Shepard's (its Kismet starts a minigame, a conversation or a base's entrance for the player, or its used event fires for the "
                   "player alone)";
        case proto::UseRefusal::Menu: return "the host is in a shared screen";
        case proto::UseRefusal::ShepardFar: return "it takes everybody along, and Shepard is too far away";
        default: return "-";
    }
}

void ClientSendUse(AActor* object) {
    g.clientUse = {};
    g.clientUse.interaction = ++g_clientUseLast;
    if (object->IsA(ABioArtPlaceable::StaticClass())) g.clientUse.use.object = static_cast<ABioArtPlaceable*>(object);
    std::string path = kismet::ActorRef(object);
    SendMsg(link::ToHost(), proto::UseRequest{g.clientUse.interaction, path});
    Log("net join: use %u: our companion asks to use %s; the host replays it", g.clientUse.interaction, path.c_str());
}

bool HoldsTreasure(ABioArtPlaceable* object) {
    UBioArtPlaceableBehavior* behavior = object->m_oBehavior;
    if (!behavior) return false;
    auto* type = behavior->m_oActorType && behavior->m_oActorType->IsA(UBioArtPlaceableType::StaticClass()) ? static_cast<UBioArtPlaceableType*>(behavior->m_oActorType) : nullptr;
    return behavior->m_bTreasureOverride || (type && type->m_bGenerateTreasure);
}

void ClientNoteUse(UObject* behavior, AActor* user) {
    if (!g.join.world.granted || !g.join.world.companion.Is(user) || !behavior->IsA(UBioArtPlaceableBehavior::StaticClass())) return;
    AActor* object = static_cast<UBioArtPlaceableBehavior*>(behavior)->Owner;
    if (!object) return;
    if (object->IsA(ABioArtPlaceable::StaticClass()) && HoldsTreasure(static_cast<ABioArtPlaceable*>(object))) static_cast<ABioArtPlaceable*>(object)->m_oLastInstigator = nullptr;
    if (g.clientUse.use.active && g.clientUse.use.object.Is(object)) {
        g.clientUse.used = true;
        return Log("net join: use %u: ours ran (the host's yes came first)", g.clientUse.interaction);
    }
    Log("net join: WARNING our companion used %s here with no yes of the host's; not asked for", PathOf(object).c_str());
}

void ClientLogNoUse(ABioPlayerController* pc, char const* why) {
    UBioPlayerSelection* const sel = pc ? pc->m_oPlayerSelection : nullptr;
    APawn* const pawn = pc ? pc->Pawn : nullptr;
    AActor* const target = sel ? sel->m_oCurrentSelectionTarget : nullptr;
    AActor* const last = sel ? sel->m_oLastSelectionTarget : nullptr;
    float distance = -1;
    if (pawn && target) {
        float const x = pawn->Location.X - target->Location.X, y = pawn->Location.Y - target->Location.Y, z = pawn->Location.Z - target->Location.Z;
        distance = std::sqrt(x * x + y * y + z * z);
    }
    Log("net join: our player's use key asked for nothing: %s; selection %s (distance %.0f, changed %.2f s ago, obstructed %d, mode %u, the last %s), pawn %s at "
        "(%.0f, %.0f, %.0f) physics %d, view yaw %d pitch %d",
        why, target ? PathOf(target).c_str() : "None", distance, sel ? sel->m_fTimeSinceSelectionChanged : -1.0f, sel && sel->m_bCurrentSelectionObstructed ? 1 : 0,
        sel ? sel->m_eCurrentSelectionMode : 0u, last ? PathOf(last).c_str() : "None", pawn ? PathOf(pawn).c_str() : "None", pawn ? pawn->Location.X : 0.0f,
        pawn ? pawn->Location.Y : 0.0f, pawn ? pawn->Location.Z : 0.0f, pawn ? static_cast<int>(pawn->Physics) : -1, pc ? pc->Rotation.Yaw : 0,
        pc ? pc->Rotation.Pitch : 0);
    auto* const placeable = target && target->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(target) : nullptr;
    UBioArtPlaceableBehavior* const behavior = placeable ? placeable->m_oBehavior : nullptr;
    if (!behavior) return;
    UBioArtPlaceableBehavior_execIsTransitioning_Parms transitioning;
    CallFunction(behavior, L"IsTransitioning", &transitioning, true);
    UBioActorBehavior_execIsDefaultActionPossible_Parms possible;
    CallFunction(behavior, L"IsDefaultActionPossible", &possible, true);
    UBioActorBehavior_execGetUseRange_Parms range;
    CallFunction(behavior, L"GetUseRange", &range, true);
    UBioState* const state = placeable->FSM ? placeable->FSM->CurrentState : nullptr;
    Log("net join:   %s: use range %.0f, active %d, transitioning %d, in physics %d, state %s, default action possible %d", PathOf(placeable).c_str(),
        range.ReturnValue, behavior->bActive ? 1 : 0, transitioning.ReturnValue ? 1 : 0, behavior->m_bInPhysics ? 1 : 0,
        !placeable->FSM ? "no state machine" : state && state->StateName.GetName() ? state->StateName.GetName() : "None", possible.ReturnValue ? 1 : 0);
}

void ClientNoteUseHold() {
    static double lastMs = 0;
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    AActor* selection = pc && pc->Pawn && pc->m_oPlayerSelection ? pc->m_oPlayerSelection->m_oCurrentSelectionTarget : nullptr;
    auto* placeable = selection && selection->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(selection) : nullptr;
    if (!placeable || !placeable->m_oBehavior || NowMs() - lastMs < 1000) return;
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = pc->Pawn->Location;
    CallFunction(placeable->m_oBehavior, L"IsWithinUseRange", &range, true);
    if (!range.ReturnValue) return;
    lastMs = NowMs();
    ClientLogNoUse(pc, "held past 0.3 s (the sprint, StormOn)");
}

bool ClientHoldUse(void* result) {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->Pawn || !pc->m_oPlayerSelection || !g_activeUseArtPlaceable) {
        ClientLogNoUse(pc, !pc ? "no controller" : !pc->Pawn ? "no pawn" : !pc->m_oPlayerSelection ? "no player selection" : "the use's active class isn't loaded");
        return false;
    }
    AActor* selection = pc->m_oPlayerSelection->m_oCurrentSelectionTarget;
    auto* placeable = selection && selection->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(selection) : nullptr;
    net::PersonUse const use = placeable ? net::PersonUse::Nothing : net::OurUseOnPerson(pc, selection);
    if (use == net::PersonUse::NoCompanion || use == net::PersonUse::Talk) {
        if (result) *static_cast<uint32_t*>(result) = 1;
        if (use == net::PersonUse::NoCompanion) {
            Log("net join: our player's talk to %s refused: no companion of ours to ask for", PathOf(selection).c_str());
            notice::HeardRefusal(notice::GameNo::Silent, "our talk: no companion of ours to ask for");
        } else if (g.clientUse.interaction) {
            Log("net join: use %u still waits for the host; the talk to %s not asked for", g.clientUse.interaction, PathOf(selection).c_str());
        } else {
            ClientSendUse(selection);
        }
        return true;
    }
    UBioArtPlaceableBehavior* behavior = placeable ? placeable->m_oBehavior : nullptr;
    if (!behavior) {
        ClientLogNoUse(pc, !selection ? "nothing selected" : use == net::PersonUse::TooFar ? "too far away to talk to" : !placeable ? "the selection is no object to use" : "the object has no behaviour");
        return false;
    }
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = pc->Pawn->Location;
    CallFunction(behavior, L"IsWithinUseRange", &range, true);
    UBioArtPlaceableBehavior_eventIsInteractive_Parms interactive;
    CallFunction(behavior, L"IsInteractive", &interactive, true);
    if (!range.ReturnValue || !interactive.ReturnValue) {
        ClientLogNoUse(pc, !range.ReturnValue ? "out of use range" : "not interactive here");
        return false;
    }
    if (result) *static_cast<uint32_t*>(result) = 1;
    APawn* companion = g.join.world.granted ? g.join.world.companion.Get() : nullptr;
    if (pc->Pawn != companion) {
        Log("net join: our player's use of %s refused: no companion of ours to ask for", PathOf(placeable).c_str());
        notice::HeardRefusal(notice::GameNo::Silent, "our use: no companion of ours to ask for");
        return true;
    }
    if (g.clientUse.interaction) {
        Log("net join: use %u still waits for the host; %s not asked for", g.clientUse.interaction, PathOf(placeable).c_str());
        return true;
    }
    bool const shepardOnly = useprompt::ShepardOnly(pc, placeable);
    ClientSendUse(placeable);
    g.clientUse.shepardOnly = shepardOnly;
    return true;
}

void ClientCancelUse(char const* why) {
    SendMsg(link::ToHost(), proto::UiDecision{g.clientUse.interaction, proto::UiKind::SkillGame, {0, 0, 1}});
    Log("net join: use %u: %s; the host's replay canceled", g.clientUse.interaction, why);
    notice::HeardRefusal(notice::GameNo::Silent, "our skill game ended without a decision");
    g.clientUse = {};
}

UBioPawnBehavior* OurCompanionBehavior() {
    APawn* const companion = g.join.world.granted ? g.join.world.companion.Get() : nullptr;
    return companion && companion->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(companion)->m_oBehavior : nullptr;
}

void ClientUseFrameEnd() {
    StartedUse const u = g.clientUse.use;
    if (!u.active || g.clientUse.panel) return;
    char const* why = g.clientUse.used                     ? "ours ran and opened no panel"
                      : !u.user.Is(OurCompanionBehavior()) ? "our companion is gone"
                                                           : StartedUseWontRun(u);
    if (!why) return;
    EndStartedUse(u);
    ClientCancelUse(why);
}

struct {
    ObjRef<> step;
    uint32_t interaction = 0;
    bool panelSeen = false;
    bool opened = false;
    bool paused = false;
} g_clientMissionHack;

void ClientUseReset() {
    g.clientUse = {};
}

void ClientUseHostGone() {
    if (g.clientUse.use.active && !g.clientUse.panel) EndStartedUse(g.clientUse.use);
    if (g_clientMissionHack.step.Kept()) Log("net join: our own mission hack %s is our world's alone now (the host left)", PathOf(g_clientMissionHack.step.Get()).c_str());
    g_clientMissionHack = {};
    ClientUseReset();
}

wrap::Wrapped g_skillStepNatives[3] = {{L"Function SFXGame.BioSeqAct_SkillGame.OnSuccess"},
                                        {L"Function SFXGame.BioSeqAct_SkillGame.OnFailure"},
                                        {L"Function SFXGame.BioSeqAct_SkillGame.OnCancel"}};
unsigned g_skillStepNativeLines = 0;

template <int I>
void MissionNativeWrapper(UObject* self, FFrame* stack, void* result) {
    loaderguard::Frame frame;
    wrap::Wrapped& w = g_skillStepNatives[I];
    bool const session = !HostRole() && g.join.active && g.clientWelcomed;
    bool const ours = session && g_clientMissionHack.interaction && g_clientMissionHack.step.Is(self);
    bool const ownFrame = stack && stack->Node == w.function && (I == 2 || stack->Locals);
    if (g_skillStepNativeLines++ < 20)
        Log("net: P.6: %s on %s (ours %d, its own frame %d, a session %d; locals %d)", ToUtf8(w.name + 37).c_str(), self ? PathOf(self).c_str() : "None",
            ours ? 1 : 0, ownFrame ? 1 : 0, session ? 1 : 0, stack && stack->Locals ? 1 : 0);
    if (!ours || !ownFrame) {
        if (ours) Log("net join: WARNING our mission hack's %s called with no frame of its own: the game's body runs here", ToUtf8(w.name + 37).c_str());
        return w.original(self, stack, result);
    }
    int const salvage = I == 2 ? 0 : *reinterpret_cast<int const*>(stack->Locals);
    uint8_t const completed = I == 0, noSalvage = I == 0 ? (salvage > 0 ? 0 : 1) : I == 1 ? 1 : 0, canceled = I == 2;
    proto::UiDecision d{g_clientMissionHack.interaction, proto::UiKind::SkillGame, {completed, noSalvage, canceled}};
    SendMsg(link::ToHost(), d);
    Log("net join: use %u: our mission hack %s ended (completed %u, no salvage %u, canceled %u; its %s(%d) not run here): sent to the host, whose "
        "step's end is the one",
        d.interaction, PathOf(self).c_str(), d.args[0], d.args[1], d.args[2], ToUtf8(w.name + 37).c_str(), salvage);
    g_clientMissionHack = {};
}

void ClientMissionHackFrameEnd() {
    g_clientMissionHack.opened = false;
    if (!g_clientMissionHack.interaction) return;
    if (flash::FindPanel("SkillGame")) return void(g_clientMissionHack.panelSeen = true);
    uint32_t const interaction = g_clientMissionHack.interaction;
    Log("net join: WARNING use %u: our mission hack's panel %s with no decision: the host's step canceled", interaction,
        g_clientMissionHack.panelSeen ? "went" : "never opened");
    SendMsg(link::ToHost(), proto::UiDecision{interaction, proto::UiKind::SkillGame, {0, 0, 1}});
    g_clientMissionHack = {};
}

void SquadCallBegin(char const* when, UObject* conversation, bool noControllerSkipped);
bool SquadCallActive();
void SquadCallEnd(char const* why);

constexpr float kTakesAlongRange = 2500;

float ShepardsDistance(AActor* from) {
    APlayerController* const pc = LocalPlayerController();
    APawn* const shepard = pc ? pc->Pawn : nullptr;
    if (!shepard) return 0;
    float const x = shepard->Location.X - from->Location.X, y = shepard->Location.Y - from->Location.Y, z = shepard->Location.Z - from->Location.Z;
    return std::sqrt(x * x + y * y + z * z);
}

proto::UseRefusal HostStartTalk(Peer& p, APawn* person, APawn* companion, uint32_t interaction) {
    auto* const pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    auto* const behavior = person->oBioComponent && person->oBioComponent->IsA(UBioActorBehavior::StaticClass()) ? static_cast<UBioActorBehavior*>(person->oBioComponent) : nullptr;
    if (!pc || !pc->Pawn || !behavior) return proto::UseRefusal::NotFound;
    UBioActorBehavior_execIsCombatSelectable_Parms combat;
    combat.pPlayerController = pc;
    CallFunction(behavior, L"IsCombatSelectable", &combat, true);
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = companion->Location;
    CallFunction(behavior, L"IsWithinUseRange", &range, true);
    ABioPlayerSquad_execIsInCombat_Parms fight{};
    if (ABioPlayerSquad* const squad = PlayerSquad()) CallFunction(squad, L"IsInCombat", &fight, true);
    if (combat.ReturnValue || !range.ReturnValue || fight.ReturnValue) {
        Log("net host: client's use %u: no talk to %s now (an enemy %d, in range %d, a fight %d)", interaction, PathOf(person).c_str(), combat.ReturnValue ? 1 : 0,
            range.ReturnValue ? 1 : 0, fight.ReturnValue ? 1 : 0);
        return proto::UseRefusal::NotUsable;
    }
    if (hacks::OwnHackObject()) return Log("net host: client's use %u: no talk to %s under our own hack", interaction, PathOf(person).c_str()), proto::UseRefusal::Busy;
    float const away = ShepardsDistance(companion);
    if (away > kTakesAlongRange) {
        Log("net host: client's use %u: no talk to %s: Shepard is %.0f away, too far", interaction, PathOf(person).c_str(), away);
        return proto::UseRefusal::ShepardFar;
    }
    bool const lend = DriverOf(person) && !SquadCallActive();
    if (lend) SquadCallBegin("a player's talk to another's companion", nullptr, false);
    bool started = false;
    if (person->Controller && person->Controller->IsA(ABioAiController::StaticClass())) {
        ABioAiController_eventPlayerActivate_Parms talk;
        talk.Target_ = pc->Pawn;
        CallFunction(person->Controller, L"PlayerActivate", &talk, true);
        started = talk.ReturnValue;
    }
    if (lend) SquadCallEnd("the talk's call is over");
    Log("net host: client's use %u: player %d talks to %s, as Shepard (%.0f away): %s", interaction, p.slot + 1, PathOf(person).c_str(), away,
        started ? "started" : "the person has nothing to say");
    return started ? proto::UseRefusal::None : proto::UseRefusal::NotUsable;
}

void HostOnUseRequest(Peer& p, proto::UseRequest const& msg) {
    proto::UseRequest const* m = &msg;
    std::string const& path = m->path;
    auto reply = [&](bool granted, proto::UseRefusal reason, bool skillGame = false, bool paused = false) {
        SendMsg(p.who().conn, proto::UseResult{m->interaction, granted, reason, skillGame, paused});
        Log("net host: client's use %u of %s: %s%s%s", m->interaction, path.c_str(), granted ? "replayed" : "refused, ",
            granted ? "" : RefusalName(reason), !granted || !skillGame ? "" : paused ? "; its hack the paused form (a story countdown runs)" : "; a personal hack");
    };
    if (p.use.interaction) return reply(false, proto::UseRefusal::Busy);
    if (g.resync.phase == State::Resync::Phase::Saving || g.resync.phase == State::Resync::Phase::Sent)
        return reply(false, proto::UseRefusal::Busy);
    if (LocalStoryMode() || p.remote.suspended) return reply(false, proto::UseRefusal::Scene);
    uint8_t unitWorld = 0;
    uint32_t unitPass = 0;
    if (screens::HostMenuOn() || tutorialbox::HostUp() || kismetbox::HostPausedUnit(&unitWorld, &unitPass) != proto::PausedUnit::None)
        return reply(false, proto::UseRefusal::Menu);
    APawn* pawn = p.remote.pawn.Get();
    UObject* o = kismet::IsExactRef(path) ? kismet::ResolveActorRef(path) : nullptr;
    auto* placeable = o && o->IsA(ABioArtPlaceable::StaticClass()) ? static_cast<ABioArtPlaceable*>(o) : nullptr;
    UBioArtPlaceableBehavior* behavior = placeable ? placeable->m_oBehavior : nullptr;
    UBioPawnBehavior* user = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
    if (o && user && o->IsA(APawn::StaticClass())) {
        proto::UseRefusal const no = HostStartTalk(p, static_cast<APawn*>(o), pawn, m->interaction);
        return reply(no == proto::UseRefusal::None, no);
    }
    if (!behavior || !user || !g_activeUseArtPlaceable) return reply(false, proto::UseRefusal::NotFound);
    if (placeable && placeable == hacks::OwnHackObject()) {
        Log("net host: client's use %u: our own hack is on %s", m->interaction, path.c_str());
        return reply(false, proto::UseRefusal::Busy);
    }
    if (loot::HostScreenOver(placeable, p.slot)) {
        Log("net host: client's use %u: a loot screen is up over %s", m->interaction, path.c_str());
        return reply(false, proto::UseRefusal::Busy);
    }
    for (Peer const& q : g.peers)
        if (&q != &p && q.who().conn && q.use.interaction && placeable && q.use.use.object.Is(placeable)) {
            Log("net host: client's use %u: %s's use %u is open on %s", m->interaction, names::Plain(SlotName(q.slot)).c_str(), q.use.interaction, path.c_str());
            return reply(false, proto::UseRefusal::Busy);
        }
    if (!UseObjectCanRun(placeable)) {
        Log("net host: client's use %u: %s is off, out of the world or in a station here", m->interaction, path.c_str());
        return reply(false, proto::UseRefusal::NotUsable);
    }
    UBioActorBehavior_execGetTargetTipText_Parms tip;
    tip.oSourcePawnBehav = user;
    CallFunction(behavior, L"GetTargetTipText", &tip, true);
    tip.strTip.~FString();
    UBioArtPlaceableBehavior_eventIsInteractive_Parms interactive;
    CallFunction(behavior, L"IsInteractive", &interactive, true);
    UBioActorBehavior_execIsWithinUseRange_Parms range;
    range.vRefLocation = pawn->Location;
    CallFunction(behavior, L"IsWithinUseRange", &range, true);
    if (!interactive.ReturnValue || !range.ReturnValue) return reply(false, proto::UseRefusal::NotUsable);
    if (UObject* why = useprompt::ShepardsUse(placeable, false)) {
        Log("net host: client's use %u of %s is Shepard's: %s", m->interaction, path.c_str(), PathOf(why).c_str());
        return reply(false, proto::UseRefusal::PlayerOnly);
    }
    if (UObject* why = kismet::KismetReaches(placeable, UBioSeqAct_SkillGame::StaticClass()) ? nullptr : kismet::UseTakesEverybody(placeable)) {
        float const away = ShepardsDistance(pawn);
        Log("net host: client's use %u of %s takes everybody along (%s): Shepard %.0f away, %s", m->interaction, path.c_str(), PathOf(why).c_str(), away,
            away > kTakesAlongRange ? "too far" : "near");
        if (away > kTakesAlongRange) return reply(false, proto::UseRefusal::ShepardFar);
    }
    UBioArtPlaceableBehavior_execGetUseCase_Parms useCase;
    CallFunction(behavior, L"GetUseCase", &useCase, true);
    std::vector<UObject*> events;
    UObject* const mission = kismet::KismetReaches(placeable, UBioSeqAct_SkillGame::StaticClass(), &events);
    bool const skillGame = useCase.ReturnValue == 3 || useCase.ReturnValue == 4;
    bool const paused = skillGame && hacks::HostPausedForm(placeable, "player 2's hack");
    if ((paused || (mission && !skillGame && hacks::HostCountdownRuns())) && PausedHackBesides(p)) {
        Log("net host: client's use %u of %s: a second hack under a story countdown (another's paused-form hack runs): refused", m->interaction, path.c_str());
        return reply(false, proto::UseRefusal::Busy);
    }
    HostUseClear(p);
    p.use.interaction = m->interaction;
    p.use.use.object = placeable;
    p.use.use.user = user;
    p.use.skillGame = skillGame;
    if (mission && p.use.skillGame) {
        Log("net host: WARNING client's use %u of %s: an object's hack whose Kismet also reaches %s: only the object's hack is player 2's", m->interaction,
            path.c_str(), PathOf(mission).c_str());
    } else if (mission) {
        p.use.isMission = true, p.use.mission = mission;
        for (UObject* e : events) p.use.events.push_back(e);
        Log("net host: client's use %u of %s leads to the mission hack %s (%zu events on its way): player 2 plays it", m->interaction, path.c_str(),
            PathOf(mission).c_str(), events.size());
    }
    user->m_oCurrentTarget = placeable;
    if (user->m_oCurrentModalActive && user->m_oCurrentModalActive->IsA(UBioActiveSelectWeapon::StaticClass())) {
        UBioPawnBehavior_execCancelActive_Parms cancel{};
        CallFunction(user, L"CancelActive", &cancel, true);
        counters::Add("net host: our copy's weapon switch ended for its player's use", user->m_oCurrentModalActive ? "still there" : "done", "use %u of %s",
                      m->interaction, path.c_str());
    }
    UBioActorBehavior_execAcquireActive_Parms active;
    active.clsActive = g_activeUseArtPlaceable;
    active.bAutoStartActive = 1;
    CallFunction(user, L"AcquireActive", &active, true);
    if (!active.ReturnValue) {
        HostUseClear(p);
        return reply(false, proto::UseRefusal::NotUsable);
    }
    p.use.use.active = active.ReturnValue;
    ownsteps::HostNoteUse(placeable, pawn, p.slot, m->interaction);
    TestUseOff(placeable);
    p.use.paused = paused;
    reply(true, proto::UseRefusal::None, p.use.skillGame, p.use.paused);
}

void HostApplyMissionDecision(Peer& pl, UObject* handler) {
    proto::UiDecision const m = pl.use.decision;
    UObject* const step = pl.use.mission.Get();
    uint32_t const interaction = pl.use.interaction;
    bool const completed = m.args[0], noSalvage = m.args[1], canceled = m.args[2];
    int const salvage = completed && !noSalvage ? static_cast<UBioSkillGame_Handler*>(handler)->m_nMaxSalvage : 0;
    HostUseClear(pl);
    if (!step || !step->IsA(UBioSeqAct_SkillGame::StaticClass())) {
        Log("net host: WARNING client's use %u: its mission hack's step is gone; its decision (completed %u, no salvage %u, canceled %u) applies "
            "nowhere", interaction, m.args[0], m.args[1], m.args[2]);
        return;
    }
    UBioInventory* inventory = SquadInventory();
    ABioPlayerSquad* squad = PlayerSquad();
    float const omniGelBefore = inventory ? inventory->m_fResourceSalvage : 0.f;
    int32_t const xpBefore = squad ? squad->m_nSquadExperience : 0;
    char const* const native = completed ? "OnSuccess" : canceled ? "OnCancel" : "OnFailure";
    Log("net host: client's use %u: its mission hack %s ended (completed %u, no salvage %u, canceled %u): the step's %s(%d) here", interaction,
        PathOf(step).c_str(), m.args[0], m.args[1], m.args[2], native, salvage);
    if (completed) {
        UBioSeqAct_SkillGame_execOnSuccess_Parms p;
        p.i_salvage = salvage;
        CallFunction(step, L"OnSuccess", &p, true);
    } else if (canceled) {
        UBioSeqAct_SkillGame_execOnCancel_Parms p;
        CallFunction(step, L"OnCancel", &p, true);
    } else {
        UBioSeqAct_SkillGame_execOnFailure_Parms p;
        p.i_salvage = 0;
        CallFunction(step, L"OnFailure", &p, true);
    }
    using K = proto::UseOutcomeKind;
    proto::UseOutcome o;
    o.interaction = interaction;
    o.kind = !completed ? (canceled ? K::Canceled : K::Failed) : noSalvage ? K::Hacked : K::Bypassed;
    if (UBioInventory* after = SquadInventory(); inventory && after == inventory)
        o.omniGel = static_cast<int32_t>(std::lround(omniGelBefore - after->m_fResourceSalvage));
    if (ABioPlayerSquad* after = PlayerSquad(); squad && after == squad) o.xp = after->m_nSquadExperience - xpBefore;
    if (pl.who().conn) SendMsg(pl.who().conn, o);
    Log("net host: client's use %u: its outcome to the client: kind %u, omni-gel spent %d, experience %d", interaction, static_cast<unsigned>(o.kind),
        o.omniGel, o.xp);
}

void HostApplyUseDecision(Peer& pl) {
    if (!pl.use.handler.Kept()) return;
    UObject* const handler = pl.use.handler.Get();
    if (!handler) {
        Log("net host: WARNING client's use %u: our skill game handler is gone; the use ends here", pl.use.interaction);
        EndStartedUse(pl.use.use);
        return HostUseClear(pl);
    }
    if (!pl.use.haveDecision) return;
    if (pl.use.held) return;
    if (pl.use.isMission) return HostApplyMissionDecision(pl, handler);
    proto::UiDecision m = pl.use.decision;
    g_hostUseEnding = pl.use.use.object.Held();
    g_hostUseEndingInteraction = m.interaction, g_hostUseEndingSlot = pl.slot;
    HostUseClear(pl);
    UBioSkillGame_Handler_eventEndSkillGame_Parms p;
    p.bCompleted = m.args[0], p.bNoSalvage = m.args[1], p.bGameCanceled = m.args[2];
    Log("net host: client's use %u: skill game ended (completed %u, no salvage %u, canceled %u); applying it", m.interaction, m.args[0],
        m.args[1], m.args[2]);
    UBioInventory* inventory = SquadInventory();
    ABioPlayerSquad* squad = PlayerSquad();
    UBioInventory* pawnInventory = nullptr;
    if (APawn* leader = squad ? squad->m_playerPawn : nullptr; leader && leader->IsA(ABioPawn::StaticClass()) && static_cast<ABioPawn*>(leader)->m_oBehavior) {
        UBioPawnBehavior_execGetInventory_Parms get;
        CallFunction(static_cast<ABioPawn*>(leader)->m_oBehavior, L"GetInventory", &get, true);
        pawnInventory = get.ReturnValue;
    }
    float const omniGelBefore = inventory ? inventory->m_fResourceSalvage : 0.f;
    int32_t const xpBefore = squad ? squad->m_nSquadExperience : 0;
    int const available = pawnInventory ? static_cast<int>(pawnInventory->m_fResourceSalvage) : 0;
    bool const noOmniGel = m.args[0] && !m.args[1] && available < static_cast<UBioSkillGame_Handler*>(handler)->m_nMaxSalvage;
    CallFunction(handler, L"EndSkillGame", &p, true);
    g_hostUseEnding = nullptr, g_hostUseEndingInteraction = 0, g_hostUseEndingSlot = 0;
    using K = proto::UseOutcomeKind;
    proto::UseOutcome o;
    o.interaction = m.interaction;
    bool const completed = m.args[0], noSalvage = m.args[1], canceled = m.args[2];
    o.kind = !completed ? (canceled ? K::Canceled : K::Failed) : noSalvage ? K::Hacked : noOmniGel ? K::NoOmniGel : K::Bypassed;
    if (UBioInventory* after = SquadInventory(); inventory && after == inventory)
        o.omniGel = static_cast<int32_t>(std::lround(omniGelBefore - after->m_fResourceSalvage));
    if (ABioPlayerSquad* after = PlayerSquad(); squad && after == squad) o.xp = after->m_nSquadExperience - xpBefore;
    if (pl.who().conn) SendMsg(pl.who().conn, o);
    Log("net host: client's use %u: its outcome to the client: kind %u, omni-gel spent %d, experience %d", m.interaction,
        static_cast<unsigned>(o.kind), o.omniGel, o.xp);
}

void HostUseFrameEnd(Peer& p) {
    if (!p.use.interaction) return;
    if (p.use.handler.Kept()) return HostApplyUseDecision(p);
    StartedUse const u = p.use.use;
    bool userLive = u.user.Get();
    if (p.use.isMission && p.use.used) {
        char const* why = "the pass of its event ran with no start of";
        for (ObjRef<> const& e : p.use.events) {
            auto* event = static_cast<USequenceOp*>(e.Get());
            if (!event || !event->bActive) continue;
            check::StartWalk();
            bool runs = !OutOfWorld(event);
            for (USequence* q = event->ParentSequence; runs && q; q = q->ParentSequence) runs = q->bEnabled;
            if (runs) return;
            why = "its event is queued where no pass runs it (a disabled sequence or a level out of our world): no start of";
        }
        Log("net host: client's use %u: %s %s: the use ends without a hack", p.use.interaction, why, PathOf(p.use.mission.Get()).c_str());
        g_hostMissionWithoutHack = p.use.mission;
        return HostUseClear(p);
    }
    if (p.use.used) {
        Log("net host: WARNING client's use %u: the skill game didn't start here; released", p.use.interaction);
    } else if (!userLive) {
        Log("net host: WARNING client's use %u: our copy of its companion is gone; released", p.use.interaction);
    } else if (char const* why = StartedUseWontRun(u)) {
        if (why == kUseActiveEnded) Log("net host: client's use %u: %s; released", p.use.interaction, why);
        else Log("net host: WARNING client's use %u: %s; released", p.use.interaction, why);
    } else {
        return;
    }
    EndStartedUse(u);
    HostUseClear(p);
}

void ClientOnUseResult(proto::UseResult const& r) {
    if (r.interaction != g.clientUse.interaction) return;
    if (!r.granted) {
        Log("net join: use %u refused by the host: %s (nothing of it ran here)", r.interaction, RefusalName(r.reason));
        switch (r.reason) {
            case proto::UseRefusal::PlayerOnly:
                if (!g.clientUse.shepardOnly) Log("net join: WARNING use %u: the host refused it as Shepard's, which our use prompt didn't say", r.interaction);
                break;
            case proto::UseRefusal::Scene: break;
            case proto::UseRefusal::Menu: break;
            case proto::UseRefusal::ShepardFar:
                notice::Answer(text::W(text::GameId::ShepardTooFar), text::W(text::GameId::ShepardTooFarLine), notice::kShortMs);
                break;
            case proto::UseRefusal::NotUsable: notice::HeardRefusal(notice::GameNo::Silent, "our use: the host's game refused it"); break;
            default: notice::HeardRefusal(notice::GameNo::Silent, "our use: co-op's refusal on the host"); break;
        }
        return ClientUseReset();
    }
    if (!r.skillGame) {
        Log("net join: use %u granted: the host runs it (no skill game: nothing of it here)", r.interaction);
        return ClientUseReset();
    }
    g.clientUse.granted = true;
    g.clientUse.paused = r.paused;
    UBioPawnBehavior* user = OurCompanionBehavior();
    StartedUse& use = g.clientUse.use;
    ABioArtPlaceable* const object = use.object.Get();
    if (!user || !object) return ClientCancelUse("our companion or the object is gone");
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    AActor* selection = pc && pc->m_oPlayerSelection ? pc->m_oPlayerSelection->m_oCurrentSelectionTarget : nullptr;
    if (selection && selection != object) return ClientCancelUse("our selection moved off it");
    user->m_oCurrentTarget = object;
    UBioActorBehavior_execAcquireActive_Parms active;
    active.clsActive = g_activeUseArtPlaceable;
    active.bAutoStartActive = 1;
    CallFunction(user, L"AcquireActive", &active, true);
    if (!active.ReturnValue) return ClientCancelUse("our use didn't start here");
    use.user = user, use.active = active.ReturnValue;
    TestUseOff(object);
    Log("net join: use %u: a skill game, granted by the host; ours runs now (%s)", r.interaction,
        r.paused ? "the paused form: a story countdown runs on the host" : "a personal hack");
}

void HostOnUiDecision(Peer& p, proto::UiDecision const& decision) {
    proto::UiDecision const* m = &decision;
    if (m->kind == proto::UiKind::TaskKey) return ownsteps::HostKey(p.slot, m->interaction, m->args[0]);
    if (m->interaction != p.use.interaction || !(p.use.skillGame || p.use.isMission) || m->kind != proto::UiKind::SkillGame)
        return Log("net host: client's decision for use %u: no such use open here", m->interaction);
    p.use.decision = *m, p.use.haveDecision = true;
    if (!p.use.handler.Kept()) Log("net host: client's use %u: decision kept until our use has run", m->interaction);
    HostApplyUseDecision(p);
}

void HostUseReset(Peer& pl, char const* why) {
    if (!pl.use.interaction) return;
    UObject* handler = pl.use.handler.Get();
    Log("net host: client's use %u canceled (%s)", pl.use.interaction, why);
    StartedUse const use = pl.use.use;
    UObject* const mission = pl.use.isMission ? pl.use.mission.Get() : nullptr;
    HostUseClear(pl);
    if (!handler) return EndStartedUse(use);
    if (mission) {
        UBioSeqAct_SkillGame_execOnCancel_Parms p;
        CallFunction(mission, L"OnCancel", &p, true);
        return Log("net host: %s canceled with player 2's use", PathOf(mission).c_str());
    }
    UBioSkillGame_Handler_eventEndSkillGame_Parms p;
    p.bGameCanceled = 1;
    CallFunction(handler, L"EndSkillGame", &p, true);
}

}

bool HostPlayerHack(int slot, PartnerHack* out) {
    *out = {};
    if (!HostRole() || slot < 1 || slot > kSlots) return false;
    Peer const& p = SlotPeer(slot);
    if (!p.use.interaction) return false;
    bool const object = p.use.skillGame, mission = p.use.isMission && p.use.handler.Kept();
    if (!object && !mission) return false;
    out->slot = p.slot;
    out->interaction = p.use.interaction, out->paused = p.use.paused, out->mission = mission;
    out->object = p.use.use.object.Get(), out->step = mission ? p.use.mission.Get() : nullptr;
    return true;
}
bool HostPartnerHack(PartnerHack* out) {
    for (int slot = 1; slot <= kSlots; ++slot)
        if (HostPlayerHack(slot, out)) return true;
    return false;
}

namespace {
bool PausedHackBesides(Peer const& p) {
    if (hacks::OwnPausedForm()) return true;
    for (Peer const& q : g.peers)
        if (&q != &p && q.who().conn && q.use.interaction && q.use.paused && (q.use.skillGame || q.use.isMission)) return true;
    return false;
}
}

void HostHoldPartnerHack(int slot) {
    if (HostRole() && SlotPeer(slot).use.interaction) SlotPeer(slot).use.held = true;
}

void HostCancelPartnerHack(int slot, char const* why, bool consequence) {
    Peer& p = SlotPeer(slot);
    if (!HostRole() || !p.use.interaction) return;
    if (consequence) return HostUseReset(p, why);
    Log("net host: client's use %u dropped with no consequence (%s)", p.use.interaction, why);
    StartedUse const use = p.use.use;
    bool const handler = p.use.handler.Kept();
    HostUseClear(p);
    if (!handler) EndStartedUse(use);
}

bool ClientOwnHackForm(uint32_t* interaction, bool* paused, bool* mission) {
    if (HostRole() || !g.join.active || !g.clientWelcomed) return false;
    if (g_clientMissionHack.interaction && g_clientMissionHack.opened) {
        *interaction = g_clientMissionHack.interaction, *paused = g_clientMissionHack.paused, *mission = true;
        return true;
    }
    if (g.clientUse.interaction && g.clientUse.granted) {
        *interaction = g.clientUse.interaction, *paused = g.clientUse.paused, *mission = false;
        return true;
    }
    return false;
}

bool ClientHackClosed(uint32_t interaction) {
    if (g_clientMissionHack.interaction == interaction && interaction) {
        g_clientMissionHack = {};
        return true;
    }
    if (g.clientUse.interaction != interaction || !interaction) return false;
    if (ABioArtPlaceable* object = g.clientUse.use.object.Get(); object && object->m_oBehavior) {
        auto const& activated = object->m_oBehavior->m_aActivatedReactive;
        for (unsigned i = 0; i < activated.Count(); ++i)
            if (UBioReactive* r = activated.GetData()[i]; r && r->IsA(UBioReactiveUseArtPlaceable::StaticClass())) {
                static_cast<UBioReactiveUseArtPlaceable*>(r)->bDone = 1;
                break;
            }
    }
    if (g.clientUse.use.active && !g.clientUse.panel) EndStartedUse(g.clientUse.use);
    ClientUseReset();
    return true;
}

namespace {

ObjRef<> g_clientHackStandIn, g_clientHackStep;
unsigned g_clientHackStandIns = 0;

bool ClientHackStandIn(UObject* gui, void* result, UObject* step, char const* why) {
    if (!result || !g_skillGameHandlerDefault) return false;
    UObject_execBioDuplicate_Parms dup;
    dup.DupObject = g_skillGameHandlerDefault;
    dup.InOuter = gui;
    CallFunction(gui, L"BioDuplicate", &dup, true);
    if (!dup.ReturnValue) {
        Log("net join: WARNING no stand-in handler for %s: the hack's panel opens here", step ? PathOf(step).c_str() : "the step");
        Diverged("no stand-in handler for the host's mission hack: its panel opened here");
        return false;
    }
    g_clientHackStandIn = dup.ReturnValue, g_clientHackStep = step;
    ++g_clientHackStandIns;
    counters::Add("net join: a mission hack's stand-in, no panel of ours", why);
    Log("net join: %s's hack: stand-in %s instead of the panel (%s): we watch it", step ? PathOf(step).c_str() : "a step", FullName(dup.ReturnValue).c_str(), why);
    *static_cast<UObject**>(result) = dup.ReturnValue;
    return true;
}

bool HostUseStandIn(Peer& p, UObject* gui, void* result) {
    if (!result || !g_skillGameHandlerDefault) return false;
    UObject_execBioDuplicate_Parms dup;
    dup.DupObject = g_skillGameHandlerDefault;
    dup.InOuter = gui;
    CallFunction(gui, L"BioDuplicate", &dup, true);
    if (!dup.ReturnValue) {
        Log("net host: WARNING use %u: no skill game handler of ours; the panel opens here", p.use.interaction);
        return false;
    }
    p.use.handler = dup.ReturnValue;
    SetRooted(dup.ReturnValue, true);
    if (p.use.paused && !p.use.isMission)
        if (ABioWorldInfo* w = World()) {
            p.use.froze = true, p.use.frozeWas = w->bPlayersOnly != 0 && !heldleave::TakeHold();
            UBioSFManager* const m = flash::Manager();
            p.use.savedWas = m && m->IsA(UMassEffectGuiManager::StaticClass()) && static_cast<UMassEffectGuiManager*>(m)->m_bGameWasPaused;
            w->bPlayersOnly = 1;
            Log("net host: use %u: its paused-form hack holds our world as the game's own freeze (players-only %d -> 1)", p.use.interaction,
                p.use.frozeWas ? 1 : 0);
        }
    uint64_t flags = 0;
    memcpy(&flags, &dup.ReturnValue->ObjectFlags, sizeof flags);
    Log("net host: use %u: skill game handler %s (flags 0x%llx) instead of the panel", p.use.interaction, FullName(dup.ReturnValue).c_str(),
        static_cast<unsigned long long>(flags));
    *static_cast<UObject**>(result) = dup.ReturnValue;
    return true;
}

struct HackAnswerCall {
    UObject* gui = nullptr;
    void* result = nullptr;
    bool standIn = false;
};
uint32_t HostHackAnswer(UObject* step, void* ctx) {
    auto* call = static_cast<HackAnswerCall*>(ctx);
    bool const paused = hacks::HostCountdownRuns();
    Peer* user = nullptr;
    bool anyUse = false;
    for (Peer& p : g.peers) {
        if (!p.who().conn || !p.use.isMission || !p.use.mission.Is(step)) continue;
        anyUse = true;
        if (p.use.interaction && p.use.used && !p.use.handler.Kept() && !user) user = &p;
    }
    if (g_hostMissionWithoutHack.Is(step) && !anyUse) {
        Log("net host: WARNING %s started after player 2's use of it ended without a hack: the hack is our player's, on our screen", PathOf(step).c_str());
        g_hostMissionWithoutHack = nullptr;
    }
    if (!user) return mecoop::record::HackOwnerValue(0, 0, paused);
    if (!HostUseStandIn(*user, call->gui, call->result)) return mecoop::record::HackOwnerValue(0, 0, paused);
    call->standIn = true;
    user->use.paused = paused;
    return mecoop::record::HackOwnerValue(user->slot, user->use.interaction, paused);
}

struct {
    FFrame* frame = nullptr;
    void* result = nullptr;
    bool squadCall = false;
} g_hostUsedCall;

void SquadCallBegin(char const* when, UObject* conversation, bool noControllerSkipped);
bool SquadCallActive();

bool HostUsedOnPartner() {
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    AActor* const selection = pc && pc->m_oPlayerSelection ? pc->m_oPlayerSelection->m_oCurrentSelectionTarget : nullptr;
    Peer const* const d = DriverOf(selection);
    return d && d->remote.pawn.Get();
}

bool InteractionScriptOverride(UObject* self, FFrame* stack, void* result) {
    if (!stack->Node || (stack->Node != g_showSkillGame && stack->Node != g_endSkillGame && stack->Node != g_used)) return false;
    if (stack->Node == g_used) {
        if (HostRole() && result) {
            g_hostUsedCall = {stack, result};
            if (HostUsedOnPartner() && !SquadCallActive()) {
                SquadCallBegin("the host's use on player 2's companion", nullptr, false);
                g_hostUsedCall.squadCall = SquadCallActive();
                counters::Add("net host: use on player 2's companion", g_hostUsedCall.squadCall ? "a squad call" : "no squad call");
            }
        }
        if (HostRole() || !g.join.active) return false;
        if (g.clientWelcomed) return ClientHoldUse(result);
        ClientLogNoUse(static_cast<ABioPlayerController*>(LocalPlayerController()), "joined, not welcomed yet (the game's own use runs)");
        return false;
    }
    if (stack->Node == g_showSkillGame && (HostRole() || (g.join.active && g.clientWelcomed))) {
        uint32_t owner = 0;
        UObject* step = nullptr;
        HackAnswerCall call{self, result};
        switch (rec::OnHackOwner(&owner, &step, HostRole() ? &HostHackAnswer : nullptr, &call)) {
            case rec::HackOwnerAsk::Recorded: return call.standIn;
            case rec::HackOwnerAsk::Answered: {
                mecoop::record::HackOwnerOf const o(owner);
                if (!o.slot) return ClientHackStandIn(self, result, step, "the host's answer: its player's hack");
                if (o.slot != OwnSlot()) return ClientHackStandIn(self, result, step, "the host's answer: the other player's hack");
                g_clientMissionHack.step = step, g_clientMissionHack.interaction = o.interaction, g_clientMissionHack.panelSeen = false;
                g_clientMissionHack.opened = true, g_clientMissionHack.paused = o.paused;
                Log("net join: %s's hack is ours (our use %u): our own panel opens; its decision goes to the host (%s)", step ? PathOf(step).c_str() : "a step",
                    o.interaction, o.paused ? "the paused form" : "a personal hack");
                return false;
            }
            case rec::HackOwnerAsk::NoAnswer: return ClientHackStandIn(self, result, step, "no host's answer there: a divergence");
            case rec::HackOwnerAsk::NoPlace: break;
        }
    }
    if (HostRole() && stack->Node == g_showSkillGame)
        for (Peer& p : g.peers)
            if (p.who().conn && p.use.interaction && p.use.skillGame && p.use.used && !p.use.handler.Kept()) return HostUseStandIn(p, self, result);
    if (!HostRole() && g.join.active && g.clientWelcomed && stack->Node == g_endSkillGame && stack->Locals) {
        auto const* p = reinterpret_cast<UBioSkillGame_Handler_eventEndSkillGame_Parms const*>(stack->Locals);
        if (g.clientUse.interaction && g.clientUse.granted) {
            g_ownHack.interaction = g.clientUse.interaction, g_ownHack.type = static_cast<UBioSkillGame_Handler*>(self)->m_nSkillGameType;
            proto::UiDecision d{g.clientUse.interaction, proto::UiKind::SkillGame,
                                {static_cast<uint8_t>(p->bCompleted ? 1 : 0), static_cast<uint8_t>(p->bNoSalvage ? 1 : 0),
                                 static_cast<uint8_t>(p->bGameCanceled ? 1 : 0)}};
            SendMsg(link::ToHost(), d);
            Log("net join: use %u: our skill game ended (completed %u, no salvage %u, canceled %u); sent to the host, whose ending is the one",
                g.clientUse.interaction, d.args[0], d.args[1], d.args[2]);
            if (ABioArtPlaceable* object = g.clientUse.use.object.Get(); object && object->m_oBehavior) {
                auto const& activated = object->m_oBehavior->m_aActivatedReactive;
                for (unsigned i = 0; i < activated.Count(); ++i)
                    if (UBioReactive* r = activated.GetData()[i]; r && r->IsA(UBioReactiveUseArtPlaceable::StaticClass())) {
                        static_cast<UBioReactiveUseArtPlaceable*>(r)->bDone = 1;
                        break;
                    }
            }
            ClientUseReset();
            return true;
        }
        Log("net join: our skill game ended without a use the host replayed: no result anywhere");
        ClientUseReset();
        return true;
    }
    return false;
}

bool Owed(ABioArtPlaceable* object) {
    for (Peer const& p : g.peers)
        if (std::any_of(p.lootOwed.begin(), p.lootOwed.end(), [&](auto const& o) { return o.object.Is(object); })) return true;
    return false;
}

void HostOweLoot(Peer& player, ABioArtPlaceable* object, uint32_t interaction) {
    if (object && HoldsTreasure(object) && !Owed(object)) player.lootOwed.push_back({object, interaction});
}

}

void HostOweHackLoot(ABioArtPlaceable* object, uint32_t interaction, int slot) {
    if (slot < 1 || slot > kSlots) return Log("net host: WARNING a hack's loot owed to slot %d, not a player's: not owed", slot);
    if (object && !Owed(object)) SlotPeer(slot).lootOwed.push_back({object, interaction});
}

namespace {

UBioInventory* InventoryOf(UBioActorBehavior* behavior) {
    UBioActorBehavior_execGetInventory_Parms inventory;
    CallFunction(behavior, L"GetInventory", &inventory, true);
    return inventory.ReturnValue;
}

void HostUseMapLoad(Peer& p) {
    if (!p.use.interaction) return;
    UObject* const handler = p.use.handler.Get();
    Log("net host: client's use %u ends with our world at its map load (its skill game handler %s): cleared before the load's collection",
        p.use.interaction, handler ? "unrooted" : "none");
    HostUseClear(p);
}

void HostLootNewWorld() {
    for (Peer& p : g.peers) {
        if (!p.lootOwed.empty()) Log("net host: WARNING %zu used objects' loot lost: their world ended in the frame of the use", p.lootOwed.size());
        p.lootOwed.clear();
    }
}

}

bool HostLootToPending(UBioInventory* loot, char const* what) {
    ABioWorldInfo* world = World();
    APawn* shepard = Shepard();
    auto* player = shepard && shepard->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(shepard)->m_oBehavior : nullptr;
    UBioInventory* to = player ? InventoryOf(player) : nullptr;
    if (!world || !world->EventNotifier || !world->m_oPendingLoot || !to || !loot) {
        Log("net host: WARNING %s's loot: no way to Shepard's inventory (world %d, notifier %d, pending %d, his inventory %d, the list %d)", what, world != nullptr,
            world && world->EventNotifier, world && world->m_oPendingLoot, to != nullptr, loot != nullptr);
        return false;
    }
    Log("net host: %s: its loot goes to Shepard: %u items pending, credits %d, grenades %d, medi-gel %.0f, omni-gel %.1f", what, loot->m_aItem.Count(),
        loot->m_nResourceCredits, loot->m_nResourceGrenades, loot->m_fResourceMedigel, loot->m_fResourceSalvage);
    UBioInventory_execTickerItems_Parms ticker;
    ticker.notifier = world->EventNotifier;
    CallFunction(loot, L"TickerItems", &ticker, true);
    UBioInventory_execSubsumeResources_Parms resources;
    resources.Other = loot, resources.notifier = world->EventNotifier, resources.bUseTalentAdjustedResources = 1;
    CallFunction(to, L"SubsumeResources", &resources, true);
    UBioInventory_execSubsumeItems_Parms items;
    items.Other = loot;
    CallFunction(world->m_oPendingLoot, L"SubsumeItems", &items, true);
    loot::HostCrateChanged(loot, "its rest moved to the pending loot");
    return true;
}

namespace {

void HostLootFrameEnd() {
    for (Peer& p : g.peers) {
        if (p.lootOwed.empty()) continue;
        auto owed = std::move(p.lootOwed);
        p.lootOwed.clear();
        for (LootOwed const& used : owed) {
            ABioArtPlaceable* object = used.object.Get();
            UBioInventory* loot = object && object->m_oBehavior ? InventoryOf(object->m_oBehavior) : nullptr;
            if (loot && loot->m_aItem.Count() && p.who().conn && loot::HostPartnerOpens(p.slot, object, loot, used.interaction)) continue;
            HostLootToPending(loot, object ? PathOf(object).c_str() : "a used object");
        }
    }
}

Peer* UseOfHandler(UObject* handler) {
    for (Peer& p : g.peers)
        if (p.use.interaction && p.use.handler.Is(handler)) return &p;
    return nullptr;
}

void InteractionOnScriptCall(UObject* self, FFrame* stack) {
    if (HostRole() && stack->Node && (stack->Node == g_tapAction || stack->Node == g_stormOn || stack->Node == g_used || stack->Node == g_onArtPlaceableUsed))
        counters::Add(stack->Node == g_tapAction ? "net host: our use key's tap (TapAction)"
                      : stack->Node == g_stormOn ? "net host: our use key's hold (StormOn)"
                      : stack->Node == g_used    ? "net host: Used (called by TapAction)"
                                                 : "net host: an object's use (OnArtPlaceableUsed)");
    if (!HostRole() && stack->Node && stack->Node == g_stormOn && g.join.active && g.clientWelcomed) ClientNoteUseHold();
    if (stack->Node == g_onArtPlaceableUsed && stack->Locals) {
        AActor* user = *reinterpret_cast<AActor**>(stack->Locals);
        if (!HostRole() && g.join.active && g.clientWelcomed) ClientNoteUse(self, user);
        for (Peer& pl : g.peers) {
            if (!HostRole() || !pl.use.interaction || pl.use.used || !self->IsA(UBioArtPlaceableBehavior::StaticClass())) continue;
            UBioPawnBehavior* const ours = pl.use.use.user.Get();
            if (!pl.use.use.object.Is(static_cast<UBioArtPlaceableBehavior*>(self)->Owner) || !ours || user != ours->Owner) continue;
            pl.use.used = true;
            ABioArtPlaceable* const object = pl.use.use.object.Raw();
            Log("net host: client's use %u: used %s here", pl.use.interaction, PathOf(object).c_str());
            if (!pl.use.skillGame) {
                HostOweLoot(pl, object, pl.use.interaction);
                if (pl.use.isMission)
                    Log("net host: client's use %u: kept open for %s's start in its event's pass", pl.use.interaction, PathOf(pl.use.mission.Get()).c_str());
                else
                    HostUseClear(pl);
            }
            break;
        }
    } else if (stack->Node == g_onSkillGameSucceeded) {
        if (HostRole() && self == g_hostUseEnding && g_hostUseEndingSlot >= 1 && g_hostUseEndingSlot <= kSlots)
            HostOweLoot(SlotPeer(g_hostUseEndingSlot), g_hostUseEnding, g_hostUseEndingInteraction);
        if (HostRole() && self->IsA(ABioArtPlaceable::StaticClass()))
            loot::HostHackSucceeded(static_cast<ABioArtPlaceable*>(self), self == g_hostUseEnding ? g_hostUseEndingInteraction : 0,
                                    self == g_hostUseEnding ? g_hostUseEndingSlot : 0);
    } else if (stack->Node == g_showSkillGame) {
        if (!HostRole() && g.join.active && g.clientUse.interaction && !rec::InReplayedUnit()) g.clientUse.panel = true;
    } else if (stack->Node == g_initSkillGameData && !HostRole() && g_clientHackStandIn.Is(self) && stack->Locals) {
        auto const* p = reinterpret_cast<UBioSkillGame_Handler_eventInitializeSkillGameData_Parms const*>(stack->Locals);
        UObject* step = g_clientHackStep.Get();
        auto const* skill = step && step->IsA(UBioSeqAct_SkillGame::StaticClass()) ? static_cast<UBioSeqAct_SkillGame*>(step) : nullptr;
        Log("net join: the host's hack's stand-in filled by the game's start: type %u, dependent %s, salvage min %d max %d (the step's +0x130 %d, "
            "+0x134 %d), difficulty %u",
            p->nSkillGameType, PathOf(p->oDependent).c_str(), p->nMinSalvage, p->nMaxSalvage, skill ? skill->m_nMinSalvage : -1,
            skill ? skill->m_nMaxSalvage : -1, p->eGameDifficulty);
    } else if (Peer* const pl = HostRole() && stack->Node == g_initSkillGameData && stack->Locals ? UseOfHandler(self) : nullptr) {
        Peer const& u = *pl;
        UObject* pawn = *reinterpret_cast<UObject**>(stack->Locals);
        UObject* dependent = *reinterpret_cast<UObject**>(static_cast<uint8_t*>(stack->Locals) + 8);
        auto const* p = reinterpret_cast<UBioSkillGame_Handler_eventInitializeSkillGameData_Parms const*>(stack->Locals);
        bool const expected = u.use.isMission ? u.use.mission.Is(dependent) : u.use.use.object.Is(dependent);
        Log("net host: use %u: skill game for %s, played by %s, type %u, salvage min %d max %d%s", u.use.interaction, PathOf(dependent).c_str(),
            PathOf(pawn).c_str(), p->nSkillGameType, p->nMinSalvage, p->nMaxSalvage,
            expected ? "" : u.use.isMission ? " (WARNING: not the mission step the client's use leads to)" : " (WARNING: not the object the client used)");
    }
}

bool InteractionInstall() {
    g_onArtPlaceableUsed = UObject::FindObject<UFunction>(L"Function SFXGame.BioArtPlaceableBehavior.OnArtPlaceableUsed");
    g_used = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeDefault.Used");
    g_tapAction = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeDefault.TapAction");
    g_stormOn = UObject::FindObject<UFunction>(L"Function SFXGame.SFXGameModeDefault.StormOn");
    g_clearCurrentGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.ClearCurrentGame");
    g_bioStartMatch = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.BioStartMatch");
    g_showSkillGame = UObject::FindObject<UFunction>(L"Function SFXGame.MassEffectGuiManager.ShowSkillGame");
    g_onSkillGameSucceeded = UObject::FindObject<UFunction>(L"Function SFXGame.BioArtPlaceable.OnSkillGameSucceeded");
    g_endSkillGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioSkillGame_Handler.EndSkillGame");
    g_initSkillGameData = UObject::FindObject<UFunction>(L"Function SFXGame.BioSkillGame_Handler.InitializeSkillGameData");
    g_activeUseArtPlaceable = UObject::FindObject<UClass>(L"Class SFXGame.BioActiveUseArtPlaceable");
    g_skillGameHandlerDefault = UObject::FindObject<UObject>(L"BioSkillGame_Handler SFXGame.Default__BioSkillGame_Handler");
    g_gameOverHandleEvent = UObject::FindObject<UFunction>(L"Function SFXGame.BioSFHandler_GameOver.HandleEvent");
    bool const natives = wrap::Wrap(g_skillStepNatives[0], &MissionNativeWrapper<0>) && wrap::Wrap(g_skillStepNatives[1], &MissionNativeWrapper<1>) &&
                         wrap::Wrap(g_skillStepNatives[2], &MissionNativeWrapper<2>);
    for (wrap::Wrapped const& w : g_skillStepNatives)
        if (wrap::IndexMissed(w)) Log("net: WARNING %s has a native index we didn't swap: its calls from bytecode aren't seen", ToUtf8(w.name).c_str());
    return natives && g_onArtPlaceableUsed && g_used && g_clearCurrentGame && g_bioStartMatch && g_showSkillGame && g_onSkillGameSucceeded && g_endSkillGame && g_initSkillGameData &&
           g_activeUseArtPlaceable && g_skillGameHandlerDefault && g_gameOverHandleEvent;
}

UBioSFPanel* GameOverPanel(UBioSFManager** manager = nullptr) {
    UBioSFPanel* panel = flash::FindPanel("GameOver");
    if (panel && manager && panel->Outer && panel->Outer->IsA(UBioSFManager::StaticClass())) *manager = static_cast<UBioSFManager*>(panel->Outer);
    return panel;
}

void GameOverOnScriptCall(FFrame* stack) {
    if (!g_gameOverHandleEvent || stack->Node != g_gameOverHandleEvent || !stack->Locals) return;
    if (HostRole() || !g.join.active || !g.clientWelcomed) return;
    auto* command = reinterpret_cast<unsigned char*>(stack->Locals);
    if (*command != 3 && *command != 4 && *command != 5) return;
    Log("net join: our mission failure screen's command %u ignored (the host's player loads)", *command);
    *command = 0;
}

void ClientLeaveGameOver() {
    UBioSFManager* manager = nullptr;
    UBioSFPanel* panel = GameOverPanel(&manager);
    if (!panel || !manager) return;
    UBioSFPanel_execSetInputDisabled_Parms off;
    off.bDisabled = 1;
    CallFunction(panel, L"SetInputDisabled", &off, true);
    UMassEffectGuiManager_execHideGameOverGui_Parms hide;
    CallFunction(manager, L"HideGameOverGui", &hide, true);
    Log("net join: left our mission failure screen for the host's save");
}

}

namespace {

std::wstring SaveFolder() {
    wchar_t docs[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, docs))) return {};
    return std::wstring(docs) + L"\\BioWare\\Mass Effect Legendary Edition\\Save\\ME1\\";
}

std::wstring Wide(std::string const& s) {
    return FromUtf8(s);
}

USFXEngine* SaveEngine() {
    static ObjRef<USFXEngine> engine;
    if (USFXEngine* live = engine.Get()) return live;
    UObject* def = EngineFindObject("SFXGame.Default__SFXEngine");
    if (!def) return nullptr;
    USFXEngine_execGetEngine_Parms p;
    CallFunction(def, L"GetEngine", &p, true);
    engine = p.ReturnValue;
    return p.ReturnValue;
}

std::string CharacterId() {
    ABioWorldInfo* world = World();
    UBioSaveGame* game = world ? world->CurrentGame : nullptr;
    return game && game->m_sCharacterID.Length() ? ToUtf8(std::wstring_view(*game->m_sCharacterID, game->m_sCharacterID.Length())) : "";
}

bool FileWriteTime(std::wstring const& path, FILETIME* time) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return *time = {}, false;
    *time = a.ftLastWriteTime;
    return true;
}

std::vector<uint8_t> ReadFileBytes(std::wstring const& path) {
    std::vector<uint8_t> file;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return file;
    DWORD size = GetFileSize(h, nullptr), got = 0;
    file.resize(size);
    if (!ReadFile(h, file.data(), size, &got, nullptr) || got != size) file.clear();
    CloseHandle(h);
    return file;
}

std::wstring FindSaveFile(std::string const& name) {
    std::wstring folder = SaveFolder(), file = Wide(name) + L".pcsav";
    std::string career = CharacterId();
    if (!career.empty() && GetFileAttributesW((folder + Wide(career) + L"\\" + file).c_str()) != INVALID_FILE_ATTRIBUTES)
        return folder + Wide(career) + L"\\" + file;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((folder + L"*").c_str(), &fd);
    std::wstring found;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            std::wstring path = folder + fd.cFileName + L"\\" + file;
            if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) found = path;
        } while (found.empty() && FindNextFileW(find, &fd));
        FindClose(find);
    }
    return found;
}

void HostSendSaveFile(State::Resync const& r, std::vector<uint8_t> const& file) {
    using SR = proto::SaveReason;
    SR const reason = r.retry ? SR::Retry : r.ownLoad ? SR::HostLoad : r.joining ? SR::Join : SR::Resync;
    proto::SaveFile save;
    save.sequence = r.sequence, save.name = r.name, save.file = file;
    std::array<decltype(save.game), 2> tails;
    if (wire::Failure why; !proto::EncodeTail(proto::SaveFileGame{false, reason}, tails[0], why) || !proto::EncodeTail(proto::SaveFileGame{true, reason}, tails[1], why))
        return Log("net host: WARNING resync %u: our save's game fields: field %s: %s: not sent", r.sequence, why.field, wire::FailText(why.cause));
    SendAll(save, [&](link::Conn peer, proto::SaveFile& m) {
        m.orderedBefore = copies::SentTo(peer);
        for (Peer const& p : g.peers)
            if (p.who().conn == peer) m.game = tails[r.asks.Answers(p.slot) ? 1 : 0];
    });
    g.load.noteReason = reason, g.load.noteOwed = true, g.load.noteSequence = r.sequence;
    if (HostRole()) link::Flush(link::Listening());
    for (Peer& p : g.peers)
        if (p.who().conn) p.awaitsLoad = false, p.joining = false;
}

void HostPlayersLoadOurSave() {
    g.load.syncSent = false;
    for (Peer& p : g.peers)
        if (p.who().conn) p.load.settled = false, p.load.syncFrom = 0, p.load.remoteMap.clear(), p.load.remoteWorldKnown = false, p.load.waitLoading = true;
}

void HostResyncStart(char const* why, bool joining, bool ownLoad) {
    if (!HostRole()) return;
    if (g.resync.phase != State::Resync::Phase::None) return Log("net host: resync %u still running (%s)", g.resync.sequence, why);
    g.resync = {};
    g.resync.phase = State::Resync::Phase::WaitAble;
    g.resync.joining = joining;
    g.resync.ownLoad = ownLoad;
    if (!joining) g.resync.asks.Everyone();
    g.resync.sequence = ++g.resyncSequence;
    g.resync.sinceMs = NowMs();
    Log("net host: resync %u (%s): our save for the client, once our game can save", g.resync.sequence, why);
}

}

void OnLoadGame(wchar_t const* file) {
    if (file) g.load.lastLoadName = ToUtf8(std::wstring_view(file));
    bool const retry = std::exchange(g.load.retryNext, false);
    if (!g.running || !HostRole() || link::ConnectedCount(link::Listening()) == 0 || g.join.active || !file) return;
    std::string name = ToUtf8(std::wstring_view(file));
    auto& r = g.resync;
    if (r.hostLoadIssued && !r.hostLoaded && !r.issuedLoad.empty() && name == r.issuedLoad) return;
    std::wstring path = FindSaveFile(name);
    std::vector<uint8_t> data = path.empty() ? std::vector<uint8_t>{} : ReadFileBytes(path);
    if (data.empty()) return Log("net host: our game loads %s; its file not found here: the client follows from a save after the load", name.c_str());
    std::wstring folder = path.substr(0, path.find_last_of(L'\\'));
    std::string career = ToUtf8(std::wstring_view(folder).substr(folder.find_last_of(L'\\') + 1));
    if (career.empty()) return Log("net host: our game loads %s; no career folder: the client follows from a save after the load", name.c_str());
    if (r.phase != State::Resync::Phase::None) Log("net host: resync %u replaced by our game's load of %s", r.sequence, name.c_str());
    r = {};
    r.phase = State::Resync::Phase::Sent;
    r.ownLoad = true;
    r.retry = retry;
    r.sequence = ++g.resyncSequence;
    r.name = career + "_MECoop";
    r.ownName = name;
    r.hostLoadIssued = true, r.hostLoadMs = NowMs(), r.sinceMs = NowMs();
    HostPlayersLoadOurSave();
    HostSendSaveFile(r, data);
    Log("net host: resync %u: our game loads %s (%zu bytes): sent to the client, both load it", r.sequence, name.c_str(), data.size());
}

void OnLoadGameReturn(wchar_t const* file, int result) {
    if (result == 1 && !HostRole() && g.resync.clientPhase == State::Resync::ClientPhase::Loading) {
        g.resync.travelDueAt = g.frameStarts + 1, g.resync.mapLoadsAtReturn = g.load.mapLoads;
        UEngine* engine = GEngine ? *GEngine : nullptr;
        if (g_testNoTravel && engine && engine->IsA(UGameEngine::StaticClass())) {
            FString& url = static_cast<UGameEngine*>(engine)->TravelURL;
            if (url.Length()) const_cast<wchar_t*>(url.Chars())[0] = L'\0';
            g_testNoTravel = false;
            Log("net test: our started load's travel emptied, as a failed Load leaves it");
        }
    }
    if (result == 1) return;
    std::string name = file ? ToUtf8(std::wstring_view(file)) : std::string("?");
    Log("net: our game's load of %s didn't start (result %d)%s", name.c_str(), result, g.load.clearing ? "; its story state's clear ends" : "");
    g.load.clearing = false, g.load.careerStarting = false;
    EndingWorldGoesOn();
    if (!g.running) return;
    if (HostRole() && g.resync.hostLoadIssued && !g.resync.hostLoaded) return HostResyncRelease("our load of our save couldn't start");
    if (!HostRole() && g.join.active && g.clientWelcomed && g.resync.clientPhase == State::Resync::ClientPhase::Loading)
        ClientResyncGiveUp("our load of the host's save couldn't start");
}

char const* CauseText(proto::WorldCause cause) {
    switch (cause) {
        case proto::WorldCause::Resync: return "a resync's save";
        case proto::WorldCause::MapChange: return "a map change";
        case proto::WorldCause::NewCareer: return "a new career";
        default: return "a load the other side doesn't share";
    }
}

void OnMapLoadEntry(FURL const* url) {
    travel::OnMapLoadEntry();
    using C = proto::WorldCause;
    std::string map = url ? ToUtf8(std::wstring_view(url->Map.Chars(), url->Map.Length())) : std::string("?");
    if (g.running && !MenuMap(map) && (HostRole() ? !g.join.active : g.join.active && g.clientWelcomed))
        names::FixOwn(HostRole() ? "the host's first world loads" : "our join's load into the session");
    bool transition = false, fromSave = false;
    for (unsigned i = 0; url && i < url->Op.Count(); ++i) {
        FString const& op = url->Op.GetData()[i];
        std::wstring_view text(op.Chars(), op.Length());
        transition |= text == L"BioTransition", fromSave |= text == L"LoadFromSave";
    }
    bool resync = fromSave && (HostRole() ? g.resync.phase != State::Resync::Phase::None && g.resync.hostLoadIssued && !g.resync.hostLoaded
                                      : g.resync.clientPhase == State::Resync::ClientPhase::Loading);
    C cause = resync                                      ? C::Resync
              : g.load.careerStarting                     ? C::NewCareer
              : !g.load.clearing && transition && !fromSave ? C::MapChange
                                                          : C::Unshared;
    if (cause == C::NewCareer) g.load.careerStarting = false;
    if (cause == C::MapChange && !HostRole() && g.join.active && g.clientWelcomed && !travel::MadeByReplay())
        Log("net join: WARNING our map change isn't one our replay of the host's passes made: a load of our own"), cause = C::Unshared;
    g.load.cause = cause, g.load.causeMap = map;
    g.load.worldSave = fromSave ? g.load.lastLoadName : std::string();
    g.load.causeArea.clear(), g.load.causeStartPoint.clear();
    if (cause == C::MapChange)
        if (ABioWorldInfo* world = World(); world && world->CurrentGame) {
            FString const& area = world->CurrentGame->m_sMapName;
            g.load.causeArea = ToUtf8(std::wstring_view(area.Length() ? *area : L"", area.Length()));
            FString start = world->CurrentGame->m_DesiredStartPoint.ToString();
            g.load.causeStartPoint = ToUtf8(std::wstring_view(*start, start.Length()));
        }
    if (fromSave && g.load.clearing == false) Log("net: WARNING our map load of %s has LoadFromSave, but no ClearCurrentGame ran before it", map.c_str());
    Log("net: our map load's cause: %s (map %s; story state cleared %d, BioTransition %d, LoadFromSave %d; area %s, start point %s)", CauseText(cause),
        map.c_str(), g.load.clearing, transition, fromSave, g.load.causeArea.empty() ? "-" : g.load.causeArea.c_str(),
        g.load.causeStartPoint.empty() ? "-" : g.load.causeStartPoint.c_str());
}

void LevelStatesOwed() {
    g.levelWatch.statesOwed = true;
}

void OnMapLoad(FURL const* url, bool after, bool loaded) {
    g.load.inMapLoad = !after;
    if (!after) ++g.load.mapLoads;
    if (after && loaded && !HostRole() && g.resync.clientPhase == State::Resync::ClientPhase::Loading) g.resync.controllerDueAt = g.frameStarts + 1;
    std::string map = url ? ToUtf8(std::wstring_view(url->Map.Chars(), url->Map.Length())) : std::string("?");
    if (after) loading::Return(loaded);
    else loading::Entry(g.running && !MenuMap(map));
    if (!after) kismet::OnMapLoad(), BumpWorld("a map load: our new Kismet world"), InputShareNewWorld(), g_playerVariableSwaps = 0;
    if (!after)
        for (Peer& p : g.peers) HostUseMapLoad(p);
    bool const ownLoad = !after && !(!HostRole() && g.join.active && g.clientWelcomed);
    if (ownLoad && !HostRole() && g.load.cause == proto::WorldCause::Resync) {
        if (!g_hostWorldKept) Log("net: the host's save loads here after its session (%s): our saves stay blocked", map.c_str());
        g_hostWorldKept = true;
        ClientBlockAutoSave(true);
    } else if (ownLoad && g_hostWorldKept && g.load.cause != proto::WorldCause::MapChange) {
        g_hostWorldKept = false;
        ClientBlockAutoSave(false);
        Log("net: our own load after a session (%s): our saves are ours again", map.c_str());
    }
    if (!after && !HostRole() && g.join.active && g.clientWelcomed) kismet::SuppressEvents(true);
    if (!HostRole() && !after) g.load.meetKnown = false;
    if (!HostRole()) lockstep::OnMapLoad(after, g.load.cause, g.load.cause == proto::WorldCause::Resync ? g.resync.sequence : 0, g.load.causeMap);
    if (after) {
        blockbox::OnMapLoadReturn();
        if (loaded) Log("net: the engine loaded map %s (our world %u)", map.c_str(), g.world.own);
        else Log("net: WARNING the engine's load of map %s failed (our world %u)", map.c_str(), g.world.own);
        if (!loaded) g.load.clearing = false, EndingWorldGoesOn();
        else g.world.endingOneShots.clear();
        if (loaded && HostRole()) {
            g.hostActors.clear(), g.hostIds.clear(), g.hostTableBuilt = false, ladder::HostWorldLoaded();
            if (g.resync.phase == State::Resync::Phase::WaitAble) {
                if (g.load.cause == proto::WorldCause::MapChange) g.resync.asks.LevelChanges(false);
                else for (Peer const& p : g.peers) g.resync.asks.Decided(p.slot);
            }
            for (Peer& p : g.peers) {
                p.offered = 0, p.offerSent = false, p.offerTurnedDown = false;
                if (!p.chosen.empty())
                    Log("net host: player 2's choice of %s at the squad screen goes with our old world", p.chosen.c_str()), p.chosen.clear(), p.chosenBefore.clear();
            }
        }
        if (loaded) g_companionGameOverOwed = false;
        if (loaded && g.running) g.load.newWorld = true, ++g.load.pcGeneration;
        if (loaded) g.pause.ours = g.pause.wasCovered = false;
        if (loaded) check::ForgetIdentities(), steps::NewWorld();
        if (!loaded && !HostRole() && g.join.active && g.clientWelcomed && g.resync.clientPhase == State::Resync::ClientPhase::Loading)
            ClientResyncGiveUp("our load of the host's save failed");
        else if (!loaded && !HostRole() && !g.clientWelcomed && g.resync.clientPhase == State::Resync::ClientPhase::Loading)
            g.resync.clientPhase = State::Resync::ClientPhase::None;
        if (!loaded && HostRole() && g.resync.hostLoadIssued && !g.resync.hostLoaded) HostResyncRelease("our load of our save failed");
        return;
    }
    std::string options;
    for (unsigned i = 0; url && i < url->Op.Count(); ++i) {
        FString const& op = url->Op.GetData()[i];
        options += (options.empty() ? "" : "?") + ToUtf8(std::wstring_view(op.Chars(), op.Length()));
    }
    Log("net: the engine loads map %s (options %s; our world %u)", map.c_str(), options.empty() ? "none" : options.c_str(), g.world.own);
}

namespace {

void EndSessionForHostLoad(char const* why);

void HostLoadFailed(char const* why) {
    if (!HostRole() || g.load.hostLoadFailed) return;
    g.load.hostLoadFailed = true;
    if (!Other().who().conn) {
        loading::Off("we give our load up");
        return Log("net host: WARNING our load can't reach its start point (%s); no partner: ours to load by hand", why);
    }
    if (g.load.worldSave.empty()) return EndSessionForHostLoad(why);
    bool second = false;
    for (Peer& p : g.peers)
        if (p.who().conn) second |= ++p.resyncGiveUps >= 2;
    if (second) return EndSessionForHostLoad(why);
    if (FindSaveFile(g.load.worldSave).empty()) return EndSessionForHostLoad("our retry's save file isn't found");
    Log("net host: WARNING our load can't reach its start point (%s): we load %s once more, the client follows", why, g.load.worldSave.c_str());
    g.load.retryNext = true;
    g.resync.issuedLoad.clear();
    if (!StartLoad(g.load.worldSave, false)) g.load.retryNext = false, EndSessionForHostLoad("our retry's load couldn't be issued");
}

void EndSessionForHostLoad(char const* why) {
    loading::Off("we give our load up");
    Log("net host: WARNING our load can't reach its start point (%s), a second time or with no save to retry: the session ends", why);
    notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::OwnLoadFailedRepeatedly), notice::kEndedMs, text::W(text::Id::PreventLoadingLoop));
    for (Peer& p : g.peers)
        if (p.who().conn) DropPeer(p.who().conn, proto::DisconnectReason::HostLoad, true);
}

}

void EndSessionForRepeat(char const* why, char const* cause, uint64_t place, float since) {
    Log("net join: WARNING the host's save led back into the same divergence, %u times within %.0f s of game time (%s on %s; %s, place %016llx; "
        "%.1f s since this world's load): the session ends",
        ladder::kRepeatLimit, ladder::kRepeatWindowSeconds, why, g.load.map.c_str(), cause, static_cast<unsigned long long>(place), since);
    notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::GamesRepeatDivergence), notice::kEndedMs, text::W(text::Id::PreventResyncLoops));
    if (PlayerRole()) DropPeer(link::ToHost(), proto::DisconnectReason::Repeat, true);
}

namespace {

void EndSessionForResync(char const* why) {
    Log("net: WARNING the resync failed twice in a row (%s): the session ends", why);
    notice::Ended(text::W(text::Id::SessionEnded), text::W(text::Id::ResyncFailedRepeatedly), notice::kEndedMs, text::W(text::Id::PreventResyncLoops));
    if (!HostRole()) {
        if (PlayerRole()) DropPeer(link::ToHost(), proto::DisconnectReason::Resync, true);
        return;
    }
    for (Peer& p : g.peers)
        if (p.who().conn) DropPeer(p.who().conn, proto::DisconnectReason::Resync, true);
}

void ClientResyncGiveUp(char const* why) {
    g.resync.clientPhase = State::Resync::ClientPhase::None;
    if (++Other().resyncGiveUps >= 2) return EndSessionForResync(why);
    Log("net join: WARNING resync %u given up here (%s): a fresh one asked of the host", g.resync.sequence, why);
    SendMsg(link::ToHost(), proto::ResyncRequest{proto::ResyncAsk::GaveUp});
    g.load.startCancel = why;
}

void HostResyncRelease(char const* why, Peer* failed) {
    uint32_t sequence = g.resync.sequence;
    bool joining = g.resync.joining, ownLoad = g.resync.ownLoad;
    ladder::LadderAsks asks = g.resync.asks;
    g.resync = {};
    SendAll(proto::ResyncGivenUp{sequence});
    bool second = false;
    for (Peer& p : g.peers)
        if (p.who().conn && (!failed || failed == &p)) second |= ++p.resyncGiveUps >= 2;
    if (second && failed && PlayersIn() > 1) {
        Log("net host: WARNING resync %u given up twice in a row by player %d (%s): its part of the session ends, the others play on", sequence,
            failed->slot + 1, why);
        HostPlayerLeft(*failed, proto::LeaveReason::Left, true);
        DropPeer(failed->who().conn, proto::DisconnectReason::Resync, true);
        HostPeerGone(failed->who().conn, failed);
        joining = std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& p) { return p.who().conn && p.joining; });
    } else if (second) {
        return EndSessionForResync(why);
    }
    Log("net host: WARNING resync %u given up (%s): a fresh resync", sequence, why);
    HostResyncStart("a fresh one after a give-up", joining, ownLoad);
    if (asks.Any()) asks.Everyone(), g.resync.asks = asks;
}

template <class T>
bool Holds(TArray<T*> const& list, UObject* o) {
    for (unsigned i = 0; i < list.Count(); ++i)
        if (list.GetData()[i] == o) return true;
    return false;
}

bool InRootKismet(USequenceOp* op) {
    auto* root = static_cast<USequence*>(rec::CurrentRoot());
    if (!root) return false;
    UObject* child = op;
    for (USequence* parent = op->ParentSequence; parent; parent = parent->ParentSequence) {
        UObject* held = child;
        if (child->Outer && child->Outer->IsA(USequenceReference::StaticClass()) &&
            static_cast<USequenceReference*>(child->Outer)->oSequenceReference == child)
            held = child->Outer;
        if (!Holds(parent->SequenceObjects, held) && !(parent == root && Holds(root->NestedSequences, held))) return false;
        if (parent == root) return true;
        child = parent;
    }
    return Holds(root->NestedSequences, child);
}

bool StartInFlight(USequenceOp* op) {
    if (!op->IsA(UBioSeqAct_StartConversation::StaticClass())) return false;
    auto* start = static_cast<UBioSeqAct_StartConversation*>(op);
    UBioConversation* c = start->Conv;
    bool asked = start->m_bPlayRequested || (op->InputLinks.Count() > 0 && op->InputLinks.GetData()[0].bHasImpulse);
    return asked && c && !c->m_bKismetInitiated && !c->m_bFailed && !c->m_bInterrupted;
}

USequenceOp* SceneSetupPending(char const** what) {
    USequenceOp* pending = nullptr;
    kismet::ForEachLoadedOp([&](USequenceOp* op) {
        if (!op->bActive) return true;
        char const* kind = StartInFlight(op) ? "a conversation's start in flight"
                           : op->IsA(UBioSeqAct_ActionStation::StaticClass()) && static_cast<UBioSeqAct_ActionStation*>(op)->m_bActionStationComplete
                               ? "an action station's exit"
                           : op->IsA(UBioSeqAct_BlackScreen::StaticClass())              ? "a black screen's fade"
                           : op->IsA(UBioSeqAct_BlockForTextureStreaming::StaticClass()) ? "a wait for texture streaming"
                                                                                          : nullptr;
        if (kind && InRootKismet(op)) *what = kind, pending = op;
        return !pending;
    });
    return pending;
}

constexpr char const* kAnotherSaveRuns = "another save runs";

bool HostSaveGate(SaveGate& s, double now, std::string* reason) {
    reason->clear();
    if (!WorldLive()) return false;
    if (MenuMap(g.load.map)) return false;
    ABioWorldInfo* world = World();
    if (!world) return false;
    ABioWorldInfo_execIsAbleToSave_Parms able;
    CallFunction(world, L"IsAbleToSave", &able, true);
    *reason = able.sReason.Length() ? ToUtf8(std::wstring_view(*able.sReason, able.sReason.Length())) : "?";
    able.sReason.~FString();
    if (able.ReturnValue) {
        if (!PlayerCouldPause()) able.ReturnValue = 0, *reason = "the game's menu gate";
        else if (rec::ConversationEndPending()) able.ReturnValue = 0, *reason = "a conversation's end before its next pass";
        else if (char const* what = nullptr; USequenceOp* setup = SceneSetupPending(&what))
            able.ReturnValue = 0, *reason = std::string(what) + ": " + PathOf(setup);
    }
    uint32_t kismetWorld = 0, pass = 0;
    bool inPass = false;
    bool positioned = rec::Position(&kismetWorld, &pass, &inPass);
    if (able.ReturnValue && positioned && (s.ableWorld != kismetWorld || s.ablePass == 0 || s.ablePass == pass)) {
        if (s.ableWorld != kismetWorld || s.ablePass == 0) s.ableWorld = kismetWorld, s.ablePass = pass, s.ableSinceMs = now;
        *reason = now - s.ableSinceMs >= 2000 ? "our Kismet's next pass" : "";
        return false;
    }
    if (!able.ReturnValue) {
        s.ableWorld = 0, s.ablePass = 0;
        return false;
    }
    if (world->CurrentGame && world->CurrentGame->m_bSavingGame) return *reason = kAnotherSaveRuns, false;
    reason->clear();
    return true;
}

bool HostFirstCheckFirst() {
    return g.resync.phase == State::Resync::Phase::WaitAble && !g.resync.joining && g.resync.asks.Waits();
}

void HostResyncTick(double now) {
    auto& r = g.resync;
    if (r.phase == State::Resync::Phase::None) return;
    if (!HostRole() || link::ConnectedCount(link::Listening()) == 0) return void(g.resync = {});
    if (r.phase == State::Resync::Phase::WaitAble) {
        std::string reason;
        if (HostFirstCheckFirst()) {
            if (r.reasonLogged != "the new area's first check")
                r.reasonLogged = "the new area's first check", Log("net host: resync %u waits for the new area's first check: equal there, it isn't needed", r.sequence);
            return;
        }
        if (!HostSaveGate(r.gate, now, &reason)) {
            if (reason.empty() || reason == r.reasonLogged) return;
            r.reasonLogged = reason;
            if (reason == kAnotherSaveRuns) return Log("net host: resync %u: another save of ours runs; ours after it", r.sequence);
            if (DesignerNoSave())
                return Log("net host: resync %u: our game can't save in this stretch (%s): Player 2 %s when you load a save", r.sequence,
                           reason.c_str(), r.joining ? "joins" : "resyncs");
            return Log("net host: resync %u: our game can't save yet (%s)%s", r.sequence, reason.c_str(),
                       r.joining ? ": Player 2 joins when you can save" : ": Player 2 resyncs when you can save");
        }
        if (g.quickCopy.phase == State::QuickCopy::Phase::Due || g.quickCopy.phase == State::QuickCopy::Phase::Copy) return;
        std::string career = CharacterId();
        if (career.empty()) return HostResyncRelease("no character id");
        r.name = career + "_MECoop";
        r.file = SaveFolder() + Wide(career) + L"\\" + Wide(r.name) + L".pcsav";
        FileWriteTime(r.file, &r.before);
        HostPlayersLoadOurSave();
        loot::BeforeSave(r.joining ? "a join's save" : "a resync's save");
        ConsoleCommand(L"quicksavegame " + Wide(r.name) + L" DevId=-1", nullptr);
        UBioSaveGame* game = World() ? World()->CurrentGame : nullptr;
        if (!game || !game->m_bSavingGame) return HostResyncRelease("our game didn't start the save (its own check said it can't save)");
        r.game = game;
        r.phase = State::Resync::Phase::Saving;
        r.sinceMs = now;
        return Log("net host: resync %u: saving %s (our save runs; waiting for its end)", r.sequence, r.name.c_str());
    }
    if (r.phase == State::Resync::Phase::Saving) {
        UBioSaveGame* game = World() ? World()->CurrentGame : nullptr;
        if (!game || game != r.game.Raw() || !r.game.Get())
            return HostResyncRelease("our save game object went during the save (a load?)");
        if (game->m_bSavingGame) return;
        if (!game->m_bLastSaveSuccess)
            return HostResyncRelease(game->m_AdditionalFreeBytesNeeded > 0 ? "our save failed: too little disk space" : "our save failed");
        FILETIME t;
        if (!FileWriteTime(r.file, &t) || CompareFileTime(&t, &r.before) == 0) return HostResyncRelease("our save finished without its file");
        std::vector<uint8_t> file = ReadFileBytes(r.file);
        if (file.empty()) return HostResyncRelease("our save couldn't be read");
        HostSendSaveFile(r, file);
        g_records.EndWorld(r.sequence, "our save for the client: it loads it");
        Log("net host: resync %u: sent %s (%zu bytes, saved in %.0f ms); waiting for the client's load", r.sequence, r.name.c_str(),
            file.size(), now - r.sinceMs);
        r.phase = State::Resync::Phase::Sent;
        r.sinceMs = now;
        return;
    }
    if (r.phase == State::Resync::Phase::Sent && !r.hostLoadIssued && r.clientLoads) {
        USFXEngine* engine = SaveEngine();
        if (!engine) return;
        bool listed = false;
        for (unsigned i = 0; i < engine->Saves.Count() && !listed; ++i) {
            FString const& f = engine->Saves.GetData()[i].Filename;
            listed = f.Length() && ToUtf8(std::wstring_view(*f, f.Length())) == r.name;
        }
        if (!r.hostLoadMs) r.hostLoadMs = now;
        if (!listed) {
            if (!r.scanned) {
                USFXEngine_execScanSaveData_Parms scan;
                CallFunction(engine, L"ScanSaveData", &scan, true);
                r.scanned = true;
                return;
            }
            return HostResyncRelease("our save isn't in our save list after its rescan");
        }
        r.hostLoadIssued = true, r.hostLoadMs = now;
        std::string const loadName = g_testLoadFail ? r.name + "_NoSuchRecord" : r.name;
        if (g_testLoadFail) g_testLoadFail = false, Log("net test: resync %u's load of ours under %s, a name with no record", r.sequence, loadName.c_str());
        if (!StartLoad(loadName, false)) return HostResyncRelease("our load of our save couldn't be issued");
        r.issuedLoad = loadName;
        Log("net host: resync %u: the client loads %s; we load it too (both start from it)", r.sequence, r.name.c_str());
    }
}

void HostZoneSaveDue(std::string const& map) {
    g.zoneSave = {};
    g.zoneSave.phase = State::ZoneSave::Phase::Due;
    g.zoneSave.map = map;
    Log("net host: the zone autosave on %s is due once both games met here and our game can save", map.c_str());
}

void HostGameAutoSaveStep() {
    if (g.zoneSave.phase != State::ZoneSave::Phase::Due) return;
    Log("net host: the zone autosave on %s isn't needed: the game's own autosave step runs in this world", g.zoneSave.map.c_str());
    g.zoneSave = {};
}

void HostQuickSaveKey() {
    if (!HostRole() || !IsPreRelease(kModVersion)) return;
    using P = State::QuickCopy::Phase;
    auto& q = g.quickCopy;
    if (q.phase != P::None && q.world == g.world.own) return void(q.again = q.phase != P::Quick);
    std::string const career = CharacterId();
    q = {};
    if (career.empty()) return;
    q.world = g.world.own;
    q.quickFile = SaveFolder() + Wide(career) + L"\\" + Wide(career) + L"_QuickSave.pcsav";
    FileWriteTime(q.quickFile, &q.seen);
    q.phase = P::Quick;
}

int NextSaveNumber(std::string const& career) {
    std::wstring const folder = SaveFolder() + Wide(career) + L"\\", prefix = Wide(career) + L"_";
    WIN32_FIND_DATAW found;
    HANDLE const find = FindFirstFileW((folder + prefix + L"*.pcsav").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    int highest = 0;
    do {
        wchar_t* end = nullptr;
        wchar_t const* const digits = found.cFileName + prefix.size();
        long const number = wcstol(digits, &end, 10);
        if (end != digits && !_wcsicmp(end, L".pcsav") && number > highest && number <= 999) highest = static_cast<int>(number);
    } while (FindNextFileW(find, &found));
    bool const whole = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    return whole && highest < 999 ? highest + 1 : 0;
}

void HostQuickCopyTick(double now) {
    using P = State::QuickCopy::Phase;
    auto& q = g.quickCopy;
    if (q.phase == P::None) return;
    if (q.world != g.world.own) {
        if (q.phase != P::Quick) Log("net host: our quick save's numbered copy dropped: another world loaded before it was saved");
        return void(q = {});
    }
    UBioSaveGame* const game = World() ? World()->CurrentGame : nullptr;
    if (!game || game->m_bSavingGame) return;
    if (q.phase == P::Copy) {
        if (game != q.game.Raw() || !q.game.Get()) Log("net host: WARNING our quick save's numbered copy %s: our save game object went during the save", q.name.c_str());
        else if (GetFileAttributesW((SaveFolder() + Wide(CharacterId()) + L"\\" + Wide(q.name) + L".pcsav").c_str()) == INVALID_FILE_ATTRIBUTES)
            Log("net host: our quick save's numbered copy %s wasn't written: another save came in between", q.name.c_str());
        else if (game->m_bLastSaveSuccess) Log("net host: our quick save is kept as %s too", q.name.c_str());
        else Log("net host: WARNING our quick save's numbered copy %s failed (the quick save itself is written)", q.name.c_str());
        if (!q.again) return void(q = {});
        q.again = false, q.phase = P::Quick;
    }
    if (q.phase == P::Quick) {
        FILETIME written;
        if (!FileWriteTime(q.quickFile, &written) || CompareFileTime(&written, &q.seen) == 0) return;
        q.seen = written, q.gate = {}, q.reasonLogged.clear(), q.phase = P::Due;
    }
    if (g.resync.phase != State::Resync::Phase::None && g.resync.phase != State::Resync::Phase::WaitAble) return;
    std::string reason;
    if (!HostSaveGate(q.gate, now, &reason)) {
        if (!reason.empty() && reason != q.reasonLogged) Log("net host: our quick save's numbered copy waits: our game can't save yet (%s)", reason.c_str());
        if (!reason.empty()) q.reasonLogged = reason;
        return;
    }
    std::string const career = CharacterId();
    int const number = NextSaveNumber(career);
    char digits[8];
    snprintf(digits, sizeof digits, "%02d", number);
    q.name = career + "_" + digits;
    std::wstring const file = SaveFolder() + Wide(career) + L"\\" + Wide(q.name) + L".pcsav";
    if (!number || GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES)
        return Log("net host: our quick save isn't kept as a numbered save: career %s has no free number we can tell", career.c_str()), void(q = {});
    loot::BeforeSave("a quick save's numbered copy");
    ConsoleCommand(L"quicksavegame " + Wide(q.name) + L" DevId=-1", nullptr);
    if (!game->m_bSavingGame) return Log("net host: our quick save isn't kept as a numbered save: our game didn't start the save"), void(q = {});
    q.game = game, q.phase = P::Copy;
}

void HostZoneSaveTick(double now) {
    auto& z = g.zoneSave;
    using P = State::ZoneSave::Phase;
    if (z.phase == P::None) return;
    if (!HostRole()) return void(z = {});
    if (z.phase == P::Due) {
        if (!PlayersIn()) {
            Log("net host: the zone autosave on %s dropped: player 2 left before it", z.map.c_str());
            return void(z = {});
        }
        if (AnyUnsettled()) return;
        std::string reason;
        bool open = false;
        ABioWorldInfo* const w = World();
        if (g.resync.phase != State::Resync::Phase::None) reason = "a resync's save comes first";
        else if (w && (w->bPlayersOnly || w->Pauser)) reason = "the world is held: a menu, a box or a pause", z.gate = {};
        else open = HostSaveGate(z.gate, now, &reason);
        if (!open) {
            if (!reason.empty() && reason != z.reasonLogged)
                Log("net host: the zone autosave on %s waits: our game can't save yet (%s)", z.map.c_str(), reason.c_str());
            if (!reason.empty()) z.reasonLogged = reason;
            return;
        }
        UBioSaveGame* game = World() ? World()->CurrentGame : nullptr;
        if (!game) return;
        UObject* profile = SessionProfile();
        int const option = profile ? GetOptionOf(profile, 25) : -1;
        if (option == 0) {
            Log("net host: the zone autosave on %s: the game's autosave switch is off: no autosave, as the game's own", z.map.c_str());
            return void(z = {});
        }
        loot::BeforeSave("the zone autosave");
        UBioSaveGame_execAutoSave_Parms parms;
        parms.bForceSave = 1, parms.bShowSavingGui = 1;
        CallFunction(game, L"AutoSave", &parms, true);
        if (!game->m_bSavingGame) {
            Log("net host: the zone autosave on %s: the game's autosave answered %u and saves nothing (the game's autosave switch %d; its other "
                "test, unread, said no: no autosave, as the game's own)",
                z.map.c_str(), static_cast<unsigned>(parms.ReturnValue), option);
            return void(z = {});
        }
        z.game = game, z.phase = P::Saving, z.sinceMs = now;
        return Log("net host: the zone autosave on %s: the game's autosave runs (its autosave slot of career %s)", z.map.c_str(), CharacterId().c_str());
    }
    UBioSaveGame* game = World() ? World()->CurrentGame : nullptr;
    if (!game || game != z.game.Raw() || !z.game.Get()) {
        Log("net host: WARNING the zone autosave on %s: our save game object went during the save (a load?)", z.map.c_str());
        return void(z = {});
    }
    if (game->m_bSavingGame) return;
    if (game->m_bLastSaveSuccess) Log("net host: the zone autosave on %s written (%.0f ms)", z.map.c_str(), now - z.sinceMs);
    else Log("net host: WARNING the zone autosave on %s failed (%.0f ms; the game's own message says why)", z.map.c_str(), now - z.sinceMs);
    z = {};
}

bool StartLoad(std::string const& name, bool leaveGameOver) {
    APlayerController* pc = LocalPlayerController();
    if (pc && pc->WorldInfo && (g.pause.applied || g.pause.stallApplied) && pc->WorldInfo->Pauser == pc->PlayerReplicationInfo)
        pc->WorldInfo->Pauser = nullptr;
    g.pause.applied = false, g.pause.stallApplied = false;
    if (!ConsoleCommand(L"defer loadgame " + Wide(name) + L" DevId=0", nullptr)) return Log("net: WARNING our load of %s couldn't be issued", name.c_str()), false;
    if (leaveGameOver) ClientLeaveGameOver();
    return true;
}

void HostOnSaveLoading(Peer& p, proto::SaveLoading const& loading) {
    proto::SaveLoading const* m = &loading;
    if (m->sequence != g.resync.sequence || g.resync.phase != State::Resync::Phase::Sent) return;
    p.load.waitLoading = false, g.resync.clientLoads = true;
    p.load.remoteMap.clear(), p.load.remoteWorldKnown = false;
    Log("net host: resync %u: the client loads our save", m->sequence);
    if (session::Admitted() > 1) Log("net host: resync %u: player %d loads our save", m->sequence, p.slot + 1);
}

bool g_hostSavesRescan = false;

[[maybe_unused]] bool const g_saveFolderSet = (host_saves::SetSaveFolder(SaveFolder), true);

void ForgetHostSaves(char const* why) {
    if (host_saves::Forget(why)) g_hostSavesRescan = true;
}

void HostSavesRescanTick() {
    if (!std::exchange(g_hostSavesRescan, false)) return;
    if (USFXEngine* engine = SaveEngine()) {
        USFXEngine_execScanSaveData_Parms scan;
        CallFunction(engine, L"ScanSaveData", &scan, true);
    }
}

void ClientOnSaveFile(proto::SaveFile const& save) {
    proto::SaveFile const* m = &save;
    std::string const& name = m->name;
    g.join.awaitingHostLoad = false;
    if ((g.load.startPending || g.load.startWaiting) && m->sequence != g.load.startResync) g.load.startCancel = "a newer save of the host's came";
    g.resync.sequence = m->sequence;
    if (!host_saves::NameOk(name)) {
        Log("net join: WARNING host's save name %s refused", name.c_str());
        return ClientResyncGiveUp("the host's save name refused");
    }
    proto::SaveFileGame why;
    if (!ReadGameTail(m->game, why, "save", link::ToHost())) return;
    std::string local;
    if (char const* const failed = host_saves::Write(save, &local)) return ClientResyncGiveUp(failed);
    if (USFXEngine* engine = SaveEngine()) {
        USFXEngine_execScanSaveData_Parms scan;
        CallFunction(engine, L"ScanSaveData", &scan, true);
    }
    g.resync.clientPhase = State::Resync::ClientPhase::WaitRecord;
    g.resync.loadName = local, g.resync.sequence = m->sequence, g.resync.sinceMs = NowMs();
    g.resync.loadAnswersLadder = why.ladder;
    g.load.noteReason = why.reason, g.load.noteOwed = true, g.load.noteSequence = m->sequence;
    g.join.awaitingSave = false, g.join.newCareer = false;
    Log("net join: resync %u: the host's save %s (%u bytes) written as %s; rescanning", m->sequence, name.c_str(), static_cast<unsigned>(m->file.size()),
        local.c_str());
}

void ClientResyncTick(double now) {
    auto& r = g.resync;
    if (r.clientPhase == State::Resync::ClientPhase::WaitRecord) {
        USFXEngine* engine = SaveEngine();
        bool listed = false;
        for (unsigned i = 0; engine && i < engine->Saves.Count() && !listed; ++i) {
            FString const& f = engine->Saves.GetData()[i].Filename;
            listed = f.Length() && ToUtf8(std::wstring_view(*f, f.Length())) == r.loadName;
        }
        if (!listed) {
            if (!engine) return;
            return ClientResyncGiveUp("its copy isn't in our save list after its rescan");
        }
        JoinRelease("loading the host's save");
        SendMsg(link::ToHost(), proto::SaveLoading{r.sequence});
        Other().load.settled = false;
        if (!StartLoad(r.loadName, true)) return ClientResyncGiveUp("our load of the host's save couldn't be issued");
        r.clientPhase = State::Resync::ClientPhase::Loading;
        r.sinceMs = now;
        return Log("net join: resync %u: loading %s", r.sequence, r.loadName.c_str());
    }
}

void ClientSaveLoaded() {
    auto& r = g.resync;
    r.clientPhase = State::Resync::ClientPhase::None;
    Other().resyncGiveUps = 0;
    Log("net join: resync %u: the host's save loaded (%.0f ms); syncing", r.sequence, NowMs() - r.sinceMs);
    ladder::SaveLoaded();
}

void ClientNewWorld() {
    g.clientProgression = {};
    placeable::NewWorld();
    ForgetHeldRemovals();
    g.clientActors.clear();
    g_held.clear();
    g_holdLines = 0;
    g.join.world = {};
    brake::NewWorld();
    g.join.heldEquip.clear();
    Other().world.peerKnown = Other().world.pendingKnown = false;
    Other().sync.status = proto::SyncStatus::Checking, Other().sync.mismatch = 0;
    ladder::NewWorld();
    g.gapStarts.clear();
    g_existsNewWorld = !g_existsDiffer.empty();
    g_existsWhere.clear();
    ClientUseReset();
    g_clientMissionHack = {};
}

}

bool LoadWaitWords(std::wstring* heading, std::wstring* line, std::wstring* hint) {
    bool const gameOver = !HostRole() && g.join.active && g.clientWelcomed && GameOverPanel(nullptr);
    if (!LoadWaiting() && !AwaitingHostSave() && !gameOver) return false;
    hint->clear();
    size_t joiners = 0;
    std::wstring const joining = HostRole() ? PeerNames([](Peer const& p) { return p.joining; }, &joiners) : std::wstring();
    std::wstring const joinHeading = joiners > 1 ? text::W(text::Id::PlayersJoining, {joining})
                                                 : text::W(text::Id::PlayerJoining, {joiners ? joining : names::Partner()});
    if (HostRole() && g.resync.phase == State::Resync::Phase::WaitAble && g.resync.joining && DesignerNoSave())
        return *heading = joinHeading, *line = text::W(text::Id::JoinOnLoad), *hint = text::W(text::Id::NoSaveHint), true;
    if (HostRole() && g.resync.phase == State::Resync::Phase::WaitAble && g.resync.joining)
        return *heading = joinHeading, *line = text::W(text::Id::JoinWhenSavePossible), *hint = text::W(text::Id::KeepPlaying), true;
    if (HostRole() && g.resync.joining && (g.resync.phase == State::Resync::Phase::Saving || g.resync.phase == State::Resync::Phase::Sent))
        return *heading = joinHeading, *line = text::W(text::Id::LoadingCurrentGame), true;
    if (!HostRole() && (g.join.awaitingHostLoad || gameOver))
        return *heading = text::W(text::Id::WaitingFor, {names::Host()}), *line = text::W(text::Id::ContinueOnTheirLoad), true;
    if (!HostRole() && g.join.awaitingSave)
        return *heading = text::W(text::Id::WaitingFor, {names::Host()}), *line = text::W(text::Id::YouJoinWhenSavePossible), true;
    if (HostRole()) {
        size_t waited = 0;
        std::wstring const who = PeerNames([](Peer const& p) { return SyncWaitsFor(p) && !p.load.settled; }, &waited);
        return *heading = text::W(text::Id::WaitingFor, {waited ? who : names::Partner()}),
               *line = text::W(waited > 1 ? text::Id::TheirGamesStillLoading : text::Id::TheirGameStillLoading), true;
    }
    return *heading = text::W(text::Id::WaitingFor, {names::Host()}), *line = text::W(text::Id::TheirGameStillLoading), true;
}

void Resync() {
    if (HostRole()) return HostResyncStart("asked here", false);
    if (!g.join.active || !g.clientWelcomed) return Log("net: resync: not connected");
    SendMsg(link::ToHost(), proto::ResyncRequest{});
    g.load.startCancel = "we asked the host for a resync";
    Log("net join: resync asked of the host");
}

unsigned g_viewLogged = 0;

void LogViewChanges() {
    static AActor* last = nullptr;
    static bool pending = false;
    unsigned& logged = g_viewLogged;
    APlayerController* pc = LocalPlayerController();
    ACamera* camera = pc ? pc->PlayerCamera : nullptr;
    if (!camera || logged > 400) return;
    FTPOV const& pov = camera->CameraCache.POV;
    if (pending) {
        pending = false, ++logged;
        Log("net view:   camera now at (%.0f, %.0f, %.0f) pitch %d yaw %d fov %.0f", pov.Location.X, pov.Location.Y, pov.Location.Z,
            pov.Rotation.Pitch, pov.Rotation.Yaw, pov.FOV);
    }
    static bool inScene = false;
    static int sceneFrames = 0;
    bool scene = LocalStoryMode() || LocalConversation();
    if (scene && !inScene) sceneFrames = 1;
    inScene = scene;
    if (sceneFrames > 0) {
        --sceneFrames, ++logged;
        Log("net view: scene frame: camera at (%.0f, %.0f, %.0f) pitch %d yaw %d fov %.0f, looking through %s", pov.Location.X, pov.Location.Y,
            pov.Location.Z, pov.Rotation.Pitch, pov.Rotation.Yaw, pov.FOV, PathOf(camera->ViewTarget.Target).c_str());
        auto* world = static_cast<ABioWorldInfo*>(pc->WorldInfo);
        UBioConversation* conv = world && world->IsA(ABioWorldInfo::StaticClass()) ? world->m_oCurrentConversation : nullptr;
        if (ABioStage* stage = conv ? conv->m_stage : nullptr) {
            char const* cam = stage->m_sCurrentCamera.GetName();
            char const* speaker = stage->m_sSpeakerTag.GetName();
            Log("net view:   stage %s camera %s speaker %s: height adjust %.1f, stage z %.1f, speaker feet z %.1f, eye height %.1f", PathOf(stage).c_str(),
                cam ? cam : "-", speaker ? speaker : "-", stage->m_fHeightAdjust, stage->m_fStageZ, stage->m_fSpeakerFeetZ, stage->m_fSpeakerEyeHeight);
        }
    }
    AActor* target = camera->ViewTarget.Target;
    if (target == last) return;
    last = target, pending = true, ++logged;
    Log("net view: %s %s (controller's view target %s), camera was at (%.0f, %.0f, %.0f)", target && target->Class ? FullName(target->Class).c_str() : "-",
        PathOf(target).c_str(), PathOf(pc->ViewTarget).c_str(), pov.Location.X, pov.Location.Y, pov.Location.Z);
}

namespace {
namespace plothook {
void Frame();
}
}

namespace {

wrap::Wrapped g_destroy{L"Function Engine.Actor.Destroy"};
UFunction* g_corpseCleanupTimer = nullptr;
UFunction* g_placeableCleanupTimer = nullptr;
struct CorpseStats {
    unsigned held = 0, reported = 0, removedBoth = 0, sent = 0, destroyedHere = 0, notFound = 0, logged = 0;
} g_corpseStats;

bool CorpseHost() {
    return HostRole() && link::ConnectedCount(link::Listening()) > 0 && !g.join.active;
}
bool CorpseClient() {
    return !HostRole() && g.join.active && g.clientWelcomed;
}

void HostNoteCorpse(APawn* pawn, uint32_t id) {
    if (pawn) g.corpses[pawn] = {pawn, id};
}

void HostForgetCorpse(APawn* pawn) {
    g.corpses.erase(pawn);
}

bool PawnName(AActor* pawn, uint32_t& id, std::string& ref) {
    id = 0, ref.clear();
    if (HostRole()) {
        auto c = g.corpses.find(pawn);
        id = c != g.corpses.end() && c->second.self.Is(pawn) ? c->second.id : pawn->IsA(APawn::StaticClass()) ? HostIdOf(static_cast<APawn*>(pawn)) : 0;
    } else {
        for (auto const& [cid, a] : g.clientActors)
            if (a.local.Is(pawn) && a.local.Get()) id = cid;
    }
    if (std::string exact = kismet::ActorRef(pawn); kismet::IsExactRef(exact)) ref = std::move(exact);
    return id || !ref.empty();
}

AActor* PawnByName(uint32_t id, std::string const& ref) {
    if (id && HostRole()) {
        for (auto const& [pawn, c] : g.corpses)
            if (c.id == id && c.self.Get()) return pawn;
        for (HostActor const& a : g.hostActors)
            if (APawn* const p = a.id == id ? a.pawn.Get() : nullptr) return p;
    } else if (id) {
        auto it = g.clientActors.find(id);
        if (APawn* const p = it != g.clientActors.end() ? it->second.local.Get() : nullptr) return p;
    }
    AActor* a = ref.empty() ? nullptr : kismet::ResolveActorRef(ref);
    return a && (a->IsA(APawn::StaticClass()) || a->IsA(ABioArtPlaceable::StaticClass())) ? a : nullptr;
}

ActorName NameActor(AActor* a) {
    ActorName n;
    if (!a) return n;
    n.id = HostRole() ? HostIdOf(a) : InHostsTable(a) ? ClientActorId(a) : 0;
    if (!n.id) n.ref = kismet::ActorRef(a);
    return n;
}

std::set<std::string> g_holderMissSaid;
ActorName NameHolder(AActor* a, char const* what) {
    ActorName n = NameActor(a);
    if (n.id || n.ref.empty() || kismet::IsExactRef(n.ref)) return n;
    std::string const cls = kismet::ClassShortName(a);
    counters::Add("net host: WARNING a holder with no exact name (player 2 can't find what it holds)", cls, "%s of %s", what, PathOf(a).c_str());
    if (g_holderMissSaid.insert(cls).second) Log("net host: WARNING %s's holder %s has no exact name (%s): not sent by it", what, PathOf(a).c_str(), n.ref.c_str());
    return {};
}

AActor* HolderNamed(uint32_t id, std::string const& ref) {
    if (!id && !kismet::IsExactRef(ref)) return nullptr;
    return ActorNamed(id, ref);
}

AActor* ActorNamed(uint32_t id, std::string const& ref) {
    if (!id) return ref.empty() ? nullptr : kismet::ResolveActorRef(ref);
    if (!HostRole()) return ClientActorFor(id);
    for (HostActor const& a : g.hostActors)
        if (a.id == id) return a.pawn.Get();
    return nullptr;
}

template <class M>
void SendPawnRef(link::Conn peer, uint32_t id, std::string const& ref) {
    M m;
    m.id = id, m.ref = ref;
    SendMsg(peer, m);
}

void CorpseRetryLater(AActor* actor) {
    AActor_execSetTimer_Parms p{};
    if (actor->IsA(ABioArtPlaceable::StaticClass())) {
        auto* placeable = static_cast<ABioArtPlaceable*>(actor);
        ++placeable->m_nCorpseCleanupAttempts;
        p.InRate = placeable->m_fCorpseCleanupAttemptRetryTime;
        p.inTimerFunc = SFXName("DestroyedCleanupTimer", 0);
    } else {
        auto* pawn = static_cast<ABioPawn*>(actor);
        ++pawn->m_nCorpseCleanupAttempts;
        p.InRate = pawn->m_fCorpseCleanupAttemptRetryTime;
        p.inTimerFunc = SFXName("CorpseCleanupTimer", 0);
    }
    CallFunction(actor, L"SetTimer", &p, true);
}

bool PlayerIn(int slot) {
    return std::any_of(g.peers.begin(), g.peers.end(), [&](Peer const& p) { return p.slot == slot && p.who().conn; });
}

bool CorpseCleanupHeld(AActor* pawn) {
    uint32_t id;
    std::string ref;
    if (!(CorpseHost() || CorpseClient()) || !PawnName(pawn, id, ref)) return false;
    double now = NowMs();
    if (HostRole()) {
        Corpse& c = g.corpses.try_emplace(pawn, Corpse{pawn, id}).first->second;
        if (c.unseen.HostUnseen(now, PlayerIn)) return ++g_corpseStats.removedBoth, false;
    } else {
        SendPawnRef<proto::CorpseUnseen>(link::ToHost(), id, ref);
        ++g_corpseStats.reported;
    }
    CorpseRetryLater(pawn);
    if (g_corpseStats.held++ < 10)
        Log("net: body %s held: our player can't see it, %s", PathOf(pawn).c_str(), HostRole() ? "the client's may" : "the host decides");
    return true;
}

void HostSendDestroyed(AActor* pawn, bool held, UObject* by) {
    HostFlushDamage(pawn);
    uint32_t id;
    std::string ref;
    if (!CorpseHost() || !PawnName(pawn, id, ref)) return;
    proto::ActorDestroyed m;
    m.id = id, m.ref = ref, m.held = held;
    g_records.Stamp(m);
    ++g_corpseStats.sent;
    g.corpses.erase(pawn);
    counters::Add("net host: destroyed, the client's copy goes too:", std::string(pawn->Class ? pawn->Class->Name.GetName() : "?") + (held ? " (held there)" : ""),
                  "%s (id %u)", PathOf(pawn).c_str(), id);
    if (g_corpseStats.logged++ < 20)
        Log("net host: %s destroyed (id %u%s%s): the client's copy goes too%s", PathOf(pawn).c_str(), id, by ? ", by " : "",
            by ? PathOf(by).c_str() : "", held ? " (its own removal held there)" : "");
    if (id) g_combat.gone.insert("id " + std::to_string(id));
    if (!ref.empty()) g_combat.gone.insert(ref);
}

std::vector<mecoop::ObjRef<AActor>> g_scriptRemoved;

mecoop::ObjRef<AActor> g_removingByView;

mecoop::ObjRef<AActor> g_removingHosts;

void ClientOwnRemoval(AActor* actor, UObject* by) {
    if (HostRole() || !ClientInSession() || g.load.inMapLoad || !actor || g_removingHosts.Is(actor)) return;
    bool const pawn = actor->IsA(APawn::StaticClass());
    if (!pawn && !actor->IsA(ABioArtPlaceable::StaticClass())) return;
    if (pawn && (lockstep::InUnit() || lockstep::Applying())) return;
    counters::Add(pawn ? "net join: a pawn removed by our own game (not the host's item)" : "net join: a placeable removed by our own game (not the host's item)",
                  actor->Class ? actor->Class->Name.GetName() : "?", "%s by %s", PathOf(actor).c_str(), by ? PathOf(by).c_str() : "its tick");
    static unsigned lines = 0;
    if (lines++ < 20)
        Log("net join: %s removed by our own game (by %s) at (%.0f, %.0f, %.0f) physics %u: not the host's item", PathOf(actor).c_str(),
            by ? PathOf(by).c_str() : "its tick's life span", actor->Location.X, actor->Location.Y, actor->Location.Z, actor->Physics);
}

void DestroyWrapper(UObject* self, FFrame* stack, void* result) {
    AActor* pawn = self && (self->IsA(APawn::StaticClass()) || self->IsA(ABioArtPlaceable::StaticClass())) ? static_cast<AActor*>(self) : nullptr;
    bool cleanup = pawn && stack &&
                   ((g_corpseCleanupTimer && stack->Node == g_corpseCleanupTimer && pawn->IsA(ABioPawn::StaticClass())) ||
                    (g_placeableCleanupTimer && stack->Node == g_placeableCleanupTimer && pawn->IsA(ABioArtPlaceable::StaticClass())));
    bool hold = cleanup && CorpseCleanupHeld(pawn);
    if (hold) pawn->bNoDelete = 1;
    mecoop::ObjRef<AActor> const outer = g_scriptDestroying;
    g_scriptDestroying = pawn;
    g_destroy.original(self, stack, result);
    g_scriptDestroying = outer;
    if (hold) pawn->bNoDelete = 0;
    if (pawn && !hold && pawn->bDeleteMe && HostRole()) {
        HostSendDestroyed(pawn, cleanup || g_removingByView.Is(pawn), stack ? stack->Node : nullptr);
        if (pawn->IsA(ABioArtPlaceable::StaticClass())) g_scriptRemoved.emplace_back(pawn);
    }
    if (pawn && !hold && pawn->bDeleteMe && !HostRole()) ClientOwnRemoval(pawn, stack ? stack->Node : nullptr);
}

constexpr uintptr_t kObserverActorVtableRva = 0x12935f0;
constexpr size_t kObserverStateSlot = 0x2c0 / 8;
constexpr uintptr_t kObserverStateRva = 0xb48810;
using ObserverStateFn = void (*)(UBioVisualEffectObserverActor* self, UObject* effect, uint32_t state);
ObserverStateFn g_observerState = nullptr;
void** g_observerVtable = nullptr;

struct HeldRemoval {
    mecoop::ObjRef<AActor> actor;
    std::string path;
    double sinceMs = 0;
    uint32_t id = 0;
    std::string ref;
};
std::vector<HeldRemoval> g_heldRemovals;
unsigned g_deathEffectEnds = 0, g_deathEffectHeld = 0, g_deathEffectTaken = 0;

void DeathEffectEndHook(UBioVisualEffectObserverActor* self, UObject* effect, uint32_t state) {
    loaderguard::Frame frame;
    AActor* const actor = self ? self->m_actor : nullptr;
    bool const removes = state == 2 && actor && self->m_isActorDeletedOnEffectDeath && !mecoop::IsPendingKill(actor) && !actor->bPendingDelete &&
                         !actor->bDeleteMe;
    if (!removes) return g_observerState(self, effect, state);
    ++g_deathEffectEnds;
    std::string const path = PathOf(actor);
    std::string const kind = actor->Class ? actor->Class->Name.GetName() : "?";
    float const seconds = World() ? World()->TimeSeconds : 0.0f;
    unsigned const heldBefore = g_deathEffectHeld;
    mecoop::ObjRef<AActor> const outer = g_deathEffectRemoving;
    g_deathEffectRemoving = actor;
    g_observerState(self, effect, state);
    g_deathEffectRemoving = outer;
    bool const removed = actor->bDeleteMe;
    if (g_deathEffectHeld != heldBefore) return;
    if (removed && HostRole() && actor->IsA(ABioArtPlaceable::StaticClass())) HostSendDestroyed(actor, !rec::CurrentUnit());
    counters::Add("bodies: a death effect's end removed its actor:", kind + (removed ? "" : " (refused)"), "%s at %.2f s (%s)", path.c_str(), seconds,
                  HostRole() ? "the host's" : lockstep::InUnit() ? "ours in a unit" : "ours");
    if (g_deathEffectEnds <= 20)
        Log("bodies: %s removed by its death effect's end at %.2f s%s%s", path.c_str(), seconds, removed ? "" : " (refused)",
            HostRole() ? "" : lockstep::InUnit() ? " (ours in our replay of a unit)" : " (ours: not held)");
}

constexpr uintptr_t kDestroyByScriptRva = 0x503f89;
constexpr uintptr_t kDestroyByDeathEffectRva = 0xb488cc;
constexpr uintptr_t kDestroyByLevelSaveRva = 0xb584d6;
mecoop::ObjRef<AActor> g_removingOnPurpose;
unsigned g_gateHeld = 0;

bool ClientAllowDestroy(AActor* actor, uintptr_t callerRva) {
    if (!actor || !CorpseClient() || g.load.inMapLoad || ClientLoading()) return true;
    if (actor->bNoDelete || actor->bStatic || actor->bDeleteMe || actor->bPendingDelete) return true;
    bool const pawn = actor->IsA(APawn::StaticClass());
    if (!pawn && !actor->IsA(ABioArtPlaceable::StaticClass())) return true;
    if (callerRva == kDestroyByLevelSaveRva) return true;
    if (g_removingHosts.Is(actor) || g_removingOnPurpose.Is(actor) || lockstep::InUnit() || lockstep::Applying() || mecoop::IsPendingKill(actor))
        return true;
    if (pawn) {
        auto* const p = static_cast<APawn*>(actor);
        if (InPlayerSquadMembers(p) || p == Shepard() || g.join.world.companion.Is(p)) return true;
    }
    for (HeldRemoval const& h : g_heldRemovals)
        if (h.actor.Is(actor)) {
            if (callerRva == kDestroyByDeathEffectRva) ++g_deathEffectHeld;
            return false;
        }
    uint32_t id;
    std::string ref;
    if (!PawnName(actor, id, ref)) return true;
    std::string const path = PathOf(actor);
    g_heldRemovals.push_back({actor, path, NowMs(), id, ref});
    std::string const kind = actor->Class ? actor->Class->Name.GetName() : "?";
    float const seconds = World() ? World()->TimeSeconds : 0.0f;
    if (callerRva == kDestroyByDeathEffectRva) {
        ++g_deathEffectHeld;
        counters::Add("bodies: our death effect's end held for the host's removal:", kind, "%s at %.2f s (id %u)", path.c_str(), seconds, id);
        if (g_deathEffectHeld <= 20) Log("bodies: %s: our death effect's end would remove it at %.2f s: held for the host's removal (id %u)", path.c_str(), seconds, id);
        return false;
    }
    ++g_gateHeld;
    char const* const by = callerRva == kDestroyByScriptRva ? "a script's Destroy" : "the engine (a life span's end, or another native caller)";
    counters::Add("bodies: our own removal held for the host's:", kind + (pawn ? "" : " (placeable)"), "%s by %s at %.2f s (id %u)", path.c_str(), by,
                  seconds, id);
    if (g_gateHeld <= 20)
        Log("bodies: %s: our own game would remove it (by %s, caller rva 0x%llx) at %.2f s, %s: held for the host's removal (id %u)", path.c_str(), by,
            static_cast<unsigned long long>(callerRva), seconds, pawn && IsDead(static_cast<APawn*>(actor)) ? "dead" : "not dead", id);
    return false;
}

bool DeathEffectInstall() {
    if (g_observerVtable) return true;
    if (!loaderguard::Available()) return false;
    uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto** vtable = reinterpret_cast<void**>(base + kObserverActorVtableRva);
    UClass* cls = UBioVisualEffectObserverActor::StaticClass();
    UObject* def = cls ? cls->ClassDefaultObject : nullptr;
    if (!def || *reinterpret_cast<void***>(def) != vtable || reinterpret_cast<uintptr_t>(vtable[kObserverStateSlot]) != base + kObserverStateRva)
        return Log("net: WARNING BioVisualEffectObserverActor's +0x2c0 isn't the supported build's state slot: a death effect's removal not held"), false;
    DWORD old;
    if (!VirtualProtect(&vtable[kObserverStateSlot], sizeof(void*), PAGE_READWRITE, &old)) return false;
    g_observerState = reinterpret_cast<ObserverStateFn>(vtable[kObserverStateSlot]);
    vtable[kObserverStateSlot] = reinterpret_cast<void*>(&DeathEffectEndHook);
    VirtualProtect(&vtable[kObserverStateSlot], sizeof(void*), old, &old);
    g_observerVtable = vtable;
    return true;
}

void DeathEffectUninstall() {
    if (!g_observerVtable) return;
    DWORD old;
    if (VirtualProtect(&g_observerVtable[kObserverStateSlot], sizeof(void*), PAGE_READWRITE, &old)) {
        g_observerVtable[kObserverStateSlot] = reinterpret_cast<void*>(g_observerState);
        VirtualProtect(&g_observerVtable[kObserverStateSlot], sizeof(void*), old, &old);
    }
    g_observerVtable = nullptr;
}

bool TakeHeldRemoval(AActor* actor) {
    for (auto it = g_heldRemovals.begin(); it != g_heldRemovals.end(); ++it) {
        if (!it->actor.Is(actor)) continue;
        double const waited = NowMs() - it->sinceMs;
        ++g_deathEffectTaken;
        counters::Add("bodies: the host's removal took our held one:", actor->Class ? actor->Class->Name.GetName() : "?", "%s after %.0f ms",
                      it->path.c_str(), waited);
        if (g_deathEffectTaken <= 20) Log("bodies: %s: the host's removal came %.0f ms after our held one", it->path.c_str(), waited);
        g_heldRemovals.erase(it);
        return true;
    }
    return false;
}

uint32_t BodyKey(uint32_t id) {
    return Fnv(kFnvBasis, "#" + std::to_string(id));
}
uint32_t BodyKey(std::string const& ref) {
    return Fnv(kFnvBasis, ref);
}

std::vector<uint32_t> HostBodyKeys() {
    std::vector<uint32_t> keys;
    if (!CorpseHost()) return keys;
    ForEachLevelActor([&](AActor* a) {
        if (!a->IsA(APawn::StaticClass()) || a->bDeleteMe || !IsDead(static_cast<APawn*>(a))) return;
        if (mecoop::IsPendingKill(a) || OutOfWorld(a)) return;
        uint32_t id;
        std::string ref;
        if (!PawnName(a, id, ref)) return;
        if (id) keys.push_back(BodyKey(id));
        if (!ref.empty()) keys.push_back(BodyKey(ref));
    });
    return keys;
}

void ClientCheckHeldRemovals(std::vector<uint32_t> const& hostBodies) {
    if (g_heldRemovals.empty()) return;
    std::unordered_set<uint32_t> const host(hostBodies.begin(), hostBodies.end());
    for (auto it = g_heldRemovals.begin(); it != g_heldRemovals.end();) {
        AActor* const a = it->actor.Get();
        if (a && !a->bDeleteMe && !a->IsA(APawn::StaticClass())) {
            ++it;
            continue;
        }
        if (a && !a->bDeleteMe && mecoop::IsPendingKill(a)) {
            Log("bodies: %s, held for the host's removal, left with its level: no longer held", it->path.c_str());
            it = g_heldRemovals.erase(it);
            continue;
        }
        if (a && !a->bDeleteMe && OutOfWorld(a)) {
            ++it;
            continue;
        }
        if (a && !a->bDeleteMe && !IsDead(static_cast<APawn*>(a))) {
            Log("bodies: %s, held for the host's removal, lives again: no longer held", it->path.c_str());
            it = g_heldRemovals.erase(it);
            continue;
        }
        bool const there = (it->id && host.count(BodyKey(it->id))) || (!it->ref.empty() && host.count(BodyKey(it->ref)));
        if (!a || a->bDeleteMe) {
            Log("bodies: WARNING %s, held for the host's removal, was removed here by another path (the host's %s)", it->path.c_str(),
                there ? "still here: its item will find none" : "gone too, with no item");
            it = g_heldRemovals.erase(it);
            continue;
        }
        if (!there) {
            auto const entry = it->id ? g.clientActors.find(it->id) : g.clientActors.end();
            bool const aliveThere = entry != g.clientActors.end() && !entry->second.markedDead && !entry->second.goneHidden;
            if (aliveThere) {
                Log("net join: WARNING the host's check has no body for %s (id %u, %s), held here for its removal: the host's copy is alive "
                    "(no death item came), ours died alone",
                    it->path.c_str(), it->id, it->ref.empty() ? "no reference" : it->ref.c_str());
                Diverged("a body held for the host's removal whose copy lives on the host");
            } else {
                Log("net join: WARNING the host's check no longer has %s (id %u, %s), held here for its removal: the host removed it with no "
                    "item%s",
                    it->path.c_str(), it->id, it->ref.empty() ? "no reference" : it->ref.c_str(),
                    it->id ? "" : " (or it lives there: no id to tell)");
                Diverged("a body held for the host's removal that the host removed with no item");
            }
            it = g_heldRemovals.erase(it);
            continue;
        }
        ++it;
    }
}

void ForgetHeldRemovals() {
    if (!g_heldRemovals.empty()) Log("bodies: %zu removals of ours held for the host's left with the old world", g_heldRemovals.size());
    g_heldRemovals.clear();
}

}

void HostActorRemoved(AActor* actor) {
    if (!HostRole()) return ClientOwnRemoval(actor, nullptr);
    if (!actor || !actor->IsA(ABioArtPlaceable::StaticClass())) return;
    for (mecoop::ObjRef<AActor> const& r : g_scriptRemoved)
        if (r.Is(actor)) {
            counters::Add("net host: a placeable's script Destroy inside its own tick, sent once:", actor->Class ? actor->Class->Name.GetName() : "?",
                          "%s", PathOf(actor).c_str());
            if (g_corpseStats.logged++ < 20)
                Log("net host: %s removed in its own tick by its script Destroy (sent there): not sent again", PathOf(actor).c_str());
            return;
        }
    HostSendDestroyed(actor, true);
}

namespace {

void HostOnCorpseUnseen(Peer& p, uint32_t id, std::string const& ref) {
    AActor* pawn = PawnByName(id, ref);
    if (!pawn || !(pawn->IsA(ABioPawn::StaticClass()) || pawn->IsA(ABioArtPlaceable::StaticClass()))) return void(++g_corpseStats.notFound);
    Corpse& c = g.corpses.try_emplace(pawn, Corpse{pawn, id}).first->second;
    if (!c.unseen.PlayerUnseen(p.slot, NowMs(), PlayerIn)) return;
    ++g_corpseStats.removedBoth;
    Log("net host: body %s: neither player sees it, removed", PathOf(pawn).c_str());
    alignas(16) unsigned char parms[16] = {};
    mecoop::ObjRef<AActor> const outer = g_removingByView;
    g_removingByView = pawn;
    CallFunction(pawn, L"Destroy", parms, true);
    g_removingByView = outer;
}

void ClientOnActorDestroyed(uint32_t id, std::string const& ref, bool held) {
    AActor* pawn = PawnByName(id, ref);
    if (!pawn && held) {
        AActor* const gone = !ref.empty() ? kismet::ResolveNamedActorRef(ref) : nullptr;
        char const* const how = gone && gone->bDeleteMe ? "removed here before the host's removal" : "not here";
        Log("net join: WARNING the host removed %s (id %u), one our game holds its own for: ours is %s", ref.empty() ? "?" : ref.c_str(), id, how);
        return Diverged(gone && gone->bDeleteMe ? "the host's removal of an actor ours holds for: ours removed before it"
                                                : "the host's removal of an actor ours holds for: ours not here");
    }
    if (!pawn) return void(++g_corpseStats.notFound);
    if (g.join.world.companion.Is(pawn) || pawn == Shepard()) return Log("net join: WARNING the host destroyed our %s; kept", PathOf(pawn).c_str());
    TakeHeldRemoval(pawn);
    alignas(16) unsigned char parms[16] = {};
    mecoop::ObjRef<AActor> const outer = g_removingHosts;
    g_removingHosts = pawn;
    CallFunction(pawn, L"Destroy", parms, true);
    g_removingHosts = outer;
    ++g_corpseStats.destroyedHere;
    counters::Add("net join: destroyed on the host, ours too:", std::string(pawn->Class ? pawn->Class->Name.GetName() : "?") + (pawn->bDeleteMe ? "" : " (refused)"),
                  "%s", PathOf(pawn).c_str());
    if (g_corpseStats.logged++ < 20) Log("net join: %s destroyed on the host: ours too%s", PathOf(pawn).c_str(), pawn->bDeleteMe ? "" : " (refused)");
    if (!pawn->bDeleteMe) Diverged("the host's removal of an actor refused here");
}

void ClientOnActorSpawned(proto::ActorSpawned const& m) {
    if (UObject* known = rec::FindNativeSpawn(m.n)) return void(Log("net join: the host's native spawn %u is %s here already", m.n, PathOf(known).c_str()));
    APawn* const shepard = Shepard();
    UBioPawnBehavior* const behavior = shepard && shepard->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(shepard)->m_oBehavior : nullptr;
    if (!behavior) {
        Log("net join: WARNING the host's native spawn %u (%s): no Shepard here to spawn it with", m.n, m.type.c_str());
        return Diverged("the host's native spawn not made here");
    }
    AActor* owner = nullptr;
    if (m.owner.kind == proto::RefKind::Actor) owner = ClientActorFor(m.owner.id);
    else if (m.owner.kind == proto::RefKind::Level) owner = kismet::ResolveActorRef(m.owner.path);
    if (m.owner.kind != proto::RefKind::None && !owner) {
        Log("net join: WARNING the host's native spawn %u (%s): its owner %s isn't here", m.n, m.type.c_str(),
            m.owner.kind == proto::RefKind::Actor ? ("id " + std::to_string(m.owner.id)).c_str() : m.owner.path.c_str());
        return Diverged("the host's native spawn's owner not here");
    }
    std::wstring const wide(m.type.begin(), m.type.end());
    UBioActorBehavior_execSpawnActorFromType_Parms p;
    new (&p.sActorResource) FString(wide.c_str());
    p.vLocation = {m.location[0], m.location[1], m.location[2]};
    p.rRotation = {m.rotation[0], m.rotation[1], m.rotation[2]};
    p.fLifeSpan = 0, p.oOwner = owner;
    CallFunction(behavior, L"SpawnActorFromType", &p, true);
    p.sActorResource.~FString();
    AActor* const copy = p.ReturnValue;
    if (!copy) {
        Log("net join: WARNING the host's native spawn %u (%s) at (%.0f, %.0f, %.0f) failed here", m.n, m.type.c_str(), m.location[0], m.location[1],
            m.location[2]);
        return Diverged("the host's native spawn failed here");
    }
    rec::AdoptNativeSpawn(copy, m.n);
    FVector const at{m.location[0], m.location[1], m.location[2]};
    bool const placed = PlaceAsOtherHasIt(copy, at);
    if (m.by == proto::NativeSpawner::Beacon) copy->Tag = SFXName("TechBeacon", 0);
    g.join.world.pendingDeathsLevels = 0;
    static unsigned lines = 0;
    counters::Add("net join: the host's native spawn made here:", m.type, "%u: %s in %s", m.n, PathOf(copy).c_str(), PathOf(copy->Outer).c_str());
    if (lines++ < 20)
        Log("net join: the host's native spawn %u (%s) made here: %s in %s%s", m.n, m.type.c_str(), PathOf(copy).c_str(), PathOf(copy->Outer).c_str(),
            placed ? "" : " (its place not taken: left where the spawn put it)");
}

}

namespace {

void CheckAddToParty(USequenceOp* op) {
    if (!HostRole() || !op->IsA(UBioSeqAct_AddToParty::StaticClass())) return;
    APawn* const shepard = Shepard();
    auto check = [&](UObject* o) {
        if (!o || !o->IsA(APawn::StaticClass())) return;
        auto* pawn = static_cast<APawn*>(o);
        AController* c = pawn->Controller;
        if (!c) return;
        if (pawn != shepard && DriverOf(pawn) && pawn == DriverOf(pawn)->remote.pawn.Get() && !c->IsA(ABioAiController::StaticClass()) && !c->IsA(ABioPlayerController::StaticClass())) {
            Log("net host: WARNING AddToParty %s has the client's companion %s as a follower outside a scene: our game skips its squad move "
                "(the client's diverges)",
                PathOf(op).c_str(), PathOf(pawn).c_str());
        }
    };
    for (unsigned l = 0; l < op->VariableLinks.Count(); ++l) {
        FSeqVarLink const& link = op->VariableLinks.GetData()[l];
        if (!link.LinkDesc.Length() || std::wstring_view(*link.LinkDesc) != L"Follower") continue;
        for (unsigned k = 0; k < link.LinkedVariables.Count(); ++k) {
            UObject* var = link.LinkedVariables.GetData()[k];
            if (var && var->IsA(USeqVar_ObjectList::StaticClass())) {
                auto const& list = static_cast<USeqVar_ObjectList*>(var)->ObjList;
                for (unsigned i = 0; i < list.Count(); ++i) check(list.GetData()[i]);
            } else if (var && var->IsA(USeqVar_Object::StaticClass())) {
                check(static_cast<USeqVar_Object*>(var)->ObjValue);
            }
        }
    }
}

EventActor DescribeVarObject(UObject* o) {
    if (o && o->IsA(AActor::StaticClass())) return DescribeEventActor(o);
    EventActor d;
    proto::ObjectRef member;
    if (o && o->IsA(USequenceObject::StaticClass())) {
        char hash[24];
        snprintf(hash, sizeof hash, "%016llx", static_cast<unsigned long long>(rec::PathHashOf(o)));
        d.ref = std::string("kismet:") + hash;
    } else if (o && DescribeMember(o, member)) {
        d.ref = "member:" + std::to_string(member.id) + ":" + member.path;
    } else if (o) {
        NoteContent(o, "a fix's value");
        d.ref = "object:" + PathOf(o);
    }
    return d;
}

}

void HostStepStarts(USequenceOp* op) {
    if (HostRole() && !LocalStoryMode()) CheckAddToParty(op);
}

void HostStepStarted(USequenceOp* op) {
    if (HostRole())
        for (Peer& p : g.peers) HostDoorLockCheck(p, op);
}

bool FollowsHost() {
    return !HostRole() && g.join.active;
}

APawn* StoryPlayer() {
    return Shepard();
}
bool StoryRides() { return false; }

bool LoadingMovieUp() {
    return InLoadingMovie(static_cast<ABioPlayerController*>(LocalPlayerController()));
}

void NoteNamedInNativeSpawn(AActor* actor) {
    NativeSpawnInFlight* const spawn = NativeSpawnOf(actor);
    if (!spawn || spawn->keyed.Kept()) return;
    UBioActorType* const type = ActorTypeOf(actor);
    if (!type) {
        if (g.nativeTypeLines++ < 20)
            Log("net host: WARNING %s named inside its native spawn before its actor type was set: keyed at the return", PathOf(actor).c_str());
        return ladder::HostDiverged("a native spawn named inside its call without its actor type");
    }
    spawn->keyed = actor;
    spawn->n = rec::NoteNativeSpawn(actor);
    spawn->stamped = StampNativeSpawn(actor, spawn->by, spawn->n, type);
    if (g.nativeNamedLines++ < 20)
        Log("net host: %s named inside its native spawn (n %u): keyed and its ActorSpawned stamped there, before the item naming it", PathOf(actor).c_str(),
            spawn->n);
}

bool HostDestroyBegun(AActor* actor) {
    return actor && (actor->bDeleteMe || HostDestroyedNow(actor));
}

void HostSendActorPath(uint64_t hash, std::string const& path) {
    if (!g_records.Stamp(proto::ActorPath{hash, path, {}}, true)) return;
    if (g.actorPathLines++ < 20) Log("net host: %s named once its destroy had begun: its path goes first", path.c_str());
}

uint32_t HostActorId(AActor* actor) {
    uint32_t id = HostIdOf(actor);
    if (DestroyedPawn const* d = id ? nullptr : HostDestroyedNow(actor); d && d->id && d->unit && d->unit == rec::CurrentUnit()) {
        if (g.destroyNameLines++ < 20)
            Log("net host: id %u (%s) named after its Destroyed event dropped it, in the same unit: by that id", d->id, PathOf(actor).c_str());
        return d->id;
    }
    if (!id && HostTableLive() && actor && actor->IsA(APawn::StaticClass())) {
        auto* pawn = static_cast<APawn*>(actor);
        uint64_t maker = 0;
        uint32_t madePass = 0, madeN = 0;
        if (HostWantsLevelPawn(pawn, World())) {
            if (rec::InActorFactoryCall() && !kismet::IsLoadedActor(pawn) && !rec::MadeKeyOf(pawn, &maker, &madePass, &madeN))
                id = HostAddEntry(pawn, proto::ActorKind::LevelActor, 0, "named inside its Kismet spawn").id;
            else ladder::HostDiverged("a record names " + PathOf(pawn) + ", wanted and not in our synced table");
        }
    }
    if (HostActor* a = id ? HostActorById(id) : nullptr) HostEnsureAnnounced(*a);
    return id;
}

void OnKismetSpawn(AActor* actor) {
    if (!actor) return;
    if (!HostRole()) return void(g.join.world.pendingDeathsLevels = 0);
    for (HostActor& a : g.hostActors)
        if (a.pawn.Is(actor) && a.pawn.Get()) {
            uint32_t world = g_records.StreamWorld();
            if (world && a.announcedIn == world) {
                Log("net host: id %u (%s) was announced inside its spawn: again with its key", a.id, a.path.c_str());
                HostAnnounce(a);
            }
            return;
        }
    if (HostTableLive() && actor->IsA(APawn::StaticClass()) && HostWantsLevelPawn(static_cast<APawn*>(actor), World()))
        HostAddEntry(static_cast<APawn*>(actor), proto::ActorKind::LevelActor, 0, "a Kismet spawn");
}

void OnActorHidden(UObject* actor, bool hidden) {
    if (!HostTableLive() || !actor || !actor->IsA(APawn::StaticClass())) return;
    TableWrite writing;
    auto* pawn = static_cast<APawn*>(actor);
    HostActor* const a = HostEntryOf(pawn);
    if (hidden) {
        if (a && a->kind == proto::ActorKind::LevelActor) a->hideOwed = true;
        return;
    }
    if (a) a->hideOwed = false;
    else if (HostWantsLevelPawn(pawn, World())) HostAddEntry(pawn, proto::ActorKind::LevelActor, 0, "shown at its call");
}

bool InHostsTable(AActor* actor) {
    uint32_t id = ClientActorId(actor);
    auto it = id ? g.clientActors.find(id) : g.clientActors.end();
    return it != g.clientActors.end() && !it->second.goneHidden;
}

uint32_t ClientActorId(AActor* actor) {
    if (!actor) return 0;
    for (auto& [id, a] : g.clientActors) {
        APawn* found = a.local.Get();
        if (!found) found = ClientActorFor(id);
        if (found == actor) return id;
    }
    return 0;
}

uint32_t QuietActorId(AActor* actor) {
    if (!actor) return 0;
    if (ClientInSession()) {
        for (auto const& [id, a] : g.clientActors)
            if (a.local.Raw() == actor && a.local.Get()) return id;
        return 0;
    }
    return HostIdOf(actor);
}

std::string PlaceKeyOf(AActor* actor, std::string const& ref) {
    if (actor && ClientInSession())
        for (auto const& [id, a] : g.clientActors)
            if (a.local.Raw() == actor && a.local.Get()) return a.path.empty() ? std::string("the player") : a.path;
    return ref;
}

AActor* ClientSyncedActor(uint32_t id) {
    return ClientActorFor(id);
}

AActor* ClientSyncedNamed(uint32_t id) {
    auto it = g.clientActors.find(id);
    if (it == g.clientActors.end()) return nullptr;
    if (APawn* const destroyed = it->second.destroyedHere.Held()) return destroyed;
    return ClientActorFor(id);
}

std::string ClientLevelActorPath(uint32_t id) {
    auto it = g.clientActors.find(id);
    return it != g.clientActors.end() && it->second.kind == proto::ActorKind::LevelActor ? it->second.path : std::string();
}

bool WorldHereFor(uint8_t world) {
    return Other().world.peerKnown && (world & proto::kWorldGeneration) == Other().world.peer && WorldLive();
}

ABioTriggerStream* CurrentStreamTrigger() {
    return g_currentTrigger ? *g_currentTrigger : nullptr;
}

bool AllowDestroy(UObject* actor, uintptr_t callerRva) {
    return !actor || !actor->IsA(AActor::StaticClass()) || ClientAllowDestroy(static_cast<AActor*>(actor), callerRva);
}

OwnRemovalScope::OwnRemovalScope(AActor* actor) {
    g_removingOnPurpose = actor;
}
OwnRemovalScope::~OwnRemovalScope() {
    g_removingOnPurpose = nullptr;
}

bool ClientInSession() {
    return !HostRole() && g.join.active && g.clientWelcomed;
}

PersonUse OurUseOnPerson(ABioPlayerController* pc, AActor* selection) {
    if (!pc || !pc->Pawn || !selection) return PersonUse::Nothing;
    ABioPlayerSquad_execIsInCombat_Parms fight{};
    if (ABioPlayerSquad* const squad = PlayerSquad()) CallFunction(squad, L"IsInCombat", &fight, true);
    if (fight.ReturnValue || !useprompt::Talks(pc, selection)) return PersonUse::Nothing;
    bool const ours = pc->Pawn == (g.join.world.granted ? g.join.world.companion.Get() : nullptr);
    if (!useprompt::InUseRange(pc, selection)) return ours ? PersonUse::TooFar : PersonUse::Nothing;
    return ours ? PersonUse::Talk : PersonUse::NoCompanion;
}

void HostPageOptions(proto::MenuStart* m) {
    auto const* profile = static_cast<UBioGamerProfile*>(g_profile.Raw());
    if (!profile) return Log("net host: WARNING our profile isn't known: the new career's Options page starts with subtitles and autosave off for the players");
    m->subtitles = profile->m_GameOptions.m_nSubTitles != 0, m->autosave = profile->m_GameOptions.m_nAutoSave != 0;
    Log("net host: %s: subtitles %d, autosave %d", m->kind == proto::MenuKind::NewCareer ? "the new career's Options page starts from ours" : "the career's Options page as chosen",
        m->subtitles, m->autosave);
}

void ClientPageOptions(proto::MenuStart const& m) {
    if (!g_own.captured) return Log("net join: WARNING our own options weren't captured: the new career's Options page starts from ours");
    std::vector<proto::GameOption> changed;
    if (!ClientSetHostOptions({{kSubtitles, m.subtitles}, {kAutosave, m.autosave}}, &changed))
        return Log("net join: WARNING our profile isn't known: the new career's Options page starts from ours");
    Log("net join: the new career's Options page starts from the host's subtitles %d, autosave %d: %s", m.subtitles, m.autosave,
        changed.empty() ? "ours were the same" : OptionsText(changed).c_str());
}

void ClientChosenOptions(proto::MenuStart const& m) {
    if (!ClientInSession()) return;
    if (!g_own.captured) return Log("net join: WARNING our own options weren't captured: the career's chosen subtitles aren't taken");
    g_chosenSubtitles.Choose(m.subtitles);
    if (UObject* profile = SessionProfile(); profile && GetOptionOf(profile, kSubtitles) != m.subtitles) SetOptionOf(profile, kSubtitles, m.subtitles);
    Log("net join: the career starts with the subtitles chosen on its Options page: %d; our own stay as they are", m.subtitles);
}

bool ProfileOption(int option, int* value) {
    UObject* profile = SessionProfile();
    if (!profile) return false;
    *value = GetOptionOf(profile, option);
    return true;
}

bool ImpactEventsAt(bool item, UObject* object, UObject* target) {
    if (ClientInSession()) {
        counters::Add(item ? "net join: a weapon impact's item event not made here (its statuses come as the host's)"
                           : "net join: a weapon impact's behaviour event not made here (its statuses come as the host's)");
        return false;
    }
    if (!HostWithPartner()) return true;
    if (!item) {
        bool const run = g_combat.itemImpact.target == target ? g_combat.itemImpact.run : true;
        if (g_combat.itemImpact.target != target) counters::Add("net host: WARNING a weapon impact's behaviour event without its item's before it: made");
        g_combat.itemImpact = {};
        return run;
    }
    bool run = true;
    if (!TakeNotedHit(target, object) && g_combat.zeroedImpact.target == target && g_combat.zeroedImpact.item == object) {
        run = false;
        counters::Add("net host: a weapon impact's events after our zeroed hit not made (player 2 decides its hits)");
    } else {
        counters::Add("net host: a weapon impact's events made (their statuses go as the host's)");
    }
    g_combat.zeroedImpact = {};
    g_combat.itemImpact = {target, run};
    return run;
}

uint8_t ItemPlaceOn(APawn* pawn, UObject* item) {
    if (!item) return proto::kNoWeaponPlace;
    for (uint8_t i = 0; i < 4; ++i)
        if (ABioWeapon* const w = WeaponAtPlace(pawn, i); w && w->m_oItem == item) return i;
    return proto::kUnknownItemPlace;
}

UObject* ItemAtPlace(APawn* pawn, uint8_t place) {
    ABioWeapon* const w = place < 4 ? WeaponAtPlace(pawn, place) : nullptr;
    return w ? w->m_oItem : nullptr;
}

UBioEquipment* EquipmentOf(APawn* pawn) {
    UBioPawnBehavior* const b = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn)->m_oBehavior : nullptr;
    return b ? b->m_oEquipment : nullptr;
}

void EquipFlush() {
    auto& e = g_combat.equip;
    if (!e.open) return;
    static unsigned lines = 0;
    if ((e.oldPlace != proto::kNoWeaponPlace || e.squad) && lines++ < 30)
        Log("net: a weapon switch's equipment events on %s: quick slot %u (active %d), old item at %u, new at %u; made here %d, sent %d",
            e.path.c_str(), e.slot, e.active, e.oldPlace, e.newPlace, e.run, e.send);
    if (e.send && HostRole()) {
        proto::EquipEvents m{};
        m.id = e.id, m.slot = e.slot, m.active = e.active, m.oldPlace = e.oldPlace, m.newPlace = e.newPlace;
        m.kismetWorld = static_cast<uint8_t>(e.world), m.pass = e.pass;
        if (PartnerTakes<proto::EquipEvents>()) {
            SendAll(m);
            counters::Add("net host: a weapon switch's equipment events carried", "", "id %u at slot %u (active %d), old item at %u, new at %u", m.id, m.slot,
                          m.active, m.oldPlace, m.newPlace);
        } else {
            counters::Add("net host: a weapon switch's equipment events not carried (player 2 has no world of ours yet)");
        }
    } else if (e.send && PlayerRole()) {
        SendMsg(link::ToHost(), proto::EquipAsk{e.id, e.slot, e.active, e.oldPlace, e.newPlace});
        counters::Add("net join: our companion's weapon switch's equipment events asked of the host", "", "slot %u (active %d), old item at %u, new at %u", e.slot,
                      e.active, e.oldPlace, e.newPlace);
    }
    e = {};
}

bool EquipEventsAt(EquipCall call, UObject* self, UObject* target, bool making) {
    auto& e = g_combat.equip;
    if (call == EquipCall::First) {
        EquipFlush();
        APawn* const pawn = target && target->IsA(ABioPawn::StaticClass()) ? static_cast<APawn*>(target) : nullptr;
        UBioEquipment* const equipment = EquipmentOf(pawn);
        e.open = true, e.pawn = pawn, e.slot = equipment ? equipment->m_eQuickSlotCurrent : proto::kNoWeaponPlace;
        e.active = equipment && equipment->m_bIsQuickSlotActive;
        e.path = PathOf(pawn);
        e.squad = pawn && (pawn == OurTakenCompanion() || PlayerSlotOf(pawn));
        if (ClientInSession()) {
            e.run = making;
            e.send = !making && pawn && pawn == OurTakenCompanion() && Other().load.settled;
            if (e.send) e.id = ClientActorId(pawn);
            if (!making) counters::Add("net join: a weapon switch's equipment events not made here (the host's come with its record)", e.path.c_str());
        } else if (!HostWithPartner()) {
            e.run = true;
        } else if (pawn && PlayerSlotOf(pawn) && !making) {
            e.run = false;
            counters::Add("net host: our copy's own equipment events not made (player 2 asks for its switch's)");
        } else {
            e.run = true;
            e.id = HostIdOf(pawn);
            e.send = e.id != 0;
            if (e.send) [&] { bool in = false; return rec::Position(&e.world, &e.pass, &in); }();
        }
        return e.run;
    }
    if (!e.open) {
        counters::Add("net: WARNING a weapon switch's equipment event without its first call: as it came");
        return !ClientInSession();
    }
    if (call == EquipCall::ItemOld) e.oldPlace = ItemPlaceOn(e.pawn, self);
    if (call == EquipCall::ItemNew) e.newPlace = ItemPlaceOn(e.pawn, self);
    return e.run;
}

void EquipFrameEnd() {
    EquipFlush();
}

enum class EquipMade { Made, NoItem, NoInterface };
EquipMade MakeEquipAt(APawn* pawn, UBioEquipment* equipment, uint8_t slot, bool active, uint8_t oldPlace, uint8_t newPlace, bool* movedOn) {
    UObject* const oldItem = ItemAtPlace(pawn, oldPlace);
    UObject* const newItem = ItemAtPlace(pawn, newPlace);
    auto const missing = [](uint8_t place, UObject* item) { return place == proto::kUnknownItemPlace || (place != proto::kNoWeaponPlace && !item); };
    if (slot >= 4 || missing(oldPlace, oldItem) || missing(newPlace, newItem)) return EquipMade::NoItem;
    uint8_t const ownSlot = equipment->m_eQuickSlotCurrent;
    bool const ownActive = equipment->m_bIsQuickSlotActive;
    *movedOn = ownSlot != slot || ownActive != active;
    equipment->m_eQuickSlotCurrent = slot, equipment->m_bIsQuickSlotActive = active;
    bool const made = impact::MakeEquipEvents(pawn, oldItem, newItem);
    equipment->m_eQuickSlotCurrent = ownSlot, equipment->m_bIsQuickSlotActive = ownActive;
    return made ? EquipMade::Made : EquipMade::NoInterface;
}

void ClientOnEquipEvents(proto::EquipEvents const& m) {
    static unsigned lines = 0;
    auto const known = g.clientActors.find(m.id);
    APawn* const pawn = known != g.clientActors.end() && !known->second.markedDead ? ClientActorFor(m.id) : nullptr;
    if (pawn && IsDead(pawn)) return counters::Add("net join: the host's equipment events on a dead pawn not made");
    UBioEquipment* const equipment = EquipmentOf(pawn);
    if (!equipment) {
        if (known != g.clientActors.end() && known->second.markedDead) return counters::Add("net join: the host's equipment events on a dead pawn not made");
        if (lines++ < 10) Log("net join: WARNING the host's equipment events on id %u: no pawn with equipment here, dropped", m.id);
        return counters::Add("net join: WARNING the host's equipment events dropped (no pawn with equipment here)");
    }
    if (g_combat.testNoEquipReplay) return counters::Add("net join: test: the host's equipment events not made (net test noequipreplay)");
    uint8_t const ownSlot = equipment->m_eQuickSlotCurrent;
    bool movedOn = false;
    switch (MakeEquipAt(pawn, equipment, m.slot, m.active, m.oldPlace, m.newPlace, &movedOn)) {
    case EquipMade::Made: break;
    case EquipMade::NoItem:
        if (lines++ < 10)
            Log("net join: WARNING the host's equipment events on %s name a slot or item not here (slot %u, old at %u, new at %u)", PathOf(pawn).c_str(), m.slot,
                m.oldPlace, m.newPlace);
        return Diverged("the host's weapon switch's equipment events name a slot or item not here");
    case EquipMade::NoInterface:
        if (lines++ < 10) Log("net join: WARNING the host's equipment events on %s can't be made here (no item interface)", PathOf(pawn).c_str());
        return Diverged("the host's weapon switch's equipment events can't be made here");
    }
    if (lines < 30)
        ++lines, Log("net join: the host's equipment events made on %s at its slot %u (active %d; ours %u), old item at %u, new at %u", PathOf(pawn).c_str(),
                     m.slot, m.active, ownSlot, m.oldPlace, m.newPlace);
    EquipFlush();
    if (movedOn) counters::Add("net join: the host's equipment events made at a slot or flag not ours (written for the call)", pawn == OurTakenCompanion() ? "ours" : "a puppet's");
    counters::Add("net join: the host's equipment events made", "", "%s at slot %u", PathOf(pawn).c_str(), m.slot);
}

void HostOnEquipAsk(Peer& p, proto::EquipAsk const& m) {
    APawn* const copy = PartnersCompanion(p.slot);
    UBioEquipment* const equipment = EquipmentOf(copy);
    if (!equipment) return counters::Add("net host: player 2's equipment events ask without our copy of its companion: not made");
    if (m.id != PartnersCompanionId(p.slot)) {
        static unsigned lines = 0;
        if (lines++ < 10) Log("net host: WARNING player 2's equipment events ask names id %u, its companion here is id %u: not made", m.id, PartnersCompanionId(p.slot));
        return counters::Add("net host: WARNING player 2's weapon switch's equipment events not made (not its companion's id)");
    }
    bool movedOn = false;
    switch (MakeEquipAt(copy, equipment, m.slot, m.active, m.oldPlace, m.newPlace, &movedOn)) {
    case EquipMade::Made: break;
    case EquipMade::NoItem: {
        static unsigned lines = 0;
        if (lines++ < 10)
            Log("net host: WARNING player 2's equipment events ask names a slot or item our copy lacks (slot %u, old at %u, new at %u): not made", m.slot, m.oldPlace,
                m.newPlace);
        return counters::Add("net host: WARNING player 2's weapon switch's equipment events not made (a slot or item our copy lacks)");
    }
    case EquipMade::NoInterface: return counters::Add("net host: WARNING player 2's weapon switch's equipment events not made (no item interface)");
    }
    EquipFlush();
    counters::Add("net host: player 2's weapon switch's equipment events made", "", "slot %u (active %d), old item at %u, new at %u", m.slot, m.active,
                  m.oldPlace, m.newPlace);
}

void SetTestNoEquipReplay(bool on) {
    if (on == g_combat.testNoEquipReplay) return;
    g_combat.testNoEquipReplay = on;
    Log("net test: the host's carried equipment events %s", on ? "not made here (the red)" : "made here as usual");
}

bool ClientSettled() {
    return ClientInSession() && Other().load.settled;
}

bool HostWithPartner() {
    return HostRole() && link::ConnectedCount(link::Listening()) > 0;
}

bool Hosting(int* free) {
    bool const hosting = g.running && HostRole() && !g.join.active;
    if (free) *free = hosting ? std::max(0, session::Admitted() - PlayersIn()) : 0;
    return hosting;
}

int SessionPlayers() {
    if (HostRole()) return PlayersIn();
    if (!g.clientWelcomed) return 0;
    int n = 1;
    for (RosterEntry const& p : g.join.roster.players) n += p.slot != g.join.slot;
    return n;
}

bool HostPartnerInOurWorld() {
    return HostRole() && PlayersIn() && !PartnerWithoutWorld();
}

UObject* ResolveRef(proto::ObjectRef const& ref) {
    return ResolveRefHere(ref, ref.path);
}

void DescribeActorRef(AActor* actor, proto::ObjectRef& ref) {
    DescribeTarget(actor, ref);
}

bool PartnerDrives(APawn* pawn) {
    if (!HostRole()) return false;
    for (Peer const& p : g.peers)
        if (p.remote.pawn.Is(pawn) && !p.remote.suspended) return true;
    return false;
}
APawn* PartnerDrivenPawn(int slot) {
    Peer& p = SlotPeer(slot);
    return HostRole() && !p.remote.suspended ? p.remote.pawn.Get() : nullptr;
}

template <class M>
bool SendCastEdge(M const& m) {
    if (!HostRole()) return ClientInSession() && SendMsg(link::ToHost(), m) != 0;
    if (!PartnerTakes<M>()) return false;
    return SendAll(m) != 0;
}
bool SendCast(proto::CastStart const& m) { return SendCastEdge(m); }
bool SendCast(proto::CastRelease const& m) { return SendCastEdge(m); }
bool SendCast(proto::CastEnd const& m) { return SendCastEdge(m); }
bool SendCast(proto::ProjectileEnd const& m) { return SendCastEdge(m); }
bool SendCast(proto::CastHit const& m) { return SendCastEdge(m); }
bool SendGrenade(proto::GrenadeStart const& m) { return SendCastEdge(m); }
bool SendGrenade(proto::GrenadeLaunch const& m) { return SendCastEdge(m); }
bool SendGrenade(proto::GrenadeStick const& m) { return SendCastEdge(m); }
bool SendGrenade(proto::GrenadeExplode const& m) { return SendCastEdge(m); }
bool SendGrenade(proto::GrenadeEnd const& m) { return SendCastEdge(m); }
template <class M>
bool SendToKeyOwner(M const& m) {
    int const slot = proto::CastKeySlot(m.key);
    if (!HostRole() || slot < 1 || slot > kSlots) return false;
    Peer& p = SlotPeer(slot);
    return p.who().conn && PartnerTakes<M>() && SendMsg(p.who().conn, m) != 0;
}
template <class M>
bool RelayFromKeyOwner(M const& m) {
    int const slot = proto::CastKeySlot(m.key);
    if (!HostRole() || slot < 1 || slot > kSlots || !PartnerTakes<M>()) return false;
    return SendRelay(m, SlotPeer(slot)) != 0;
}
bool KeyOwnerSends(uint32_t key) {
    int const slot = proto::CastKeySlot(key);
    if (!HostRole() || slot < 1 || slot > kSlots) return false;
    Peer const& p = SlotPeer(slot);
    return DrivenBy(p, p.who().conn);
}
bool SendCastToOwner(proto::CastEnd const& m) { return SendToKeyOwner(m); }
bool SendCastToOwner(proto::ProjectileEnd const& m) { return SendToKeyOwner(m); }
bool RelayCast(proto::CastStart const& m) { return RelayFromKeyOwner(m); }
bool RelayCast(proto::CastRelease const& m) { return RelayFromKeyOwner(m); }
bool RelayCast(proto::CastEnd const& m) { return RelayFromKeyOwner(m); }
bool RelayCast(proto::ProjectileEnd const& m) { return RelayFromKeyOwner(m); }
bool RelayGrenade(proto::GrenadeStart const& m) { return RelayFromKeyOwner(m); }
bool RelayGrenade(proto::GrenadeLaunch const& m) { return RelayFromKeyOwner(m); }
bool RelayGrenade(proto::GrenadeStick const& m) { return RelayFromKeyOwner(m); }
bool RelayGrenade(proto::GrenadeExplode const& m) { return RelayFromKeyOwner(m); }
bool RelayGrenade(proto::GrenadeEnd const& m) { return RelayFromKeyOwner(m); }
bool SendGrenade(proto::GrenadeAnswer const& m) { return SendToKeyOwner(m); }
bool StampCastImpact(proto::CastImpact const& m) {
    return HostRole() && Other().who().conn && g_records.Stamp(m) != 0;
}
bool StampStatus(proto::StatusPut const& m) {
    return HostRole() && Other().who().conn && g_records.Stamp(m) != 0;
}
bool StampKnockdown(proto::Knockdown const& m, std::vector<uint64_t> const& running) {
    if (!HostPartnerInOurWorld()) return false;
    HostFlushDamage(nullptr, false, running);
    return HostRole() && Other().who().conn && g_records.Stamp(m) != 0;
}
bool HitKnockedDown(uint64_t serial) {
    for (Combat::PendingDamage& d : g_combat.pendingDamage)
        if (d.serial == serial) return d.msg.knockedDown = true;
    return false;
}
void DescribeObjectRef(UObject* object, proto::ObjectRef& ref) {
    DescribeRef(object, ref);
}

bool DescribeControllerRef(UObject* controller, proto::ObjectRef& ref) {
    ref = {};
    APawn* const pawn = controller && controller->IsA(AController::StaticClass()) ? static_cast<AController*>(controller)->Pawn : nullptr;
    if (!pawn) return false;
    ActorName const name = NameHolder(pawn, "a controller");
    ref.kind = proto::RefKind::ControllerOf, ref.id = name.id, ref.path = name.ref;
    return true;
}

namespace {
bool DescribeHeldOn(APawn* holder, UObject* o, proto::ObjectRef& ref) {
    proto::RefKind kind = proto::RefKind::ItemOf;
    int place = RefItemPlace(holder, o);
    if (place < 0) kind = proto::RefKind::ModOf, place = RefModPlace(holder, o);
    if (place < 0) return false;
    ActorName const name = NameHolder(holder, "an item");
    if (!name.id && name.ref.empty()) return false;
    ref.kind = kind, ref.id = name.id, ref.path = name.ref, ref.place = static_cast<uint8_t>(place);
    return true;
}
}

bool DescribeItemRef(APawn* holder, UObject* item, proto::ObjectRef& ref) {
    ref = {};
    if (!item || !(item->IsA(UBioItem::StaticClass()))) return false;
    if (DescribeHeldOn(holder, item, ref)) return true;
    if (item->Outer && item->Outer->IsA(UBioActorBehavior::StaticClass())) {
        AActor* const owner = static_cast<UBioActorBehavior*>(item->Outer)->Owner;
        if (owner && owner != holder && owner->IsA(APawn::StaticClass()) && DescribeHeldOn(static_cast<APawn*>(owner), item, ref)) return true;
    }
    ABioPlayerSquad* const squad = PlayerSquad();
    for (unsigned i = 0; squad && i < squad->Members.Count(); ++i) {
        APawn* const p = squad->Members.GetData()[i].SquadMember;
        if (p && p != holder && DescribeHeldOn(p, item, ref)) return true;
    }
    ref = {};
    return false;
}

namespace {
void SquadCallEnd(char const* why);
}

void HandOverForSeat() {
    if (!ClientInSession()) return;
    SquadCallEnd("the seat's handover");
    PlayerSwapEnd("the seat's handover");
    HandOverForGameCall();
}

bool ClientLoading() {
    return !HostRole() && g.resync.clientPhase != State::Resync::ClientPhase::None;
}

bool OurWorldLive() {
    return WorldLive() || g.world.syncing;
}

bool ClientAtStartPoint() {
    return g.load.ready && !g.load.startPending;
}

void OnPaired(uint8_t hostWorld) {
    if (HostRole()) return;
    g.load.meetWorld = hostWorld, g.load.meetKnown = true;
    if (!g.load.inMapLoad && !g.load.newWorld && (ClientAtStartPoint() || g.load.startWaiting) && g.clientWelcomed) SendMapReady(link::ToHost());
}

void HostPassStarts() {
    if (HostRole()) HostFlushDamage();
}

void ApplyEffect(Effect const& effect) {
    std::visit(
        [&](auto const& m) {
            using M = std::decay_t<decltype(m)>;
            if constexpr (std::is_same_v<M, proto::ActorAnnounce>) ClientOnAnnounce(m);
            else if constexpr (std::is_same_v<M, proto::ActorGone>) ClientActorGone(m.id, m.reason, m.deadRef);
            else if constexpr (std::is_same_v<M, proto::ForcedMove>) ClientOnForcedMove(m);
            else if constexpr (std::is_same_v<M, proto::SpectateState>) ClientOnSpectateState(m);
            else if constexpr (std::is_same_v<M, proto::ActorDead>) ClientActorDead(m.path);
            else if constexpr (std::is_same_v<M, proto::ConvStart>) ClientOnConvStart(m);
            else if constexpr (std::is_same_v<M, proto::SyncDone>) ClientOnSyncDone(m, effect.world);
            else if constexpr (std::is_same_v<M, proto::ActorDestroyed>) ClientOnActorDestroyed(m.id, m.ref, m.held);
            else if constexpr (std::is_same_v<M, proto::ActorRevived>) ClientOnRevived(m.id);
            else if constexpr (std::is_same_v<M, proto::GameOver>) ClientOnGameOver(m.gameOverString);
            else if constexpr (std::is_same_v<M, proto::StateCheck>) check::OnCheck(m);
            else if constexpr (std::is_same_v<M, proto::ScriptDetail>) check::OnDetail(m);
            else if constexpr (std::is_same_v<M, proto::ScriptFix>) check::OnFix(m);
            else if constexpr (std::is_same_v<M, proto::PlotState>) ClientOnPlotState(m);
            else if constexpr (std::is_same_v<M, proto::PlaceableState>) placeable::ApplyHost(m);
            else if constexpr (std::is_same_v<M, proto::GameOptions>) ClientOnGameOptions(m);
            else if constexpr (std::is_same_v<M, proto::CompanionReleased>) {
                if (m.slot == OwnSlot() && g.join.world.granted && m.id == g.join.world.controlledId) g.join.world.hostLetGo = true;
                g.join.world.refused.erase(m.id);
                Log("net join: the host released id %u at gap %u (%s)", m.id, m.at.gap, m.slot == OwnSlot() ? "ours" : "the other player's");
            }
            else if constexpr (std::is_same_v<M, proto::Progression>) ClientOnProgression(m);
            else if constexpr (std::is_same_v<M, proto::ControlOffer>) ClientOnControlOffer(m);
            else if constexpr (std::is_same_v<M, proto::ActorSpawned>) ClientOnActorSpawned(m);
            else if constexpr (std::is_same_v<M, proto::ActorPath>) lockstep::NoteHostPath(m.at.kismetWorld, m.hash, m.path);
            else if constexpr (std::is_same_v<M, proto::CastImpact>) casts::ApplyImpact(m);
            else if constexpr (std::is_same_v<M, proto::StatusPut>) statuses::Apply(m);
            else if constexpr (std::is_same_v<M, proto::Knockdown>) knockrecord::Apply(m);
            else if constexpr (std::is_same_v<M, proto::Damage>) ClientOnDamage(m);
        },
        effect.message);
}

bool HostPlaceableState(proto::PlaceableState const& m) {
    return HostRole() && g_records.Stamp(m) != 0;
}

void ApplyHostTrigger(ABioTriggerStream* trigger, int32_t hostState) {
    if (!g_currentTrigger) return;
    if (!trigger) {
        if (*g_currentTrigger) Log("net join: streaming trigger none (was %s), as the host's", PathOf(*g_currentTrigger).c_str());
        *g_currentTrigger = nullptr;
        return;
    }
    if (*g_currentTrigger == trigger && trigger->m_StoredStateIndex == hostState) return;
    *g_currentTrigger = nullptr;
    g_applyingHostTrigger = true;
    trigger->DoTouch();
    g_applyingHostTrigger = false;
    if (trigger->m_StoredStateIndex == hostState) return Log("net join: streaming trigger %s (state %d), as the host's", PathOf(trigger).c_str(), hostState);
    Log("net join: WARNING streaming trigger %s: state %d here, the host's %d", PathOf(trigger).c_str(), trigger->m_StoredStateIndex, hostState);
    Diverged("our streaming trigger's state otherwise than the host's");
}

namespace {

struct PlayerSwap {
    APlayerController* pc = nullptr;
    APawn* real = nullptr;
    APawn* shepard = nullptr;
    AController* form = nullptr;
    int depth = 0;
    bool active = false;
    bool tickOffBefore = false;
    unsigned swaps = 0, endedEarly = 0, changed = 0, logged = 0, resumed = 0, noForm = 0, notOurs = 0;
    std::unordered_set<std::string> watched, formWatched;
} g_playerSwap;

bool OurControllerOnOurCompanion(APlayerController const* pc) {
    if (HostRole() || !g.join.active || !g.clientWelcomed || !g.join.world.granted || !pc) return false;
    APawn* const companion = g.join.world.companion.Get();
    APawn* const shepard = Shepard();
    return companion && shepard && !shepard->bDeleteMe && shepard != companion && pc->Pawn == companion;
}

struct {
    UObject* pawn = nullptr;
    double session = 0;
    uint8_t world = 0;
} g_portArmsAnswered;

}

UObject* PortArmsLeader(UObject* pawn, UObject* leader) {
    if (HostRole() || !g.join.active || !pawn || pawn == leader) return leader;
    APlayerController* pc = LocalPlayerController();
    if (!pc || pawn != pc->Pawn || !OurControllerOnOurCompanion(pc)) {
        if (pawn == g_portArmsAnswered.pawn) g_portArmsAnswered.pawn = nullptr;
        return leader;
    }
    if (g_portArmsAnswered.pawn != pawn || g_portArmsAnswered.session != g.startMs || g_portArmsAnswered.world != g.world.own) {
        g_portArmsAnswered = {pawn, g.startMs, g.world.own};
        Log("net join: port arms: %s's leader rule answered with itself (the game's leader %s)", PathOf(pawn).c_str(),
            leader ? PathOf(leader).c_str() : "None");
    }
    return pawn;
}

namespace {

struct {
    ObjRef<APawn> pawn;
    bool pending = false;
    unsigned taken = 0, lines = 0;
} g_stasis;

void StasisNoted(APawn* companion) {
    g_stasis.pawn = companion;
    g_stasis.pending = true;
}

void ClientStasisTick() {
    if (!g_stasis.pending || HostRole()) return;
    g_stasis.pending = false;
    APawn* const p = g_stasis.pawn.Get();
    APlayerController* const pc = LocalPlayerController();
    if (!p || p->bDeleteMe || !p->bTickIsDisabled || !OurControllerOnOurCompanion(pc)) return;
    unsigned char const before = p->Physics, kept = p->PreStasisPhysicsState;
    alignas(16) unsigned char parms[32] = {};
    reinterpret_cast<AActor_execSetTickIsDisabled_Parms*>(parms)->bInDisabled = 0;
    CallSimple(p, L"SetTickIsDisabled", parms);
    bool const lay = kept == proto::kPhysicsRigidBody || kept == proto::kPhysicsSoftBody;
    if (lay) EndKnockdown(p, "our companion", g.join.world.controlledId, "out of the game's streaming stasis");
    if (before == 0 && kept != 0) {
        alignas(16) unsigned char phys[32] = {};
        reinterpret_cast<AActor_execSetPhysics_Parms*>(phys)->newPhysics = lay ? 2 : kept;
        CallSimple(p, L"SetPhysics", phys);
    }
    ++g_stasis.taken;
    if (g_stasis.lines++ < 20)
        Log("net join: our companion was put into the game's streaming stasis inside our Kismet's unit (its form controller isn't the player's): "
            "taken out (its tick on again%s; physics %u, before the stasis %u)", before == 0 && kept != 0 ? ", its physics back" : "",
            static_cast<unsigned>(p->Physics), static_cast<unsigned>(kept));
}

void PlayerSwapBegin() {
    if (HostRole() || !g.join.active || !g.clientWelcomed || !g.join.world.granted) return;
    APlayerController* pc = LocalPlayerController();
    APawn* companion = g.join.world.companion.Get();
    APawn* shepard = Shepard();
    if (!pc || !shepard || shepard->bDeleteMe) return;
    bool const none = !pc->Pawn;
    if (!none && !OurControllerOnOurCompanion(pc)) return;
    if (!none && companion->Controller != pc) {
        if (g_playerSwap.notOurs++ < 5)
            Log("net join: WARNING our controller has our companion, whose controller is %s: our Kismet sees our companion as the player's",
                FullName(companion->Controller).c_str());
        Diverged("our companion's controller isn't ours in our Kismet's unit");
        return;
    }
    AController* const form = none ? nullptr : g.join.world.form.Get();
    if (!none && (!form || form->Pawn)) {
        if (g_playerSwap.noForm++ < 5)
            Log("net join: WARNING our companion has no free form controller for our Kismet's unit (%s): our Kismet would take it for the player's",
                form ? "it has a pawn" : "none");
        Diverged("our companion without its form controller in our Kismet's unit");
        return;
    }
    g_playerSwap.pc = pc, g_playerSwap.real = none ? nullptr : companion, g_playerSwap.shepard = shepard, g_playerSwap.form = form;
    g_playerSwap.tickOffBefore = !none && companion->bTickIsDisabled;
    pc->Pawn = shepard;
    if (form) companion->Controller = form, form->Pawn = companion;
    g_playerSwap.active = true;
    ++g_playerSwap.swaps;
}

void PlayerSwapEnd(char const* why) {
    if (!g_playerSwap.active) return;
    APlayerController* pc = g_playerSwap.pc;
    g_playerSwap.active = false;
    APawn* const real = g_playerSwap.real;
    AController* const form = g_playerSwap.form;
    bool const gone = real && real->bDeleteMe;
    bool const back = real && !gone && real->Controller == form;
    if (back) real->Controller = pc;
    else if (real && !gone)
        ++g_playerSwap.changed, Log("net join: WARNING our companion's controller became %s while it showed its form: our controller gets no pawn back",
                                    FullName(real->Controller).c_str());
    if (form && !form->bDeleteMe && form->Pawn == real) form->Pawn = nullptr;
    if (pc->Pawn != g_playerSwap.shepard) {
        ++g_playerSwap.changed;
        Log("net join: WARNING our controller's pawn became %s while our Kismet saw Shepard: kept", PathOf(pc->Pawn).c_str());
        return;
    }
    pc->Pawn = back ? real : nullptr;
    if (back && !g_playerSwap.tickOffBefore && real->bTickIsDisabled) StasisNoted(real);
    if (gone) Log("net join: our companion was destroyed inside our Kismet's unit: our controller has no pawn");
    if (back && why && g_playerSwap.endedEarly++ < 20) Log("net join: our controller's pawn is our companion again for %s (our Kismet saw Shepard)", why);
}

void PlayerSwapScriptCall(UObject* self, FFrame* stack) {
    if (!g_playerSwap.active || !stack->Node) return;
    char const* n = stack->Node->Name.GetName();
    std::string name = n ? n : "?";
    if (g_playerSwap.form && self == g_playerSwap.form) {
        char const* caller = stack->PreviousFrame && stack->PreviousFrame->Node ? stack->PreviousFrame->Node->Name.GetName() : nullptr;
        bool const always = name == "Possess" || name == "UnPossess" || name == "PawnDied";
        if (always || (g_playerSwap.formWatched.size() < 40 && g_playerSwap.formWatched.insert(name).second))
            Log("net join: watch: our companion's form controller's %s called in our Kismet's unit (from %s)", name.c_str(), caller ? caller : "native code");
        return;
    }
    if (self != g_playerSwap.pc) return;
    if (name == "Possess" || name == "UnPossess") return PlayerSwapEnd(("its " + name).c_str());
    if (g_playerSwap.watched.size() < 40 && g_playerSwap.watched.insert(name).second) {
        char const* caller = stack->PreviousFrame && stack->PreviousFrame->Node ? stack->PreviousFrame->Node->Name.GetName() : nullptr;
        Log("net join: watch: our controller's %s called while our Kismet sees Shepard (from %s)", name.c_str(), caller ? caller : "native code");
    }
}

struct SquadCall {
    struct Held {
        APawn* member;
        AController* real;
        ABioAiController* ai;
        APawn* aiPawn;
        ABioPawn* aiMyBP;
        UBioPawnBehavior* aiMyBPBehavior;
        ABioPawn* myBP;
        UBioPawnBehavior* myBPBehavior;
    };
    int depth = 0;
    bool active = false;
    bool logThis = false;
    char const* when = "";
    ObjRef<UBioConversation> conversation;
    std::vector<Held> held;
    APlayerController* pc = nullptr;
    bool pair = false;
    APawn* pcPawn = nullptr;
    APawn* leader = nullptr;
    AController* leaderController = nullptr;
    unsigned calls = 0, members = 0, endedEarly = 0, changed = 0, noAi = 0, foreign = 0, nested = 0, logged = 0;
    unsigned handedOver = 0;
    unsigned orphaned = 0;
    std::unordered_set<std::string> watched;
} g_squadCall;

bool SquadCallActive() {
    return g_squadCall.active;
}

struct {
    int depth = 0;
    bool began = false;
    unsigned reached[4] = {}, underHold[4] = {}, begun[4] = {};
} g_squadLoop;

bool SquadCallOurs(APawn* member, APlayerController* pc) {
    if (member->Controller && member->Controller == pc) return true;
    if (member == OurTakenCompanion()) return true;
    if (Peer const* d = DriverOf(member); d && d->remote.pawn.Get()) return true;
    for (auto const& [id, a] : g.clientActors)
        if (a.puppet && a.local.Is(member)) return true;
    return IsPassiveController(member->Controller);
}

void SquadCallBegin(char const* when, UObject* conversation, bool noControllerSkipped) {
    SquadCall& s = g_squadCall;
    if (s.active) return;
    ABioPlayerSquad* squad = PlayerSquad();
    APlayerController* pc = LocalPlayerController();
    ABioWorldInfo* world = World();
    if (!squad || !pc || !world) return;
    APawn* leader = squad->m_playerPawn;
    APawn* pcOwn = g_playerSwap.active && g_playerSwap.pc == pc ? g_playerSwap.real : pc->Pawn;
    std::vector<APawn*> need;
    bool pcOnMember = false;
    auto& members = squad->Members;
    for (unsigned m = 1; m < members.Count(); ++m) {
        APawn* member = members.GetData()[m].SquadMember;
        if (!member || member->bDeleteMe || member == leader) continue;
        if (member->IsA(AVehicle::StaticClass())) continue;
        AController* const possessor =
            g_playerSwap.active && g_playerSwap.pc == pc && member == g_playerSwap.real && member->Controller == g_playerSwap.form ? pc : member->Controller;
        if (member == pcOwn && possessor == pc) pcOnMember = true;
        if (member->Controller && member->Controller->IsA(ABioAiController::StaticClass())) continue;
        if (!SquadCallOurs(member, pc)) {
            if (noControllerSkipped && !member->Controller) continue;
            if (s.foreign++ < 5)
                Log("net: WARNING squad member %s has no Bio AI for the game's squad call, and its controller %s isn't ours: left as it is",
                    PathOf(member).c_str(), FullName(member->Controller).c_str());
            continue;
        }
        need.push_back(member);
    }
    bool pair = pcOnMember && leader && !leader->bDeleteMe;
    if (need.empty() && !pair) return;
    std::vector<AController*> own;
    for (auto const& [id, a] : g.clientActors)
        if (AController* const ai = a.ai.Get()) own.push_back(ai);
    std::vector<ABioAiController*> taken;
    auto isFree = [&](AController* c) {
        return c && !c->bDeleteMe && c->IsA(ABioAiController::StaticClass()) && !c->Pawn &&
               std::find(taken.begin(), taken.end(), c) == taken.end();
    };
    std::vector<ABioAiController*> ais(need.size(), nullptr);
    for (size_t i = 0; i < need.size(); ++i) {
        for (auto const& [id, a] : g.clientActors) {
            AController* const ai = a.ai.Get();
            if (!a.local.Is(need[i]) || !isFree(ai)) continue;
            ais[i] = static_cast<ABioAiController*>(ai);
            taken.push_back(ais[i]);
            break;
        }
    }
    for (size_t i = 0; i < need.size(); ++i) {
        for (AController* c = world->ControllerList; c && !ais[i]; c = c->NextController) {
            if (!c->IsA(ABioAI_Henchman::StaticClass()) || !isFree(c) || std::find(own.begin(), own.end(), c) != own.end()) continue;
            ais[i] = static_cast<ABioAiController*>(c);
            taken.push_back(ais[i]);
        }
    }
    s.held.clear();
    s.when = when;
    auto* conv = conversation && conversation->IsA(UBioConversation::StaticClass()) ? static_cast<UBioConversation*>(conversation) : nullptr;
    s.conversation = conv;
    s.logThis = s.logged < 20;
    bool log = s.logThis;
    for (size_t i = 0; i < need.size(); ++i) {
        APawn* member = need[i];
        ABioAiController* ai = ais[i];
        if (!member->Controller && member == OurTakenCompanion() && s.orphaned++ < 5)
            Log("net: WARNING our companion %s has no controller for the game's squad call (%s): held by fields", PathOf(member).c_str(), when);
        if (!ai) {
            ++s.noAi;
            Log("net: WARNING squad member %s has no free Bio AI for the game's squad call (its controller %s)", PathOf(member).c_str(),
                FullName(member->Controller).c_str());
            continue;
        }
        ABioPawn* bp = member->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(member) : nullptr;
        UBioPawnBehavior* behavior = bp && bp->oBioComponent && bp->oBioComponent->IsA(UBioPawnBehavior::StaticClass())
                                         ? static_cast<UBioPawnBehavior*>(bp->oBioComponent) : nullptr;
        s.held.push_back({member, member->Controller, ai, ai->Pawn, ai->MyBP, ai->MyBPBehavior, bp, behavior});
        if (log)
            Log("net: squad call (%s, depth %d): %s held by %s for the game's squad loop, fields only (its controller %s)", when, s.depth,
                PathOf(member).c_str(), FullName(ai).c_str(), FullName(member->Controller).c_str());
        member->Controller = ai;
        ai->Pawn = member;
        ai->MyBP = bp;
        ai->MyBPBehavior = behavior;
        ++s.members;
    }
    s.pc = pc;
    s.pair = pair;
    if (pair) {
        s.pcPawn = pc->Pawn, s.leader = leader, s.leaderController = leader->Controller;
        if (log)
            Log("net: squad call (%s, depth %d): our controller's pawn is Shepard for it, fields only (it possesses %s)", when, s.depth,
                PathOf(pcOwn).c_str());
        pc->Pawn = leader;
        leader->Controller = pc;
    }
    s.active = !s.held.empty() || pair;
    if (!s.active) return;
    ++s.calls;
    if (log) ++s.logged;
}

void SquadCallEnd(char const* why) {
    SquadCall& s = g_squadCall;
    if (!s.active) return;
    s.active = false;
    auto changed = [&](char const* what, UObject* object, UObject* now) {
        ++s.changed;
        Log("net: WARNING %s of %s became %s during the game's squad call: kept", what, FullName(object).c_str(), FullName(now).c_str());
    };
    if (s.pair) {
        if (s.leader->Controller == s.pc) s.leader->Controller = s.leaderController;
        else changed("the controller", s.leader, s.leader->Controller);
        if (s.pc->Pawn == s.leader) s.pc->Pawn = s.pcPawn;
        else changed("the pawn", s.pc, s.pc->Pawn);
    }
    for (auto h = s.held.rbegin(); h != s.held.rend(); ++h) {
        if (h->member->Controller == h->ai) h->member->Controller = h->real;
        else changed("the controller", h->member, h->member->Controller);
        if (h->ai->Pawn == h->member) h->ai->Pawn = h->aiPawn;
        else changed("the pawn", h->ai, h->ai->Pawn);
        if (h->ai->MyBP == h->myBP) h->ai->MyBP = h->aiMyBP;
        else changed("MyBP", h->ai, h->ai->MyBP);
        if (h->ai->MyBPBehavior == h->myBPBehavior) h->ai->MyBPBehavior = h->aiMyBPBehavior;
        else changed("MyBPBehavior", h->ai, h->ai->MyBPBehavior);
    }
    if (why) {
        if (s.endedEarly++ < 20) Log("net: the game's squad call (%s): real possession again for %s", s.when, why);
        return;
    }
    if (!s.logThis) return;
    UBioConversation* conv = s.conversation.Get();
    for (auto const& h : s.held) {
        UObject_execGetStateName_Parms state;
        CallFunction(h.ai, L"GetStateName", &state, true);
        Log("net: squad call (%s) over: %s back to %s; %s in state %s (ambient %d)", s.when, PathOf(h.member).c_str(),
            FullName(h.real).c_str(), FullName(h.ai).c_str(), state.ReturnValue.GetName(), conv ? static_cast<int>(conv->m_bAmbient) : -1);
    }
}

void SquadCallScriptCall(UObject* self, FFrame* stack) {
    SquadCall& s = g_squadCall;
    if (!s.active || !stack->Node) return;
    bool watched = s.pair && self == s.pc;
    for (auto const& h : s.held) watched = watched || self == h.ai || self == h.real;
    if (!watched) return;
    char const* n = stack->Node->Name.GetName();
    std::string name = n ? n : "?";
    if (name == "Possess" || name == "UnPossess") {
        if (s.pair && self == s.pc && !g_handover) {
            char const* caller = stack->PreviousFrame && stack->PreviousFrame->Node ? stack->PreviousFrame->Node->Name.GetName() : nullptr;
            if (s.handedOver++ < 20)
                Log("net: the game's squad call (%s): %s on our controller (from %s) while it shows Shepard: the scene's handover first",
                    s.when, name.c_str(), caller ? caller : "native code");
            SquadCallEnd("the scene's handover");
            PlayerSwapEnd("the scene's handover");
            return HandOverForGameCall();
        }
        Log("net: WARNING %s on %s during the game's squad call: its fields back first", name.c_str(), FullName(self).c_str());
        return SquadCallEnd(("its " + name).c_str());
    }
    if (s.watched.size() < 40 && s.watched.insert(name).second) {
        char const* caller = stack->PreviousFrame && stack->PreviousFrame->Node ? stack->PreviousFrame->Node->Name.GetName() : nullptr;
        Log("net: watch: %s on %s during the game's squad call (from %s)", name.c_str(), FullName(self).c_str(),
            caller ? caller : "native code");
    }
}

void SwapLogsNewSession() {
    knockwatch::NewSession();
    g_viewLogged = 0;
    SquadCall& s = g_squadCall;
    s.calls = s.members = s.endedEarly = s.changed = s.noAi = s.foreign = s.nested = s.logged = s.handedOver = s.orphaned = 0;
    s.watched.clear();
    g_playerSwap.swaps = g_playerSwap.endedEarly = g_playerSwap.changed = g_playerSwap.logged = g_playerSwap.resumed = g_playerSwap.noForm = g_playerSwap.notOurs = 0;
    g_playerSwap.watched.clear(), g_playerSwap.formWatched.clear();
    for (int i = 0; i < 4; ++i) g_squadLoop.reached[i] = g_squadLoop.underHold[i] = g_squadLoop.begun[i] = 0;
    g_weaponStateLogged = 0;
    g_holdFindsLogged = g_copyWatchLogged = g_leftDownLogged = g_getUpLogged = g_getUpEaseLogged = g_puppetFallLines = 0;
    g_coverSent.clear(), g_coverSentLines.clear(), g_coverLeanSent.clear(), g_coverCheckLines = 0, g_coverRefusedLines = g_coverShareLines = 0;
}

}

void BeginDrivenUnit() {
    if (g_playerSwap.depth == 0) {
        APawn* p = g.join.world.companion.Get();
        g.wall.unitHave = p != nullptr;
        if (p) g.wall.unitFrom = p->Location;
    }
    if (g_playerSwap.depth++ == 0) PlayerSwapBegin();
}

void EndDrivenUnit() {
    if (--g_playerSwap.depth != 0) return;
    PlayerSwapEnd(nullptr);
    APawn* p = g.join.world.companion.Get();
    if (!g.wall.unitHave || !p || !g.wall.have) return;
    float const dx = p->Location.X - g.wall.unitFrom.X, dy = p->Location.Y - g.wall.unitFrom.Y, dz = p->Location.Z - g.wall.unitFrom.Z;
    if (dx * dx + dy * dy + dz * dz <= kRoundingUnits * kRoundingUnits) return;
    g.wall.last = riders::Now(p);
    ++g.wall.unitMoves;
    if (g.wall.unitLines < 40) {
        ++g.wall.unitLines;
        SampleOf pos{};
        bool const havePos = OurKismetPosition(&pos);
        Log("net join: wall: a replayed unit moved our companion %.1f units (pass %u of world %u): its place now the wall's last",
            std::sqrt(dx * dx + dy * dy + dz * dz), havePos ? pos.pass : 0u, havePos ? static_cast<unsigned>(pos.kismetWorld) : 0u);
    }
}

bool OnSequenceUpdate(UObject* sequence, float deltaSeconds, uint32_t  , MECoopSequenceUpdateFn* original, uint32_t* done) {
    if (!sequence || sequence->Class != USequence::StaticClass()) return false;
    bool outer = g_playerSwap.depth++ == 0;
    if (outer) PlayerSwapBegin();
    *done = original(sequence, deltaSeconds);
    if (outer) PlayerSwapEnd(nullptr);
    --g_playerSwap.depth;
    return true;
}

void OnFrameEnd() {
    g.lastFrameEndMs = NowMs();
    plothook::Frame();
    if (g_storyEnd.owed) return HostStoryEndLeave();
    if (!g.running || g_handover) return;
    ++g.frameEnds;
    g.frameEnded = true;
    LogViewChanges();
    APlayerController* framePc = LocalPlayerController();
    if (AWorldInfo* frameWorld = framePc ? framePc->WorldInfo : nullptr) {
        float t = frameWorld->GameTimeSeconds;
        if (g.frameGeneration != g.load.pcGeneration || t < g.lastFrameGameTime) {
            g.frameGeneration = g.load.pcGeneration, g.frameGameDelta = 0;
        } else if (t > g.lastFrameGameTime) {
            ++g.frames;
            g.frameGameDelta = t - g.lastFrameGameTime;
        }
        g.lastFrameGameTime = t;
    }
}

void ElevatorLinesTick(double now) {
    static double nextMs = 0;
    auto* pc = static_cast<ABioPlayerController*>(LocalPlayerController());
    if (!pc || !pc->bInElevator || now < nextMs) return;
    nextMs = now + 250;
    ABioPlayerSquad* squad = PlayerSquad();
    for (unsigned m = 0; squad && m < squad->Members.Count(); ++m) {
        APawn* p = squad->Members.GetData()[m].SquadMember;
        if (!p) continue;
        FVector const at = p->Base ? p->Base->Location : FVector{};
        Log("net elevator: %s at (%.0f, %.0f, %.0f), base %s at (%.0f, %.0f, %.0f), physics %u", PathOf(p).c_str(), p->Location.X, p->Location.Y, p->Location.Z,
            p->Base ? PathOf(p->Base).c_str() : "None", at.X, at.Y, at.Z, p->Physics);
    }
}

void FrameEndWork() {
    EquipFrameEnd();
    bool live = WorldLive();
    if (!live) ++g.frameEndsNotLive;
    LevelWatchTick();
    steps::Tick();
    if (live) {
        if (!HostRole() && g.join.active && g.clientWelcomed) ClientWallTick();
        if (HostRole()) HostFlushDamage();
        if (HostRole()) {
            for (Peer& p : g.peers) HostUseFrameEnd(p);
            HostLootFrameEnd();
        }
        else if (g.join.active && g.clientWelcomed) ClientUseFrameEnd(), ClientMissionHackFrameEnd();
    }
    if (HostRole()) HostQuickCopyTick(NowMs());
    if (HostRole()) HostResyncTick(NowMs());
    if (HostRole()) HostZoneSaveTick(NowMs());
    if (HostRole() && Other().who().conn) HostProfileTick();
    if (g.join.active && g.clientWelcomed) ClientResyncTick(NowMs());
    if (!live) return;
    bool hostScene = HostRole() && (g.hostSceneSent || std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& p) { return p.remote.suspended && p.remote.pawn.Get(); }));
    bool joinScene = g.join.active && g.join.world.ownStory;
    static bool sceneMissWarned = false;
    if (HostPartnerInOurWorld() && !hostScene && LocalStoryMode()) {
        if (!sceneMissWarned) sceneMissWarned = true, Log("net host: WARNING a scene began that the game mode hook didn't report: no handover for it");
    } else {
        sceneMissWarned = false;
    }
    if (!hostScene && !joinScene) return;
    ++g.sceneFrames;
    if (hostScene && !LocalStoryMode()) {
        Log("net host: scene over after %u frames", g.sceneFrames);
        g.sceneFrames = 0;
        bool taken = false;
        for (Peer& p : g.peers)
            if (p.remote.pawn.Get() && p.remote.suspended) HostSetStory(p, false), taken = true;
        if (!taken) HostSendScene(false);
    }
    if (joinScene && !JoinInScene()) {
        Log("net join: scene over after %u frames", g.sceneFrames);
        g.sceneFrames = 0;
        JoinSetStory(false);
    }
}

wrap::Wrapped g_updateCurrentMode{L"Function SFXGame.SFXGameModeManager.UpdateCurrentMode"};
UFunction* g_reactToDeath = nullptr;
UFunction *g_attachDriver = nullptr, *g_enteringStasis = nullptr, *g_setMovementPhysics = nullptr;
UFunction* g_endGame = nullptr;
UFunction* g_addSquadMember = nullptr;
wrap::Wrapped g_removeSquadMember{L"Function SFXGame.BioBaseSquad.RemoveMember"};

void RemoveSquadMemberWrapper(UObject* self, FFrame* stack, void* result) {
    auto* squad = static_cast<ABioPlayerSquad*>(self);
    bool player = self->IsA(ABioPlayerSquad::StaticClass());
    unsigned before = player ? squad->Members.Count() : 0;
    g_removeSquadMember.original(self, stack, result);
    if (player && squad->Members.Count() != before) {
        std::string members;
        for (unsigned m = 0; m < squad->Members.Count(); ++m) members += " " + PathOf(squad->Members.GetData()[m].SquadMember);
        Log("net: player squad member removed; now:%s", members.c_str());
    }
}

int g_modeChangeDepth = 0;
void UpdateCurrentModeWrapper(UObject* self, FFrame* stack, void* result) {
    bool outer = g_modeChangeDepth++ == 0;
    SquadCallEnd("a mode change");
    PlayerSwapEnd("a mode change");
    g_updateCurrentMode.original(self, stack, result);
    if (HostRole()) HostOnModeChanged();
    else if (g.join.active) JoinOnModeChanged();
    --g_modeChangeDepth;
    if (outer && !g_handover && g_playerSwap.depth > 0 && !g_playerSwap.active) {
        PlayerSwapBegin();
        if (g_playerSwap.active && g_playerSwap.resumed++ < 20) Log("net join: our Kismet sees Shepard again after a mode change");
    }
    if (outer && !g_handover && g_squadCall.depth) SquadCallBegin("after a mode change", World() ? World()->m_oCurrentConversation : nullptr, false);
}

UObject* OnPlayerVariable(UObject* variable, UObject* value);

wrap::Wrapped g_playerGetObjectValue{L"Function Engine.SeqVar_Player.GetObjectValue"};
void PlayerGetObjectValueWrapper(UObject* self, FFrame* stack, void* result) {
    g_playerGetObjectValue.original(self, stack, result);
    if (auto** value = static_cast<UObject**>(result); value && *value) *value = OnPlayerVariable(self, *value);
}

UObject* OnPlayerVariable(UObject* variable, UObject* value) {
    if (HostRole() || !g.join.active || !g.clientWelcomed) return value;
    APlayerController* pc = LocalPlayerController();
    if (!OurControllerOnOurCompanion(pc) || value != pc->Pawn) return value;
    APawn* const shepard = Shepard();
    if (g_playerVariableSwaps++ < 10)
        Log("net join: Kismet Player %s: Shepard instead of our %s", PathOf(variable).c_str(), PathOf(pc->Pawn).c_str());
    return shepard;
}

unsigned g_levelEventsLogged = 0;
void OnLevelEventDiag(UObject* event, std::vector<int> const* outputs, bool pushTop, bool fromQueued) {
    if (g_levelEventsLogged >= 60) return;
    ++g_levelEventsLogged;
    UBioGlobalVariableTable* t = PlotTable();
    unsigned words = t ? t->BoolVariables.Count() : 0, set = 0;
    for (unsigned i = 0; i < words; ++i) set += __builtin_popcount(static_cast<uint32_t>(t->BoolVariables.GetData()[i]));
    Log("net: level event %s output %s pushTop %d fromQueued %d (plot table: %u bool words, %u bools set)", PathOf(event).c_str(),
        kismet::OutputsText(outputs).c_str(), pushTop ? 1 : 0, fromQueued ? 1 : 0, words, set);
}

wrap::Wrapped g_orderPower{L"Function SFXGame.BioPlayerController.SquadOrderUsePower"};
wrap::Wrapped g_orderWeapon{L"Function SFXGame.BioPlayerController.SquadOrderEquipWeapon"};
wrap::Wrapped g_orderGrenade{L"Function SFXGame.BioPlayerController.SquadOrderUseGrenade"};
unsigned g_ordersCleared = 0;

struct OrderSlot {
    int index = -1;
    uint64_t power = 0;
    uint8_t weapon = 0, action = 0;
    bool operator==(OrderSlot const& o) const { return index == o.index && power == o.power && weapon == o.weapon && action == o.action; }
};
OrderSlot PartnersSlot(int slot) {
    APawn* pawn = HostRole() ? SlotPeer(slot).remote.pawn.Get() : nullptr;
    ABioPlayerSquad* squad = pawn ? PlayerSquad() : nullptr;
    for (int i = 0; squad && i < static_cast<int>(squad->Members.Count()); ++i) {
        FMemberData const& m = squad->Members.GetData()[i];
        if (m.SquadMember != pawn) continue;
        OrderSlot s{i, 0, m.eSwitchWeapon, m.eAction};
        memcpy(&s.power, &m.nmPower, std::min(sizeof s.power, sizeof m.nmPower));
        return s;
    }
    return {};
}

using PlayersOrders = std::array<OrderSlot, kSlots>;
PlayersOrders PartnersSlots() {
    PlayersOrders r;
    for (int slot = 1; slot <= kSlots; ++slot) r[static_cast<size_t>(slot - 1)] = PartnersSlot(slot);
    return r;
}

void ClearPartnersOrder(char const* what, int slot, OrderSlot const& before) {
    OrderSlot after = PartnersSlot(slot);
    if (after.index < 0 || after == before) return;
    APawn* pawn = SlotPeer(slot).remote.pawn.Held();
    ABioPlayerSquad* squad = PlayerSquad();
    {
        int i = after.index;
        ABioBaseSquad_execClearTacticalOrders_Parms parms;
        parms.nIndex = i;
        CallFunction(squad, L"ClearTacticalOrders", &parms, true);
        if (g_ordersCleared++ < 5)
            Log("net host: our %s order for the client's companion %s cleared (weapon %u, action %u; it would act through Shepard)", what,
                PathOf(pawn).c_str(), after.weapon, after.action);
        notice::Answer(text::W(text::Id::CantGiveOrders), text::W(text::Id::PlayerControlsSquadmate, {PeerName(SlotPeer(slot))}), notice::kShortMs);
    }
}

void ClearPartnersOrders(char const* what, PlayersOrders const& before) {
    for (int slot = 1; slot <= kSlots; ++slot) ClearPartnersOrder(what, slot, before[static_cast<size_t>(slot - 1)]);
}

void OrderPowerWrapper(UObject* self, FFrame* stack, void* result) {
    medigel::OnOrderPower(stack);
    PlayersOrders const before = PartnersSlots();
    APawn* const pawn = !HostRole() && g.join.world.granted ? g.join.world.companion.Get() : nullptr;
    auto* const ours = pawn && pawn->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(pawn) : nullptr;
    casts::PowerOrder const oursBefore = casts::OrderNow(ours);
    g_orderPower.original(self, stack, result);
    ClearPartnersOrders("power", before);
    casts::OrderTaken(ours, oursBefore);
}
void OrderWeaponWrapper(UObject* self, FFrame* stack, void* result) {
    PlayersOrders const before = PartnersSlots();
    g_orderWeapon.original(self, stack, result);
    ClearPartnersOrders("weapon", before);
}
void OrderGrenadeWrapper(UObject* self, FFrame* stack, void* result) {
    medigel::OnOrderGrenade(stack);
    PlayersOrders const before = PartnersSlots();
    g_orderGrenade.original(self, stack, result);
    ClearPartnersOrders("grenade", before);
    if (!HostRole()) grenades::AfterOurOrder(g.join.world.companion.Get());
}

namespace {
namespace plothook {
bool Install();
}
}

std::string Install() {
    rec::SetSink(&g_records);
    ForgetHostSaves("left by an earlier session: the module's start");
    std::string missing;
    auto need = [&](bool ok, char const* what) {
        if (!ok) missing += std::string(missing.empty() ? "" : ", ") + what;
    };
    auto wrapped = [](wrap::Wrapped& w, wrap::NativeFn fn) { return wrap::Wrap(w, fn) && !wrap::IndexMissed(w); };
    need(BlocksInstall(), "B's blocked actions");
    need(ResolveInputShare(), "the player's input share's functions (the freeze)");
    need(ProfileGuardInstall(), "B's profile guard");
    need(SaveScreensInstall(), "the save screens and the options' apply");
    need(wrapped(g_orderPower, &OrderPowerWrapper) && wrapped(g_orderWeapon, &OrderWeaponWrapper) && wrapped(g_orderGrenade, &OrderGrenadeWrapper),
         "the squad orders");
    need(wrapped(g_showTutorial, &ShowTutorialWrapper), "the tutorials");
    kismet::SetLevelEventListener(&OnLevelEventDiag);
    need(wrapped(g_updateCurrentMode, &UpdateCurrentModeWrapper), "the mode changes");
    need(wrapped(g_removeSquadMember, &RemoveSquadMemberWrapper), "the squad's removals");
    need(wrapped(g_playerGetObjectValue, &PlayerGetObjectValueWrapper), "Kismet's Player variable");
    g_corpseCleanupTimer = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.CorpseCleanupTimer");
    g_placeableCleanupTimer = UObject::FindObject<UFunction>(L"Function SFXGame.BioArtPlaceable.DestroyedCleanupTimer");
    need(g_corpseCleanupTimer && g_placeableCleanupTimer && wrapped(g_destroy, &DestroyWrapper), "the bodies' removal");
    need(DeathEffectInstall(), "a death effect's removal of its actor");
    if (UFunction* const actorTakeDamage = UObject::FindObject<UFunction>(L"Function Engine.Actor.TakeDamage"))
        g_takeDamageName = actorTakeDamage->Name, g_takeDamageNamed = true;
    need(g_takeDamageNamed, "the damage functions");
    g_fireOn = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.FireOn");
    g_fireOff = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.FireOff");
    need(g_fireOn && g_fireOff, "the weapons' fire");
    g_currentTrigger = FindCurrentTrigger();
    g_triggerTouch = UObject::FindObject<UFunction>(L"Function SFXGame.BioTriggerStream.Touch");
    g_triggerUntouch = UObject::FindObject<UFunction>(L"Function SFXGame.BioTriggerStream.UnTouch");
    bool const stream = g_currentTrigger && g_triggerTouch && g_triggerUntouch && wrap::Wrap(g_doTouch, &DoTouchWrapper) &&
                        wrap::Wrap(g_doUntouch, &DoUntouchWrapper) && wrap::Wrap(g_retouch, &RetouchWrapper) &&
                        wrap::Wrap(g_isPlayerPawn, &IsPlayerPawnWrapper);
    if (!stream) g_currentTrigger = nullptr;
    need(stream, "the streaming trigger");
    need(wrap::Wrap(g_spawnActorFromType, &SpawnActorFromTypeWrapper) && !wrap::IndexMissed(g_spawnActorFromType), "the typed spawn");
    g_addSquadMember = UObject::FindObject<UFunction>(L"Function SFXGame.BioPlayerSquad.AddMemberInternal");
    need(g_addSquadMember != nullptr, "the squad's additions");
    need(InteractionInstall(), "the uses and skill games");
    need(g_clearCurrentGame && wrapped(g_restoreProfile, &RestoreProfileWrapper), "a new career's account values");
    g_reactToDeath = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawnBehavior.ReactToDeath");
    g_possessedBy = UObject::FindObject<UFunction>(L"Function Engine.Pawn.PossessedBy");
    need(g_possessedBy != nullptr, "the possession note");
    g_attachDriver = UObject::FindObject<UFunction>(L"Function SFXGame.BioVehicleBase.AttachDriver");
    g_enteringStasis = UObject::FindObject<UFunction>(L"Function SFXGame.BioAiController.OnEnteringStasis");
    g_setMovementPhysics = UObject::FindObject<UFunction>(L"Function Engine.Pawn.SetMovementPhysics");
    need(g_attachDriver && g_enteringStasis && g_setMovementPhysics, "the game's own ends of a knockdown");
    g_endGame = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.EndGame");
    need(g_reactToDeath && g_endGame, "deaths and the game over");
    g_isMin1Health = UObject::FindObject<UFunction>(L"Function SFXGame.BioActorBehavior.IsMin1Health");
    g_canPlayDeathAnimation = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawnBehavior.CanPlayDeathAnimation");
    need(g_canPlayDeathAnimation, "how a pawn killed by the host's hit dies");
    g_getBaseAimRotation = UObject::FindObject<UFunction>(L"Function Engine.Pawn.GetBaseAimRotation");
    g_getAdjustedAim = UObject::FindObject<UFunction>(L"Function SFXGame.BioWeaponRanged.GetAdjustedAim");
    need(g_isMin1Health && g_getBaseAimRotation && g_getAdjustedAim, "the replayed hits and the driven aim (its shots' aim too)");
    need(MenuPauseResolve(), "the menus' pause calls");
    g_fellOutOfWorld = UObject::FindObject<UFunction>(L"Function Engine.Pawn.FellOutOfWorld");
    g_outsideWorldBounds[0] = UObject::FindObject<UFunction>(L"Function Engine.Pawn.OutsideWorldBounds");
    g_outsideWorldBounds[1] = UObject::FindObject<UFunction>(L"Function SFXGame.BioPawn.OutsideWorldBounds");
    g_actorTrace = UObject::FindObject<UFunction>(L"Function Engine.Actor.Trace");
    need(g_fellOutOfWorld && g_outsideWorldBounds[0] && g_outsideWorldBounds[1] && g_actorTrace, "the falls out of the world");
    need(plothook::Install(), "the plot setters");
    if (missing.empty()) Log("net: hooks installed");
    else Log("net: WARNING hooks NOT installed: %s", missing.c_str());
    return missing;
}

namespace {
namespace plothook {

using SetBoolFn = void (*)(UObject*, int, unsigned long, unsigned long);
using SetIntFn = void (*)(UObject*, int, int);
using SetFloatFn = void (*)(UObject*, int, float);
constexpr size_t kSetBool = 0x2c8 / 8, kSetInt = 0x2d8 / 8, kSetFloat = 0x2e8 / 8;

void** g_vtable = nullptr;
SetBoolFn g_setBool = nullptr;
SetIntFn g_setInt = nullptr;
SetFloatFn g_setFloat = nullptr;
double g_nextTryMs = 0;

bool g_audit = false;
std::set<std::pair<int, int>> g_written;
uint64_t g_calls[3] = {}, g_changes = 0, g_unexplained = 0, g_loads = 0;
std::vector<int32_t> g_snapshot[3];
UObject* g_table = nullptr;
unsigned g_pcGeneration = 0;

bool Write(int kind, int index, uint32_t raw, unsigned long evaluateAchievement) {
    if (g_audit) ++g_calls[kind], g_written.insert({kind, index});
    bool go = OnPlotWrite(kind, index, raw, evaluateAchievement);
    rec::OnPlotWrite(kind, index, raw, evaluateAchievement != 0, go);
    travel::NotePlotWrite();
    return go;
}

int g_plotSetterDepth = 0;

void SetBoolHook(UObject* t, int i, unsigned long v, unsigned long a) {
    loaderguard::Frame frame;
    if (Write(0, i, v ? 1 : 0, a)) g_setBool(t, i, v, a);
}
void SetIntHook(UObject* t, int i, int v) {
    loaderguard::Frame frame;
    if (!Write(1, i, static_cast<uint32_t>(v), 0)) return;
    ++g_plotSetterDepth;
    g_setInt(t, i, v);
    --g_plotSetterDepth;
}
void SetFloatHook(UObject* t, int i, float v) {
    loaderguard::Frame frame;
    uint32_t raw;
    memcpy(&raw, &v, 4);
    if (Write(2, i, raw, 0)) g_setFloat(t, i, v);
}

bool Patch(void** vtable, bool on) {
    DWORD old;
    void** first = vtable + kSetBool;
    if (!VirtualProtect(first, (kSetFloat - kSetBool + 1) * sizeof(void*), PAGE_READWRITE, &old)) return false;
    if (on) {
        g_setBool = reinterpret_cast<SetBoolFn>(vtable[kSetBool]), g_setInt = reinterpret_cast<SetIntFn>(vtable[kSetInt]);
        g_setFloat = reinterpret_cast<SetFloatFn>(vtable[kSetFloat]);
        vtable[kSetBool] = reinterpret_cast<void*>(&SetBoolHook), vtable[kSetInt] = reinterpret_cast<void*>(&SetIntHook);
        vtable[kSetFloat] = reinterpret_cast<void*>(&SetFloatHook);
    } else {
        vtable[kSetBool] = reinterpret_cast<void*>(g_setBool), vtable[kSetInt] = reinterpret_cast<void*>(g_setInt);
        vtable[kSetFloat] = reinterpret_cast<void*>(g_setFloat);
    }
    VirtualProtect(first, (kSetFloat - kSetBool + 1) * sizeof(void*), old, &old);
    return true;
}

bool Install() {
    if (g_vtable) return true;
    if (!loaderguard::Available()) return false;
    UClass* cls = UBioGlobalVariableTable::StaticClass();
    UObject* def = cls ? cls->ClassDefaultObject : nullptr;
    if (!def) return false;
    void** vtable = *reinterpret_cast<void***>(def);
    if (!Patch(vtable, true)) return false;
    g_vtable = vtable;
    Log("net: plot setters hooked (the table class's vtable +0x2c8/+0x2d8/+0x2e8)");
    return true;
}

void EnsureInstalled() {
    static bool checked = false;
    if (checked || NowMs() < g_nextTryMs) return;
    g_nextTryMs = NowMs() + 1000;
    UBioGlobalVariableTable* t = PlotTable();
    if (!t) return;
    checked = true;
    void** vtable = *reinterpret_cast<void***>(t);
    if (vtable == g_vtable) Log("net: the live plot table has its class default's vtable: its setters are hooked");
    else Log("net: WARNING the live plot table's vtable isn't its class default's: its setters aren't hooked");
}

void Uninstall() {
    if (g_vtable) Patch(g_vtable, false), g_vtable = nullptr;
}

bool Apply(int kind, int index, uint32_t raw, unsigned long evaluateAchievement) {
    UBioGlobalVariableTable* t = PlotTable();
    if (!t || !g_vtable) return false;
    if (kind == 0) g_setBool(t, index, raw & 1, evaluateAchievement);
    else if (kind == 1) ++g_plotSetterDepth, g_setInt(t, index, static_cast<int>(raw)), --g_plotSetterDepth;
    else {
        float v;
        memcpy(&v, &raw, 4);
        g_setFloat(t, index, v);
    }
    return true;
}

void Read(UBioGlobalVariableTable* t, std::vector<int32_t>* out) {
    out[0].assign(t->BoolVariables.GetData(), t->BoolVariables.GetData() + t->BoolVariables.Count());
    out[1].assign(t->IntVariables.GetData(), t->IntVariables.GetData() + t->IntVariables.Count());
    out[2].resize(t->FloatVariables.Count());
    memcpy(out[2].data(), t->FloatVariables.GetData(), 4ull * t->FloatVariables.Count());
}

void Frame() {
    EnsureInstalled();
    if (!g_audit) return;
    UBioGlobalVariableTable* t = PlotTable();
    if (!t) return;
    std::vector<int32_t> now[3];
    Read(t, now);
    bool fresh = t != g_table || g_pcGeneration != g.load.pcGeneration;
    if (fresh && g_table) ++g_loads, Log("plot audit: a new world (a load or a new map): not compared");
    for (int k = 0; k < 3 && !fresh; ++k) {
        size_t n = std::min(now[k].size(), g_snapshot[k].size());
        for (size_t i = 0; i < n; ++i) {
            if (now[k][i] == g_snapshot[k][i]) continue;
            if (k == 0) {
                uint32_t bits = static_cast<uint32_t>(now[k][i] ^ g_snapshot[k][i]);
                for (int b = 0; b < 32; ++b) {
                    if (!((bits >> b) & 1)) continue;
                    ++g_changes;
                    int index = static_cast<int>(i) * 32 + b;
                    if (g_written.count({0, index})) continue;
                    if (g_unexplained++ < 50) Log("plot audit: DIRECT WRITE bool %d -> %u (no SetBool)", index, (now[k][i] >> b) & 1);
                }
                continue;
            }
            ++g_changes;
            if (g_written.count({k, static_cast<int>(i)})) continue;
            if (g_unexplained++ < 50)
                Log("plot audit: DIRECT WRITE %s %zu: 0x%x -> 0x%x (no setter)", k == 1 ? "int" : "float", i, g_snapshot[k][i], now[k][i]);
        }
    }
    for (int k = 0; k < 3; ++k) g_snapshot[k] = std::move(now[k]);
    g_table = t, g_pcGeneration = g.load.pcGeneration;
    g_written.clear();
}

void Stats() {
    Log("plot audit: %s (setters %s); setter calls bool %llu int %llu float %llu, changes %llu, not explained %llu, new worlds %llu",
        g_audit ? "on" : "off", g_vtable ? "hooked" : "not hooked", g_calls[0], g_calls[1], g_calls[2], g_changes, g_unexplained, g_loads);
}

void Command(std::string const& arg) {
    if (arg == "on" && !g_audit) {
        g_audit = true, g_table = nullptr;
        for (auto& c : g_calls) c = 0;
        g_changes = g_unexplained = g_loads = 0;
        g_written.clear();
    } else if (arg == "off") {
        g_audit = false;
    }
    Stats();
}

}
}

void PlotAudit(std::string const& arg) {
    plothook::Command(arg);
}

void ApplyHostPlot(int kind, int index, uint32_t raw, bool evaluateAchievement) {
    if (!plothook::Apply(kind, index, raw, evaluateAchievement ? 1 : 0))
        Log("net join: WARNING the host's plot write %s = 0x%x not made here (no plot table, or its setters not hooked)", PlotName(kind, index).c_str(), raw);
}

void SyncItems(std::function<void(std::string const&)> const& line) {
    check::ListItems(line);
}

void PlotGet(std::string const& arg) {
    char kind[16] = {};
    int index = -1;
    if (sscanf(arg.c_str(), "%15s %d", kind, &index) != 2) return Log("usage: plot get <bool|int|float> <index>");
    int k = !strcmp(kind, "bool") ? 0 : !strcmp(kind, "int") ? 1 : !strcmp(kind, "float") ? 2 : -1;
    if (k < 0 || index < 0) return Log("usage: plot get <bool|int|float> <index>");
    uint32_t v = CurrentPlotValue(k, index);
    float f;
    memcpy(&f, &v, 4);
    if (k == 2) Log("plot %s = %g (0x%x)", PlotName(k, index).c_str(), f, v);
    else Log("plot %s = %d", PlotName(k, index).c_str(), static_cast<int>(v));
}

void Uninstall() {
    signs::Uninstall();
    reach::Uninstall();
    ServiceClosingHosts(true);
    ProfileGuardUninstall();
    SaveScreensUninstall();
    ClientTutorialsGate(false);
    wrap::Unwrap(g_showTutorial);
    for (wrap::Wrapped& w : g_skillStepNatives) wrap::Unwrap(w);
    wrap::Unwrap(g_orderPower), wrap::Unwrap(g_orderWeapon), wrap::Unwrap(g_orderGrenade);
    if (g_hostWorldKept) g_hostWorldKept = false, ClientBlockAutoSave(false);
    steps::Uninstall();
    SquadCallEnd("the module unloading");
    PlayerSwapEnd("the module unloading");
    kismet::SetLevelEventListener(nullptr);
    plothook::Uninstall();
    wrap::Unwrap(g_updateCurrentMode);
    wrap::Unwrap(g_removeSquadMember);
    wrap::Unwrap(g_doTouch);
    wrap::Unwrap(g_doUntouch);
    wrap::Unwrap(g_retouch);
    wrap::Unwrap(g_isPlayerPawn);
    wrap::Unwrap(g_spawnActorFromType);
    wrap::Unwrap(g_playerGetObjectValue);
    wrap::Unwrap(g_destroy);
    DeathEffectUninstall();
    wrap::Unwrap(g_restoreProfile);
}

namespace {

struct InputShare {
    uint8_t move = 0, look = 0;
    int ourPossess = 0;
    bool resolved = false;
    UFunction *ignoreMove = nullptr, *ignoreLook = nullptr, *reset = nullptr, *onToggleInput = nullptr, *onToggleCinematic = nullptr;
    UFunction* clear = nullptr;
    unsigned counted = 0, resets = 0, followed = 0, skipped = 0, flips = 0;
    unsigned ownOutside = 0, ownOutsideLines = 0;
    std::unordered_set<UObject*> flipsLogged;
} g_share;

bool ResolveInputShare() {
    g_share.resolved = false;
    g_share.ignoreMove = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.IgnoreMoveInput");
    g_share.ignoreLook = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.IgnoreLookInput");
    g_share.reset = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.ResetPlayerMovementInput");
    g_share.onToggleInput = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.OnToggleInput");
    g_share.onToggleCinematic = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.OnToggleCinematicMode");
    g_share.clear = UObject::FindObject<UFunction>(L"Function SFXGame.BioEpicPawnBehavior.ClearAllActionsOnPawn");
    g_share.resolved = g_share.ignoreMove && g_share.ignoreLook && g_share.reset && g_share.onToggleInput && g_share.onToggleCinematic && g_share.clear;
    return g_share.resolved;
}

void InputShareNewWorld() {
    g_share.move = g_share.look = 0;
    g_share.ownOutsideLines = 0;
}

bool OwnResetOutsideUnits(UObject* self) {
    return !HostRole() && lockstep::Driven() && self == LocalPlayerController() && !lockstep::InUnit() && !g_share.ourPossess && !matinee::InPicture();
}

void InputShareFill(proto::StateCheck& m) {
    m.inputMove = g_share.move, m.inputLook = g_share.look;
}

bool FromKismetHandler(FFrame* stack) {
    FFrame* f = stack->PreviousFrame;
    for (int up = 0; up < 4 && f; ++up, f = f->PreviousFrame)
        if (f->Node && (f->Node == g_share.onToggleInput || f->Node == g_share.onToggleCinematic)) return true;
    return false;
}

void PlayerClearCall(UObject* self) {
    if (!self->IsA(UBioEpicPawnBehavior::StaticClass())) return;
    auto* behavior = static_cast<UBioEpicPawnBehavior*>(self);
    APawn* shepard = Shepard();
    if (!shepard || behavior->Owner != shepard) return;
    bool const isPlayer = shepard->Controller && shepard->Controller->IsA(ABioPlayerController::StaticClass()) && behavior->Squad &&
                          behavior->Squad->IsA(ABioPlayerSquad::StaticClass());
    if (matinee::InPicture()) return rec::OnPictureClear(matinee::InPicture(), isPlayer ? 1 : 0);
    if (knockwatch::ClearInDoor(shepard, isPlayer)) return;
    uint32_t host = 0;
    if (!rec::OnPlayerClear(isPlayer ? 1 : 0, &host) || !host) return;
    FollowHostClear("at Shepard's clear");
}

void InputShareScriptCall(UObject* self, FFrame* stack) {
    UStruct* node = stack->Node;
    if (!node || !g_share.resolved) return;
    if (node == g_share.clear) return PlayerClearCall(self);
    if (node != g_share.ignoreMove && node != g_share.ignoreLook && node != g_share.reset && node != g_share.onToggleInput) return;
    if (self != LocalPlayerController()) return;
    if (node == g_share.onToggleInput) {
        auto* action = stack->Locals ? *reinterpret_cast<USequenceOp**>(stack->Locals) : nullptr;
        if (action && action->InputLinks.Count() > 2 && action->InputLinks.GetData()[2].bHasImpulse) {
            ++g_share.flips;
            if (g_share.flipsLogged.size() < 40 && g_share.flipsLogged.insert(action).second)
                Log("net: WARNING a toggle's flip on the player's input (%s): each game flips by its own counter", PathOf(action).c_str());
            if (!HostRole()) DivergedHere("a toggle's flip on the player's input: the host's direction isn't taken yet");
        }
        return;
    }
    if (node == g_share.reset) {
        if (g_share.ourPossess || matinee::InPicture()) return;
        if (OwnResetOutsideUnits(self)) {
            ++g_share.ownOutside;
            if (g_share.ownOutsideLines++ < 5)
                Log("net join: our own reset of the player's input outside a driven unit (our player's restart): Kismet's share kept (move %u, look %u), the host's comes at its place",
                    g_share.move, g_share.look);
            return;
        }
        g_share.move = g_share.look = 0;
        ++g_share.resets;
        if (HostRole()) rec::OnPlayerReset();
        return;
    }
    if (!FromKismetHandler(stack)) return;
    bool const raise = stack->Locals && (*reinterpret_cast<uint32_t const*>(stack->Locals) & 1);
    uint8_t& v = node == g_share.ignoreMove ? g_share.move : g_share.look;
    v = raise ? static_cast<uint8_t>(v + 1) : v ? static_cast<uint8_t>(v - 1) : 0;
    ++g_share.counted;
}

uint16_t ClientInputDiffers(proto::StateCheck const& msg) {
    if (msg.inputMove == g_share.move && msg.inputLook == g_share.look) return 0;
    if (g.join.world.inputLines++ < 5)
        Log("net join:   input: Kismet's share of the player's input here move %u, look %u; the host's move %u, look %u", g_share.move, g_share.look,
            msg.inputMove, msg.inputLook);
    return proto::kPartInput;
}

}

void FollowHostClear(char const* where) {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return;
    if (g_testNoClear) {
        --g_testNoClear, ++g_share.skipped;
        Log("net test: the host's reset of the player's input at Shepard's clear skipped here (move %u, look %u kept)", pc->bIgnoreMoveInput,
            pc->bIgnoreLookInput);
        return;
    }
    auto const* def = pc->Class ? static_cast<APlayerController*>(pc->Class->ClassDefaultObject) : nullptr;
    unsigned char const move = pc->bIgnoreMoveInput, look = pc->bIgnoreLookInput;
    pc->bIgnoreMoveInput = def ? def->bIgnoreMoveInput : 0;
    pc->bIgnoreLookInput = def ? def->bIgnoreLookInput : 0;
    g_share.move = g_share.look = 0;
    counters::Add("net join: the host's reset of the player's input followed", where);
    if (g_share.followed++ < 20)
        Log("net join: the host's reset of the player's input followed %s (move %u, look %u before)", where, move, look);
}

InputKept KeepInput() {
    InputKept k;
    if (APlayerController* pc = LocalPlayerController()) k.pc = pc, k.move = pc->bIgnoreMoveInput, k.look = pc->bIgnoreLookInput;
    k.shareMove = g_share.move, k.shareLook = g_share.look;
    return k;
}

void PutBackInput(InputKept const& k) {
    if (k.pc && k.pc == LocalPlayerController()) {
        if (k.pc->bIgnoreMoveInput != k.move || k.pc->bIgnoreLookInput != k.look) {
            static unsigned lines = 0;
            if (lines++ < 10)
                Log("net join: a picture changed our player's input (move %u -> %u, look %u -> %u): put back; a reset of the host's comes at its place",
                    k.move, k.pc->bIgnoreMoveInput, k.look, k.pc->bIgnoreLookInput);
        }
        k.pc->bIgnoreMoveInput = k.move, k.pc->bIgnoreLookInput = k.look;
    }
    g_share.move = k.shareMove, g_share.look = k.shareLook;
}

namespace {

struct ControlsProbe {
    std::string why;
    double since = 0;
    double next = 0;
    bool pending = false;
    unsigned lines = 0;
} g_controls;

std::string ControlsText() {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return "no player controller";
    auto* bpc = pc->IsA(ABioPlayerController::StaticClass()) ? static_cast<ABioPlayerController*>(pc) : nullptr;
    UObject_execGetStateName_Parms state;
    CallFunction(pc, L"GetStateName", &state, true);
    char const* stateName = state.ReturnValue.GetName();
    char const* pausePrev = bpc ? bpc->m_nPauseActionPrevState.GetName() : nullptr;
    APawn* companion = g.join.world.companion.Get();
    AController* companionController = companion ? companion->Controller : nullptr;
    int mode = bpc && bpc->GameModeManager ? static_cast<int>(bpc->GameModeManager->CurrentMode) : -1;
    AActor* view = pc->PlayerCamera ? pc->PlayerCamera->ViewTarget.Target : nullptr;
    int combat = -1;
    if (pc->PlayerInput && pc->PlayerInput->IsA(UBioPlayerInput::StaticClass())) {
        UBioPlayerInput_execIsCombatEnabled_Parms p;
        CallFunction(pc->PlayerInput, L"IsCombatEnabled", &p, true);
        combat = p.ReturnValue ? 1 : 0;
    }
    int instigate = -1;
    if (bpc) {
        ABioPlayerController_execIsAbleToInstigate_Parms p;
        CallFunction(bpc, L"IsAbleToInstigate", &p, true);
        instigate = p.ReturnValue ? 1 : 0;
    }
    AWorldInfo* w = pc->WorldInfo;
    APawn* const own = pc->Pawn;
    auto* const ownBio = own && own->IsA(ABioPawn::StaticClass()) ? static_cast<ABioPawn*>(own) : nullptr;
    UBioPawnBehavior* const behaviour = ownBio ? ownBio->m_oBehavior : nullptr;
    char tests[200];
    snprintf(tests, sizeof tests, "dead %d, static %d, tick off %d, get-up state %d, stasis %d", behaviour ? static_cast<int>(behaviour->m_bIsDead) : -1,
             own ? static_cast<int>(own->bStatic) : -1, own ? static_cast<int>(own->bTickIsDisabled) : -1,
             ownBio ? static_cast<int>(ownBio->m_eRagdollRecoverState) : -1, own ? static_cast<int>(own->m_bCombatStasis) : -1);
    char buffer[1100];
    snprintf(buffer, sizeof buffer,
             "state %s (pause's previous %s), pawn %s (%s), our companion's controller %s; input ignored move %u look %u (Kismet's share %u, "
             "%u), cinematic %u, game mode %d, view target %s, players-only %d, paused %d, combat %d, able to instigate %d (%s), physics %d",
             stateName ? stateName : "?", pausePrev ? pausePrev : "-", pc->Pawn ? PathOf(pc->Pawn).c_str() : "None",
             !pc->Pawn ? "-" : pc->Pawn == companion ? "our companion" : pc->Pawn == Shepard() ? "Shepard" : "another",
             !companionController ? "None" : companionController == pc ? "ours" : FullName(companionController).c_str(), pc->bIgnoreMoveInput,
             pc->bIgnoreLookInput, g_share.move, g_share.look, pc->bCinematicMode ? 1u : 0u, mode, view ? PathOf(view).c_str() : "None",
             w ? static_cast<int>(w->bPlayersOnly) : -1, w ? (w->Pauser != nullptr) : -1, combat, instigate, tests,
             companion ? static_cast<int>(companion->Physics) : -1);
    return buffer;
}

void ControlsLine(char const* why) {
    if (g_controls.lines++ >= 400) return;
    Log("controls: %s: %s", why, ControlsText().c_str());
}

void ControlsWatch(char const* why) {
    if (HostRole()) return;
    g_controls.why = why, g_controls.since = NowMs(), g_controls.next = g_controls.since + 2000, g_controls.pending = true;
}

void ControlsTick() {
    if (HostRole() || !g.join.active || !g_controls.since) return;
    if (ClientLoading() || !g.join.world.granted) return;
    if (g_controls.pending) {
        g_controls.pending = false;
        ControlsLine(g_controls.why.c_str());
        return;
    }
    double const now = NowMs();
    if (now < g_controls.next) return;
    double const after = (now - g_controls.since) / 1000;
    std::string const why = g_controls.why + " +" + std::to_string(static_cast<int>(after + 0.5)) + " s";
    ControlsLine(why.c_str());
    g_controls.next += 2000;
    if (after >= 20) g_controls.since = 0;
}

}

void ControlsNow(char const* why) {
    if (HostRole()) return Log("controls: %s: %s", why, HostCopyText().c_str());
    ControlsLine(why);
}

void ClientCheckDeath(APawn* pawn, FFrame* stack) {
    if (lockstep::InUnit() || lockstep::Applying() || g_combat.killingLocally || g_combat.replayingHit || ReplayingHostHit()) return;
    std::string calls;
    int depth = 0;
    for (FFrame* f = stack; f; f = f->PreviousFrame) {
        if (depth++ < 12) {
            UObject* const owner = f->Node ? f->Node->Outer : nullptr;
            calls += (calls.empty() ? "" : " < ") + std::string(owner ? owner->Name.GetName() : "?") + "." + (f->Node ? f->Node->Name.GetName() : "?");
        }
    }
    auto const* p = reinterpret_cast<UBioPawnBehavior_execReactToDeath_Parms const*>(stack->Locals);
    uint32_t const id = ClientActorId(pawn);
    Log("net join: WARNING %s (id %u) died here outside the host's hit or death item: damage %.1f, type %s, instigator %s (its pawn %s), "
        "damage object %s; the calls %s < %s",
        PathOf(pawn).c_str(), id, p->Damage, p->DamageType ? PathOf(p->DamageType).c_str() : "None", FullName(p->InstigatedBy).c_str(),
        p->InstigatedBy && p->InstigatedBy->Pawn ? PathOf(p->InstigatedBy->Pawn).c_str() : "None", FullName(p->pDamage).c_str(), calls.c_str(),
        depth > 12 ? "..." : "native code");
    ladder::Diverged("a pawn died here outside the host's hit or death item");
}

void KnockdownScriptCall(UObject* self, FFrame* stack) {
    if (!stack->Node || !self || (!HostRole() && !(g.join.active && g.clientWelcomed))) return;
    APawn* pawn = nullptr;
    char const* why = "";
    if (stack->Node == g_attachDriver && stack->Locals) {
        if (!static_cast<ABioVehicleBase*>(self)->bAttachDriver) return;
        pawn = *reinterpret_cast<APawn**>(stack->Locals), why = "before it boards";
    } else if (stack->Node == g_setMovementPhysics) {
        pawn = static_cast<APawn*>(self), why = "before a script moves it";
        if (!Lying(pawn)) return;
    } else if (stack->Node == g_enteringStasis) {
        pawn = static_cast<AController*>(self)->Pawn, why = "before the game takes it out of its streaming stasis";
        if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return;
        auto* const p = static_cast<ABioPawn*>(pawn);
        ABioWorldInfo const* const world = World();
        if (!p->m_oBehavior || !p->m_oBehavior->Squad || !p->m_oBehavior->Squad->IsA(ABioPlayerSquad::StaticClass()) || !world ||
            world->m_bWaitingForStreamingLoadVisibleComplete)
            return;
        if (!Lying(p) && p->m_eRagdollRecoverState != kRecoverStarted) return;
    }
    if (pawn) EndKnockdown(pawn, "our game's pawn", QuietActorId(pawn), why);
}

void OnScriptCall(UObject* self, FFrame* stack) {
    if (stack && g_blocks.applyOptions && stack->Node == g_blocks.applyOptions) g_optionsApplies.push_back(stack);
    if (stack && g_blocks.quickSave && stack->Node == g_blocks.quickSave) HostQuickSaveKey();
    SquadCallScriptCall(self, stack);
    PlayerSwapScriptCall(self, stack);
    PossessedByNote(self, stack);
    KnockdownScriptCall(self, stack);
    InputShareScriptCall(self, stack);
    if (stack->Node == g_bioStartMatch && g_bioStartMatch && g.load.matchStarted != g.world.own) {
        g.load.matchStarted = g.world.own;
        APlayerController* pc = LocalPlayerController();
        Log("net: our world %u's match starts (BioStartMatch): our player %s", g.world.own, pc && pc->Pawn ? "has its pawn" : "has no pawn yet");
    }
    if (stack->Node == g_clearCurrentGame && g_clearCurrentGame) {
        g.load.clearing = true, g.load.clearingMs = NowMs(), g.load.clearingMapLoads = g.load.mapLoads;
        g.join.ownWorld = false;
        g.corpses.clear();
        check::ForgetIdentities();
        g_levelEventsLogged = 0;
        Log("net: our game clears its story state (a load starts): its plot writes until the new world aren't sent");
    }
    if (!HostRole() && g.join.active && g.clientWelcomed && IsTakeDamage(stack->Node) &&
        self->IsA(AActor::StaticClass()))
        return ClientOnTakeDamage(static_cast<AActor*>(self), stack);
    if (!HostRole() && g.join.active && g.clientWelcomed && IsTakeDamage(stack->Node) && self->IsA(UBioActorBehavior::StaticClass()))
        return ClientOnBehaviorTakeDamage(self, stack);
    if (HostRole() && link::ConnectedCount(link::Listening()) > 0 && IsTakeDamage(stack->Node) &&
        self->IsA(AActor::StaticClass()))
        return HostOnTakeDamage(static_cast<AActor*>(self), stack);
    if (stack->Node && (stack->Node == g_fireOn || stack->Node == g_fireOff)) return OnFireEvent(self, stack->Node == g_fireOn);
    InteractionOnScriptCall(self, stack);
    GameOverOnScriptCall(stack);
    if (stack->Node == g_endGame && g_endGame && HostRole()) return HostOnEndGame(self, stack);
    if (stack->Node == g_addSquadMember && g_addSquadMember && stack->Locals) {
        APawn* pawn = *reinterpret_cast<APawn**>(stack->Locals);
        Log("net: player squad adds %s", pawn ? PathOf(pawn).c_str() : "None");
        return;
    }
    if (stack->Node != g_reactToDeath || !self) return;
    AActor* owner = static_cast<UBioPawnBehavior*>(self)->Owner;
    if (!owner || !owner->IsA(APawn::StaticClass())) return;
    std::string const key = DeathKey(owner);
    if (key.rfind("spawned:", 0) == 0 && !InPlayerSquadMembers(static_cast<APawn*>(owner))) {
        static unsigned lines = 0;
        if (lines++ < 10) Log("net: WARNING %s died without an exact name (%s): the deaths part counts it by class and tag", PathOf(owner).c_str(), key.c_str());
    }
    g.deathRecord.insert(key);
    if (HostRole()) HostOnDeath(static_cast<APawn*>(owner));
    else if (g.join.active && g.clientWelcomed) ClientCheckDeath(static_cast<APawn*>(owner), stack);
}

bool SyncLine(std::string* text, unsigned char rgb[3]) {
    bool connected = (HostRole() && link::ConnectedCount(link::Listening()) > 0) || (g.join.active && g.clientWelcomed);
    if (!g.running || !connected) return false;
    auto color = [&](unsigned char r, unsigned char gr, unsigned char b) { rgb[0] = r, rgb[1] = gr, rgb[2] = b; };
    if (Peer::World const& w = Other().world; !HostRole() && w.peerKnown && w.newestKnown && w.newestPeer != w.peer) {
        *text = "sync: worlds differ (the host's " + std::to_string(w.newestPeer) + ", ours of " + std::to_string(w.peer) + ")";
        color(230, 200, 80);
        return true;
    }
    check::Verdict const& shown = ShownVerdict().sync;
    double age = shown.verdictMs ? (NowMs() - shown.verdictMs) / 1000 : 0;
    std::string since = age > 6 ? " (" + std::to_string(static_cast<int>(age)) + " s ago)" : "";
    std::string repaired = shown.repairs ? ", repaired " + std::to_string(shown.repairs) + "x" : "";
    switch (shown.status) {
        case proto::SyncStatus::InSync: *text = "SYNC OK" + repaired + since; color(90, 220, 90); break;
        case proto::SyncStatus::OutOfSync: {
            std::string where = ladder::Where();
            if (!g_existsWhere.empty()) where += (where.empty() ? "" : "; ") + g_existsWhere;
            *text = "OUT OF SYNC: " + PartNames(shown.mismatch) + (where.empty() ? "" : " (" + where + ")") + repaired + since;
            color(240, 70, 60);
            break;
        }
        case proto::SyncStatus::Checking: *text = "sync: checking" + since; color(230, 200, 80); break;
        default: *text = "sync: no check yet" + since; color(160, 160, 160); break;
    }
    return true;
}

void CareerStart() {
    if (HostRole())
        for (Peer& p : g.peers) p.awaitsLoad = false, p.load.waitLoading = false;
    if (g.join.active) g.join.awaitingHostLoad = false;
    g.load.careerStarting = true;
    Log("net: the new career starts: its start map is the session's next world");
}

void HostCareerStartArrived() {
    if (!HostRole()) lockstep::OnCareerStart();
}

template <class M>
bool SendMenuMessage(M const& m) {
    if (!HostRole() || !PlayersIn()) return false;
    SendAll(m);
    return true;
}
bool SendMenu(proto::MenuStart const& m) {
    return SendMenuMessage(m);
}
bool SendMenu(proto::MenuInput const& m) {
    return SendMenuMessage(m);
}
bool SendMenu(proto::MenuCareer const& m) {
    return SendMenuMessage(m);
}
bool SendMenu(proto::MenuTalents const& m) {
    return SendMenuMessage(m);
}
bool SendMenu(proto::MenuPointer const& m) {
    return SendMenuMessage(m);
}
bool SendMenu(proto::MenuPartnerInput const& m) {
    if (HostRole() || !g.join.active || !PlayerRole() || !g.clientWelcomed) return false;
    return SendMsg(link::ToHost(), m) != 0;
}

bool SendPathQuery(proto::PathQuery const& m) {
    if (!g.join.active || !PlayerRole() || !g.clientWelcomed) return false;
    return SendMsg(link::ToHost(), m) != 0;
}

bool SendScreenRequest(proto::ScreenRequest const& m) {
    if (!g.join.active || !PlayerRole() || !g.clientWelcomed) return false;
    return SendMsg(link::ToHost(), m) != 0;
}

bool SendScreenAnswer(proto::ScreenAnswer const& m) {
    if (!HostRole()) return false;
    if (!g.answering) {
        Log("net host: WARNING a screen answer (request %u) made outside a request's handling: not sent", m.sequence);
        return counters::Add("screens host: an answer outside a request's handling"), false;
    }
    Peer const& to = SlotPeer(g.answering);
    if (!to.who().conn) return false;
    return SendMsg(to.who().conn, m) != 0;
}

int RequestSlot() {
    return HostRole() ? g.answering : 0;
}

bool SendAgree(proto::Agree const& m) {
    if (!g.join.active || !PlayerRole() || !g.clientWelcomed) return false;
    return SendMsg(link::ToHost(), m) != 0;
}

bool SendAgreeState(proto::AgreeState const& m) {
    if (!HostRole() || !PlayersIn()) return false;
    return SendAll(m) != 0;
}

template <class M>
bool SendCarMessage(M const& m) {
    if (HostRole()) return PlayersIn() && PartnerTakes<M>() && SendAll(m) != 0;
    if (!ClientInSession() || !PlayerRole()) return false;
    return SendMsg(link::ToHost(), m) != 0;
}
bool SendCarAim(proto::CarAim const& m) { return SendCarMessage(m); }
bool SendCarFire(proto::CarFire const& m) { return SendCarMessage(m); }
bool SendCarDrive(proto::CarDrive const& m) { return SendCarMessage(m); }
bool SendCarUse(proto::CarUse const& m) {
    if (HostRole() || !ClientInSession() || !PlayerRole()) return false;
    return SendMsg(link::ToHost(), m) != 0;
}
bool SendCarUseAnswer(proto::CarUseAnswer const& m, int slot) {
    if (!HostRole() || slot < 1 || slot > kSlots || !SlotPeer(slot).who().conn) return false;
    return SendMsg(SlotPeer(slot).who().conn, m) != 0;
}
int FirstPlayerSlot() {
    int order[kPlayerSlots];
    return SlotsByJoinOrder(order) ? order[0] : 0;
}
bool AnyPlayerSettled() {
    if (!HostRole()) return false;
    for (Peer const& p : g.peers)
        if (p.who().conn && p.load.settled && !WithoutWorld(p)) return true;
    return false;
}
bool PartnerTakesPhysics() { return HostRole() && PlayersIn() && WorldLive() && AnyPlayerSettled() && PartnerTakes<proto::PhysicsRest>(); }
bool SendPhysics(proto::PhysicsFlight const& m) { return HostRole() && SendAll(m) != 0; }
bool SendPhysics(proto::PhysicsRest const& m) { return HostRole() && SendAll(m) != 0; }
bool PartnerTakesAiOutputs() { return HostRole() && PlayersIn() && WorldLive() && AnyPlayerSettled() && PartnerTakes<proto::AiOutputs>(); }
bool SendAiOutputs(proto::AiOutputs const& m) { return HostRole() && SendAll(m) != 0; }
APawn* ClientGrantedCompanion() {
    if (HostRole() || !g.join.active || !g.join.world.granted) return nullptr;
    return g.join.world.companion.Get();
}
uint32_t LevelActorKey(AActor* actor) { return ActorKeyHash(proto::ActorKind::LevelActor, PathOf(actor)); }
void HostForEachSyncedPawn(std::function<void(uint32_t id, APawn* pawn)> const& fn) {
    if (!HostRole()) return;
    for (HostActor const& a : g.hostActors)
        if (APawn* const p = a.pawn.Get()) fn(a.id, p);
}
void ForEachSyncedPawn(std::function<void(uint32_t id, APawn* pawn)> const& fn) {
    if (HostRole()) return HostForEachSyncedPawn(fn);
    if (!ClientInSession()) return;
    for (auto const& [id, a] : g.clientActors)
        if (APawn* const p = a.local.Get()) fn(id, p);
}
AActor* HostCarById(uint32_t id) {
    return HostRole() && id ? ActorNamed(id, std::string()) : nullptr;
}
uint32_t CarId(AActor* actor) {
    return HostRole() ? HostIdOf(actor) : ClientActorId(actor);
}
bool DriveClockMs(uint32_t* ms) {
    if (HostRole()) return *ms = static_cast<uint32_t>(NowMs() - g.startMs), true;
    if (!g.interp.haveOffset) return false;
    *ms = static_cast<uint32_t>(NowMs() + g.interp.clockOffsetMs);
    return true;
}
bool PartnerBodyAge(uint32_t stampMs, double* beyond, double* oneWay) {
    uint32_t now = 0;
    if (!DriveClockMs(&now)) return false;
    *beyond = static_cast<double>(static_cast<int32_t>(now - stampMs));
    *oneWay = PingMs(HostRole() ? Other().who().conn : link::ToHost()) / 2.0;
    return true;
}

bool PartnerPaused() {
    for (Peer const& p : g.peers)
        if (p.pause.remote) return true;
    return false;
}

bool PartnerPausedByPanel(char const* panel) {
    for (Peer const& p : g.peers)
        if (p.pause.remote && _stricmp(p.pause.remotePanel.c_str(), panel) == 0) return true;
    return false;
}

bool HackLinkUp() {
    bool const linked = HostRole() ? (PlayersIn() && link::ConnectedCount(link::Listening()) > 0 && !PartnerWithoutWorld()) : (g.join.active && PlayerRole() && g.clientWelcomed);
    return linked && WorldLive();
}

uint32_t OurWorldNumber() {
    return g.world.own;
}

void PauseReportNow(int* playersOnly, int* sentPaused) {
    PauseTick();
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    *playersOnly = world ? world->bPlayersOnly : -1;
    *sentPaused = g.pause.localSent;
}

bool WorldIsLive() {
    return WorldLive();
}

template <class M>
bool SendHackMessage(M const& m) {
    if (!HackLinkUp()) return false;
    return (HostRole() ? SendAll(m) : SendMsg(link::ToHost(), m)) != 0;
}
bool SendHack(proto::HackOpen const& m) { return SendHackMessage(m); }
bool SendMenuSound(proto::MenuSound const& m) { return SendHackMessage(m); }

bool SendOwnName() {
    bool const hosting = g.running && HostRole() && !g.join.active && PlayersIn();
    link::Conn const to = !g.running || HostRole() ? nullptr : g.join.active && g.clientWelcomed ? link::ToHost() : nullptr;
    if (!to && !hosting) return false;
    proto::PlayerName m;
    m.name = ToUtf8(names::Own());
    if (!HostRole()) g.join.helloName = m.name;
    if (!(hosting ? SendAll(m) : SendMsg(to, m))) return Log("net: WARNING our new name couldn't be sent"), false;
    Log("net: our new name sent to the %s", HostRole() ? "partner" : "host");
    return true;
}
bool SendHack(proto::HackStart const& m) { return SendHackMessage(m); }
bool SendHack(proto::HackState const& m) { return SendHackMessage(m); }
bool SendHack(proto::HackEnd const& m) { return SendHackMessage(m); }
bool SendHack(proto::HackClose const& m) { return SendHackMessage(m); }
bool SendHack(proto::HackHover const& m) { return SendHackMessage(m); }

uint32_t HostConversationRun() {
    return g.convRun;
}

int OwnSlot() {
    return HostRole() || !g.clientWelcomed ? 0 : g.join.slot;
}

bool OtherPlayerPlaying(OtherPlayer* out) {
    if (HostRole() || !g.clientWelcomed) return false;
    RosterEntry const* other = nullptr;
    for (RosterEntry const& p : g.join.roster.players)
        if (p.slot != g.join.slot && !p.companion.empty()) other = &p;
    auto* const squad = other ? static_cast<ABioPlayerSquad*>(OurPlayerSquad()) : nullptr;
    for (unsigned i = 0; squad && i < squad->Members.Count(); ++i) {
        APawn* const p = squad->Members.GetData()[i].SquadMember;
        char const* const t = p ? p->Tag.GetName() : nullptr;
        if (!t || other->companion != t) continue;
        if (out) out->slot = other->slot, out->activity = other->activity, out->companion = p;
        return true;
    }
    return false;
}

APawn* OtherPlayersCompanion() {
    OtherPlayer o;
    return OtherPlayerPlaying(&o) ? o.companion : nullptr;
}

int PartnerSlot() {
    return HostRole() && Other().who().conn ? Other().slot : 0;
}

int SlotsByJoinOrder(int (&out)[kPlayerSlots]) {
    std::fill(std::begin(out), std::end(out), 0);
    if (!HostRole()) return 0;
    std::vector<Peer const*> order;
    for (Peer const& p : g.peers)
        if (p.who().conn) order.push_back(&p);
    std::sort(order.begin(), order.end(), [](Peer const* x, Peer const* y) { return x->who().joinOrder < y->who().joinOrder; });
    for (size_t i = 0; i < order.size(); ++i) out[i] = order[i]->slot;
    return static_cast<int>(order.size());
}

bool SlotConnected(int slot) {
    return HostRole() && slot >= 1 && slot <= kSlots && SlotPeer(slot).who().conn != nullptr;
}

bool PartnerInOurWorld() {
    return HostRole() && Other().who().conn && link::ConnectedCount(link::Listening()) > 0 && !PartnerWithoutWorld() && Other().load.settled;
}

bool PlayerInOurWorld(int slot) {
    if (!HostRole() || slot < 1 || slot > kSlots) return false;
    Peer const& p = SlotPeer(slot);
    return p.who().conn && !WithoutWorld(p) && p.load.settled;
}

std::vector<APawn*> PlayersCompanions() {
    std::vector<APawn*> out;
    if (HostRole())
        for (Peer const& p : g.peers)
            if (APawn* const pawn = p.who().conn && !p.remote.suspended && !p.remote.releaseOwed ? p.remote.pawn.Get() : nullptr) out.push_back(pawn);
    return out;
}

void SendTaskKey(uint32_t interaction, uint8_t button) {
    SendMsg(link::ToHost(), proto::UiDecision{interaction, proto::UiKind::TaskKey, {button, 0, 0}});
}

bool PlayerFollowsCreation(int slot) {
    if (!HostRole() || slot < 1 || slot > kSlots) return false;
    Peer const& p = SlotPeer(slot);
    return p.who().conn && !p.joining;
}

uint32_t PlayerWorldTag(int slot, uint8_t world) {
    if (!HostRole() || slot < 1 || slot > kSlots) return 0;
    return SlotPeer(slot).who().connection << 7 | (world & proto::kWorldGeneration);
}

uint32_t PlayerEnteredTag(int slot) {
    if (!HostRole() || slot < 1 || slot > kSlots) return 0;
    Peer const& p = SlotPeer(slot);
    return p.world.peerKnown ? PlayerWorldTag(slot, p.world.peer) : 0;
}

bool PlayerResyncHeld(int slot) {
    return slot >= 1 && slot <= kSlots && HostRole() && SlotPeer(slot).who().conn && g.resync.phase == State::Resync::Phase::WaitAble && !g.resync.joining &&
           g.resync.asks.Held(slot, false);
}

bool SlotInHostWorld(int slot) {
    if (HostRole()) return PlayerInOurWorld(slot);
    if (!g.clientWelcomed) return false;
    for (RosterEntry const& r : g.join.roster.players)
        if (r.slot == slot) return r.link != proto::RosterLink::Joining;
    return false;
}

std::wstring SlotName(int slot) {
    if (slot <= 0) return names::Host();
    if (HostRole()) return slot <= kSlots ? PeerName(SlotPeer(slot)) : names::Slot(slot, "");
    if (slot == g.join.slot) return names::Own().empty() ? names::Slot(slot, "") : names::Slot(slot, ToUtf8(names::Own()));
    for (RosterEntry const& r : g.join.roster.players)
        if (r.slot == slot) return names::Slot(slot, r.name);
    return names::Slot(slot, "");
}

session::LobbyInfo Lobby() {
    session::LobbyInfo l;
    l.hosting = g.running && HostRole() && !g.join.active;
    l.joining = g.running && g.join.active && !HostRole();
    l.port = g.port;
    l.partner = l.hosting ? Other().who().conn != nullptr : l.joining && g.clientWelcomed;
    l.players = l.hosting ? PlayersIn() : 0;
    l.admitted = session::Admitted();
    link::Conn peer = l.hosting ? Other().who().conn : l.joining ? link::ToHost() : nullptr;
    if (peer && l.partner) l.pingMs = static_cast<int>(PingMs(peer));
    l.waitingForLoad = l.joining && g.join.awaitingHostLoad;
    l.waitingForSave = l.joining && g.join.awaitingSave;
    if (l.joining) l.link = g.join.link, l.refused = g.join.refused, l.address = g.join.address, l.byCode = g.join.byCode;
    if (l.hosting) l.refused = g.lobbyRefused;
    if (l.hosting)
        for (Peer const& p : g.peers)
            if (p.who().conn) l.others.push_back({p.slot, names::Filter(FromUtf8(p.who().name)), static_cast<int>(PingMs(p.who().conn))});
    if (l.joining && g.clientWelcomed)
        for (RosterEntry const& r : g.join.roster.players)
            if (r.slot != g.join.slot) l.others.push_back({r.slot, names::Filter(FromUtf8(r.name)), -1});
    return l;
}

void Status(MECoopModStatus& st) {
    MECoopModStatus out{};
    out.size = sizeof out;
    if (g.running) {
        out.role = HostRole() ? 1 : g.join.active ? 2 : 0;
        out.connected = (HostRole() && link::ConnectedCount(link::Listening()) > 0) || (g.join.active && g.clientWelcomed);
    }
    check::Verdict const& shown = ShownVerdict().sync;
    out.sync = static_cast<uint8_t>(shown.status);
    out.inScene = InScene();
    out.loadHold = g.load.holding;
    out.mismatch = shown.mismatch;
    out.verdicts = shown.checks;
    out.verdictAgeMs = shown.verdictMs ? static_cast<uint32_t>(NowMs() - shown.verdictMs) : 0xFFFFFFFFu;
    out.repairs = shown.repairs;
    out.actors = static_cast<uint32_t>(HostRole() ? g.hostActors.size() : g.clientActors.size());
    if (HostRole()) out.actorsResolved = out.actors;
    else
        for (auto const& [id, a] : g.clientActors) out.actorsResolved += a.local.Get() ? 1 : 0;
    out.setLocationFailed = g.setLocationFailed;
    out.world = g.world.own;
    APlayerController* const pc = g.join.active ? LocalPlayerController() : nullptr;
    APawn* const car = pc && pc->Pawn && pc->Pawn->IsA(ABioVehicleBase::StaticClass()) ? pc->Pawn : nullptr;
    if (car) for (auto const& [id, a] : g.clientActors) {
        if (a.local.Get() != car) continue;
        for (auto it = g.interp.buffer.rbegin(); it != g.interp.buffer.rend(); ++it) {
            proto::ActorState const* s = it->Find(id);
            if (!s) continue;
            out.carSequence = it->sequence, out.carBaseKey = s->baseKey;
            out.carHostTimeMs = it->hostTimeMs, out.carAgeMs = NowMs() + g.interp.clockOffsetMs - it->hostTimeMs;
            for (int i = 0; i < 3; ++i) out.carPlace[i] = s->place[i], out.carRotation[i] = s->rotation[i], out.carVelocity[i] = s->velocity[i];
            break;
        }
        break;
    }
    uint32_t size = std::min<uint32_t>(st.size, sizeof out);
    memcpy(&st, &out, size);
    st.size = size;
}

[[gnu::format(printf, 2, 3)]] void AddLine(std::vector<std::string>& lines, char const* format, ...) {
    char buf[256];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    lines.emplace_back(buf);
}

std::vector<std::string> StatusLines() {
    std::vector<std::string> lines;
    if (!g.running) return lines;
    double now = NowMs();
    char buf[256];
    link::Conn peer = nullptr;
    if (HostRole()) {
        std::string players;
        for (Peer const& p : g.peers)
            if (p.who().conn && link::Connected(p.who().conn)) {
                if (!peer) peer = p.who().conn;
                snprintf(buf, sizeof buf, "%sslot %d ping %u ms", players.empty() ? "" : ", ", p.slot, PingMs(p.who().conn));
                players += buf;
            }
        for (link::Conn q : link::Peers(link::Listening()))
            if (!peer && link::Connected(q)) peer = q;
        if (!players.empty()) AddLine(lines, "ME-Coop host %s: %s", kModVersion, players.c_str());
        else if (peer) AddLine(lines, "ME-Coop host %s: client connected, ping %u ms", kModVersion, PingMs(peer));
        else AddLine(lines, "ME-Coop host %s: waiting for the client", kModVersion);
    } else if (g.join.active) {
        if (!g.clientWelcomed && g.join.refused.kind != RefusedJoin::Kind::None)
            return AddLine(lines, "ME-Coop client %s: refused by the host", kModVersion), lines;
        if (!g.clientWelcomed) return AddLine(lines, "ME-Coop client %s: connecting...", kModVersion), lines;
        peer = link::ToHost();
        AddLine(lines, "ME-Coop client %s: connected, ping %u ms", kModVersion, PingMs(peer));
    } else {
        return lines;
    }
    uint32_t world = 0, pass = 0;
    uint8_t replayedWorld = 0;
    bool inPass = false;
    if (HostRole() && rec::Position(&world, &pass, &inPass)) {
        double rate = g.rates.passes.Update(pass, now);
        std::string theirs;
        for (Peer const& p : g.peers) {
            if (!p.who().conn) continue;
            if (p.present.kismetWorld == static_cast<uint8_t>(world) && p.present.pass) {
                int behind = static_cast<int>(pass) - static_cast<int>(p.present.pass);
                snprintf(buf, sizeof buf, "%sslot %d at %u (%d behind, ~%.0f ms)", theirs.empty() ? "" : ", ", p.slot, p.present.pass, behind,
                         rate > 0 ? behind * 1000.0 / rate : 0.0);
            } else {
                snprintf(buf, sizeof buf, "%sslot %d replays another world", theirs.empty() ? "" : ", ", p.slot);
            }
            theirs += buf;
        }
        if (theirs.empty()) theirs = "the client replays another world";
        Peer const& slow = PauseHolder();
        bool braked = g.pause.applied && slow.pause.remote && slow.pause.remotePanel == "CatchingUp";
        AddLine(lines, "story: world %u pass %u, %s%s", world, pass, theirs.c_str(), braked ? (", we wait for slot " + std::to_string(slow.slot) + " (its brake)").c_str() : "");
    } else if (!HostRole() && lockstep::Driven() && lockstep::ReplayedPass(&replayedWorld, &pass)) {
        g.rates.passes.Update(pass, now);
        std::string stall = lockstep::StallText();
        int behind = replayedWorld == brake::Host().kismetWorld ? static_cast<int>(brake::Host().pass) - static_cast<int>(pass) : 0;
        char lag[48] = "";
        if (brake::Now().lagKnown) snprintf(lag, sizeof lag, ", %.0f ms", std::max(0.0, brake::Now().lag) * 1000);
        if (!stall.empty()) AddLine(lines, "story: pass %u, stalled %.1f s: %s", pass, lockstep::StallSeconds(), stall.c_str());
        else AddLine(lines, "story: pass %u of the host's %u (%d behind%s)%s", pass, brake::Host().pass, std::max(0, behind), lag,
                 brake::Now().asking ? ", the host waits for us (our brake)" : "");
    } else {
        AddLine(lines, "story: %s", HostRole() ? "no records (no Kismet world yet)" : "our own world (not the host's yet)");
    }
    link::Host own = HostRole() ? link::Listening() : link::Connecting();
    if (own && peer && HostRole()) {
        AddLine(lines, "link: out %.1f KB/s, in %.1f KB/s", g.rates.bytesOut.Update(link::StatsOf(own).bytesOut, now) / 1024,
                g.rates.bytesIn.Update(link::StatsOf(own).bytesIn, now) / 1024);
        for (Peer const& p : g.peers) {
            if (!p.who().conn) continue;
            char loss[64] = "loss not measured yet";
            if (loss::Out(p.slot) >= 0) snprintf(loss, sizeof loss, "it missed %.2f %%", loss::Out(p.slot));
            AddLine(lines, "link of slot %d: %s (copies %s), our queue %zu", p.slot, loss, loss::Copying(p.slot) ? "on" : "off",
                    link::QueuedReliable(p.who().conn));
        }
    } else if (own && peer) {
        AddLine(lines, "link: out %.1f KB/s, in %.1f KB/s, our queue %zu", g.rates.bytesOut.Update(link::StatsOf(own).bytesOut, now) / 1024,
            g.rates.bytesIn.Update(link::StatsOf(own).bytesIn, now) / 1024, link::QueuedReliable(peer));
    }
    if (HostRole()) {
        unsigned received = 0, taken = 0;
        for (Peer const& p : g.peers)
            if (APawn* const companion = p.remote.pawn.Get()) {
                ++taken, received += p.remote.received;
                AddLine(lines, "companion of slot %d: %s (%s)", p.slot, SquadTag(companion).c_str(), p.remote.suspended ? "a scene: its AI" : "the player");
            }
        if (taken) AddLine(lines, "players' input %.0f/s", g.rates.remote.Update(received, now));
        else AddLine(lines, "companion: none taken");
        AddLine(lines, "actors %zu, snapshots %.0f/s out", g.hostActors.size(), g.rates.sent.Update(g.sent, now));
        AddLine(lines, "throttle %u/32", peer ? link::Throttle(peer) : 0u);
        AddLine(lines, "Kismet world %u, %.0f passes/s", world, g.rates.passes.perSecond);
    } else {
        APawn* companion = g.join.world.granted ? g.join.world.companion.Get() : nullptr;
        if (g.join.world.ownStory) AddLine(lines, "companion: a scene, we watch%s", g.join.world.hostStory ? " (the host's)" : "");
        else if (companion) AddLine(lines, "companion: %s (you)%s", SquadTag(companion).c_str(), g.join.world.hostStory ? ", the host in a scene" : "");
        else AddLine(lines, "companion: none, we watch%s", g.join.world.hostStory ? " (the host in a scene)" : "");
        unsigned resolved = 0;
        for (auto const& [id, a] : g.clientActors) resolved += a.local.Get() ? 1 : 0;
        AddLine(lines, "host actors %zu (%u resolved), snapshots %.0f/s in, delay %.0f ms%s", g.clientActors.size(), resolved,
            g.rates.received.Update(g.received, now), g.interp.delayMs, g.setLocationFailed ? ", puppet moves failed" : "");
        if (heartbeat::Clock const clock = heartbeat::HostClock(Other().slot); clock.known)
            AddLine(lines, "throttle %u/32, the host's clock ours %+.1f ms (+-%.1f)", link::Throttle(peer), clock.offsetUs / 1000.0, clock.errorUs / 1000.0);
        else AddLine(lines, "throttle %u/32, the host's clock not estimated yet", link::Throttle(peer));
        AddLine(lines, "the host's Kismet world %u, %.0f passes/s replayed", brake::Host().kismetWorld, g.rates.passes.perSecond);
    }
    return lines;
}

std::string PartnerFrameRates() {
    if (!g.running) return {};
    if (!HostRole()) return g.join.active && g.clientWelcomed ? ", the host's " + std::to_string((heartbeat::FpsTenths(g.peers[0].slot) + 5) / 10) : std::string();
    std::string out;
    for (Peer const& p : g.peers)
        if (p.who().conn) out += ", slot " + std::to_string(p.slot) + "'s " + std::to_string((heartbeat::FpsTenths(p.slot) + 5) / 10);
    return out;
}

namespace {

void HostSendConvStart(UObject* conversation, UObject* owner, UObject* target) {
    if (!HostRole() || !conversation || link::ConnectedCount(link::Listening()) == 0) return;
    auto idOf = [](UObject* o) -> uint32_t {
        for (HostActor& a : g.hostActors)
            if (a.pawn.Is(o)) return HostEnsureAnnounced(a), a.id;
        return 0;
    };
    uint32_t ownerId = idOf(owner), targetId = idOf(target);
    auto refOf = [](UObject* o) -> std::string {
        if (!o->IsA(AActor::StaticClass())) return PathOf(o);
        std::string ref = kismet::ActorRef(static_cast<AActor*>(o));
        if (!kismet::IsExactRef(ref)) Log("net host: WARNING a conversation's cast %s has no exact name (%s): player 2 won't find it, its cast check diverges", PathOf(o).c_str(), ref.c_str());
        return ref;
    };
    std::string conv = PathOf(conversation), ownerPath = owner && !ownerId ? refOf(owner) : "", targetPath = target && !targetId ? refOf(target) : "";
    proto::ConvStart m;
    m.run = ++g.convRun;
    m.ownerId = ownerId, m.targetId = targetId;
    m.conversation = conv, m.owner = ownerPath, m.target = targetPath;
    g_records.Stamp(m, true);
    Log("net host: conversation %s started, run %u (owner %s, target %s)", conv.c_str(), g.convRun, FullName(owner).c_str(), FullName(target).c_str());
}

void ClientOnConvStart(proto::ConvStart const& start) {
    State::HostConversation h;
    h.conversation = start.conversation;
    h.ownerPath = start.owner, h.targetPath = start.target;
    h.run = start.run;
    h.ownerId = start.ownerId, h.targetId = start.targetId;
    h.arrivedMs = NowMs();
    h.gap = start.at.gap;
    g.gapStarts.push_back(std::move(h));
}

UObject* ClientActorOrPath(uint32_t id, std::string const& path) {
    if (id) return ClientActorFor(id);
    if (path.empty() || path.rfind("spawned:", 0) == 0) return nullptr;
    if (kismet::IsExactRef(path)) return kismet::ResolveNamedActorRef(path);
    return ObjectByPath(path);
}

void ClientCheckConversationCast(State::HostConversation const& h) {
    ABioWorldInfo* world = World();
    UBioConversation* c = world ? world->m_oCurrentConversation : nullptr;
    if (!c || PathOf(c) != h.conversation) return;
    UObject* owner = ClientActorOrPath(h.ownerId, h.ownerPath);
    UObject* player = ClientActorOrPath(h.targetId, h.targetPath);
    bool ownerNamed = h.ownerId || !h.ownerPath.empty(), playerNamed = h.targetId || !h.targetPath.empty();
    bool ownerSame = !ownerNamed || static_cast<UObject*>(c->m_pConversationOwner) == owner;
    bool playerSame = !playerNamed || static_cast<UObject*>(c->m_pConversationPlayer) == player;
    if (ownerSame && playerSame) {
        Log("net join: conversation %s cast as on the host (owner %s, player %s)", h.conversation.c_str(), PathOf(c->m_pConversationOwner).c_str(),
            PathOf(c->m_pConversationPlayer).c_str());
        return;
    }
    Log("net join: DIVERGENCE conversation %s: owner here %s (the host's: %s), player here %s (the host's: %s)", h.conversation.c_str(),
        PathOf(c->m_pConversationOwner).c_str(), owner ? PathOf(owner).c_str() : "not found here",
        PathOf(c->m_pConversationPlayer).c_str(), player ? PathOf(player).c_str() : "not found here");
    ladder::Diverged("the host's conversation started with another cast here");
}

void ClientNoteConversationStart(UObject* conversation) {
    std::string path = PathOf(conversation);
    for (auto& h : g.gapStarts) {
        if (h.started || h.conversation != path) continue;
        h.started = true;
        Log("net join: our replay started %s, %.0f ms after the host's start came (its run %u)", path.c_str(), NowMs() - h.arrivedMs, h.run);
        conversation::NoteHostRun(h.run);
        ClientCheckConversationCast(h);
        return;
    }
    Log("net join: WARNING our replay started %s without the host's start in this gap", path.c_str());
    ladder::Diverged("our replay started a conversation the host's hasn't");
}

}

bool ReplayedToHostsScreenDown(uint8_t world, uint32_t pass) {
    auto const& screen = g.join.hostScreen;
    return screen.known && screen.world == world && screen.down && pass >= screen.downAfter;
}
constexpr char const* kScreenDownHere = "our replay is where the host's went down";

void AfterReplayedPass(uint32_t pass) {
    for (auto const& h : g.gapStarts) {
        if (h.gap > pass || h.started) continue;
        APawn* pawn = LocalPlayerController() ? LocalPlayerController()->Pawn : nullptr;
        UBioActive* modal = pawn && pawn->IsA(ABioPawn::StaticClass()) && static_cast<ABioPawn*>(pawn)->m_oBehavior ? static_cast<ABioPawn*>(pawn)->m_oBehavior->m_oCurrentModalActive : nullptr;
        Log("net join: WARNING the host's conversation %s (its run %u) didn't start here by the end of pass %u (our controller's pawn %s, its modal action %s)", h.conversation.c_str(), h.run, pass,
            PathOf(pawn).c_str(), modal ? FullName(modal->Class).c_str() : "none");
        ladder::Diverged("the host's conversation didn't start here");
        agree::NotStartedHere(h.run);
    }
    g.gapStarts.erase(std::remove_if(g.gapStarts.begin(), g.gapStarts.end(), [pass](auto const& h) { return h.gap <= pass; }), g.gapStarts.end());
    uint8_t world = 0;
    uint32_t before = 0;
    if (lockstep::ReplayedPass(&world, &before) && ReplayedToHostsScreenDown(world, pass)) loadscreen::LetGo(kScreenDownHere);
}

UObject* ConversationTarget(UObject* conversation, UObject*  , UObject* target) {
    if (HostRole() || !g.join.active || !g.clientWelcomed) return target;
    auto* c = conversation && conversation->IsA(UBioConversation::StaticClass()) ? static_cast<UBioConversation*>(conversation) : nullptr;
    std::string path = PathOf(conversation);
    for (auto const& h : g.gapStarts) {
        if (h.started || h.conversation != path || (!h.targetId && h.targetPath.empty())) continue;
        UObject* host = ClientActorOrPath(h.targetId, h.targetPath);
        if (!host) break;
        if (host != target || (c && static_cast<UObject*>(c->m_pConversationPlayer) != host && c->m_pConversationPlayer))
            Log("net join: conversation %s: the host's target %s (the game's %s, set up before: player %s, node state flags 0x%x)", path.c_str(),
                PathOf(host).c_str(), PathOf(target).c_str(), c ? PathOf(c->m_pConversationPlayer).c_str() : "-", c ? c->m_nNodeStateFlags : 0);
        if (c && c->m_pConversationPlayer && host->IsA(APawn::StaticClass())) c->m_pConversationPlayer = static_cast<APawn*>(host);
        return host;
    }
    return target;
}

void LogConversationStartPlaces(UObject* conversation) {
    ABioPlayerSquad* squad = PlayerSquad();
    if (!squad) return;
    std::string text;
    for (unsigned m = 0; m < squad->Members.Count() && m < 3; ++m) {
        APawn* p = squad->Members.GetData()[m].SquadMember;
        if (!p) continue;
        char place[256];
        snprintf(place, sizeof place, "%smember %u at (%.0f, %.0f, %.0f) yaw %d physics %u world %d base %s", text.empty() ? "" : ", ", m, p->Location.X,
                 p->Location.Y, p->Location.Z, p->Rotation.Yaw & 0xffff, p->Physics, p->bCollideWorld, p->Base ? PathOf(p->Base).c_str() : "None");
        text += place;
    }
    Log("net: the cast's places at the start of %s: %s", PathOf(conversation).c_str(), text.c_str());
}

bool OnConversation(UObject* conversation, UObject* owner, UObject* target, MECoopConversationPhase phase, bool started) {
    if (phase == MECoopConversationPhase::BeforeStart && !HostRole() && lockstep::TestRefusesStart(conversation)) return false;
    if (phase == MECoopConversationPhase::AfterStart && started) LogConversationStartPlaces(conversation);
    bool before = phase == MECoopConversationPhase::BeforeStart || phase == MECoopConversationPhase::BeforeEnd;
    if (!before && g_squadCall.depth > 0 && --g_squadCall.depth == 0) SquadCallEnd(nullptr);
    if (HostRole()) {
        if (phase == MECoopConversationPhase::AfterStart && started) HostSendConvStart(conversation, owner, target);
        static bool runningBeforeEnd = false;
        if (phase == MECoopConversationPhase::BeforeEnd) runningBeforeEnd = LocalConversation();
        if (phase == MECoopConversationPhase::AfterEnd && runningBeforeEnd && !LocalConversation())
            Log("net host: conversation run %u ended", g.convRun);
    } else if (g.join.active && g.clientWelcomed) {
        if (phase == MECoopConversationPhase::BeforeStart) {
            ABioWorldInfo* world = World();
            if (world && world->m_oCurrentConversation == conversation)
                Log("net join: WARNING %s started again while it runs here", PathOf(conversation).c_str());
        }
        if (phase == MECoopConversationPhase::AfterStart && started) ClientNoteConversationStart(conversation);
    }
    if (before) {
        bool start = phase == MECoopConversationPhase::BeforeStart;
        if (g_squadCall.depth++ == 0) {
            ABioWorldInfo* world = World();
            SquadCallBegin(start ? "its start" : "its end", start ? conversation : world ? world->m_oCurrentConversation : nullptr, false);
        } else {
            counters::Add("net: squad call:", std::string(start ? "a start" : "an end") + " inside the game's call");
            if (g_squadCall.nested++ < 20)
                Log("net: squad call: %s inside the game's call (depth %d), one swap for both", start ? "a start" : "an end", g_squadCall.depth);
        }
    }
    return true;
}

void OnSquadLoop(MECoopSquadLoop loop, UObject* conversation, bool before) {
    int const which = static_cast<int>(loop);
    if (before) {
        if (g_squadLoop.depth++ > 0) return;
        ++g_squadLoop.reached[which];
        g_squadLoop.began = !g_squadCall.active;
        if (!g_squadLoop.began) {
            ++g_squadLoop.underHold[which];
            return;
        }
        bool const actionState = loop == MECoopSquadLoop::ActionStateStep || loop == MECoopSquadLoop::ActionStateConversationStart;
        SquadCallBegin(actionState ? "the action-state loop" : "the conversation's loop", conversation, actionState);
        if (g_squadCall.active) ++g_squadLoop.begun[which];
    } else if (--g_squadLoop.depth == 0 && g_squadLoop.began) {
        g_squadLoop.began = false;
        SquadCallEnd(nullptr);
    }
}

bool LoadWaiting() {
    return g.load.holding || g.join.awaitingHostLoad;
}

bool AwaitingHostSave() {
    return !HostRole() && g.join.active && g.join.awaitingSave;
}

bool InScene() {
    return LocalStoryMode() || LocalConversation();
}

bool IsHost() {
    return HostRole();
}

bool InTalkOrCutscene() {
    if (LocalConversation()) return true;
    return (StoryModeCode() & (proto::kStoryModeConversation | proto::kStoryModeCinematic | proto::kStoryModeMovie)) != 0;
}

bool Spectating() {
    auto const& w = g.join.world;
    bool const between = w.requested || (!w.leftTag.empty() && w.offered && !w.refused.count(w.offered));
    return !HostRole() && g.join.active && g.clientWelcomed && Other().load.settled && !LoadWaiting() && !w.granted && !between && !JoinInScene() &&
           !kismetbox::CreditsRunning();
}

std::wstring HackWatchersHeading() {
    if (!HostRole()) return text::W(text::Id::WatchingHeading, {names::Host()});
    size_t n = 0;
    std::wstring const who = PeerNames([](Peer const& p) { return !WithoutWorld(p); }, &n);
    return text::W(n > 1 ? text::Id::PlayersWatching : text::Id::WatchingHeading, {n ? who : names::Partner()});
}

bool HostPlayersWatching(std::wstring* heading) {
    if (!HostRole() || LoadWaiting() || LocalStoryMode() || kismetbox::CreditsRunning()) return false;
    size_t n = 0;
    std::wstring const who = PeerNames(
        [](Peer const& p) { return !WithoutWorld(p) && p.load.settled && !p.remote.pawn.Kept() && (!p.offered || p.offerTurnedDown); }, &n);
    if (!n) return false;
    *heading = text::W(n > 1 ? text::Id::PlayersWatching : text::Id::WatchingHeading, {who});
    return true;
}

bool RemotePaused() {
    return g.pause.applied;
}

char const* CloseOurMenu(char const* why) {
    return CloseMenuNow(why);
}

bool RemotePausedByPauser() {
    return g.pause.applied && g.pause.form == State::Pause::Form::Pauser;
}

bool PlayingOurCompanion() {
    return OurControllerOnOurCompanion(LocalPlayerController());
}

APawn* OurPlayedCompanion() {
    if (g_playerSwap.active) return g_playerSwap.real;
    APlayerController* const pc = LocalPlayerController();
    return OurControllerOnOurCompanion(pc) ? pc->Pawn : nullptr;
}

void CoverStandUp(APawn* pawn) {
    if (pawn && pawn->IsA(ABioPawn::StaticClass())) StandUpFromCover(static_cast<ABioPawn*>(pawn), true);
}

bool PawnIsDead(APawn* pawn) {
    return pawn && IsDead(pawn);
}

bool ProgressionApplying() {
    return g_progressionApplying;
}

bool IsSquadInventory(UObject* inventory) {
    ABioPlayerSquad* squad = inventory ? PlayerSquad() : nullptr;
    return squad && inventory == squad->m_Inventory;
}

void HostNotices(std::vector<proto::ProgressionNotice>&& notices, char const* call) {
    if (!HostRole() || !Other().who().conn) return;
    HostProgressionSent& sent = g.hostProgression;
    for (proto::ProgressionNotice& n : notices) {
        if (sent.notices.size() >= proto::kMaxProgressionNotices) {
            Log("net host: WARNING a notice of our %s dropped: %zu since our last progression stamp", call, sent.notices.size());
            return;
        }
        if (sent.noticeLines++ < 60)
            Log("net host: our %s posted a notice: type %d, context %d, icon %d, quantity %d, min %d, max %d, title %d \"%s\": to the client with our next stamp", call,
                n.type, n.context, n.icon, n.quantity, n.quantityMin, n.quantityMax, n.titleRef, n.title.c_str());
        sent.notices.push_back(std::move(n));
    }
}

bool InPlayerSquad(APawn* pawn) {
    ABioPlayerSquad* squad = pawn ? PlayerSquad() : nullptr;
    if (!squad) return false;
    for (unsigned i = 0; i < squad->Members.Count(); ++i)
        if (squad->Members.GetData()[i].SquadMember == pawn) return true;
    return false;
}

bool InPlotSetter() {
    return plothook::g_plotSetterDepth > 0;
}

bool OurMissionHackOpened() {
    bool const opened = std::exchange(g_clientMissionHack.opened, false);
    return !HostRole() && opened && g_clientMissionHack.interaction && g_clientMissionHack.step.Kept() && flash::FindPanel("SkillGame");
}

bool InHostsWorld() {
    return ClientInSession() && !ClientLoading() && lockstep::Driven();
}

proto::PartnerActivity PartnerActivity(int slot) {
    return (HostRole() ? SlotPeer(slot) : g.peers[0]).pause.remoteActivity;
}

APawn* PartnersCompanion(int slot) {
    return HostRole() ? SlotPeer(slot).remote.pawn.Get() : nullptr;
}

int PlayerSlotOf(APawn* pawn) {
    if (!HostRole() || !pawn) return 0;
    for (Peer const& p : g.peers)
        if (p.remote.pawn.Get() == pawn) return p.slot;
    return 0;
}

uint32_t PartnersCompanionId(int slot) {
    Peer const& p = SlotPeer(slot);
    return HostRole() && p.remote.pawn.Get() ? p.remote.id : 0;
}

std::string KnockdownState(APawn* pawn) {
    if (!pawn || !pawn->IsA(ABioPawn::StaticClass())) return "no BioPawn";
    auto* p = static_cast<ABioPawn*>(pawn);
    UBioPawnBehavior* const b = p->m_oBehavior;
    char text[512];
    if (b)
        snprintf(text, sizeof text, "abilities ALL %d Queue %d Stack %d Powers %d, recover state %u, abilities off for the get-up %u, recovery %u, physics %u, modal %s",
                 b->m_nALLEnabled, b->m_nQueueEnabled, b->m_nStackEnabled, b->m_nPowersEnabled, p->m_eRagdollRecoverState,
                 static_cast<unsigned>(p->m_bRagdollRecoveryDisabledAIAbilities), static_cast<unsigned>(p->m_bEnableRagdollRecovery), p->Physics,
                 FullName(b->m_oCurrentModalActive).c_str());
    else
        snprintf(text, sizeof text, "no behaviour, recover state %u, physics %u", p->m_eRagdollRecoverState, p->Physics);
    return text;
}

PartnerBlock PartnerActionBlock(int slot) {
    Peer const& p = SlotPeer(slot);
    if (!HostRole() || !p.who().conn || !p.remote.pawn.Get()) return PartnerBlock::NoCompanion;
    if (LocalStoryMode() || p.remote.suspended) return PartnerBlock::Scene;
    if (g.resync.phase == State::Resync::Phase::Saving || g.resync.phase == State::Resync::Phase::Sent) return PartnerBlock::Saving;
    ABioWorldInfo* world = World();
    if (!world || world->bTriggeredGameOver || g_companionGameOverOwed) return PartnerBlock::GameOver;
    return PartnerBlock::None;
}

bool PartnerTakesCompanion(int slot) {
    if (!HostRole()) return g.join.active && g.join.squadIndex != kNoCompanion;
    Peer const& p = SlotPeer(slot);
    return p.who().conn && p.companionSlot != kNoCompanion;
}

std::string PartnerCharacter(int slot) {
    return HostRole() ? SlotPeer(slot).character : std::string();
}

void ChooseCompanion(int slot, std::string const& tag, bool marked) {
    if (!HostRole() || slot < 1 || slot > kSlots || tag.empty()) return;
    Peer& p = SlotPeer(slot);
    if (!p.who().conn || p.companionSlot == kNoCompanion) return;
    p.chosen = tag, p.character = tag, p.chosenBefore.clear(), p.picked = marked;
    std::string before;
    for (HostActor const& a : g.hostActors)
        if (a.kind == proto::ActorKind::SquadMember && a.pawn.Get() && a.tag == tag) p.chosenBefore.push_back(a.id), before += " " + std::to_string(a.id);
    Log("net host: %s chose %s at the squad screen's confirm (%s): offered once the screen's rebuild brings it into our squad, nobody "
        "before (the chosen state; its pawns now:%s)",
        slot == 2 ? "player 3" : "player 2", tag.c_str(), marked ? "an F's mark: its own pick" : "the screen's default mark", before.empty() ? " none" : before.c_str());
    HostOffer(slot == 2 ? "player 3's choice at the squad screen" : "player 2's choice at the squad screen");
}

std::string SaveSystemBusy() {
    static char const* const names[] = {"nothing",      "load",       "save",           "delete",           "create career",
                                        "delete career", "careers scan", "saves scan",   "free space query", "prepare save",
                                        "delete prepared save", "profile save", "profile load"};
    USFXEngine* engine = SaveEngine();
    if (!engine) return "no engine";
    std::string busy;
    for (unsigned char a = 1; a < sizeof names / sizeof *names; ++a) {
        USFXEngine_execIsPerformingSaveAction_Parms p;
        p.eAction = a;
        CallFunction(engine, L"IsPerformingSaveAction", &p, true);
        if (p.ReturnValue) busy += (busy.empty() ? "" : ", ") + std::string(names[a]);
    }
    return busy;
}

unsigned PartnerSilentSeconds(Peer const& p) {
    return silence::SilentSeconds(HostRole() ? p.who().conn : link::ToHost());
}

char const* PartnerRole(Peer const& p) {
    return !HostRole() ? "the host" : p.slot == 2 ? "player 3" : "player 2";
}

void SetPlayersAdmitted(int players) {
    int const admitted = players - 1;
    if (admitted < 1 || admitted > kSlots) return Log("net players: %d isn't a session's size (2 or 3: the host and one or two players)", players);
    if (admitted == session::Admitted()) return Log("net players: %d (the host and %d admitted), as before", players, admitted);
    session::SetAdmitted(admitted);
    Log("net players: %d now (the host and %d admitted; %d in)", players, admitted, HostRole() ? PlayersIn() : 0);
}

void SetTestHostWait(unsigned seconds) {
    if (!silence::SetTestCountdown(seconds)) return;
    if (link::Conn peer = HostRole() ? Other().who().conn : link::ToHost()) {
        link::SetDeadline(peer, silence::LinkTimeoutMs());
        Log("net test: the partner's deadline %u ms", silence::LinkTimeoutMs());
    }
}

void EndLostPartner(Peer& p) {
    link::Conn const peer = HostRole() ? p.who().conn : link::ToHost();
    if (HostRole()) Log("net: the link lost (our countdown ran out): no menu opened, our game plays on alone");
    inbox::Drop(peer);
    if (HostRole()) {
        HostPlayerLeft(p, proto::LeaveReason::LostConnection, true);
        if (peer) handshake::Forget(peer), link::DropSilent(peer, proto::DisconnectData(proto::DisconnectReason::Dropped));
        HostPeerGone(peer, PeerOf(peer));
        return;
    }
    PartnerEndedNotice(text::W(text::Id::PlayerLostConnection, {names::Host()}), "signaloff", names::Host());
    ClientMainMenuOwed("the host didn't answer");
    g.join.link = session::LobbyInfo::Link::Lost;
    if (peer) link::DropSilent(peer, proto::DisconnectData(proto::DisconnectReason::Dropped));
    ClientSessionEnd("the host didn't answer");
    g.clientWelcomed = false;
}

void EndSilentPartner(Peer& p, double now) {
    Log("net stall: WARNING %s hasn't answered for %u ms (our pause held %.1f s, its countdown ran out): the session ends as a lost "
        "connection",
        PartnerRole(p), silence::SilentMs(HostRole() ? p.who().conn : link::ToHost()), (now - silence::Of(p.slot).heldSinceMs) / 1000);
    EndLostPartner(p);
}

void EndMissingPartners(double waitedMs) {
    for (Peer& p : g.peers) {
        if (HostRole() ? !SyncWaitsFor(p) || (PeerHere(p) && !p.load.waitLoading) : &p != &g.peers[0]) continue;
        Log("net: WARNING %s hasn't come to the start point of %s in the %.0f s we waited: its part of the session ends as a lost connection",
            PartnerRole(p), g.load.map.c_str(), waitedMs / 1000);
        EndLostPartner(p);
    }
}

char const* StallNotWatching(Peer const& p) {
    link::Conn peer = HostRole() ? p.who().conn : link::ToHost();
    if (!peer || !link::Connected(peer)) return "the session ended";
    if (!HostRole() && g_hostLoadingAtMs) return "the host's game is loading";
    if (HostRole() ? WithoutWorld(p) || g.resync.phase != State::Resync::Phase::None : !g.clientWelcomed || ClientLoading())
        return "player 2 joins or loads";
    if (PauseLoading() || !p.load.settled || (!HostRole() && g.load.holding)) return "a load or a sync point";
    return nullptr;
}

void StallTick(double now) {
    auto const where = [] {
        uint8_t replayedWorld = 0;
        uint32_t pass = 0, kismetWorld = 0;
        bool inPass = false;
        if (HostRole()) rec::Position(&kismetWorld, &pass, &inPass);
        else lockstep::ReplayedPass(&replayedWorld, &pass), kismetWorld = replayedWorld;
        return "our pass " + std::to_string(pass) + " of world " + std::to_string(kismetWorld) + ", " + (InTalkOrCutscene() ? "in a scene" : "in play");
    };
    auto const look = [&](Peer& p) {
        link::Conn const conn = HostRole() ? p.who().conn : link::ToHost();
        if (silence::Tick(p.slot, conn, PartnerRole(p), StallNotWatching(p), now, where)) EndSilentPartner(p, now);
    };
    if (!HostRole()) return look(g.peers[0]);
    for (Peer& p : g.peers) look(p);
}

text::GameId const* PanelDoing(char const* panel) {
    static std::pair<char const*, text::GameId> const panels[] = {
        {"SkillGame", text::GameId::PlayerIsHacking},
        {"Options", text::GameId::PlayerInOptions},
        {"Save", text::GameId::PlayerInSaveMenu},
        {"Load", text::GameId::PlayerInLoadMenu},
        {"Quit", text::GameId::PlayerDecidingToLeave},
        {"Invite", text::GameId::PlayerInviting},
    };
    for (auto const& [tag, id] : panels)
        if (_stricmp(panel, tag) == 0) return &id;
    return nullptr;
}

std::wstring PartnerPageNotice(char const* panel, int slot) {
    text::GameId const* doing = PanelDoing(panel);
    return doing ? text::W(*doing, {SlotName(slot)}) : std::wstring();
}

uint8_t RosterPage(int slot) {
    if (HostRole() || !g.clientWelcomed) return mecoop::record::kNoOwnPage;
    for (RosterEntry const& p : g.join.roster.players)
        if (p.slot == slot) return p.page;
    return mecoop::record::kNoOwnPage;
}

double RelayedCountdownUntilMs() {
    Peer const& p = g.peers[0];
    return !HostRole() && p.pause.remote && p.pause.remoteBy && _stricmp(p.pause.remotePanel.c_str(), "NotResponding") == 0
               ? static_cast<double>(p.pause.remoteCountdownTickMs)
               : 0;
}

bool PartnerMenuOpen() {
    return std::any_of(g.peers.begin(), g.peers.end(), [](Peer const& p) { return (HostRole() ? p.who().conn != nullptr : &p == &g.peers[0]) && p.pause.remoteWheel; });
}

Peer& PauseNoticePeer() {
    if (!HostRole()) return Other();
    for (Peer& p : g.peers)
        if (p.who().conn && p.pause.remote) return PauseHolder();
    for (Peer& p : g.peers)
        if (p.who().conn && p.pause.remoteWheel) return p;
    return Other();
}

std::wstring PauseWho(Peer const& p) {
    if (HostRole()) return PlayersIn() > 1 ? PeerName(p) : names::Other();
    return p.pause.remoteBy ? SlotName(p.pause.remoteBy) : names::Other();
}

menuwords::Say WheelsSay(bool weWatch) {
    int playing = 1 + (!HostRole() && !weWatch), watching = weWatch;
    if (HostRole()) {
        for (Peer const& p : g.peers)
            if (p.who().conn) ++(p.remote.id == 0 ? watching : playing);
    } else
        for (RosterEntry const& p : g.join.roster.players)
            if (p.slot != g.join.slot && p.link != proto::RosterLink::Joining) ++(p.companion.empty() ? watching : playing);
    return menuwords::For(weWatch, playing, watching);
}

bool PartnerPauseNotice(std::wstring* heading, std::wstring* line, bool* away) {
    *away = false, heading->clear(), line->clear();
    Peer& np = PauseNoticePeer();
    if (PartnerSilentSeconds(np)) return false;
    std::wstring const who = PauseWho(np);
    uint8_t mode = np.pause.remoteMode;
    if (g.pause.applied || !np.pause.remoteWheel) {
        if (!np.pause.remoteBy && _stricmp(np.pause.remotePanel.c_str(), "CatchingUp") == 0) return false;
        if (_stricmp(np.pause.remotePanel.c_str(), "FocusLost") == 0) return *heading = who, *away = true, true;
        if (_stricmp(np.pause.remotePanel.c_str(), "NotResponding") == 0)
            return *heading = text::W(text::Id::PlayerNotResponding, {who}),
                   *line = np.pause.remoteCountdownTickMs ? text::W(text::Id::DroppingThemIn) : text::W(text::GameId::AwayHint), true;
        if (np.pause.remoteBy && _stricmp(np.pause.remotePanel.c_str(), "CatchingUp") == 0)
            return *heading = text::W(text::Id::WaitingFor, {who}), *line = text::W(text::Id::TheirGameCatchingUp), true;
        if (_stricmp(np.pause.remotePanel.c_str(), "Resync") == 0)
            return *heading = text::W(text::Id::WaitingFor, {who}), *line = text::W(text::Id::TheirGameStillLoading), true;
        if (text::GameId const* doing = PanelDoing(np.pause.remotePanel.c_str()))
            return *heading = text::W(*doing, {who}),
                   *line = text::W(_stricmp(np.pause.remotePanel.c_str(), "SkillGame") == 0 && hackwatch::ViewUp() ? text::GameId::PausedUntilDoneSeeLive
                                                                                                                     : text::GameId::PausedUntilDone),
                   true;
    } else {
        mode = np.pause.remoteWheelMode;
    }
    switch (mode) {
        case 2:
        case 3:
        case 4:
            if (!g.pause.applied && !g.pause.ours) return false;
            if (g.pause.applied && (HostRole() || np.pause.remoteUnit != proto::PausedUnit::Wheels)) break;
            switch (WheelsSay(g.pause.applied)) {
                case menuwords::Say::HostPaused: break;
                case menuwords::Say::Everyone: return *heading = text::W(text::Id::GamePaused), *line = text::W(text::Id::EveryoneHasMenuOpen), true;
                case menuwords::Say::EveryonePlaying: return *heading = text::W(text::Id::GamePaused), *line = text::W(text::Id::EveryonePlayingHasMenuOpen), true;
            }
            break;
        default: break;
    }
    return *heading = text::W(text::Id::PlayerPausedGame, {who}), *line = text::W(text::Id::PausedUntilContinue), true;
}

bool HostLoadingNow() {
    if (HostRole() || !g_hostLoadingAtMs || !PlayerRole() || !link::Connected(link::ToHost())) return false;
    return link::HeardSilentMs(link::ToHost()) >= 1000;
}

constexpr double kLoadWaitShowMs = 1000;
bool CatchUpNotice(std::wstring* heading, std::wstring* line, std::wstring* hint) {
    heading->clear(), line->clear(), hint->clear();
    static double waitSinceMs = 0;
    if (LoadWaitWords(heading, line, hint)) {
        double const now = NowMs();
        if (!waitSinceMs) waitSinceMs = now;
        if (now - waitSinceMs < kLoadWaitShowMs) return false;
        return true;
    }
    waitSinceMs = 0;
    if (HostLoadingNow()) return *heading = text::W(text::Id::HostGameLoading, {names::Host()}), *line = text::W(text::Id::ContinueOnceDone), true;
    if (HostRole()) {
        Peer const& slow = PauseHolder();
        if (!g.pause.applied || _stricmp(slow.pause.remotePanel.c_str(), "CatchingUp") != 0) return false;
        *heading = text::W(text::Id::WaitingFor, {PeerName(slow)});
        *line = slow.brakes.cantKeepUp ? text::W(text::GameId::TheirGameCantKeepUp) : text::W(text::Id::TheirGameCatchingUp);
        return true;
    }
    static std::string logged;
    static unsigned lines = 0;
    bool const behind = !brake::Now().asking && brake::Now().lag > brake::kOnS && !brake::Now().cantWhy.empty();
    if (!behind) logged.clear();
    else if (logged != brake::Now().cantWhy && lines < 50)
        ++lines, logged = brake::Now().cantWhy,
            Log("net brake: lag %.1f s, behind the host with no brake (%s): the notice says catching up", brake::Now().lag, brake::Now().cantWhy.c_str());
    if (!brake::Now().asking && !behind) return false;
    *heading = text::W(text::GameId::CatchingUp);
    *line = text::W(text::GameId::YourGameCatchingUpWith, {names::Host()});
    return true;
}

bool ResyncHeldFor(Peer const& p) {
    return PlayerResyncHeld(p.slot) && g.resync.asks.Apart(p.slot, false);
}

notice::LinkFacts FactsOf(Peer& np, link::Conn conn) {
    notice::LinkFacts f;
    f.slot = np.slot, f.conn = conn;
    f.settling = !WorldLive() || !np.load.settled || g.load.holding || ClientLoading();
    if (HostRole()) HostLinkFigures(np, &f.pingMs, &f.loss);
    else f.pingMs = heartbeat::HostPingMs(Other().slot), f.loss = heartbeat::HostLoss(Other().slot);
    f.silent = PartnerSilentSeconds(np) && !silence::Of(np.slot).watching && !HostLoadingNow();
    f.apart = !InTalkOrCutscene() && (HostRole() ? np.sync.partnerAwaitsSave || ResyncHeldFor(np) : ladder::Marked() || ladder::ResyncAsked());
    f.resyncWaitsForLoad = DesignerNoSave();
    f.who = HostRole() ? PeerName(np) : names::Other();
    return f;
}

bool ConnectionNotice(notice::Words* words) {
    std::vector<notice::LinkFacts> links;
    if (!HostRole()) {
        if (link::ToHost()) links.push_back(FactsOf(g.peers[0], link::ToHost()));
        return notice::LinkWords(false, links, words);
    }
    int order[kSlots];
    int const players = SlotsByJoinOrder(order);
    for (int i = 0; i < players; ++i) links.push_back(FactsOf(SlotPeer(order[i]), SlotPeer(order[i]).who().conn));
    return notice::LinkWords(true, links, words);
}

void SetOrderedHold(unsigned ms) {
    inbox::HoldOrdered(ms);
    if (ms) Log("net hold: our next ordered message and those after it for %u ms are handled at the hold's end (test)", ms);
}

void SetCopiesForced(int forced) {
    copies::Force(forced);
}

void SetCheckEvery(int ms) {
    if ((ms > 0 ? ms : 0) == g_checkEveryMs) return;
    g_checkEveryMs = ms > 0 ? ms : 0;
    g.sync.nextCheckMs = 0;
    Log("net: state checks every %d ms (tests)", g_checkEveryMs ? g_checkEveryMs : kStateCheckIntervalMs);
}

void SetCheckDump(bool on) {
    check::SetDump(on);
    Log("net checkdump: %s", on ? "on (a check's differing items written to dumps)" : "off");
}

void SetTestKeepAis(bool on, bool released) {
    bool const was = std::exchange(g_testKeepAis, on);
    if (on) return Log("net test: this game keeps its puppets' AIs at a level's unload");
    if (!was) {
        if (released) Log("net test: keepais release: the plant isn't armed, nothing kept to let go");
        return;
    }
    g_aisSeenAtCollection = ~0u;
    Log("net test: this game lets its kept puppets' AIs go: the sweep ends those of pawns gone");
}

void SetTestPauseSkip(unsigned n) {
    g_testPauseSkip = n, g_testPauseSkipLeft = 0, g_testPauseSkipAnswers = kismetbox::HostBoxAnswers();
    Log("net test: %s", n ? "our pause reports skipped for a few ticks after our next box answer" : "no pause report skipped");
}

void SetTestNoClear(unsigned n) {
    if (n == g_testNoClear) return;
    g_testNoClear = n;
    Log("net test: %s", n ? "the next followed resets of the player's input skipped (the freeze's check)" : "no reset skipped");
}

void BeginOurPossess() {
    ++g_share.ourPossess;
}

void EndOurPossess() {
    if (g_share.ourPossess > 0) --g_share.ourPossess;
}

void SetTestKnockNoEnd(bool on) {
    if (on != g_testKnockNoEnd) g_testKnockNoEnd = on, g_testKnockNoEndSaid = {}, Log("net test: knockdowns %s", on ? "not ended by us" : "ended by us again");
}
void SetTestKnockNoStay(bool on) {
    if (on != g_testKnockNoStay) g_testKnockNoStay = on, Log("net test: our copy of a player's companion %s", on ? "doesn't stay down" : "stays down again");
}

void SetTestNoBase(uint32_t id) {
    if (id == g_testNoBase) return;
    g_testNoBase = id;
    if (id) Log("net test: our driven pawn of id %u unbased after each drive (the placement's check)", id);
    else Log("net test: no pawn unbased");
}

void SetTestCoverRefused(unsigned applies) {
    g_testCoverRefused = applies;
    Log("net test: our next %u puppet cover applies taken as refused by the game (the puppets' cover check)", applies);
}

void SetTestRed(unsigned checks) {
    if (!check::TestRed(checks)) return;
    Log("net test: our next %u checks see the scripts part differ, every item equal", checks);
}

void JoinFromHostSave(char const* why) {
    if (HostRole() || !g.clientWelcomed || !PlayerRole()) return;
    g.join.awaitingHostLoad = false, g.join.awaitingSave = true, g.join.newCareer = true;
    SendMsg(link::ToHost(), proto::ResyncRequest{proto::ResyncAsk::NoWorld});
    Log("net join: no world of the host's here (%s): we join with its save, once its game can save", why);
}

void SetTestModVersion(std::string const& text) {
    std::string const now = text == "off" ? std::string() : text;
    if (now == g_testModVersion) return;
    g_testModVersion = now;
    Log("net test: our intro names %s", g_testModVersion.empty() ? "our own ME-Coop release" : ("ME-Coop " + g_testModVersion).c_str());
}

void SetTestProtocol(unsigned protocol) {
    uint16_t const now = protocol <= 0xffff ? static_cast<uint16_t>(protocol) : 0;
    if (now == g_testProtocol) return;
    g_testProtocol = now;
    if (now) Log("net test: our connect and intro name protocol v%u (ours v%u)", static_cast<unsigned>(now), static_cast<unsigned>(proto::kCoreVersion));
    else Log("net test: our connect and intro name our own protocol v%u", static_cast<unsigned>(proto::kCoreVersion));
}

void SetTestGame(unsigned game) {
    uint8_t const now = game <= 0xff ? static_cast<uint8_t>(game) : 0;
    if (now == g_testGame) return;
    g_testGame = now;
    if (now) Log("net test: our intro names game %u (ours %u)", static_cast<unsigned>(now), static_cast<unsigned>(proto::kGame));
    else Log("net test: our intro names our own game %u", static_cast<unsigned>(proto::kGame));
}

void SetTestGameProtocol(unsigned protocol) {
    uint16_t const now = protocol <= 0xffff ? static_cast<uint16_t>(protocol) : 0;
    if (now == g_testGameProtocol) return;
    g_testGameProtocol = now;
    if (now) Log("net test: our intro names game protocol v%u (ours v%u)", static_cast<unsigned>(now), static_cast<unsigned>(proto::kVersion));
    else Log("net test: our intro names our own game protocol v%u", static_cast<unsigned>(proto::kVersion));
}

void SetTestNoTravel(bool on) {
    if (on == g_testNoTravel) return;
    g_testNoTravel = on;
    if (on) Log("net test: our next started load of the host's save leaves no travel");
}

void SetTestStartDelay(unsigned ms) {
    if (ms == g_testStartDelayMs) return;
    g_testStartDelayMs = ms;
    if (!ms) return Log("net: test: our next start point on time again");
    Log("net: test: our next start point comes %u ms late (a slow load)", ms);
}

void SetTestStartWait(unsigned seconds) {
    if (seconds == g_testStartWaitS) return;
    g_testStartWaitS = seconds;
    Log("net test: we wait %.0f s at a start point", seconds ? seconds * 1.0 : kStartWaitMs / 1000);
}

void SetTestWaitStep(unsigned ms) {
    if (ms == std::exchange(g_testWaitStepMs, ms)) return;
    Log("net test: the loading screen's line changes its number every %u ms of a wait (0: the seconds left)", ms);
}

void SetTestSignsLimit(unsigned seconds) {
    if (seconds == std::exchange(g_testSignsLimitS, seconds)) return;
    signs::SetLimit(SignsLimitMs());
    Log("net test: a load of ours gives signs of life for %u s of its stands", SignsLimitMs() / 1000);
}

void SetTestNoPawn(bool on) {
    if (on == g_testNoPawn) return;
    g_testNoPawn = on;
    if (on) Log("net test: our next world's controller lets go of its pawn once its match started");
}

void SetTestLoadFail(bool on) {
    if (on == g_testLoadFail) return;
    g_testLoadFail = on;
    Log("net test: our next resync load %s", on ? "is issued under a name with no record" : "as usual");
}

void SetTestSaveCharacterUnblocked(bool on) {
    if (on == g_blocks.saveCharacterOff) return;
    g_blocks.saveCharacterOff = on;
    Log("net test: our character save step %s", on ? "runs unblocked (the block's red)" : "blocked in a session as usual");
}

void SetTestLoseParting(bool on) {
    link::SetLoseParting(on);
    if (on) Log("net test: our parting word to a player our deadline drops isn't sent");
}

void SetTestCut(bool on) {
    if (!link::SetCut(on)) return;
    Log("net test: %s", on ? "every datagram we receive dropped (a cut link: both sides' timeouts end the session)" : "the cut link mended");
}

void SetTestPossessFail(bool on) {
    g_testPossessFail = on;
    if (on) Log("net test: our next grant's possess is taken as refused");
}

void SetTestUseOff(bool on) {
    g_testUseOff.armed = on;
    if (on) Log("net test: the next use this game starts has its object switched off");
}

void SetSceneHold(unsigned frames) {
    g_sceneHoldFrames = frames;
    if (frames) copies::DropKept();
    if (frames) return Log("net hold: the host's next story mode waits %u of our frame starts more on our receiving, once (test)", frames);
    unsigned const released = inbox::EndFrameHolds();
    Log("net hold: off%s", released ? " (the held story mode goes on)" : "");
}

void SetConditions(int latencyMs, int lossPercent) {
    g.latencyMs = latencyMs;
    g.lossPercent = lossPercent;
    Log("net: latency %d ms, loss %d%%", latencyMs, lossPercent);
}

void LogStats() {
    unsigned resolved = 0;
    for (auto const& [id, a] : g.clientActors) resolved += a.local.Get() ? 1 : 0;
    Log("net: sent %u received %u dropped %u buffered %zu delayed %zu held %u setLocationFailed %u, "
        "welcomed %d; host tracks %zu (announced %u, gone %u), client knows %zu (resolved %u)",
        g.sent, g.received, g.dropped, g.interp.buffer.size(), g.delayed.size(), g.interp.held, g.setLocationFailed,
        g.clientWelcomed ? 1 : 0, g.hostActors.size(), g.announced, g.gone, g.clientActors.size(), resolved);
    inbox::LogDelay();
    if (!g.interp.buffer.empty()) {
        double now = NowMs();
        Log("net interp: buffer host time %.0f..%.0f ms, render time %.0f (offset %.0f, delay %.0f ms)",
            g.interp.buffer.front().hostTimeMs, g.interp.buffer.back().hostTimeMs,
            now + g.interp.clockOffsetMs - g.interp.delayMs, g.interp.clockOffsetMs, g.interp.delayMs);
    }
    Log("net world: ours %u, the other side's %u%s (newest seen %u); messages not sent %u, not sent to a client without our world %u, "
        "dropped as older %u, dropped as not synced %u",
        g.world.own, Other().world.peer, Other().world.peerKnown ? "" : " (none synced yet)", Other().world.newestPeer, g.world.droppedSource, g.world.withheld,
        g.world.droppedStale, g.world.droppedUnsynced);
    Log("net freeze: steps on Shepard routed to our controller %u (targets changed in their call %u); the input share counted %u, reset %u, "
        "the host's resets followed %u (skipped by a test %u), flips %u",
        steps::Routed(), steps::RoutedChanged(), g_share.counted, g_share.resets, g_share.followed, g_share.skipped, g_share.flips);
    Log("net areas: %zu streaming area volumes; wall stopped our companion %u times (%u frames), replayed units moved it %u times; "
        "companion brought to Shepard %u times (no free spot %u); our companion put back from out of the world %u times; disabled doors: "
        "the companion brought in %u times (no free spot %u), on Shepard's side %u times",
        g.areas.volumes.size(), g.wall.stops, g.wall.frames, g.wall.unitMoves, g.areas.catchUps, g.areas.catchUpFailed,
        g.areas.voidPutBacks, g.areas.doorLocks, g.areas.doorLockFailed, g.areas.doorLockInside);
    Log("net combat: client hits sent %u, our own TakeDamage not run here %u; host hits applied %u, dropped %u", g_combat.hitsSent, g_combat.ownNotRun, g_combat.hitsApplied, g_combat.hitsDropped);
    Log("net combat: fire states sent %u, applied %u; host: companion's own shots not run %u, the client's hits with no weapon's place %u; "
        "client: weapon hits at no place %u", g_combat.fireSent, g_combat.fireApplied, g_combat.companionShotsZeroed, g_combat.hitsNoPlace,
        g_combat.hitsWeaponNoPlace);
    Log("net fire this world: sent %u, applied %u; not sent: overheated %u, no instigator %u, not synced %u, partner without the world "
        "%u, our world not live %u, at no place %u; received not taken %u, no copy %u, an empty place %u; relayed %u",
        g_combat.fire.sent, g_combat.fire.applied, g_combat.fire.overheated, g_combat.fire.noInstigator, g_combat.fire.notSynced,
        g_combat.fire.noWorld, g_combat.fire.notLive, g_combat.fire.noPlace, g_combat.fire.notTaken, g_combat.fire.noCopy,
        g_combat.fire.emptyPlace, g_combat.fire.relayed);
    Log("net fire this world: the shooter's weapon state written %u times; before it our copy would have refused %u on(s) for its own "
        "overheat, its heat was off by more than 1 at %u (at most %.1f), its has-fired other at %u",
        g_combat.fire.stateWritten, g_combat.fire.refusedOwnOverheat, g_combat.fire.heatDrift, g_combat.fire.heatDriftMax, g_combat.fire.hasFiredDiffer);
    Log("net combat: host hits in passes recorded %u; client's taken in their call %u (deaths told at the unit's end %u), applied at the pass's end %u, "
        "ours in a unit with no host hit there zeroed %u",
        g_combat.hitsRecorded, g_combat.hitsTakenInUnit, g_combat.unitDeaths, g_combat.hitsAppliedLate, g_combat.unitHitsNone);
    Log("net combat: host damage noted %u, stamped %u (no stream to place it in %u); client replayed %u (guarded %u, killed %u), dropped %u, "
        "refs missing %u",
        g_combat.damageNoted, g_combat.damageSent, g_combat.damageUnplaced, g_combat.damageReplayed, g_combat.replayGuarded,
        g_combat.replayKills, g_combat.damageDropped, g_combat.refMisses);
    Log("net aim: %zu driven pawns aim with the other side's aim; GetBaseAimRotation answered %u times, aim pose ticks %u",
        g.drivenAim.size(), g_aimAnswered, g_aimPoses);
    Log("net shots: our aims traced %u (an actor named %u, from the last shot's hit %u), ShotAims sent %u (%u aims), the other side's taken %u; the other side's shots "
        "aimed at our copy of its target %u, at its world point %u; left to the game: no aim from the shooter %u, its target not here %u, "
        "the measurement's baseline %u",
        g_shotAimsMade, g_shotAimsTarget, g_shotAimsFromHit, g_shotAimsSent, g_shotAimEntriesSent, g_shotAimEntriesTaken, g_shotAnswers.answered,
        g_shotAnswers.world, g_shotAnswers.noAim, g_shotAnswers.notHere, g_shotAnswers.baseline);
    shots::LogStats();
    knockwatch::LogStats();
    Log("net player swap: %u Kismet updates saw Shepard as our controller's pawn, ended early %u, begun again after a mode change %u, "
        "possession changed during one %u, without a form controller %u, our companion's controller not ours %u, controller functions watched %zu",
        g_playerSwap.swaps - g_playerSwap.resumed, g_playerSwap.endedEarly, g_playerSwap.resumed, g_playerSwap.changed, g_playerSwap.noForm,
        g_playerSwap.notOurs, g_playerSwap.watched.size());
    Log("net squad call: %u calls, %u members held by fields, ended early %u, changed during one %u, without an AI %u, "
        "not ours %u, nested calls %u, functions watched %zu, handed over for the game's possession change %u, our companion without a controller %u",
        g_squadCall.calls, g_squadCall.members, g_squadCall.endedEarly, g_squadCall.changed, g_squadCall.noAi, g_squadCall.foreign,
        g_squadCall.nested, g_squadCall.watched.size(), g_squadCall.handedOver, g_squadCall.orphaned);
    Log("net squad loops (reached, under a conversation's hold, held here): a \"disable combat\" step %u %u %u; a conversation's start %u %u %u; its end %u %u %u; an entry's start from its update %u %u %u",
        g_squadLoop.reached[0], g_squadLoop.underHold[0], g_squadLoop.begun[0], g_squadLoop.reached[1], g_squadLoop.underHold[1], g_squadLoop.begun[1],
        g_squadLoop.reached[2], g_squadLoop.underHold[2], g_squadLoop.begun[2], g_squadLoop.reached[3], g_squadLoop.underHold[3], g_squadLoop.begun[3]);
    Log("net movers: %zu named, %zu names collided, %u levels walked, the longest walk %.2f ms", movers::All().byKey.size(), movers::All().collided.size(), movers::All().levels, movers::All().longestMs);
    Log("net bodies: held %u, reported %u, removed when neither saw them %u, destroyed sent %u, destroyed here %u, not found %u; death "
        "effects' ends removing their actor %u, ours held %u, taken by the host's removal %u, held now %zu",
        g_corpseStats.held, g_corpseStats.reported, g_corpseStats.removedBoth, g_corpseStats.sent, g_corpseStats.destroyedHere,
        g_corpseStats.notFound, g_deathEffectEnds, g_deathEffectHeld, g_deathEffectTaken, g_heldRemovals.size());
    steps::LogStats();
    Log("net pause: local sent %d, remote %d, applied %d (sent %u, received %u)", g.pause.localSent, Other().pause.remote,
        g.pause.applied, g.pause.sent, g.pause.received);
    Log("net frames: frame starts %u, engine frame ends %u (their work waited for a live world in %u), world frames %u", g.frameStarts,
        g.frameEnds, g.frameEndsNotLive, g.frames);
    if (g.join.active) {
        Log("net join: requested %d granted %d controlled id %u, sent %u, Shepard id %u applied %u held %u", g.join.world.requested,
            g.join.world.granted, g.join.world.controlledId, g.join.sent, g.join.world.shepardId, g.join.shepardApplied, g.interp.held);
        Log("net join: spectating: %u passes, %u without our Shepard, %u without host state for him, %u driven (scene %d)",
            g.join.spectatePasses, g.join.spectateNoShepard, g.join.spectateNoSample, g.join.spectateDriven, g.join.world.spectateScene);
    }
    for (Peer const& pl : g.peers) {
        if (pl.remote.pawn.Kept()) Log("net interp (remote companion of slot %d): delay %.0f ms", pl.slot, pl.remote.interp.delayMs);
        if (APawn* const companion = pl.remote.pawn.Get())
            Log("net: remote companion of slot %d, id %u: received %u applied %u held %u, speed %.0f, at (%.0f, %.0f, %.0f), epoch %u "
                "(forced moves %u, sweeps driven back %u in %u frames, stale states dropped %u)",
                pl.slot, pl.remote.id, pl.remote.received, pl.remote.applied, pl.remote.interp.held, pl.remote.lastSpeed, companion->Location.X,
                companion->Location.Y, companion->Location.Z, pl.remote.epoch, pl.remote.forcedMoves, pl.remote.sweeps, pl.remote.sweepFrames,
                pl.remote.staleEpoch);
    }
}

void LogLatent(std::string const& running) {
    if (!running.empty()) {
        kismet::ForEachLoadedObject([&](USequenceObject* o) {
            if (!o->IsA(USequenceOp::StaticClass()) || kismet::ClassShortName(o) != running) return true;
            auto* op = static_cast<USequenceOp*>(o);
            if (!op->bActive) return true;
            std::string targets;
            if (op->IsA(USequenceAction::StaticClass()))
                for (unsigned k = 0; k < static_cast<USequenceAction*>(op)->Targets.Count(); ++k)
                    targets += (targets.empty() ? "" : ", ") + PathOf(static_cast<USequenceAction*>(op)->Targets.GetData()[k]);
            Log("net latent: running %s (targets: %s)", PathOf(op).c_str(), targets.empty() ? "none" : targets.c_str());
            return true;
        });
        return;
    }
    struct Count {
        unsigned loaded = 0, active = 0, mirrored = 0;
    };
    std::map<std::string, Count> classes;
    kismet::ForEachLoadedObject([&](USequenceObject* o) {
        if (!o->IsA(USequenceOp::StaticClass()) || o->IsA(USequence::StaticClass())) return true;
        auto* op = static_cast<USequenceOp*>(o);
        if (!op->bLatentExecution) return true;
        Count& c = classes[kismet::ClassShortName(op)];
        ++c.loaded;
        c.active += op->bActive ? 1 : 0;
        c.mirrored += rec::StepEndsAtHosts(op) ? 1 : 0;
        return true;
    });
    for (auto const& [cls, c] : classes) Log("net latent: %-40s %4u loaded, %3u running, %4u end at the host's", cls.c_str(), c.loaded, c.active, c.mirrored);
    steps::LogClasses();
}

void LogAnim(std::string const& arg) {
    char what[16] = {}, who[32] = {}, watch[16] = {};
    if (sscanf(arg.c_str(), "%*s %15s %31s %15s", what, who, watch) >= 2 && std::string(what) == "power") {
        APawn* p = nullptr;
        uint32_t id = 0;
        if (std::string(who) == "ours") p = LocalPlayerController() ? LocalPlayerController()->Pawn : nullptr, id = p ? (HostRole() ? HostIdOf(p) : ClientActorId(p)) : 0;
        else if (sscanf(who, "%u", &id) == 1) {
            if (HostRole()) {
                for (HostActor const& a : g.hostActors)
                    if (a.id == id) p = a.pawn.Get();
            } else if (auto it = g.clientActors.find(id); it != g.clientActors.end()) p = it->second.local.Get();
        }
        animbranch::PowerNodes now;
        if (!p || !animbranch::ReadPower(p, &now)) return Log("anim now: power: no BioPawn with a mesh for %s", who);
        Log("anim now: power id %u %s: %d nodes, %d off idle, %d with no animation, %d additives, %d off primary, stuck %d: %s", id, PathOf(p).c_str(), now.count,
            now.offIdle, now.bare, now.additives, now.additiveOff, now.Stuck() ? 1 : 0, now.text.c_str());
        if (std::string(watch) == "watch") animbranch::WatchPowerAfter("a test's arm", p, false);
        return;
    }
    auto line = [](uint32_t id, APawn* p) {
        animbranch::Inputs in;
        if (animbranch::Read(p, &in, true)) Log("anim now: id %u %s: %s", id, PathOf(p).c_str(), animbranch::Describe(in).c_str());
    };
    if (HostRole())
        for (HostActor const& a : g.hostActors) line(a.id, a.pawn.Get());
    else
        for (auto const& [id, a] : g.clientActors) line(id, a.local.Get());
}

void LogActors() {
    static char const* const kKinds[] = {"player", "squad", "level"};
    Snapshot const* latest = g.interp.buffer.empty() ? nullptr : &g.interp.buffer.back();
    for (auto const& [id, a] : g.clientActors) {
        proto::ActorState const* s = latest ? latest->Find(id) : nullptr;
        APawn* const pawn = a.local.Get();
        std::string local = pawn ? PathOf(pawn) : "UNRESOLVED";
        Log("  id %-3u %-6s %-58s -> %-58s %s%s%s", id, kKinds[static_cast<int>(a.kind)],
            a.kind == proto::ActorKind::SquadMember ? ("squad[" + std::to_string(a.squadIndex) + "]").c_str() : a.path.c_str(),
            local.c_str(),
            s ? ("(" + std::to_string(static_cast<int>(s->place[0])) + ", " + std::to_string(static_cast<int>(s->place[1])) + ")" +
                 (s->baseKey ? " rel" : "")).c_str()
              : "-",
            a.hostSequence ? (" host: phys " + std::to_string(a.hostPhysics) + " coll " + CollisionText(a.hostCollision)).c_str() : " host: -",
            a.puppet ? (" puppet applied " + std::to_string(a.applied) + (a.goneHidden ? " GONE" : "") +
                        " interfered: ctrl " + std::to_string(a.repossessed) +
                        " phys " + std::to_string(a.hold.physicsFound)).c_str()
                     : "");
    }
}

constexpr size_t kWorldMinStepFlag = 0x38c;

void StartPointTick(double now);
void ClientMainMenuTick();
void Work(double now);

void ClientLoadGivenUp(char const* why) {
    if (g.join.active && g.clientWelcomed) return ClientResyncGiveUp(why);
    g.resync.clientPhase = State::Resync::ClientPhase::None;
    Log("net join: our load of the host's save ends with no host to tell (%s)", why);
}

void ClientLoadTick() {
    auto& r = g.resync;
    if (r.clientPhase != State::Resync::ClientPhase::Loading) {
        r.travelDueAt = r.controllerDueAt = 0;
        return;
    }
    if (r.travelDueAt && g.frameStarts >= r.travelDueAt) {
        r.travelDueAt = 0;
        if (g.load.mapLoads == r.mapLoadsAtReturn) {
            UEngine* engine = GEngine ? *GEngine : nullptr;
            UGameEngine* game = engine && engine->IsA(UGameEngine::StaticClass()) ? static_cast<UGameEngine*>(engine) : nullptr;
            FString const* url = game ? &game->TravelURL : nullptr;
            std::string const travel = url && url->Length() && url->Chars()[0] ? ToUtf8(std::wstring_view(url->Chars(), url->Length())) : std::string();
            Log("net join: resync %u: our load started; its travel at our next frame start: %s", r.sequence, travel.empty() ? "none" : travel.c_str());
            if (game && travel.empty()) {
                g.load.clearing = false, g.load.careerStarting = false;
                EndingWorldGoesOn();
                return ClientLoadGivenUp("our load of the host's save set no travel (its Load failed)");
            }
        }
    }
    if (r.controllerDueAt && g.frameStarts >= r.controllerDueAt) {
        r.controllerDueAt = 0;
        if (!LocalPlayerController()) return ClientLoadGivenUp("our load of the host's map made no player controller");
    }
}

namespace {

bool g_testBleedOutStays = false;
unsigned g_bleedOutMoves = 0;

bool BleedOutEnabled(UBioPawnBehavior* b) {
    return b && b->m_bIsBleedOutEnabled;
}

ABioPawn* BleedOutOwner() {
    APawn* shepard = Shepard();
    if (!shepard || !shepard->IsA(ABioPawn::StaticClass())) return nullptr;
    bool const player2 = !HostRole() && g.join.active && g.clientWelcomed && !g_testBleedOutStays;
    if (!player2) return static_cast<ABioPawn*>(shepard);
    APlayerController* pc = LocalPlayerController();
    APawn* own = pc ? pc->Pawn : nullptr;
    if (!own || !own->IsA(ABioPawn::StaticClass()) || (own != shepard && !InPlayerSquadMembers(own))) return nullptr;
    return static_cast<ABioPawn*>(own);
}

void MoveBleedOut(ABioPawn* from, ABioPawn* to) {
    bool wasBleeding = false;
    uint32_t parms[2] = {0, 0};
    if (UBioPawnBehavior* b = from ? from->m_oBehavior : nullptr) {
        wasBleeding = b->m_bIsBleedingOut;
        if (wasBleeding && b->m_PawnAttributes) {
            float const health = b->m_PawnAttributes->m_HealthCurrent;
            CallFunction(b, L"RecoverFromBleedOut", nullptr, true);
            b->m_PawnAttributes->m_HealthCurrent = health;
        }
        CallFunction(b, L"EnableBleedOut", parms, true);
    }
    parms[0] = 1;
    CallFunction(to->m_oBehavior, L"EnableBleedOut", parms, true);
    if (g_bleedOutMoves++ < 40)
        Log("net: the low-health effect moves from %s (bleeding %d) to %s (health %.0f)", from ? PathOf(from).c_str() : "no pawn", wasBleeding ? 1 : 0,
            PathOf(to).c_str(), to->m_oBehavior->m_PawnAttributes ? to->m_oBehavior->m_PawnAttributes->m_HealthCurrent : -1.f);
}

void BleedOutTick() {
    if (ClientLoading()) return;
    ABioPawn* owner = BleedOutOwner();
    if (!owner || !owner->m_oBehavior || BleedOutEnabled(owner->m_oBehavior)) return;
    ABioPawn* holder = nullptr;
    ForEachPawn([&](APawn* p) {
        if (!holder && p != owner && p->IsA(ABioPawn::StaticClass()) && BleedOutEnabled(static_cast<ABioPawn*>(p)->m_oBehavior))
            holder = static_cast<ABioPawn*>(p);
    });
    MoveBleedOut(holder, owner);
}

}

void SetTestBleedOutStays(bool on) {
    if (on == g_testBleedOutStays) return;
    g_testBleedOutStays = on;
    Log("net test: the low-health effect %s", on ? "stays on Shepard's puppet (the move's red)" : "follows our player's pawn as usual");
}

void AnimWatchTick() {
    if (!WorldLive() || ClientLoading()) return;
    animbranch::PowerWatchTick();
    if (HostRole()) {
        for (HostActor const& a : g.hostActors)
            if (APawn* const p = a.pawn.Get()) animbranch::Watch(DriverOf(p) ? "host copy" : "host", a.id, p);
        return;
    }
    if (!g.join.active || !g.clientWelcomed) return;
    for (auto const& [id, a] : g.clientActors)
        if (APawn* const p = a.hostDropped ? nullptr : a.local.Get()) animbranch::Watch(g.join.world.companion.Is(p) ? "join own" : "join", id, p);
}

void ClientStandsStillTick(double now) {
    if (HostRole() || !g.join.active || !g.clientWelcomed) return;
    ladder::StandsStill(now, OtherSideHere(), ClientInResync(), lockstep::HeldInHostsEndedWorld(), true);
}

char const* StartScreenEnds() {
    if (!ClientInSession()) return "no session of ours";
    if (!g.load.startWait) return "the host isn't awaited at this map's start";
    if (g.load.startPending) return ladder::Marked() ? "our game diverged before its start point" : nullptr;
    if (lockstep::HostWorldOver()) return "the host left this world";
    uint8_t world = 0;
    uint32_t pass = 0;
    if (!lockstep::ReplayedPass(&world, &pass)) return "our world runs no passes of the host's";
    if (ReplayedToHostsScreenDown(world, pass)) return kScreenDownHere;
    if (!g.join.hostScreen.known || g.join.hostScreen.world != world) return "the host isn't at this world's start";
    if (ladder::Marked() && lockstep::StalledForGood()) return "our replay diverged and stands";
    APlayerController* pc = LocalPlayerController();
    if (!pc || !pc->WorldInfo) return "no player of ours";
    if (pc->WorldInfo->bPlayersOnly || pc->WorldInfo->Pauser) return "our game is paused";
    return nullptr;
}

void HostTellsMapStart() {
    static uint32_t toldWorld = 0;
    if (!HostRole() || g.load.startPending || !loadscreen::MapLoadScreenUp()) return;
    uint32_t world = 0, pass = 0;
    bool inPass = false;
    rec::Position(&world, &pass, &inPass);
    if (!TellHostLoading(pass)) return;
    link::Flush(link::Listening());
    if (std::exchange(toldWorld, world) != world) Log("net host: our loading screen is still up after the meeting at %s: the players told our game loads", g.load.map.c_str());
}

void FrameStart() {
    g_destroyedPawns.clear();
    if (!g_optionsApplies.empty()) {
        Log("net: WARNING %zu of our Options screen's applies still open at a frame start (their returns not seen): cleared", g_optionsApplies.size());
        g_optionsApplies.clear();
    }
    g_scriptRemoved.clear();
    HostSavesRescanTick();
    OwnOptionsTick(NowMs());
    OwnGameTick();
    OwedProfileTick();
    optionspage::FrameStart(ClientInSession(), !ClientInSession() && !g_own.captured);
    BleedOutTick();
    bool const session = (HostRole() && Other().who().conn) || ClientInSession();
    profileread::SessionMovieModeOff(session, session ? (HostRole() ? "player 2 accepted" : "the host's welcome") : "no session");
    ClientMainMenuTick();
    HostStoryEndTick();
    storygame::CreditsCloseTick();
    if (link::Closing()) ServiceClosingHosts(false);
    if (!g.running && !g_handover) casts::FrameStart(false), grenades::FrameStart(false);
    if (g_handover || !g.running) return;
    ++g.frameStarts;
    if (HostRole()) HostCompanionGameOverTick();
    HostStasisTick();
    if (g.load.minStepDue) {
        g.load.minStepDue = false;
        if (GWorld && *GWorld) {
            *reinterpret_cast<int*>(reinterpret_cast<BYTE*>(*GWorld) + kWorldMinStepFlag) = 1;
            Log("net: the minimum step after the meeting at %s", g.load.map.c_str());
        }
    }
    double now = NowMs();
    LoadTick(now);
    if (!HostRole()) ClientLoadTick();
    if (g_testNoPawn && g.load.startPending && g.load.matchStarted == g.world.own) {
        APlayerController* pc = LocalPlayerController();
        if (pc && pc->Pawn) {
            g_testNoPawn = false;
            unsigned char parms[16] = {};
            CallFunction(pc, L"UnPossess", parms, true);
            Log("net: test: our controller let go of its pawn after our world's match started (pawn now %s)", pc->Pawn ? "still there" : "none");
        }
    }
    StartPointTick(now);
    loading::Frame(!g.load.inMapLoad && !g.load.newWorld && g.load.ready && !g.load.startPending);
    if (WorldLive()) ElevatorLinesTick(now);
    hackwatch::SenderTick();
    if (!HostRole()) ClientPuppetFallTick();
    if (!HostRole()) ClientPuppetStasisTick();
    Work(NowMs());
    if (g.frameEnded) g.frameEnded = false, FrameEndWork();
    ClientEnsureForm();
    HostProgressionScan();
    if (HostRole()) loot::HostStampCrates();
    if (!HostRole() && g.join.active && g.clientWelcomed && !ClientLoading()) ClientReleaseEquip();
    casts::FrameStart(ClientLoading());
    grenades::FrameStart(ClientLoading());
    lockstep::FrameStart(ClientLoading());
    ClientStandsStillTick(NowMs());
    ClientHoldUnnamed();
    AnimWatchTick();
    ClientStasisTick();
    ControlsTick();
    ClientNamesWait();
    HostTellsMapStart();
}

bool LevelBeingShown() {
    if (levelstate::ShowUnderWay()) return true;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (!world) return false;
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
        ULevelStreaming* l = world->StreamingLevels.GetData()[i];
        if (l && l->bShouldBeLoaded && levelstate::StageOf(l) == levelstate::Stage::ShowAsked && (l->LoadedLevel || levelstate::LoadInFlight(l)) && !levelstate::NothingBrings(l)) return true;
    }
    return false;
}

void ClientMainMenuTick() {
    if (std::exchange(g_leaveAsked, false)) {
        if (HostRole()) return Log("net host: our player ends the session while another player holds the game"), Stop();
        notice::DropEnded("our player leaves by the way out");
        ClientMainMenuOwed("our player left while another player held the game");
        Stop();
    }
    if (g_mainMenu.issued) {
        if (!MainMenuUp()) return;
        g_mainMenu = {};
        notice::EndedAgain(8000, "player 2's main menu is up after the session's end");
        return Log("net: our main menu is up after the session's end");
    }
    if (!g_mainMenu.owed || HostRole()) return;
    if (g.join.active && g.clientWelcomed) return;
    if (ClientLoading() || g.load.inMapLoad || g.load.clearing) return;
    char const* const why = g_mainMenu.why;
    if (MainMenuUp() || MenuMap(g.load.map)) return g_mainMenu = {}, Log("net: the session ended (%s) at our main menu: nothing to leave", why);
    if (!g_hostWorldKept) return g_mainMenu = {}, Log("net: the session ended (%s) in a world of our own: we stay in it", why);
    if (LevelBeingShown()) {
        if (g_mainMenu.levelsSince == 0) {
            g_mainMenu.levelsSince = NowMs();
            Log("net: our game goes back to its main menu once our levels are shown");
        }
        return;
    }
    if (g_mainMenu.levelsSince != 0) Log("net: our levels are shown after %.0f ms: our quit to the main menu goes on", NowMs() - g_mainMenu.levelsSince);
    std::string const map = g.load.map;
    Stop();
    bool const issued = ConsoleCommand(L"defer open EntryMenu", nullptr);
    if (issued) *reinterpret_cast<uint32_t*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kEngineFlagsRva) |= kReturnToMenuFlag;
    g_mainMenu.owed = false, g_mainMenu.issued = issued;
    if (!issued) return Log("net: WARNING the session ended (%s): our quit to the main menu couldn't be issued (no player controller): we stay in %s", why,
                            map.c_str());
    Log("net: the session ended (%s): our game goes back to its main menu from %s (the game's own quit to it)", why, map.c_str());
}

void StartPointTick(double now) {
    if (!g.load.startPending) return;
    APlayerController* pc = LocalPlayerController();
    AWorldInfo* world = pc ? pc->WorldInfo : nullptr;
    if (world && !g.load.clearing && !pc->Pawn && g.load.matchStarted == g.world.own && !g.load.noPawnLogged) {
        g.load.noPawnLogged = true;
        Log("net: WARNING map %s not at its start point: our player has no pawn after our world's match started (nothing brings one)", g.load.map.c_str());
        if (!HostRole()) ladder::Diverged("our player has no pawn after our world's match started: our start point can't come");
        else HostLoadFailed("our player has no pawn after our world's match started");
    }
    if (HostRole() && world && !g.load.hostLoadFailed) {
        std::string const& held = rec::OldWorldHeld();
        if (!held.empty() && _stricmp(held.substr(0, held.find('.')).c_str(), g.load.map.c_str()) == 0)
            HostLoadFailed("the old world outlived our load of the same map");
    }
    if (world && !g.load.clearing && !MapLoaded(world, pc) && !g.load.lateLogged && now - g.load.sinceMs > 10000) {
        g.load.lateLogged = true;
        if (!pc->Pawn) Log("net: map %s not at its start point after %.0f ms: our player has no pawn", g.load.map.c_str(), now - g.load.sinceMs);
        for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i) {
            ULevelStreaming* l = world->StreamingLevels.GetData()[i];
            if (!l || !levelstate::Coming(levelstate::StageOf(l))) continue;
            Log("net: map %s not at its start point after %.0f ms: level %s still coming", g.load.map.c_str(), now - g.load.sinceMs,
                l->PackageName.GetName() ? l->PackageName.GetName() : "?");
            LevelStateLines(l, "the start point waits for it");
        }
    }
    if (!world || !MapLoaded(world, pc)) return;
    if (unsigned const delay = std::exchange(g_testStartDelayMs, 0u)) {
        Log("net: test: our start point of %s held %u ms (a slow load)", g.load.map.c_str(), delay);
        for (double const until = NowMs() + delay; NowMs() < until;) {
            inbox::Service(true, NowMs());
            inbox::Service(false, NowMs());
            Sleep(1);
        }
        if (!g.load.startPending || !g.load.startCancel.empty())
            return Log("net: test: the held start point of %s is over before its end (%s)", g.load.map.c_str(),
                       g.load.startCancel.empty() ? "a new load" : g.load.startCancel.c_str());
    }
    g.load.startPending = false;
    g.load.ready = true;
    rec::OnStartPoint();
    if (HostRole()) HostBuildTable("our start point");
    auto connected = [] { return HostRole() ? link::ConnectedCount(link::Listening()) > 0 && !g.join.active : g.clientWelcomed; };
    Log("net: map %s at its start point after %.0f ms (world time %.2f, story time %.2f)", g.load.map.c_str(), now - g.load.sinceMs,
        world->TimeSeconds, GameTime());
    if (APawn* pawn = pc->Pawn) {
        Log("net: our player %s at (%.1f, %.1f, %.1f) yaw %d at the start point", PathOf(pawn).c_str(), pawn->Location.X, pawn->Location.Y,
            pawn->Location.Z, pawn->Rotation.Yaw);
        if (!HostRole() && g.join.active && g.clientWelcomed) lockstep::HoldPlayerForLevels(pawn);
    }
    if (!connected()) return;
    signs::Arrived(g_testSignsLimitS ? SignsLimitMs() : kArrivedSignsMs);
    SendMapReady(HostRole() ? nullptr : link::ToHost());
    if (!g.load.startWait) return;
    auto otherThere = [] { return OtherSideHere(); };
    char const* cause = g.load.startResync ? "both load the same save" : "both travel";
    if (!otherThere()) {
        Log("net: waiting for partner at the start point of %s (%s, resync %u)", g.load.map.c_str(), cause, g.load.startResync);
    }
    double nextLine = now + 10000;
    std::array<int, kSlots + 1> told{};
    double const limitMs = g_testStartWaitS ? g_testStartWaitS * 1000.0 : kStartWaitMs;
    double waitedMs = 0, lookedMs = NowMs();
    g.load.startWaiting = true;
    while (!otherThere() && connected() && g.load.startCancel.empty()) {
        Peer const* const missing = HostRole() ? PeerNotHere() : nullptr;
        int const left = SecondsShown(limitMs - waitedMs);
        SayWhoMisses(missing ? PeerName(*missing) : names::Other(), left);
        if (HostRole()) TellWhoIsHere(told, left);
        if (char const* why = HostRole() ? PartnerWithoutWorld() : nullptr) {
            g.load.startCancel = why;
            break;
        }
        if (!HostRole() && g.load.startResync && g.load.startResync == g.load.hostGaveUp) {
            g.load.startCancel = "the host gave this resync up";
            break;
        }
        inbox::Service(true, NowMs());
        inbox::Service(false, NowMs());
        double const looked = NowMs();
        waitedMs += std::min(looked - std::exchange(lookedMs, looked), 500.0);
        if (waitedMs >= limitMs && !otherThere() && connected() && g.load.startCancel.empty()) {
            EndMissingPartners(waitedMs);
            waitedMs = 0;
            continue;
        }
        Sleep(1);
        if (NowMs() >= nextLine) {
            nextLine += 10000;
            Log("net: still waiting for partner at the start point of %s after %.0f s (%s)", g.load.map.c_str(), (NowMs() - now) / 1000, cause);
        }
    }
    g.load.startWaiting = false;
    loadscreen::EndWaitLine();
    double waited = NowMs() - now;
    if (otherThere()) Log("net: the other side is at the start point too (waited %.0f ms)", waited);
    else if (!connected()) Log("net: the partner left while we waited at the start point of %s (%.0f ms); going on alone", g.load.map.c_str(), waited);
    else Log("net: the wait at the start point of %s ends after %.0f ms: %s", g.load.map.c_str(), waited, g.load.startCancel.c_str());
    g.load.startCancel.clear();
    g.load.minStepDue = true;
}

void Tick() {
    if (g_handover) return;
    if (!g.running) return;
    double now = NowMs();
    static double nextTick = 0;
    if (now < nextTick) return;
    nextTick = now + 2;
    if (g.lastTickMs && now - g.lastTickMs > 250) {
        Log("net: no tick for %.0f ms (remote paused %d, frame ends %.0f ms ago)", now - g.lastTickMs, Other().pause.remote,
            now - g.lastFrameEndMs);
    }
    g.lastTickMs = now;
    inbox::Receive();
}

void Work(double now) {
    inbox::Service(true, now);
    inbox::Service(false, now);
    if (now >= g.nextSnapshotMs) {
        g.nextSnapshotMs = now + kSnapshotIntervalMs;
        HostSendSnapshot(now);
    }
    SendHeartbeat(now);
    if (HostRole()) HostSendRoster();
    if (g.recordsStopped) {
        g.recordsStopped = false;
        if (HostRole() && Other().who().conn && g.resync.phase == State::Resync::Phase::None) HostResyncStart("our records to the client stopped", false);
        else g.resync.asks.Everyone();
    }
    HostProgressionScan();
    if (now >= g.nextApplyMs) {
        g.nextApplyMs = now + kApplyIntervalMs;
        bool clientLoading = !HostRole() && g.resync.clientPhase != State::Resync::ClientPhase::None;
        ClientReleaseDelayed(now);
        if (!clientLoading && !HostRole() && g.join.active && g.clientWelcomed) ClientBlockAutoSave(true);
        if (!HostRole() && g.join.active && g.clientWelcomed && lockstep::Driven()) g.clientWasDriven = true;
        if (!clientLoading) ClientTutorialsGate(!HostRole() && g.join.active && g.clientWelcomed);
        animbranch::DrivesBegin();
        for (Peer& p : g.peers) HostApplyRemote(p, now);
        if (!clientLoading) JoinTick(now);
        loot::SessionTick();
        hacks::SessionTick();
        StallTick(now);
        PauseTick();
        if (HostRole() && link::ConnectedCount(link::Listening()) > 0 && now >= g.sync.nextCheckMs && CheckPlayersSettled()) {
            g.sync.nextCheckMs = now + (g_checkEveryMs ? g_checkEveryMs : kStateCheckIntervalMs);
            check::Send();
        }
        if (g.castLogMs && now >= g.castLogMs) {
            g.castLogMs = 0;
            LogMatineeCast(HostRole() ? "host" : "join");
        }
        if (HostRole()) conversation::Tick();
        if (HostRole()) HostSendPointing();
        else ClientSendPointer(g.join.active && g.clientWelcomed && !clientLoading && PlayerRole());
        if (g.join.active && g.clientWelcomed && !clientLoading) {
            if (lockstep::Driven()) ClientProgressionAfterMenu(), ClientProgressionJoins();
            ClientHeldMoveTick();
            ClientVoidTick();
            conversation::Tick();
        }
        if (HostRole())
            for (Peer& p : g.peers) HostVoidTick(p);
    }
}

void OnScriptReturn(UObject*, FFrame* stack) {
    if (!g_optionsApplies.empty() && g_optionsApplies.back() == stack) g_optionsApplies.pop_back();
    if (!g_hostUsedCall.frame || stack != g_hostUsedCall.frame || stack->Node != g_used) return;
    bool const used = g_hostUsedCall.result && (*static_cast<uint32_t*>(g_hostUsedCall.result) & 1u);
    bool const squadCall = g_hostUsedCall.squadCall;
    g_hostUsedCall = {};
    if (squadCall) SquadCallEnd(nullptr);
    counters::Add("net host: Used's result", used ? "TRUE" : "FALSE");
}

bool OnProfileSave(int argument) {
    return ProfileSaveAnswer(argument);
}

wayout::Held HeldNow() {
    if ((!HostRole() && !PlayerRole()) || !PauseConnected() || ClientLoading()) return {};
    if (AnyStallHeld()) return {wayout::Kind::Silent, -1};
    int slot = 0;
    if (screens::PartnerPageWaited(&slot)) return {wayout::Kind::Page, slot};
    Peer const& p = PauseHolder();
    if (!p.pause.remote || p.pause.remoteUnit == proto::PausedUnit::Wheels) return {};
    if (heldleave::Up() ? p.pause.remoteUnit != proto::PausedUnit::None && !g.pause.unitHold : !(g.pause.applied && g.pause.form == State::Pause::Form::Pauser))
        return {};
    char const* const panel = p.pause.remotePanel.c_str();
    int const holder = HostRole() ? p.slot : p.pause.remoteBy;
    if (_stricmp(panel, "NotResponding") == 0) return {wayout::Kind::Silent, holder};
    if (_stricmp(panel, "CatchingUp") == 0 || _stricmp(panel, "Resync") == 0) return {wayout::Kind::CatchingUp, holder};
    return {wayout::Kind::Pause, holder};
}
void LeaveWhileHeld() { g_leaveAsked = true; }

}

namespace movers {

uint32_t KeyOfActor(AActor* actor) { return net::LevelActorKey(actor); }
bool Named(AInterpActor const* actor) { return actor->bPawnCanBaseOn; }
std::function<bool(AActor*)> LeftOut() {
    return [crosshair = galaxy::Crosshair()](AActor* mover) { return mover == crosshair; };
}

}

namespace riders {
bool FarMove(AActor* actor, FVector const& to, bool attached) {
    return GWorld && *GWorld && FarMoveActorTarget()(*GWorld, actor, &to, 0, 1, attached ? 1 : 0) != 0;
}
}
