// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "gameoverlay.hpp"

#include <windows.h>

#include <cstring>

#include "LESDK/Headers.hpp"
#include "common/log.hpp"
#include "net.hpp"

using namespace mecoop;

namespace gameoverlay {

namespace {

using NativeFn = void (*)(UObject* self, FFrame* stack, void* result);
using StateFn = bool (*)();

enum class FocusMode { Game, Always, Away };
enum class Plant { None, Steam, Ea };

UFunction* g_hasFocusFn = nullptr;
NativeFn g_hasFocusOriginal = nullptr;
FocusMode g_mode = FocusMode::Game;
Plant g_plant = Plant::None;

int g_steam = -1, g_ea = -1;
bool g_up = false;
bool g_away = false;
int g_gameFocus = -1, g_gameFocusLogged = -1;
int g_foreground = -1;
unsigned g_lines = 0;
constexpr unsigned kMostLines = 400;

int Ask(wchar_t const* module, char const* const* exports, size_t count) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(0, module, &m) || !m) return -1;
    int answer = -1;
    for (size_t i = 0; i < count; ++i)
        if (auto fn = reinterpret_cast<StateFn>(GetProcAddress(m, exports[i]))) answer = (answer == 1 || fn()) ? 1 : 0;
    FreeLibrary(m);
    return answer;
}

void HasFocusWrap(UObject* self, FFrame* stack, void* result) {
    g_hasFocusOriginal(self, stack, result);
    auto* r = static_cast<unsigned long*>(result);
    g_gameFocus = *r ? 1 : 0;
    if (g_mode == FocusMode::Always) *r = 1;
    else if (g_mode == FocusMode::Away) *r = 0;
    if (g_away) *r = 0;
}

char const* PlantName(Plant p) {
    return p == Plant::Steam ? "steam" : p == Plant::Ea ? "ea" : "none";
}

char const* ModeName() {
    return g_mode == FocusMode::Always ? "off" : g_mode == FocusMode::Away ? "away" : "game";
}

char const* StateText(int v) {
    return v < 0 ? "not loaded" : v ? "up" : "down";
}

bool Line() {
    return g_lines < kMostLines && (++g_lines < kMostLines || (Log("game overlay: the budget of %u lines is reached: no more lines", kMostLines), false));
}

void SetAway(bool away) {
    if (away != g_away)
        Log("game overlay: %s", away ? "an overlay is up in our session: the game's focus test says not focused, as if minimized (its own "
                                       "focus-loss pause where it would pause, the partner's AWAY)"
                                     : "the overlay is down: the game's own focus test again");
    g_away = away;
}

}

bool Install() {
    if (g_hasFocusFn) return true;
    UFunction* fn = UObject::FindObject<UFunction>(L"Function SFXGame.BioWorldInfo.HasFocus");
    if (!fn) return Log("game overlay: WARNING BioWorldInfo.HasFocus not found: an overlay that leaves the window's focus alone doesn't pause"), false;
    g_hasFocusFn = fn;
    g_hasFocusOriginal = reinterpret_cast<NativeFn>(fn->Func);
    fn->Func = reinterpret_cast<void*>(&HasFocusWrap);
    Log("game overlay: BioWorldInfo.HasFocus wrapped: an overlay up in a session is a minimize (ADR 0241)");
    return true;
}

void Uninstall() {
    if (g_hasFocusFn && g_hasFocusFn->Func == reinterpret_cast<void*>(&HasFocusWrap)) g_hasFocusFn->Func = reinterpret_cast<void*>(g_hasFocusOriginal);
    g_hasFocusFn = nullptr, g_away = false;
}

void FrameStart() {
    static char const* const kSteam[] = {"SteamOverlayIsUsingMouse", "SteamOverlayIsUsingGamepad"};
    static char const* const kEa[] = {"IsIGOActive"};
    static bool const underWine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    int const steam = underWine ? -1 : Ask(L"GameOverlayRenderer64.dll", kSteam, 2), ea = Ask(L"IGO64.dll", kEa, 1);
    bool const up = steam == 1 || ea == 1 || g_plant != Plant::None;
    bool const session = net::HostWithPartner() || net::ClientInSession();
    HWND const fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    int const ours = pid == GetCurrentProcessId() ? 1 : 0;
    bool const away = up && session;
    if (steam != g_steam || ea != g_ea)
        Log("game overlay: the Steam overlay %s, the EA overlay %s (a plant: %s)", StateText(steam), StateText(ea), PlantName(g_plant));
    if (ours != g_foreground && g_foreground != -1 && Line()) {
        wchar_t cls[96] = {};
        if (fg) GetClassNameW(fg, cls, 96);
        char text[96] = {};
        WideCharToMultiByte(CP_UTF8, 0, cls, -1, text, sizeof text - 1, nullptr, nullptr);
        Log("game overlay: our window %s the foreground: the foreground window %p (class \"%s\") of process %lu, ours %lu; the Steam overlay %s, the "
            "EA overlay %s",
            ours ? "has" : "lost", static_cast<void*>(fg), text, static_cast<unsigned long>(pid), static_cast<unsigned long>(GetCurrentProcessId()),
            StateText(steam), StateText(ea));
    }
    if (g_gameFocus != g_gameFocusLogged && g_gameFocus != -1 && Line()) {
        Log("game overlay: the game's own focus test now says %s (our window %s the foreground; an overlay up %d, taken as minimized %d)",
            g_gameFocus ? "focused" : "not focused", ours ? "has" : "hasn't", up ? 1 : 0, away ? 1 : 0);
        g_gameFocusLogged = g_gameFocus;
    }
    SetAway(away);
    g_steam = steam, g_ea = ea, g_up = up, g_foreground = ours;
}

void Command(std::string const& arg) {
    if (arg.rfind("test ", 0) == 0) {
        std::string const which = arg.substr(5);
        g_plant = which == "steam" ? Plant::Steam : which == "ea" ? Plant::Ea : Plant::None;
        if (which != "steam" && which != "ea" && which != "off") return Log("game overlay: usage: gameoverlay [status] | gameoverlay test steam|ea|off");
        if (g_plant != Plant::None) g_up = true, SetAway(net::HostWithPartner() || net::ClientInSession());
        return Log("game overlay: test plant %s", PlantName(g_plant));
    }
    if (!arg.empty() && arg != "status") return Log("game overlay: usage: gameoverlay [status] | gameoverlay test steam|ea|off");
    auto const v = [](int x) { return x < 0 ? "-" : x ? "1" : "0"; };
    Log("gameoverlay: status steam %s ea %s test %s up %d away %d focus %s game focus %s", v(g_steam), v(g_ea), PlantName(g_plant), g_up ? 1 : 0,
        g_away ? 1 : 0, ModeName(), v(g_gameFocus));
}

void FocusPause(std::string const& arg) {
    g_mode = arg == "away" ? FocusMode::Away : arg == "off" ? FocusMode::Always : FocusMode::Game;
    if (!g_hasFocusFn) Log("focuspause: WARNING BioWorldInfo.HasFocus isn't wrapped (the hooks aren't in yet): the mode applies once they are");
    Log("focuspause: %s", g_mode == FocusMode::Always ? "off (keeps running without focus)"
                          : g_mode == FocusMode::Away  ? "away (the game believes it has no focus)"
                                                       : "on (the game's own: pauses without focus)");
}

}
