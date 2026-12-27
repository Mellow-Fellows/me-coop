// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <windows.h>

#include "core/base/module_api.hpp"

namespace mecoop::loaderguard {

inline MECoopLoaderGuardFn* g_enter = nullptr;
inline MECoopLoaderGuardFn* g_leave = nullptr;

inline bool Available() {
    if (!g_enter || !g_leave)
        if (HMODULE loader = GetModuleHandleW(MECOOP_LOADER_FILE)) {
            g_enter = reinterpret_cast<MECoopLoaderGuardFn*>(GetProcAddress(loader, MECOOP_LOADER_ENTER));
            g_leave = reinterpret_cast<MECoopLoaderGuardFn*>(GetProcAddress(loader, MECOOP_LOADER_LEAVE));
        }
    return g_enter && g_leave;
}

struct Frame {
    Frame() { g_enter(); }
    ~Frame() { g_leave(); }
    Frame(Frame const&) = delete;
    Frame& operator=(Frame const&) = delete;
};

}
