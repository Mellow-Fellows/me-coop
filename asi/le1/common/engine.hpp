// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "LESDK/Headers.hpp"

class ISharedProxyInterface;

namespace mecoop {

bool ResolveEngine(ISharedProxyInterface* spi);

using ProcessEventFn = void(UObject* self, UFunction* function, void* parms, void* result);
ProcessEventFn* ProcessEventTarget();

using ProcessInternalFn = void(UObject* self, FFrame* stack, void* result);
ProcessInternalFn* ProcessInternalTarget();

using FarMoveActorFn = uint32_t(UWorld* world, AActor* actor, FVector const* destination, uint32_t test, uint32_t noCheck,
                                uint32_t attachedMove);
FarMoveActorFn* FarMoveActorTarget();

bool EngineReady();

APlayerController* LocalPlayerController();

bool ConsoleCommand(std::wstring const& command, std::wstring* output);

std::string FullName(UObject const* object);

UFunction* FindFunction(UObject* object, wchar_t const* name);

UFunction* FindCallable(UObject* object, wchar_t const* name);

void SetClassOnlyCalls(bool on);

void ProcessEventAny(UObject* object, UFunction* function, void* parms);

bool CallFunction(UObject* object, wchar_t const* name, void* parms, bool quiet = false);

void SetRooted(UObject* o, bool on);

}
