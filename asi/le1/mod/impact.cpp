// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "impact.hpp"

#include <windows.h>

#include <intrin.h>

#include <cstring>
#include <string>
#include <vector>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/loader_guard.hpp"
#include "core/base/log.hpp"
#include "core/base/counters.hpp"
#include "net.hpp"

using namespace mecoop;

namespace impact {

namespace {

constexpr uintptr_t kItemCallRva = 0xc5fb19, kItemReturnRva = 0xc5fb1f;
constexpr uintptr_t kBehaviorCallRva = 0xc5fb2b, kBehaviorReturnRva = 0xc5fb31;
constexpr unsigned char kItemCall[] = {0xb2, 0x02, 0xff, 0x90, 0xa0, 0x03, 0x00, 0x00};
constexpr unsigned char kBehaviorCall[] = {0xb2, 0x02, 0xff, 0x90, 0xe8, 0x04, 0x00, 0x00};

constexpr uintptr_t kItemFnRva = 0xa63340;
constexpr uintptr_t kItemSlots[] = {0x123c0c8, 0x123c480, 0x123c838, 0x123cbf0, 0x123cfa8, 0x123d378, 0x123d730, 0x123dae8, 0x123dea0};
constexpr uintptr_t kBehaviorFnRva = 0xbf9d20;
constexpr uintptr_t kBehaviorSlots[] = {0x1252338, 0x1252908, 0x1253078, 0x12911e0, 0x1291a70, 0x12e38d8, 0x130ea60};

constexpr uintptr_t kEquipFnRva = 0xaad430;
constexpr unsigned char kEquipProlog[] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20};
constexpr uintptr_t kEquipFirstReturn = 0xaad463, kEquipItemOldReturn = 0xaad481, kEquipBehaviorOldReturn = 0xaad496,
                    kEquipItemNewReturn = 0xaad4b4, kEquipBehaviorNewReturn = 0xaad4c9;
constexpr uintptr_t kSwitchCallerReturn = 0xaad662;
constexpr uint8_t kEquipmentChange = 0;

using EventFn = void (*)(UObject* self, uint8_t event, UObject* target);
using EquipFn = void (*)(UObject* itemInterface, UObject* oldItem, UObject* newItem);
EventFn g_item = nullptr, g_behavior = nullptr;
EquipFn g_equip = nullptr;
bool g_making = false;
std::vector<void**> g_itemSlots, g_behaviorSlots;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

bool WriteSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

constexpr uint8_t kWeaponImpact = 2;

int SwitchCall(uintptr_t ret, uint8_t event, void* returnSlot) {
    if (event != kEquipmentChange) return -1;
    uintptr_t const r = ret - Base();
    int const call = r == kEquipFirstReturn         ? static_cast<int>(net::EquipCall::First)
                     : r == kEquipItemOldReturn     ? static_cast<int>(net::EquipCall::ItemOld)
                     : r == kEquipBehaviorOldReturn ? static_cast<int>(net::EquipCall::BehaviorOld)
                     : r == kEquipItemNewReturn     ? static_cast<int>(net::EquipCall::ItemNew)
                     : r == kEquipBehaviorNewReturn ? static_cast<int>(net::EquipCall::BehaviorNew)
                                                    : -1;
    if (call < 0) return -1;
    uintptr_t const caller = *reinterpret_cast<uintptr_t const*>(static_cast<char*>(returnSlot) + 0x30);
    return g_making || caller == Base() + kSwitchCallerReturn ? call : -1;
}

constexpr uintptr_t kGrenadeItemReturnRva = 0xc4344c;
constexpr uintptr_t kEventListRva = 0x9eacd0;
struct RawArray {
    UObject** data;
    int32_t count, max;
};
using EventListFn = RawArray* (*)(void* map, uint8_t event);

void ItemHook(UObject* item, uint8_t event, UObject* target);
int PropertiesFor(UObject* item, uint8_t event, std::string& names) {
    uintptr_t const fn = item ? (*reinterpret_cast<uintptr_t* const*>(item))[0x3a0 / 8] : 0;
    if (fn != Base() + kItemFnRva && fn != reinterpret_cast<uintptr_t>(&ItemHook)) return 0;
    auto* const container = *reinterpret_cast<UObject**>(reinterpret_cast<char*>(item) + 0xd4);
    auto* const dispatcher = container ? *reinterpret_cast<char**>(reinterpret_cast<char*>(container) + 0x78) : nullptr;
    if (!dispatcher) return 0;
    RawArray const* const list = reinterpret_cast<EventListFn>(Base() + kEventListRva)(dispatcher + 0xa8, event);
    if (!list) return 0;
    for (int i = 0; i < list->count; ++i) {
        UObject* const p = list->data[i];
        char const* const n = p && p->IsA(UBioGameProperty::StaticClass()) ? static_cast<UBioGameProperty*>(p)->m_nmGamePropertyName.GetName() : nullptr;
        names += names.empty() ? "" : ", ";
        names += n ? n : "?";
    }
    return list->count;
}

void CheckGrenadeImpact(UObject* item, uint8_t event) {
    if (!item) return;
    std::string names;
    int properties = PropertiesFor(item, event, names), mods = 0;
    auto const* const slots = reinterpret_cast<RawArray const*>(reinterpret_cast<char*>(item) + 0xf0);
    for (int i = 0; i < slots->count; ++i) {
        auto const* const slot = reinterpret_cast<RawArray const*>(reinterpret_cast<char const*>(slots->data) + i * 0x14);
        for (int k = 0; k < slot->count; ++k)
            if (UObject* const mod = slot->data[k]) ++mods, properties += PropertiesFor(mod, event, names);
    }
    if (properties == 0) return counters::Add("impact: a grenade's impact item event with no property (passed through)");
    static unsigned lines = 0;
    if (lines++ < 10)
        Log("impact: WARNING a grenade's impact item event has %d properties (%s; %d X-mods) on %s: made on each game from its own blast", properties,
            names.c_str(), mods, FullName(item).c_str());
    counters::Add("impact: WARNING a grenade's impact item event with properties, made on each game");
}

void ItemHook(UObject* item, uint8_t event, UObject* target) {
    loaderguard::Frame frame;
    uintptr_t const ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_equip) {
        if (int const call = SwitchCall(ret, event, _AddressOfReturnAddress()); call >= 0) {
            if (net::EquipEventsAt(static_cast<net::EquipCall>(call), item, target, g_making)) g_item(item, event, target);
            return;
        }
    }
    if (ret == Base() + kGrenadeItemReturnRva && event == kWeaponImpact) CheckGrenadeImpact(item, event);
    if (ret != Base() + kItemReturnRva || event != kWeaponImpact) return g_item(item, event, target);
    if (net::ImpactEventsAt(true, item, target)) g_item(item, event, target);
}

