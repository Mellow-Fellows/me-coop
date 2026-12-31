// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>

class ISharedProxyInterface;
class UObject;
class UFunction;
struct FFrame;
struct FURL;

#define MECOOP_MODULE_EXPORT extern "C" __declspec(dllexport)

using MECoopModuleLoadFn = bool(ISharedProxyInterface* spi);
using MECoopModuleUnloadFn = void();
using MECoopModuleProcessEventFn = void(UObject* self, UFunction* function, void* parms, void* result);

using MECoopModuleProcessInternalFn = void(UObject* self, FFrame* stack);

using MECoopModuleClientTickFn = void(float deltaSeconds, bool after);

using MECoopModuleNestedTickFn = void();

using MECoopModuleFrameEndFn = void(float deltaSeconds);

using MECoopModuleMapLoadFn = void(FURL const* url, bool after, bool loaded);

using MECoopModuleGameExitFn = void();
#define MECOOP_MODULE_GAMEEXIT "MECoopModuleGameExit"

using MECoopModCommandFn = bool(char const* line);
#define MECOOP_MOD_COMMAND "MECoopModCommand"

using MECoopModuleScriptOverrideFn = bool(UObject* self, FFrame* stack, void* result);
#define MECOOP_MODULE_SCRIPTOVERRIDE "MECoopModuleScriptOverride"

struct MECoopModStatusHead {
    uint32_t size;
    uint8_t role;
    uint8_t connected;
    uint8_t sync;
    uint8_t inScene;
    uint8_t loadHold;
    uint8_t reserved[3];
};
#define MECOOP_MOD_STATUS "MECoopModGetStatus"

using MECoopLoaderGuardFn = void();

struct MECoopLogFile;
using MECoopLoaderLogOpenFn = MECoopLogFile*(wchar_t const* path);
using MECoopLoaderLogTextFn = void(MECoopLogFile* file, char const* text, size_t size, size_t stampSize);
using MECoopLoaderLogCrashFn = void();
enum : uint32_t { MECOOP_LOG_HOLD_OUTSIDE = 0, MECOOP_LOG_HOLD_INSIDE = 1 };
using MECoopLoaderLogHoldFn = void(MECoopLogFile* file, uint32_t ms, uint32_t mode);
using MECoopLoaderLogLimitFn = void(MECoopLogFile* file, uint32_t bytes);
struct MECoopLogStats {
    uint32_t size;
    uint32_t capacity;
    uint32_t limit;
    uint32_t peak;
    uint32_t queuedNow;
    uint32_t holdLeftMs;
    uint32_t writeFailures;
    uint8_t crash;
    uint8_t inFlight;
    uint8_t reserved[2];
    uint64_t queued;
    uint64_t written;
    uint64_t lines;
    uint64_t dropped;
    uint64_t notes;
};
using MECoopLoaderLogStatsFn = bool(MECoopLogFile* file, MECoopLogStats* stats);

using MECoopLoaderCursorFn = bool(void* from, void* to);

#define MECOOP_LOADER_FILE L"MECoopLoader.asi"
#define MECOOP_LOADER_LOGOPEN "MECoopLoaderLogOpen"
#define MECOOP_LOADER_LOGTEXT "MECoopLoaderLogText"
#define MECOOP_LOADER_LOGCRASH "MECoopLoaderLogCrash"
#define MECOOP_LOADER_LOGHOLD "MECoopLoaderLogHold"
#define MECOOP_LOADER_LOGLIMIT "MECoopLoaderLogLimit"
#define MECOOP_LOADER_LOGSTATS "MECoopLoaderLogStats"
#define MECOOP_LOADER_CURSOR "MECoopLoaderCursor"
#define MECOOP_LOADER_ENTER "MECoopLoaderEnter"
#define MECOOP_LOADER_LEAVE "MECoopLoaderLeave"

#define MECOOP_MODULE_LOAD "MECoopModuleLoad"
#define MECOOP_MODULE_UNLOAD "MECoopModuleUnload"
#define MECOOP_MODULE_PROCESSEVENT "MECoopModuleProcessEvent"
#define MECOOP_MODULE_PROCESSINTERNAL "MECoopModuleProcessInternal"
#define MECOOP_MODULE_CLIENTTICK "MECoopModuleClientTick"
#define MECOOP_MODULE_NESTEDTICK "MECoopModuleNestedTick"
#define MECOOP_MODULE_FRAMEEND "MECoopModuleFrameEnd"
#define MECOOP_MODULE_MAPLOAD "MECoopModuleMapLoad"
