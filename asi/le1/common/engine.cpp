// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "engine.hpp"

#include <windows.h>

#include <cstring>
#include <new>

#include "SPI.h"
#include "log.hpp"

namespace mecoop {

namespace {

enum class Kind { RipRelative, PostHook, Rva };

struct Global {
    char const* name;
    Kind kind;
    char const* pattern;
    uintptr_t expectedRva;
    void* address = nullptr;
};

Global g_globals[] = {
    {"GObjObjects", Kind::RipRelative, "48 8B 05 ?? ?? ?? ?? 4D 8B 0C ?? 4D 85 C9", 0x1770670},
    {"GBioNamePools", Kind::RipRelative, "4C 8D 25 ?? ?? ?? ?? 33 F6 49 8B E9", 0x16a2090},
    {"SFXName::Init", Kind::PostHook, "54 41 55 41 56 41 57 48 81 EC 00 07 00 00", 0xdd800},
    {"GMalloc", Kind::RipRelative, "48 8B 0D ?? ?? ?? ?? 48 8B 01 44 8B C3 48 8B D7", 0x16b6700},
    {"GEngine", Kind::RipRelative, "48 8B 05 ?? ?? ?? ?? 83 A0 ?? ?? ?? ?? DF E8", 0x17813e8},
    {"GWorld", Kind::RipRelative, "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 0F 84 ?? ?? ?? ?? 33 D2", 0x1783b48},
    {"UObject::ProcessEvent", Kind::PostHook, "57 48 81 EC 90 00 00 00 48 8D 6C 24 ?? 48 C7 45 ?? FE FF FF FF", 0x12dd20},
    {"UObject::ProcessInternal", Kind::PostHook, "48 81 EC 88 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 ?? 48 8B 01", 0x12e060},
    {"GNatives", Kind::Rva, nullptr, 0x16dd3c0},
    {"UWorld::FarMoveActor", Kind::Rva, nullptr, 0x3ffce0},
};

enum GlobalIndex {
    kGObjObjects, kNamePools, kNameInit, kGMalloc, kGEngine, kGWorld, kProcessEvent, kProcessInternal, kGNatives, kFarMoveActor, kCount
};
static_assert(sizeof g_globals / sizeof g_globals[0] == kCount);

UFunction* g_consoleCommandFn = nullptr;

void* Resolve(ISharedProxyInterface* spi, Global& g, uintptr_t base) {
    if (g.kind == Kind::Rva) {
        Log("resolve %-22s rva=0x%llx (fixed)", g.name, static_cast<unsigned long long>(g.expectedRva));
        return reinterpret_cast<void*>(base + g.expectedRva);
    }
    char pattern[300];
    strncpy_s(pattern, g.pattern, _TRUNCATE);
    void* hit = nullptr;
    SPIReturn rc = spi->FindPattern(&hit, pattern);
    if (rc != SPIReturn::Success || !hit) {
        Log("resolve %-22s FAILED rc=%d pattern=\"%s\"", g.name, static_cast<int>(rc), g.pattern);
        return nullptr;
    }
    auto* p = static_cast<BYTE*>(hit);
    void* address = nullptr;
    if (g.kind == Kind::RipRelative) {
        int32_t disp;
        memcpy(&disp, p + 3, sizeof disp);
        address = p + 7 + disp;
    } else {
        address = p - 5;
    }
    uintptr_t rva = reinterpret_cast<uintptr_t>(address) - base;
    Log("resolve %-22s ok   rva=0x%llx expected=0x%llx %s", g.name, static_cast<unsigned long long>(rva),
        static_cast<unsigned long long>(g.expectedRva), rva == g.expectedRva ? "MATCH" : "DIFFERENT");
    return address;
}

}

bool ResolveEngine(ISharedProxyInterface* spi) {
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    Log("module base=0x%llx", static_cast<unsigned long long>(base));
    bool ok = true;
    for (Global& g : g_globals) {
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

FarMoveActorFn* FarMoveActorTarget() {
    return reinterpret_cast<FarMoveActorFn*>(g_globals[kFarMoveActor].address);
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
    UFunction* function = FindCallable(object, name);
    if (!function) {
        Log("call %s.%s: function not found", FullName(object).c_str(), ToUtf8(name).c_str());
        return false;
    }
    if (!quiet) Log("call %s -> %s", FullName(object).c_str(), FullName(function).c_str());
    ProcessEventAny(object, function, parms);
    return true;
}

void SetRooted(UObject* o, bool on) {
    constexpr uint64_t kRootSet = 0x4000;
    uint64_t flags;
    memcpy(&flags, &o->ObjectFlags, sizeof flags);
    flags = on ? flags | kRootSet : flags & ~kRootSet;
    memcpy(&o->ObjectFlags, &flags, sizeof flags);
}

}
