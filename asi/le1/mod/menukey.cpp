// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "menukey.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <utility>

#include "LESDK/Headers.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"

using namespace mecoop;

namespace menukey {
namespace {

constexpr uintptr_t kVtable = 0x131b618, kOffset = 0x2d0, kFunction = 0xc6de70;
constexpr int kPressed = 0, kReleased = 1;

using InputKeyFn = unsigned(UBioPlayerInput*, int controller, uint64_t key, int event, float amount, unsigned gamepad);
InputKeyFn* g_original = nullptr;
bool g_installed = false;
Press g_press;
bool g_down = false;

uintptr_t Base() { return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)); }
void** Slot() { return reinterpret_cast<void**>(Base() + kVtable + kOffset); }
bool Write(void* value) {
    DWORD old = 0;
    if (!VirtualProtect(Slot(), sizeof(void*), PAGE_READWRITE, &old)) return false;
    *Slot() = value;
    VirtualProtect(Slot(), sizeof(void*), old, &old);
    return true;
}

bool Is(SFXName const& name, uint64_t key) {
    static_assert(sizeof(SFXName) == sizeof key);
    return std::memcmp(&name, &key, sizeof key) == 0;
}

unsigned OnInputKey(UBioPlayerInput* self, int controller, uint64_t key, int event, float amount, unsigned gamepad) {
    loaderguard::Frame guard;
    static SFXName const kEscape(L"Escape", 0), kStart(L"XboxTypeS_Start", 0), kB(L"XboxTypeS_B", 0);
    bool const menu = Is(kEscape, key) || Is(kStart, key), b = !menu && Is(kB, key);
    if ((menu || b) && (event == kPressed || event == kReleased)) {
        g_down = event == kPressed;
        if (g_down) (menu ? g_press.menu : g_press.b) = true;
    }
    return g_original(self, controller, key, event, amount, gamepad);
}

}

bool Install() {
    if (g_installed) return true;
    if (!loaderguard::Available()) return Log("menu key: WARNING the loader exports no guard"), false;
    if (uintptr_t const holds = reinterpret_cast<uintptr_t>(*Slot()); holds != Base() + kFunction)
        return Log("menu key: WARNING the input's slot holds rva 0x%llx, not 0x%llx", static_cast<unsigned long long>(holds - Base()), static_cast<unsigned long long>(kFunction)), false;
    g_original = reinterpret_cast<InputKeyFn*>(Base() + kFunction);
    if (!Write(reinterpret_cast<void*>(&OnInputKey))) return Log("menu key: WARNING the input's slot can't be written"), false;
    return g_installed = true;
}

Press TakePress() { return std::exchange(g_press, {}); }
bool Down() { return g_down; }

void Uninstall() {
    if (g_installed && (*Slot() != reinterpret_cast<void*>(&OnInputKey) || !Write(reinterpret_cast<void*>(Base() + kFunction)))) Log("menu key: WARNING our hook can't be given back");
    g_installed = false;
}

}
