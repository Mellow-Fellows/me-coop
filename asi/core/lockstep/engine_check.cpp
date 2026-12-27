// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "engine_check.hpp"

#include <windows.h>

#include "core/base/engine_image.hpp"
#include "core/base/log.hpp"
#include "game/engine_table.hpp"

namespace mecoop::engine {

bool SyncTableHolds() {
    auto* const exe = GetModuleHandleW(nullptr);
    Image const image(reinterpret_cast<uint8_t const*>(exe), reinterpret_cast<uintptr_t>(exe));
    unsigned hooked = 0;
    bool const ok = CheckSync(image, kSync, [&](char const* name, bool byAHook) {
        if (byAHook) ++hooked;
        else Log("engine table: WARNING %s isn't what the table says in this exe (another build?)", name);
    });
    Log("engine table: %s; %u slots already hold a hook", ok ? "every address and slot holds" : "doesn't hold, the mod isn't loaded", hooked);
    return ok;
}

}
