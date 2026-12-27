// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "core/lockstep/way_rule.hpp"

class UObject;
class USequence;
class USequenceOp;

namespace way {

using wayrule::kNobodys;
using wayrule::Use;

Use Begin();
void End();
bool Quiet();
Use Of(UObject const* step);
Use AtWork();
void Each(std::function<void(USequenceOp*, Use)> const& f);
std::vector<Use> Sweep(bool (*shown)(USequenceOp*));
void Clear();

void Impulse(USequenceOp* step, USequenceOp* by, int input, bool due);
void Delayed(UObject* step, int input, UObject* by);
void EventActivated(UObject* event, bool fromQueued);

enum class Part : uint8_t { Start, Update, End, Sequence };
class Run {
public:
    Run(USequenceOp* step, Part part);
    ~Run();
    Run(Run const&) = delete;
    Run& operator=(Run const&) = delete;

private:
    struct Input {
        USequenceOp* step;
        int input, waited;
    };
    USequenceOp* step_ = nullptr;
    Part part_;
    std::vector<Input> behind_;
};

}
