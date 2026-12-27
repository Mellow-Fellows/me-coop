// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/lockstep/riders.hpp"

#include "core/base/engine.hpp"
#include "core/lockstep/movers.hpp"
#include "core/lockstep/placement.hpp"

using namespace mecoop;

namespace riders {
namespace {
constexpr unsigned char kInterpolating = 7;

placement::Axes AxesOf(AActor const* mover) { return placement::AxesOf(mover->Rotation.Pitch, mover->Rotation.Yaw, mover->Rotation.Roll); }
FVector InFrame(AActor const* mover, FVector const& world) {
    float const from[3] = {world.X, world.Y, world.Z};
    float to[3];
    placement::ToFrame(AxesOf(mover), from, to);
    return {to[0], to[1], to[2]};
}
FVector Offset(AActor const* actor, AActor const* mover) { return {actor->Location.X - mover->Location.X, actor->Location.Y - mover->Location.Y, actor->Location.Z - mover->Location.Z}; }

void SetBase(APawn* pawn, AActor* base) {
    AActor_execSetBase_Parms parms;
    parms.NewBase = base;
    parms.NewFloor = {0, 0, 1};
    CallFunction(pawn, L"SetBase", &parms, true);
}
}

Place Now(AActor* actor) {
    if (uint32_t const key = movers::KeyOf(actor->Base)) return {key, InFrame(actor->Base, Offset(actor, actor->Base))};
    return {0, actor->Location};
}

bool WorldOf(Place const& at, FVector* world) {
    if (!at.baseKey) return *world = at.place, true;
    AActor* const mover = movers::Here(at.baseKey);
    if (!mover) return false;
    float const rel[3] = {at.place.X, at.place.Y, at.place.Z};
    float offset[3];
    placement::FromFrame(AxesOf(mover), rel, offset);
    *world = {mover->Location.X + offset[0], mover->Location.Y + offset[1], mover->Location.Z + offset[2]};
    return true;
}

bool In(AActor* actor, uint32_t key, FVector* place) {
    if (!key) return *place = actor->Location, true;
    AActor* const mover = movers::Here(key);
    if (!mover) return false;
    *place = InFrame(mover, Offset(actor, mover));
    return true;
}

bool Turned(FVector const& world, uint32_t key, FVector* turned) {
    if (!key) return *turned = world, true;
    AActor* const mover = movers::Here(key);
    if (!mover) return false;
    *turned = InFrame(mover, world);
    return true;
}

Put Stand(APawn* pawn, Place const& at) {
    if (!at.baseKey) return FarMove(pawn, at.place, false) ? Put::Moved : Put::Failed;
    AActor* const mover = movers::Here(at.baseKey);
    if (!mover) return Put::NotHere;
    if (pawn->Base != mover) SetBase(pawn, mover);
    FVector world;
    WorldOf(at, &world);
    if (!FarMove(pawn, world, true)) return Put::Failed;
    if (!pawn->bHardAttach && pawn->Physics != kInterpolating) pawn->RelativeLocation = Offset(pawn, mover);
    return Put::Moved;
}

void StepOff(APawn* pawn, uint32_t key) {
    if (!pawn->Base) return;
    auto const& byKey = movers::All().byKey;
    auto const entry = byKey.find(key);
    if (entry == byKey.end() || entry->second.actor.Raw() != pawn->Base) SetBase(pawn, nullptr);
}

}
