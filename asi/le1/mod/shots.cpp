// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "shots.hpp"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>

#include "LESDK/Headers.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/lockstep/placement.hpp"
#include "core/lockstep/kismet.hpp"
#include "net.hpp"

using namespace mecoop;

namespace shots {
namespace {

constexpr uintptr_t kWeaponVtable = 0x1315460;
constexpr size_t kTraceSlot = 0x918;
constexpr uintptr_t kTraceRva = 0xc62d40;
constexpr size_t kTraceInfoSize = 0x58, kHitPointAt = 0x28, kHitActorAt = 0x4c;
using TraceFn = void (*)(void* weapon, void* entry, FVector const* start, FVector const* end, void* instigator);

bool g_installed = false;
bool g_baseline = false;

struct Shot {
    AActor* weapon = nullptr;
    FVector start{}, from{}, point{};
    AActor* target = nullptr;
    bool answered = false;
    std::string shooterName, targetName;
} g_shot;

bool FirstHit(void* entry, int before, AActor* target, FVector* hit, AActor** hitActor, bool* onTarget);

struct Totals {
    unsigned shots = 0, onTarget = 0;
    double ray = 0, impact = 0;
    float rayMax = 0, impactMax = 0;
};
Totals g_target[2], g_world[2];
unsigned g_lines = 0;

struct OwnShot {
    AActor* target = nullptr;
    FVector point{};
    FVector targetAt{};
    bool firing = false;
    bool hasLast = false;
    AActor* lastActor = nullptr;
    float lastRel[3] = {};
    FVector lastWorld{};
    bool hasAim = false;
    uint32_t id = 0, burst = 0, next = 0;
};
std::unordered_map<AActor*, OwnShot> g_own;

struct CopyKey {
    uint32_t id = 0, burst = 0, next = 0;
};
std::unordered_map<AActor*, CopyKey> g_copy;
bool g_pairs = false;
constexpr unsigned kPairLines = 3000;
unsigned g_pairLines = 0, g_pairDropped = 0;

struct PairHit {
    uint32_t on = 0;
    float rel[3] = {};
};
PairHit PairOf(AActor* hitActor, FVector const& hit) {
    PairHit p;
    if (!hitActor || hitActor->IsA(AWorldInfo::StaticClass())) return p;
    p.on = net::ShotTargetIdOf(hitActor);
    if (!p.on) return p;
    auto const axes = mecoop::placement::AxesOf(hitActor->Rotation.Pitch, hitActor->Rotation.Yaw, hitActor->Rotation.Roll);
    float const world[3] = {hit.X - hitActor->Location.X, hit.Y - hitActor->Location.Y, hit.Z - hitActor->Location.Z};
    mecoop::placement::ToFrame(axes, world, p.rel);
    return p;
}
struct Pose {
    bool known = false;
    unsigned crouched = 0, cover = 0, type = 0, action = 0;
    float height = 0;
};
Pose PoseOf(AActor* actor) {
    Pose p;
    if (!actor || !actor->IsA(APawn::StaticClass())) return p;
    auto* const pawn = static_cast<APawn*>(actor);
    p.known = true, p.crouched = pawn->bIsCrouched ? 1 : 0;
    p.height = pawn->CylinderComponent ? pawn->CylinderComponent->CollisionHeight : -1.0f;
    if (actor->IsA(ABioPawn::StaticClass())) {
        auto* const bio = static_cast<ABioPawn*>(actor);
        p.cover = bio->bInCover ? 1 : 0, p.type = bio->CoverType, p.action = bio->CoverAction;
    }
    return p;
}

bool PairBudget() {
    if (!g_pairs) return false;
    if (g_pairLines < kPairLines) return ++g_pairLines, true;
    return ++g_pairDropped, false;
}
bool PairCopy(void* weapon, void* entry, int before, char const* how, AActor* target) {
    auto const it = g_copy.find(static_cast<AActor*>(weapon));
    if (!weapon || it == g_copy.end()) return false;
    CopyKey& c = it->second;
    FVector hit;
    AActor* hitActor = nullptr;
    bool on = false;
    if (!FirstHit(entry, before, nullptr, &hit, &hitActor, &on)) return true;
    unsigned const index = c.next++;
    if (!PairBudget()) return true;
    PairHit const p = PairOf(hitActor, hit);
    Pose const pose = PoseOf(target ? target : hitActor);
    uint32_t const aimed = target ? net::ShotTargetIdOf(target) : 0;
    Log("shots: pair copy id %u burst %u shot %u (%s): on %u at %.1f %.1f %.1f, world %.1f %.1f %.1f; its target's pose known %u crouched %u "
        "cover %u type %u action %u height %.1f; aimed at %u",
        c.id, c.burst, index, how, p.on, p.rel[0], p.rel[1], p.rel[2], hit.X, hit.Y, hit.Z, pose.known ? 1u : 0u, pose.crouched, pose.cover,
        pose.type, pose.action, pose.height, aimed);
    return true;
}
Totals g_ownTotals;
unsigned g_ownLines = 0;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}
void** SlotAddress() {
    return reinterpret_cast<void**>(Base() + kWeaponVtable + kTraceSlot);
}
bool PatchSlot(void* value) {
    DWORD old = 0;
    void** const slot = SlotAddress();
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

float Distance(FVector const& a, FVector const& b) {
    float const dx = a.X - b.X, dy = a.Y - b.Y, dz = a.Z - b.Z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float RayDistance(FVector const& start, FVector const& dir, FVector const& point) {
    float const px = point.X - start.X, py = point.Y - start.Y, pz = point.Z - start.Z;
    float t = px * dir.X + py * dir.Y + pz * dir.Z;
    if (t < 0) t = 0;
    FVector const nearest{start.X + dir.X * t, start.Y + dir.Y * t, start.Z + dir.Z * t};
    return Distance(nearest, point);
}

bool FirstHit(void* entry, int before, AActor* target, FVector* hit, AActor** hitActor, bool* onTarget) {
    auto* const list = static_cast<TArray<uint8_t>*>(entry);
    int const count = list ? static_cast<int>(list->Count()) : 0;
    if (count <= before || count <= 0) return false;
    uint8_t const* const data = reinterpret_cast<uint8_t const*>(list->GetData());
    *onTarget = false;
    for (int i = before < 0 ? 0 : before; i < count; ++i) {
        AActor* a = nullptr;
        memcpy(&a, data + static_cast<size_t>(i) * kTraceInfoSize + kHitActorAt, sizeof a);
        if (target && a == target) *onTarget = true;
    }
    uint8_t const* const last = data + static_cast<size_t>(count - 1) * kTraceInfoSize;
    memcpy(hit, last + kHitPointAt, sizeof *hit);
    memcpy(hitActor, last + kHitActorAt, sizeof *hitActor);
    return true;
}

void Add(Totals& t, bool on, float ray, float impact) {
    ++t.shots, t.onTarget += on ? 1 : 0, t.ray += ray, t.impact += impact;
    if (ray > t.rayMax) t.rayMax = ray;
    if (impact > t.impactMax) t.impactMax = impact;
}

void Measure(FVector const* start, FVector const* end, void* entry, int before) {
    FVector hit;
    AActor* hitActor = nullptr;
    bool on = false;
    if (!FirstHit(entry, before, g_shot.target, &hit, &hitActor, &on)) return;
    float dx = end->X - start->X, dy = end->Y - start->Y, dz = end->Z - start->Z;
    float const len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len <= 0) return;
    FVector const dir{dx / len, dy / len, dz / len};
    float const ray = RayDistance(*start, dir, g_shot.point), impact = Distance(hit, g_shot.point);
    Add((g_shot.target ? g_target : g_world)[g_shot.answered ? 1 : 0], on, ray, impact);
    float hitAxis = -1, pointAxis = -1, radius = -1;
    if (g_shot.target && g_shot.target->IsA(APawn::StaticClass())) {
        auto* const pawn = static_cast<APawn*>(g_shot.target);
        FVector const c = pawn->Location;
        hitAxis = std::hypot(hit.X - c.X, hit.Y - c.Y), pointAxis = std::hypot(g_shot.point.X - c.X, g_shot.point.Y - c.Y);
        radius = pawn->CylinderComponent ? pawn->CylinderComponent->CollisionRadius : -1.0f;
    }
    if (g_lines++ < 40)
        Log("shots: %s's shot at %s (%s): its ray passed %.1f from our copy's point, its hit %.1f away (%s); from the target's axis the hit "
            "%.1f, the point %.1f, its cylinder's radius %.1f",
            g_shot.shooterName.c_str(), g_shot.target ? g_shot.targetName.c_str() : "a world point", g_shot.answered ? "aimed by us" : "the baseline: the game's aim", ray,
            impact, on ? "on its target" : hitActor ? kismet::PathOf(hitActor).c_str() : "nothing hit", hitAxis, pointAxis, radius);
}

void MeasureOwn(OwnShot& own, void* weapon, void* entry, int before) {
    FVector hit;
    AActor* hitActor = nullptr;
    bool on = false;
    if (!FirstHit(entry, before, own.target, &hit, &hitActor, &on)) return;
    if (own.id) {
        unsigned const index = own.next++;
        if (PairBudget()) {
            PairHit const p = PairOf(hitActor, hit);
            Pose const pose = PoseOf(hitActor);
            Log("shots: pair own id %u burst %u shot %u: on %u at %.1f %.1f %.1f, world %.1f %.1f %.1f; its target's pose known %u crouched %u "
                "cover %u type %u action %u height %.1f",
                own.id, own.burst, index, p.on, p.rel[0], p.rel[1], p.rel[2], hit.X, hit.Y, hit.Z, pose.known ? 1u : 0u, pose.crouched, pose.cover,
                pose.type, pose.action, pose.height);
        }
    }
    own.hasLast = true, own.lastWorld = hit, own.lastActor = nullptr;
    if (hitActor && !hitActor->IsA(AWorldInfo::StaticClass())) {
        auto const axes = mecoop::placement::AxesOf(hitActor->Rotation.Pitch, hitActor->Rotation.Yaw, hitActor->Rotation.Roll);
        float const world[3] = {hit.X - hitActor->Location.X, hit.Y - hitActor->Location.Y, hit.Z - hitActor->Location.Z};
        mecoop::placement::ToFrame(axes, world, own.lastRel);
        own.lastActor = hitActor;
    }
    if (!own.hasAim) return;
    float const impact = Distance(hit, own.point);
    Add(g_ownTotals, on, 0, impact);
    float hitAxis = -1, pointAxis = -1;
    if (own.target) {
        FVector const c = own.targetAt;
        hitAxis = std::hypot(hit.X - c.X, hit.Y - c.Y), pointAxis = std::hypot(own.point.X - c.X, own.point.Y - c.Y);
    }
    if (g_ownLines++ < 40)
        Log("shots: our %s's own shot: the game's hit %.1f from the aim we sent (%s), on %s; from the target's axis the hit %.1f, the point %.1f",
            kismet::PathOf(static_cast<AActor*>(weapon)->Instigator).c_str(), impact, own.target ? (on ? "on its actor" : "its actor missed") : "a world point",
            hitActor ? kismet::PathOf(hitActor).c_str() : "nothing", hitAxis, pointAxis);
}

void TraceHook(void* weapon, void* entry, FVector const* start, FVector const* end, void* instigator) {
    loaderguard::Frame guard;
    bool const ours = g_shot.weapon && weapon == g_shot.weapon && start && end && !memcmp(start, &g_shot.start, sizeof(FVector));
    auto* const list = static_cast<TArray<uint8_t>*>(entry);
    int const before = list ? static_cast<int>(list->Count()) : 0;
    FVector from, to;
    if (ours && g_shot.answered) {
        from = g_shot.from;
        to = {end->X + from.X - start->X, end->Y + from.Y - start->Y, end->Z + from.Z - start->Z};
        start = &from, end = &to;
    }
    reinterpret_cast<TraceFn>(Base() + kTraceRva)(weapon, entry, start, end, instigator);
    if (ours) {
        PairCopy(weapon, entry, before, g_shot.answered ? "aimed by us" : "the baseline", g_shot.target);
        return Measure(start, end, entry, before);
    }
    if (!weapon) return;
    if (PairCopy(weapon, entry, before, "not aimed", nullptr)) return;
    if (auto const it = g_own.find(static_cast<AActor*>(weapon)); it != g_own.end()) MeasureOwn(it->second, weapon, entry, before);
}

void LogTotals(char const* what, Totals const& t) {
    if (!t.shots) return Log("shots: %s: no shot", what);
    Log("shots: %s: %u shots, %u on their target; the ray passed the point by %.1f on average (at most %.1f), the hit landed %.1f from "
        "it on average (at most %.1f)",
        what, t.shots, t.onTarget, t.ray / t.shots, t.rayMax, t.impact / t.shots, t.impactMax);
}

}

bool Install() {
    if (g_installed) return true;
    if (reinterpret_cast<uintptr_t>(*SlotAddress()) != Base() + kTraceRva)
        return Log("shots: WARNING BioWeaponRanged's trace slot (+0x918) isn't this build's function (another module's wrap?): not wrapped"), false;
    if (!loaderguard::Available()) return Log("shots: WARNING no loader guard: the trace slot not wrapped"), false;
    if (!PatchSlot(reinterpret_cast<void*>(&TraceHook))) return Log("shots: WARNING the trace slot couldn't be written"), false;
    g_installed = true;
    Log("shots: BioWeaponRanged's per-shot trace (+0x918, 0xc62d40) wrapped: the other side's shots start at the shooter's start, measured here");
    return true;
}

void Uninstall() {
    if (!g_installed) return;
    if (*SlotAddress() == reinterpret_cast<void*>(&TraceHook)) PatchSlot(reinterpret_cast<void*>(Base() + kTraceRva));
    else Log("shots: WARNING the trace slot isn't our wrap any more: left as it is");
    g_installed = false;
}

void Aimed(AActor* weapon, FVector const& start, FVector const& from, AActor* target, FVector const& point, bool answered) {
    g_shot = {weapon, start, from, point, target, answered, {}, {}};
    if (!weapon || g_lines >= 40) return;
    g_shot.shooterName = kismet::PathOf(weapon->Instigator);
    if (target) g_shot.targetName = kismet::PathOf(target);
}

void OwnAim(AActor* weapon, AActor* target, FVector const& point) {
    if (!weapon || g_copy.count(weapon)) return;
    OwnShot& own = g_own[weapon];
    own.target = target, own.point = point, own.hasAim = true;
    own.targetAt = target ? target->Location : FVector{};
}

bool LastHit(AActor* weapon, AActor** actor, float rel[3], FVector* world) {
    auto const it = g_own.find(weapon);
    if (!weapon || it == g_own.end() || !it->second.firing || !it->second.hasLast) return false;
    OwnShot const& own = it->second;
    *actor = own.lastActor, *world = own.lastWorld;
    for (int i = 0; i < 3; ++i) rel[i] = own.lastRel[i];
    return true;
}

void FireEdge(AActor* weapon, uint32_t id, uint32_t burst, bool on) {
    if (!weapon) return;
    g_copy.erase(weapon);
    OwnShot& own = g_own[weapon];
    own.firing = on, own.hasLast = false, own.lastActor = nullptr;
    if (on) own.id = id, own.burst = burst, own.next = 0;
}

void CopyEdge(AActor* weapon, uint32_t id, uint32_t burst) {
    if (!weapon) return;
    g_own.erase(weapon);
    g_copy[weapon] = {id, burst, 0};
}

void NewWorld() {
    g_own.clear(), g_copy.clear(), g_shot = {};
}

void FrameStart() {
    g_shot = {};
}

bool Baseline() {
    return g_baseline;
}

void LogStats() {
    LogTotals("the other side's shots at an actor, aimed by us", g_target[1]);
    LogTotals("the other side's shots at an actor, the baseline (the game's own aim)", g_target[0]);
    LogTotals("the other side's shots at a world point, aimed by us", g_world[1]);
    LogTotals("the other side's shots at a world point, the baseline", g_world[0]);
    LogTotals("our own shots against the aim we sent", g_ownTotals);
    Log("shots: pairing lines %u, dropped past the budget %u", g_pairLines, g_pairDropped);
}

void Command(std::string const& arg) {
    if (arg == "stats") return LogStats();
    if (arg == "reset") {
        for (Totals* t : {&g_target[0], &g_target[1], &g_world[0], &g_world[1], &g_ownTotals}) *t = {};
        g_lines = g_ownLines = g_pairLines = g_pairDropped = 0;
        return Log("shots: the totals reset");
    }
    if (arg == "baseline on" || arg == "baseline off") {
        g_baseline = arg == "baseline on";
        return Log("shots: the baseline %s (the other side's shots: %s)", g_baseline ? "on" : "off",
                   g_baseline ? "the game's own aim, measured" : "aimed at our copy of the shooter's point");
    }
    if (arg == "pairs on" || arg == "pairs off") {
        g_pairs = arg == "pairs on";
        return Log("shots: the pairing's lines %s", g_pairs ? "on" : "off");
    }
    Log("usage: shots stats | reset | baseline on|off | pairs on|off");
}

}
