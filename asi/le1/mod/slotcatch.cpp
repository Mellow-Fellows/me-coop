// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "slotcatch.hpp"

#include <windows.h>

#include <intrin.h>

#include <vector>

#include "LESDK/Headers.hpp"
#include "core/base/loader_guard.hpp"
#include "agree.hpp"
#include "core/base/log.hpp"
#include "partyselect.hpp"
#include "screens.hpp"

using namespace mecoop;

namespace slotcatch {

namespace {

constexpr uintptr_t kCommandRva = 0x1a3d60;
constexpr uintptr_t kSlotRvas[] = {0xfdd1a0, 0x12e4420, 0x132a910, 0x1246e80, 0x1282ae0};
constexpr uintptr_t kDispatchReturnRva = 0x1a4085;
using CommandFn = void (*)(UObject* handler, uint8_t command, TArray<FString>* arguments);

CommandFn g_original = nullptr;
std::vector<void**> g_slots;
unsigned g_inDispatch = 0;
uintptr_t g_dispatchReturn = 0;

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

void CommandHook(UObject* handler, uint8_t command, TArray<FString>* arguments) {
    loaderguard::Frame frame;
    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_dispatchReturn && handler &&
        (agree::OnDispatch(static_cast<UBioSFHandler*>(handler), command, arguments) ||
         screens::OnDispatch(static_cast<UBioSFHandler*>(handler), command, arguments) ||
         partyselect::OnDispatch(static_cast<UBioSFHandler*>(handler), command, arguments)))
        return;
    bool const dispatch = reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_dispatchReturn;
    g_inDispatch += dispatch;
    g_original(handler, command, arguments);
    g_inDispatch -= dispatch;
}

}

bool Install() {
    if (!g_slots.empty()) return true;
    auto const base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!loaderguard::Available())
        return Log("slotcatch: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the handlers' command slot not wrapped"), false;
    for (uintptr_t rva : kSlotRvas)
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) != base + kCommandRva)
            return Log("slotcatch: WARNING a handler's command slot (rva 0x%llx) holds rva 0x%llx, not the supported build's 0x%llx (another module's "
                       "wrap?): not wrapped",
                       static_cast<unsigned long long>(rva), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(*reinterpret_cast<void**>(base + rva)) - base),
                       static_cast<unsigned long long>(kCommandRva)),
                   false;
    g_original = reinterpret_cast<CommandFn>(base + kCommandRva);
    g_dispatchReturn = base + kDispatchReturnRva;
    for (uintptr_t rva : kSlotRvas) {
        auto** slot = reinterpret_cast<void**>(base + rva);
        if (!WriteSlot(slot, reinterpret_cast<void*>(&CommandHook))) {
            Uninstall();
            return Log("slotcatch: WARNING a handler's command slot couldn't be written"), false;
        }
        g_slots.push_back(slot);
    }
    Log("slotcatch: the handlers' command function wrapped on BioSFHandler's, SharedIGG's, the pause wheel's, Loot's and the shop's vtables (the movie's dispatch "
        "returns to rva 0x%llx)",
        static_cast<unsigned long long>(kDispatchReturnRva));
    return true;
}

bool InDispatch() {
    return g_inDispatch > 0;
}

void Uninstall() {
    for (void** slot : g_slots)
        if (*slot == reinterpret_cast<void*>(&CommandHook)) WriteSlot(slot, reinterpret_cast<void*>(g_original));
        else Log("slotcatch: WARNING a handler's command slot holds another wrap than ours at our unwrap: left as it is");
    g_slots.clear();
}

}
