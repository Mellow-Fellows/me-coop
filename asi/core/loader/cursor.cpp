// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/loader/cursor.hpp"

#include <windows.h>

#include "core/base/log.hpp"
#include "core/base/module_api.hpp"
#include "core/loader/import_slot.hpp"

namespace mecoop::loader::cursor {

namespace {

using SetCursorFn = HCURSOR WINAPI(HCURSOR);
SetCursorFn* g_original = nullptr;
HCURSOR g_from = nullptr, g_to = nullptr;

HCURSOR WINAPI Hook(HCURSOR cursor) {
    HCURSOR const before = g_original(g_to && cursor == g_from ? g_to : cursor);
    return g_to && before == g_to ? g_from : before;
}

}

void Install() {
    void** const slot = ImportSlot("MECoopLoader_SetCursor", L"user32.dll", "SetCursor");
    if (!slot) return;
    g_original = reinterpret_cast<SetCursorFn*>(*slot);
    if (SetSlot(slot, reinterpret_cast<void*>(&Hook))) return;
    g_original = nullptr;
    Log("MECoopLoader_SetCursor: WARNING the slot can't be written: every player's own pointer stays the game's");
}

static bool Swap(HCURSOR from, HCURSOR to) {
    if (!g_original) return false;
    HCURSOR const shown = GetCursor(), was = g_to ? g_to : g_from;
    if (shown && (shown == from || shown == was)) g_original(to ? to : from);
    g_from = from, g_to = to;
    return true;
}

}

MECOOP_MODULE_EXPORT bool MECoopLoaderCursor(void* from, void* to) {
    return mecoop::loader::cursor::Swap(static_cast<HCURSOR>(from), static_cast<HCURSOR>(to));
}