void BehaviorHook(UObject* behavior, uint8_t event, UObject* target) {
    loaderguard::Frame frame;
    uintptr_t const ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_equip) {
        if (int const call = SwitchCall(ret, event, _AddressOfReturnAddress()); call >= 0) {
            if (net::EquipEventsAt(static_cast<net::EquipCall>(call), behavior, target, g_making)) g_behavior(behavior, event, target);
            return;
        }
    }
    if (ret != Base() + kBehaviorReturnRva || event != kWeaponImpact) return g_behavior(behavior, event, target);
    if (net::ImpactEventsAt(false, behavior, target)) g_behavior(behavior, event, target);
}

bool WrapAll(uintptr_t const* rvas, size_t n, uintptr_t fnRva, void* hook, std::vector<void**>& done, char const* what) {
    for (size_t i = 0; i < n; ++i) {
        auto** slot = reinterpret_cast<void**>(Base() + rvas[i]);
        if (reinterpret_cast<uintptr_t>(*slot) != Base() + fnRva)
            return Log("impact: WARNING the %s slot at rva 0x%llx isn't the supported build's function: not wrapped", what,
                       static_cast<unsigned long long>(rvas[i])),
                   false;
    }
    for (size_t i = 0; i < n; ++i) {
        auto** slot = reinterpret_cast<void**>(Base() + rvas[i]);
        if (!WriteSlot(slot, hook)) return Log("impact: WARNING the %s slot at rva 0x%llx couldn't be written", what, static_cast<unsigned long long>(rvas[i])), false;
        done.push_back(slot);
    }
    return true;
}

