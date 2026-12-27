// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"
#include "core/lockstep/rider_rule.hpp"

namespace staged {

using riderrule::At;

void Watch(AActor* body);
bool Holds(AActor* body, At const& said, FVector const& place);

struct Steps {
    explicit Steps(At const& counts);
    ~Steps();
    Steps(Steps const&) = delete;
    Steps& operator=(Steps const&) = delete;
};
void Pictures(At const& last);
void BeforePicture();
void AfterPicture(UObject const* matinee, double picture, double control);
void Control(UObject const* matinee, double control);
void RunOver(UObject const* matinee);
void Rebase(UObject const* matinee, double by);
void Reset();

}
