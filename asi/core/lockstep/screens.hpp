// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <functional>

class USequenceOp;

namespace stepscreens {

void Began(USequenceOp* step, bool shownHere, std::function<void()> close = {});

bool Outcome(USequenceOp* step, std::function<void()> apply);
void BeforeUpdate(USequenceOp* step);

void HostEnded(USequenceOp* step);

bool Open();
void Each(std::function<void(USequenceOp*, bool shownHere)> const& fn);

void FrameStart();
void MapLoad();

}
