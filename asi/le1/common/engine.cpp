// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "engine.hpp"

#include <windows.h>

#include <cstring>

namespace mecoop {

FarMoveActorFn* FarMoveActorTarget() {
    constexpr uintptr_t kFarMoveActorRva = 0x3ffce0;
    return reinterpret_cast<FarMoveActorFn*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kFarMoveActorRva);
}

void SetRooted(UObject* o, bool on) {
    constexpr uint64_t kRootSet = 0x4000;
    uint64_t flags;
    memcpy(&flags, &o->ObjectFlags, sizeof flags);
    flags = on ? flags | kRootSet : flags & ~kRootSet;
    memcpy(&o->ObjectFlags, &flags, sizeof flags);
}

}
