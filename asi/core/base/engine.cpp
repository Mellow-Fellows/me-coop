// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "engine.hpp"

#include <windows.h>

#include <cstring>
#include <new>

#include "SPI.h"
#include "core/base/log.hpp"
#include "game/engine_table.hpp"

namespace mecoop {

namespace {

engine::Globals const& kTable = engine::kGlobals;

struct Resolved {
    char const* name;
    engine::Global const& from;
    void* address = nullptr;
};

Resolved g_globals[] = {
    {"GObjObjects", kTable.objects},
    {"GBioNamePools", kTable.namePools},
    {"SFXName::Init", kTable.nameInit},
    {"GMalloc", kTable.malloc},
    {"GEngine", kTable.engine},
    {"GWorld", kTable.world},
    {"UObject::ProcessEvent", kTable.processEvent},
    {"UObject::ProcessInternal", kTable.processInternal},
    {"GNatives", kTable.natives},
};

enum GlobalIndex { kGObjObjects, kNamePools, kNameInit, kGMalloc, kGEngine, kGWorld, kProcessEvent, kProcessInternal, kGNatives, kCount };
static_assert(sizeof g_globals / sizeof g_globals[0] == kCount);

UFunction* g_consoleCommandFn = nullptr;

void* Resolve(ISharedProxyInterface* spi, Resolved const& g, uintptr_t base) {
    using Find = engine::Global::Find;
    if (g.from.find == Find::Fixed) {
        Log("resolve %-24s rva=0x%llx (fixed)", g.name, static_cast<unsigned long long>(g.from.rva));
        return reinterpret_cast<void*>(base + g.from.rva);
    }
    char pattern[300];
    strncpy_s(pattern, g.from.pattern, _TRUNCATE);
    void* hit = nullptr;
    SPIReturn rc = spi->FindPattern(&hit, pattern);
    if (rc != SPIReturn::Success || !hit) {
        Log("resolve %-24s FAILED rc=%d pattern=\"%s\"", g.name, static_cast<int>(rc), g.from.pattern);
        return nullptr;
    }
    auto* p = static_cast<BYTE*>(hit);
    void* address = nullptr;
    if (g.from.find == Find::RipRelative) {
        int32_t disp;
        memcpy(&disp, p + 3, sizeof disp);
        address = p + 7 + disp;
    } else {
        address = p - 5;
    }
    uintptr_t const rva = reinterpret_cast<uintptr_t>(address) - base;
    bool const match = rva == g.from.rva;
    Log("resolve %-24s ok   rva=0x%llx expected=0x%llx %s", g.name, static_cast<unsigned long long>(rva),
        static_cast<unsigned long long>(g.from.rva), match ? "MATCH" : "DIFFERENT");
    return match || !kTable.rvaMustMatch ? address : nullptr;
}

}

bool ResolveEngine(ISharedProxyInterface* spi) {
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    Log("module base=0x%llx", static_cast<unsigned long long>(base));
    bool ok = true;
    for (Resolved& g : g_globals) {
        g.address = Resolve(spi, g, base);
        ok = ok && g.address;
    }
    if (!ok) return false;

    UObject::GObjObjects = static_cast<TArray<UObject*>*>(g_globals[kGObjObjects].address);
    SFXName::GBioNamePools = static_cast<SFXNameEntry const**>(g_globals[kNamePools].address);
    SFXName::GInitMethod = reinterpret_cast<SFXName::tInitMethod*>(g_globals[kNameInit].address);
    GMalloc = static_cast<FMallocLike**>(g_globals[kGMalloc].address);
    GEngine = static_cast<UEngine**>(g_globals[kGEngine].address);
    GWorld = static_cast<UWorld**>(g_globals[kGWorld].address);
    GNatives = static_cast<tNative**>(g_globals[kGNatives].address);
    return true;
}

ProcessEventFn* ProcessEventTarget() {
    return reinterpret_cast<ProcessEventFn*>(g_globals[kProcessEvent].address);
}

ProcessInternalFn* ProcessInternalTarget() {
    return reinterpret_cast<ProcessInternalFn*>(g_globals[kProcessInternal].address);
}

bool EngineReady() {
    return GMalloc && *GMalloc && UObject::GObjObjects && UObject::GObjObjects->Count() > 0 && GEngine && *GEngine;
}

APlayerController* LocalPlayerController() {
    if (!EngineReady()) return nullptr;
    auto& players = (*GEngine)->GamePlayers;
    if (players.Count() == 0 || !players.GetData()[0]) return nullptr;
    return players.GetData()[0]->Actor;
}

bool ConsoleCommand(std::wstring const& command, std::wstring* output) {
    APlayerController* pc = LocalPlayerController();
    if (!pc) return false;
    if (!g_consoleCommandFn) {
        g_consoleCommandFn = UObject::FindObject<UFunction>(L"Function Engine.PlayerController.ConsoleCommand");
        if (!g_consoleCommandFn) return false;
    }
    APlayerController_execConsoleCommand_Parms parms;
    new (&parms.Command) FString(command.c_str());
    parms.bWriteToLog = 1;
    pc->ProcessEvent(g_consoleCommandFn, &parms, nullptr);
    if (output) output->assign(parms.ReturnValue.Length() ? *parms.ReturnValue : L"");
    parms.Command.~FString();
    parms.ReturnValue.~FString();
    return true;
}

std::string FullName(UObject const* object) {
    if (!object) return "None";
    FString name = object->GetFullName();
    return ToUtf8(std::wstring_view(*name, name.Length()));
}

namespace {

UFunction* FindInChain(UStruct* start, wchar_t const* name) {
    UClass* functionClass = UFunction::StaticClass();
    for (UStruct* st = start; st; st = static_cast<UStruct*>(st->SuperField)) {
        for (UField* field = st->Children; field; field = field->Next) {
            if (field->Class != functionClass) continue;
            FString fieldName = field->GetName();
            if (fieldName.Equals(name)) return static_cast<UFunction*>(field);
        }
    }
    return nullptr;
}

bool g_classOnlyCalls = false;

}

UFunction* FindFunction(UObject* object, wchar_t const* name) {
    return object ? FindInChain(object->Class, name) : nullptr;
}

UFunction* FindCallable(UObject* object, wchar_t const* name) {
    if (!object) return nullptr;
    if (!g_classOnlyCalls && object->StateFrame && object->StateFrame->StateNode && object->StateFrame->StateNode != object->Class)
        if (UFunction* f = FindInChain(object->StateFrame->StateNode, name)) return f;
    return FindFunction(object, name);
}

void SetClassOnlyCalls(bool on) {
    g_classOnlyCalls = on;
}

void ProcessEventAny(UObject* object, UFunction* function, void* parms) {
    short const savedNative = function->iNative;
    function->iNative = 0;
    object->ProcessEvent(function, parms, nullptr);
    function->iNative = savedNative;
}

bool CallFunction(UObject* object, wchar_t const* name, void* parms, bool quiet) {
    UFunction* function = kTable.callsSeeState ? FindCallable(object, name) : FindFunction(object, name);
    if (!function) {
        Log("call %s.%s: function not found", FullName(object).c_str(), ToUtf8(name).c_str());
        return false;
    }
    if (!quiet) Log("call %s -> %s", FullName(object).c_str(), FullName(function).c_str());
    ProcessEventAny(object, function, parms);
    return true;
}

}