void UnwrapAll(std::vector<void**>& slots, void* hook, void* original) {
    for (void** slot : slots)
        if (*slot == hook) WriteSlot(slot, original);
    slots.clear();
}

}

bool Install() {
    if (g_item) return true;
    if (!loaderguard::Available()) return Log("impact: WARNING the loader has no MECoopLoaderEnter/Leave (older loader): the impact's events not wrapped"), false;
    if (memcmp(reinterpret_cast<void const*>(Base() + kItemCallRva - 2), kItemCall, sizeof kItemCall) ||
        memcmp(reinterpret_cast<void const*>(Base() + kBehaviorCallRva - 2), kBehaviorCall, sizeof kBehaviorCall))
        return Log("impact: WARNING the weapon impact's two event calls aren't the supported build's: not wrapped"), false;
    g_item = reinterpret_cast<EventFn>(Base() + kItemFnRva);
    g_behavior = reinterpret_cast<EventFn>(Base() + kBehaviorFnRva);
    if (!memcmp(reinterpret_cast<void const*>(Base() + kEquipFnRva), kEquipProlog, sizeof kEquipProlog))
        g_equip = reinterpret_cast<EquipFn>(Base() + kEquipFnRva);
    else
        Log("impact: WARNING the weapon switch's equipment-change function isn't the supported build's: its events not wrapped");
    if (!WrapAll(kItemSlots, std::size(kItemSlots), kItemFnRva, reinterpret_cast<void*>(&ItemHook), g_itemSlots, "item OnGPEvent") ||
        !WrapAll(kBehaviorSlots, std::size(kBehaviorSlots), kBehaviorFnRva, reinterpret_cast<void*>(&BehaviorHook), g_behaviorSlots, "behaviour OnGPEvent")) {
        Uninstall();
        return false;
    }
    Log("impact: the weapon impact's property events wrapped (%zu item and %zu behaviour vtables), the weapon switch's equipment change %s",
        g_itemSlots.size(), g_behaviorSlots.size(), g_equip ? "too" : "not");
    return true;
}

void Uninstall() {
    UnwrapAll(g_itemSlots, reinterpret_cast<void*>(&ItemHook), reinterpret_cast<void*>(g_item));
    UnwrapAll(g_behaviorSlots, reinterpret_cast<void*>(&BehaviorHook), reinterpret_cast<void*>(g_behavior));
    g_item = g_behavior = nullptr;
    g_equip = nullptr;
}

bool EventsFollow(ABioWeapon* weapon, AActor* target) {
    if (!weapon || !target) return false;
    UObject* const component = target->oBioComponent;
    if (!component || !component->IsA(UBioActorBehavior::StaticClass())) return true;
    alignas(16) unsigned char parms[0x40] = {};
    auto* p = reinterpret_cast<UBioActorBehavior_eventIsFriendlyFire_Parms*>(parms);
    p->pInstigatorController = weapon->AttachPawn ? weapon->AttachPawn->Controller : nullptr;
    p->pDamage = weapon->m_pDamage;
    CallFunction(component, L"IsFriendlyFire", parms, true);
    return p->ReturnValue == 0;
}

bool MakeEvents(ABioWeapon* weapon, AActor* target) {
    if (!g_item || !weapon || !target || !weapon->m_oItem) return false;
    APawn* const holder = weapon->AttachPawn;
    UObject* const behavior = holder ? holder->oBioComponent : nullptr;
    if (!behavior || !behavior->IsA(UBioEpicPawnBehavior::StaticClass())) return false;
    g_item(weapon->m_oItem, kWeaponImpact, target);
    g_behavior(behavior, kWeaponImpact, target);
    return true;
}

bool MakeEquipEvents(APawn* pawn, UObject* oldItem, UObject* newItem) {
    if (!g_equip || !pawn || !pawn->IsA(ABioPawn::StaticClass())) return false;
    UBioPawnBehavior* const b = static_cast<ABioPawn*>(pawn)->m_oBehavior;
    if (!b || !b->m_oItemInterface) return false;
    if (*reinterpret_cast<UObject* const*>(reinterpret_cast<char const*>(b->m_oItemInterface) + 0x8c) != b) return false;
    g_making = true;
    g_equip(b->m_oItemInterface, oldItem, newItem);
    g_making = false;
    return true;
}

}
