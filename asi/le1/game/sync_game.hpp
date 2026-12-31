// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <variant>

#include "common/module_api.hpp"
#include "common/protocol.hpp"
#include "core/lockstep/record.hpp"

class AActor;
class UObject;

namespace net {

struct Effect {
    std::variant<mecoop::proto::ActorAnnounce, mecoop::proto::ActorGone, mecoop::proto::ForcedMove, mecoop::proto::SpectateState,
                 mecoop::proto::ActorDead, mecoop::proto::ConvStart, mecoop::proto::SyncDone,
                 mecoop::proto::ActorDestroyed, mecoop::proto::ActorRevived, mecoop::proto::GameOver,
                 mecoop::proto::StateCheck, mecoop::proto::ScriptDetail, mecoop::proto::ScriptFix, mecoop::proto::PlotState,
                 mecoop::proto::PlaceableState, mecoop::proto::GameOptions, mecoop::proto::CompanionReleased, mecoop::proto::Progression,
                 mecoop::proto::ControlOffer, mecoop::proto::ActorSpawned, mecoop::proto::ActorPath,
                 mecoop::proto::CastImpact, mecoop::proto::StatusPut, mecoop::proto::Damage, mecoop::proto::Knockdown>
        message;
    uint8_t world = 0;
};

bool HitKilled(AActor* target, bool wasDestroyed = false);
bool HitPlaysDeathAnim(AActor* target);
bool ReplayingHostHit();
void AfterUnitHits();
void ApplyHostHit(AActor* target, mecoop::record::Hit const& hit, char const* why);
void ApplyHostSquad(uint32_t id, UObject* squad, bool member);
void ApplyHostCollision(uint32_t id, uint8_t bits);
bool ClientPawnHasSquad(uint32_t id);
UObject* MakeOwnedSquad(uint32_t id, uint64_t nameHash, char const* className = nullptr);
UObject* MakeHackedSquad(UObject* source);
UObject* OurPlayerSquad();

}
