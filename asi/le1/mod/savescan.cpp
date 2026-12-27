// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "savescan.hpp"

#include <intrin.h>
#include <windows.h>

#include <atomic>
#include <cstdint>

#include "core/base/log.hpp"

using namespace mecoop;

namespace savescan {
namespace {

constexpr uintptr_t kVtable = 0x1427428, kOffset = 0x8, kFunction = 0xfa930;
constexpr uintptr_t kWorldsRead = 0xcd0050, kTextRead = 0x14844f;
constexpr int kPastEnd = 0x7c;

using SerializeFn = void(uint8_t* reader, void* to, int size);
SerializeFn* g_original = nullptr;
bool g_installed = false;
std::atomic<bool> g_said{false};
std::atomic<int> g_inside{0};

uintptr_t Base() {
    static uintptr_t const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return base;
}
void** Slot() { return reinterpret_cast<void**>(Base() + kVtable + kOffset); }
bool Write(void* value) {
    DWORD old = 0;
    if (!VirtualProtect(Slot(), sizeof(void*), PAGE_READWRITE, &old)) return false;
    *Slot() = value;
    VirtualProtect(Slot(), sizeof(void*), old, &old);
    return true;
}

void OnSerialize(uint8_t* reader, void* to, int size) {
    uintptr_t const from = reinterpret_cast<uintptr_t>(_ReturnAddress()) - Base();
    ++g_inside;
    g_original(reader, to, size);
    bool const past = (from == kWorldsRead || from == kTextRead) && size == sizeof(int) && *reinterpret_cast<int*>(reader + kPastEnd);
    if (past) *static_cast<int*>(to) = 0;
    if (past && !g_said.exchange(true)) Log("saves: a save that ends early in the list's scan (a finished character's): its missing lengths read as 0");
    --g_inside;
}

}

bool Install() {
    if (g_installed) return true;
    if (uintptr_t const holds = reinterpret_cast<uintptr_t>(*Slot()); holds != Base() + kFunction)
        return Log("saves: WARNING the memory reader's slot holds rva 0x%llx, not 0x%llx", static_cast<unsigned long long>(holds - Base()), static_cast<unsigned long long>(kFunction)), false;
    g_original = reinterpret_cast<SerializeFn*>(Base() + kFunction);
    if (!Write(reinterpret_cast<void*>(&OnSerialize))) return Log("saves: WARNING the memory reader's slot can't be written"), false;
    return g_installed = true;
}

void Uninstall() {
    if (g_installed && (*Slot() != reinterpret_cast<void*>(&OnSerialize) || !Write(reinterpret_cast<void*>(Base() + kFunction)))) Log("saves: WARNING our hook can't be given back");
    g_installed = false;
    while (g_inside) Sleep(1);
}

}
