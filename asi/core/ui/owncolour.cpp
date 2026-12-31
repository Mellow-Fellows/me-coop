// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/ui/owncolour.hpp"

#include <windows.h>

#include <optional>
#include <utility>

#include "core/base/log.hpp"
#include "core/base/module_api.hpp"
#include "core/lockstep/game.hpp"
#include "core/session/players.hpp"
#include "core/ui/pointerimage.hpp"
#include "core/ui/pointers.hpp"

using namespace mecoop;

namespace owncolour {

namespace {

std::optional<bool> g_told;
uint32_t g_rgb = 0;

struct {
    uint32_t rgb = 0;
    HCURSOR ours = nullptr;
    bool failed = false;
} g_pointer;

bool Hand(HCURSOR from, HCURSOR to) {
    static auto* const cursor = [] {
        HMODULE const loader = GetModuleHandleW(MECOOP_LOADER_FILE);
        return loader ? reinterpret_cast<MECoopLoaderCursorFn*>(GetProcAddress(loader, MECOOP_LOADER_CURSOR)) : nullptr;
    }();
    return cursor && cursor(from, to);
}

void Pointer(uint32_t rgb) {
    if (rgb == g_pointer.rgb || (rgb && g_pointer.failed)) return;
    HCURSOR ours = nullptr;
    if (rgb) {
        pointerimage::FrameStart();
        if (!pointerimage::GameArrow()) return;
        ours = pointerimage::MakeCursor(rgb);
    }
    if ((rgb && !ours) || !Hand(pointerimage::GameArrow(), ours)) {
        g_pointer.failed = true;
        if (ours) DestroyCursor(ours);
        if (!rgb) {
            g_pointer.rgb = 0;
            return Log("owncolour: WARNING our own mouse pointer can't be the game's again: the loader doesn't take it");
        }
        Log("owncolour: WARNING our own mouse pointer can't be shown in our colour (%s): it stays the game's", !ours ? "its image couldn't be made" : "the loader doesn't take it");
        return;
    }
    if (HCURSOR const old = std::exchange(g_pointer.ours, ours)) DestroyCursor(old);
    g_pointer.rgb = rgb;
    if (rgb) Log("owncolour: our own mouse pointer is %06X", rgb);
    else Log("owncolour: our own mouse pointer is the game's again");
}

}

void FrameStart() {
    bool const session = net::ClientInSession() || session::PlayersIn() > 0;
    int const slot = net::OwnSlot();
    bool const coloured = g_told.value_or(slot != 0 || kHostInGold);
    g_rgb = session && coloured ? pointers::Rgb(slot) : 0;
    Pointer(g_rgb);
}

uint32_t Now() { return g_rgb; }

void Unload() { g_rgb = 0, Pointer(0); }

bool Command(std::string const& arg) {
    if (arg == "colour" || arg == "game") g_told = arg == "colour";
    else if (!arg.empty()) return false;
    Log("owncolour: status now=%06X pointer=%06X", g_rgb, g_pointer.rgb);
    return true;
}

}
