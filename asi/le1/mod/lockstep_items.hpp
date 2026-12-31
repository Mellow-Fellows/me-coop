// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/lockstep/recorder.hpp"

namespace lockstep {

mecoop::record::Hit const* TakeHit(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* target);
mecoop::record::Knockdown const* TakeKnockdown(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* pawn);
mecoop::record::PlaceableSet const* TakePlaceableSet(rec::Replay& replay, UObject* op, rec::Slot slot, uint32_t j, AActor* placeable, bool anyPlace);

}
