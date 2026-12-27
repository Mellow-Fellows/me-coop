// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "blockbox.hpp"

#include <windows.h>

#include <cstdint>

#include "LESDK/Headers.hpp"
#include "common/engine.hpp"
#include "core/base/log.hpp"

using namespace mecoop;

namespace blockbox {
namespace {

constexpr uintptr_t kBoxRva = 0x1781c30;
constexpr uintptr_t kBoxVtableRva = 0x1246808;
constexpr size_t kBoxSize = 0xd8;

uintptr_t Base() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

UObject*& Box() {
    return *reinterpret_cast<UObject**>(Base() + kBoxRva);
}

struct Reading {
    bool readable = false, boxVtable = false, inTable = false;
    uintptr_t panel = 0;
    bool operator==(Reading const&) const = default;
};

Reading Read(UObject* box) {
    Reading r;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(box, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return r;
    if (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize < reinterpret_cast<uintptr_t>(box) + kBoxSize) return r;
    r.readable = true;
    r.boxVtable = *reinterpret_cast<uintptr_t*>(box) == Base() + kBoxVtableRva;
    r.panel = *reinterpret_cast<uintptr_t*>(reinterpret_cast<char*>(box) + 0x80);
    int const index = box->ObjectInternalInteger;
    auto const& objects = *UObject::GObjObjects;
    r.inTable = index >= 0 && static_cast<unsigned>(index) < objects.Count() && objects.GetData()[index] == box;
    return r;
}

UObject* g_lastBox = nullptr;
Reading g_lastReading;

}

void FrameStart() {
    UObject* box = Box();
    if (!box) {
        if (g_lastBox) Log("blockbox: the box 0x%llx left the global", reinterpret_cast<unsigned long long>(g_lastBox));
        g_lastBox = nullptr;
        return;
    }
    Reading const r = Read(box);
    if (box == g_lastBox && r == g_lastReading) return;
    g_lastBox = box;
    g_lastReading = r;
    Log("blockbox: WARNING a box at a frame start: 0x%llx, readable %d, its vtable %d, in the object table %d, its panel 0x%llx", reinterpret_cast<unsigned long long>(box), r.readable ? 1 : 0, r.boxVtable ? 1 : 0, r.inTable ? 1 : 0, static_cast<unsigned long long>(r.panel));
}

void BeforeCollection() {
    UObject* box = Box();
    if (!box) return;
    Reading const r = Read(box);
    if (!r.readable || r.panel) return;
    Log("blockbox: a collection takes the box 0x%llx, its panel gone with the session's end: the global cleared", reinterpret_cast<unsigned long long>(box));
    Box() = nullptr;
}

void OnMapLoadReturn() {
    UObject* box = Box();
    if (!box) return;
    Reading const r = Read(box);
    Log("blockbox: WARNING a map load returned with a box set: 0x%llx, readable %d, its vtable %d, in the object table %d, its panel 0x%llx", reinterpret_cast<unsigned long long>(box), r.readable ? 1 : 0, r.boxVtable ? 1 : 0, r.inTable ? 1 : 0, static_cast<unsigned long long>(r.panel));
}

void LogForCrash() {
    UObject* box = Box();
    Reading const r = box ? Read(box) : Reading{};
    Log("CRASH: the block step's box 0x%llx: readable %d, its vtable %d, in the object table %d, its panel 0x%llx", reinterpret_cast<unsigned long long>(box), r.readable ? 1 : 0, r.boxVtable ? 1 : 0, r.inTable ? 1 : 0, static_cast<unsigned long long>(r.panel));
}

}
