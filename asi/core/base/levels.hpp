// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"

namespace levels {

template <typename F>
void ForEachActor(AWorldInfo* world, F&& visit) {
    if (!world) return;
    auto level = [&](UObject* l) {
        if (!l || !l->IsA(ULevel::StaticClass())) return;
        auto const& actors = static_cast<ULevel*>(l)->Actors;
        for (unsigned i = 0; i < actors.Count(); ++i)
            if (AActor* a = actors.GetData()[i]) visit(a);
    };
    level(world->Outer);
    for (unsigned i = 0; i < world->StreamingLevels.Count(); ++i)
        if (ULevelStreaming* l = world->StreamingLevels.GetData()[i]) level(l->LoadedLevel);
}

}
