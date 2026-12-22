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

using MECoopModuleScriptOverrideFn = bool(UObject* self, FFrame* stack, void* result);

using MECoopModuleProcessInternalEndFn = void(UObject* self, FFrame* stack);

using MECoopModuleActivateEventFn = bool(UObject* event, UObject* originator, UObject* instigator, void const* activateIndices,
                                         bool pushTop, bool fromQueued);

enum class MECoopConversationPhase : int { BeforeStart = 0, AfterStart = 1, BeforeEnd = 2, AfterEnd = 3 };
using MECoopModuleConversationFn = bool(UObject* worldInfo, UObject* conversation, UObject* owner, UObject* target,
                                        MECoopConversationPhase phase);

using MECoopModuleConversationTargetFn = UObject*(UObject* worldInfo, UObject* conversation, UObject* owner, UObject* target);

using MECoopModulePlayerVariableFn = UObject*(UObject* variable, UObject* value);

using MECoopModuleFindByTagFn = bool(UObject* variable, int index, UObject*** answer);

using MECoopModuleRandomVariableFn = void(UObject* variable, void* value);

using MECoopModuleRandFn = bool(uintptr_t callSiteRva, int* value);

using MECoopModuleAimNodeFn = void(UObject* node, bool after);

using MECoopModuleClientTickFn = void(float deltaSeconds, bool after);

using MECoopModuleFrameEndFn = void(float deltaSeconds);

using MECoopModuleLoadGameFn = void(wchar_t const* file, int device);

using MECoopModuleLoadingMovieFn = void(UObject* manager, uintptr_t callerRva, bool after, bool started);

using MECoopModuleMovieEventFn = bool(void* movie, void const* event);

using MECoopModuleClipEventFn = void(uint32_t eventId, bool after);

using MECoopSequenceUpdateFn = uint32_t(UObject* sequence, float deltaSeconds);
using MECoopModuleSequenceUpdateFn = bool(UObject* sequence, float deltaSeconds, uint32_t depth, MECoopSequenceUpdateFn* original,
                                          uint32_t* done);

using MECoopModuleMapLoadFn = void(FURL const* url, bool after, bool loaded);

using MECoopModuleLevelVisibilityFn = void(UObject* world, UObject* streamingLevel, bool add, bool after);

using MECoopModuleGarbageCollectFn = void(uintptr_t callerRva, bool fullPurge, bool after);
using MECoopModuleAllowCollectFn = bool(uintptr_t callerRva, bool fullPurge);

using MECoopModuleInPlaceLoadFn = void(wchar_t const* package, bool after);

using MECoopModuleResurrectFn = void(UObject* pawn);
using MECoopModuleAllowResurrectFn = bool(UObject* pawn, uintptr_t callerRva);

using MECoopModuleActorHiddenFn = void(UObject* actor, bool hidden);

using MECoopModuleLoadGameReturnFn = void(wchar_t const* file, int result);

using MECoopModuleConversationTestFn = bool(UObject* conversation, int32_t isEntry, int32_t index, uint32_t own, uint32_t* answer);

using MECoopModuleStartCheckFn = bool(UObject* behavior, bool before, uint32_t* answer);

using MECoopModulePortArmsLeaderFn = UObject*(UObject* pawn, UObject* leader);

enum class MECoopSquadLoop : int { ActionStateStep = 0, ActionStateConversationStart = 1, ConversationEnd = 2, ConversationEntry = 3 };
using MECoopModuleSquadLoopFn = void(MECoopSquadLoop loop, UObject* conversation, bool before);

using MECoopModuleGrenadeTargetFn = bool(UObject* active, float* point, float distance);

using MECoopModulePropertyAddFn = bool(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before, bool remove);

using MECoopModuleAllowDestroyFn = bool(UObject* actor, uintptr_t callerRva);

using MECoopModuleProfileSaveFn = bool(int argument);

using MECoopModuleGameStoppedFn = void(char const* why);
#define MECOOP_GAME_STOPPED_EXCEPTION 0xE04D4353u

using MECoopModuleGameExitFn = void();

using MECoopModCommandFn = bool(char const* line);
#define MECOOP_MOD_COMMAND "MECoopModCommand"

struct MECoopModStatus {
    uint32_t size;
    uint8_t role;
    uint8_t connected;
    uint8_t sync;
    uint8_t inScene;
    uint8_t loadHold;
    uint8_t reserved[3];
    uint32_t mismatch;
    uint32_t verdicts;
    uint32_t verdictAgeMs;
    uint32_t repairs;
    uint32_t actors;
    uint32_t actorsResolved;
    uint32_t setLocationFailed;
    uint32_t world;
    uint32_t carSequence;
    uint32_t carBaseKey;
    double carHostTimeMs;
    double carAgeMs;
    float carPlace[3];
    int32_t carRotation[3];
    float carVelocity[3];
};
using MECoopModStatusFn = void(MECoopModStatus* status);
#define MECOOP_MOD_STATUS "MECoopModGetStatus"

using MECoopLoaderGuardFn = void();

using MECoopLoaderHooksFn = uint32_t();
enum : uint32_t {
    MECOOP_HOOK_ACTIVATEEVENT = 1u << 0,
    MECOOP_HOOK_STARTCONVERSATION = 1u << 1,
    MECOOP_HOOK_ENDCONVERSATION = 1u << 2,
    MECOOP_HOOK_PLAYERVARIABLE = 1u << 3,
    MECOOP_HOOK_RANDOMINT = 1u << 4,
    MECOOP_HOOK_RANDOMFLOAT = 1u << 5,
    MECOOP_HOOK_AIMNODE = 1u << 6,
    MECOOP_HOOK_LOADGAME = 1u << 7,
    MECOOP_HOOK_MOVIEEVENT = 1u << 8,
    MECOOP_HOOK_RAND = 1u << 9,
    MECOOP_HOOK_CLIENTTICK = 1u << 10,
    MECOOP_HOOK_FRAMEEND = 1u << 11,
    MECOOP_HOOK_LOADINGMOVIE = 1u << 12,
    MECOOP_HOOK_SEQUENCEUPDATE = 1u << 13,
    MECOOP_HOOK_MAPLOAD = 1u << 14,
    MECOOP_HOOK_KISMETCLOCK = 1u << 15,
    MECOOP_HOOK_LEVELVISIBILITY = 1u << 16,
    MECOOP_HOOK_GARBAGECOLLECT = 1u << 17,
    MECOOP_HOOK_PROFILESAVE = 1u << 18,
    MECOOP_HOOK_INPLACELOAD = 1u << 19,
    MECOOP_HOOK_RESURRECT = 1u << 20,
    MECOOP_HOOK_SQUADLOOPS = 1u << 21,
    MECOOP_HOOK_FINDBYTAG = 1u << 22,
    MECOOP_HOOK_FINDBYTAGLIST = 1u << 23,
    MECOOP_HOOK_CONVERSATIONTEST = 1u << 24,
    MECOOP_HOOK_REVIVECOPY = 1u << 25,
    MECOOP_HOOK_ACTORHIDDEN = 1u << 26,
    MECOOP_HOOK_MOVIESKIP = 1u << 27,
    MECOOP_HOOK_LOADGAMERETURN = 1u << 28,
    MECOOP_HOOK_SCRIPTEND = 1u << 29,
    MECOOP_HOOK_STARTCHECK = 1u << 30,
    MECOOP_HOOK_PORTARMSLEADER = 1u << 31,
    MECOOP_HOOKS_REQUIRED = 0xffffffffu,
};

using MECoopLoaderSetKismetClockFn = void(bool on, float timeSeconds);

using MECoopLoaderSaveProfileFn = bool();

using MECoopLoaderSetMovieSkipBlockFn = void(bool block);
using MECoopLoaderMovieSkipsFn = void(uint32_t* blocked, uint32_t* passed);

using MECoopLoaderCollectGateFn = uint32_t();

using MECoopLoaderGrenadeTargetFn = uint32_t();

using MECoopLoaderMotionBlurScaleFn = uint32_t();

using MECoopLoaderPropertyAddFn = uint32_t();

using MECoopLoaderDestroyGateFn = uint32_t();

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

#define MECOOP_LOADER_FILE L"MECoopLoader.asi"
#define MECOOP_LOADER_LOGOPEN "MECoopLoaderLogOpen"
#define MECOOP_LOADER_LOGTEXT "MECoopLoaderLogText"
#define MECOOP_LOADER_LOGCRASH "MECoopLoaderLogCrash"
#define MECOOP_LOADER_LOGHOLD "MECoopLoaderLogHold"
#define MECOOP_LOADER_LOGLIMIT "MECoopLoaderLogLimit"
#define MECOOP_LOADER_LOGSTATS "MECoopLoaderLogStats"
#define MECOOP_LOADER_ENTER "MECoopLoaderEnter"
#define MECOOP_LOADER_LEAVE "MECoopLoaderLeave"
#define MECOOP_LOADER_HOOKS "MECoopLoaderHooks"
#define MECOOP_LOADER_SETKISMETCLOCK "MECoopLoaderSetKismetClock"
#define MECOOP_LOADER_SAVEPROFILE "MECoopLoaderSaveProfile"
#define MECOOP_LOADER_SETMOVIESKIPBLOCK "MECoopLoaderSetMovieSkipBlock"
#define MECOOP_LOADER_MOVIESKIPS "MECoopLoaderMovieSkips"
#define MECOOP_LOADER_COLLECTGATE "MECoopLoaderCollectGate"
#define MECOOP_LOADER_CLIPEVENTHOOKED "MECoopLoaderClipEventHooked"
#define MECOOP_LOADER_GRENADETARGET "MECoopLoaderGrenadeTarget"
#define MECOOP_LOADER_MOTIONBLURSCALE "MECoopLoaderMotionBlurScale"
#define MECOOP_LOADER_PROPERTYADD "MECoopLoaderPropertyAdd"
#define MECOOP_LOADER_DESTROYGATE "MECoopLoaderDestroyGate"

#define MECOOP_MODULE_LOAD "MECoopModuleLoad"
#define MECOOP_MODULE_UNLOAD "MECoopModuleUnload"
#define MECOOP_MODULE_PROCESSEVENT "MECoopModuleProcessEvent"
#define MECOOP_MODULE_PROCESSINTERNAL "MECoopModuleProcessInternal"
#define MECOOP_MODULE_SCRIPTOVERRIDE "MECoopModuleScriptOverride"
#define MECOOP_MODULE_PROCESSINTERNALEND "MECoopModuleProcessInternalEnd"
#define MECOOP_MODULE_ACTIVATEEVENT "MECoopModuleActivateEvent"
#define MECOOP_MODULE_CONVERSATION "MECoopModuleConversation"
#define MECOOP_MODULE_CONVERSATIONTARGET "MECoopModuleConversationTarget"
#define MECOOP_MODULE_PLAYERVARIABLE "MECoopModulePlayerVariable"
#define MECOOP_MODULE_FINDBYTAG "MECoopModuleFindByTag"
#define MECOOP_MODULE_RANDOMVARIABLE "MECoopModuleRandomVariable"
#define MECOOP_MODULE_RAND "MECoopModuleRand"
#define MECOOP_MODULE_AIMNODE "MECoopModuleAimNode"
#define MECOOP_MODULE_CLIENTTICK "MECoopModuleClientTick"
#define MECOOP_MODULE_FRAMEEND "MECoopModuleFrameEnd"
#define MECOOP_MODULE_LOADGAME "MECoopModuleLoadGame"
#define MECOOP_MODULE_LOADINGMOVIE "MECoopModuleLoadingMovie"
#define MECOOP_MODULE_MOVIEEVENT "MECoopModuleMovieEvent"
#define MECOOP_MODULE_CLIPEVENT "MECoopModuleClipEvent"
#define MECOOP_MODULE_SEQUENCEUPDATE "MECoopModuleSequenceUpdate"
#define MECOOP_MODULE_MAPLOAD "MECoopModuleMapLoad"
#define MECOOP_MODULE_LEVELVISIBILITY "MECoopModuleLevelVisibility"
#define MECOOP_MODULE_GARBAGECOLLECT "MECoopModuleGarbageCollect"
#define MECOOP_MODULE_ALLOWCOLLECT "MECoopModuleAllowCollect"
#define MECOOP_MODULE_INPLACELOAD "MECoopModuleInPlaceLoad"
#define MECOOP_MODULE_RESURRECT "MECoopModuleResurrect"
#define MECOOP_MODULE_ALLOWRESURRECT "MECoopModuleAllowResurrect"
#define MECOOP_MODULE_CONVERSATIONTEST "MECoopModuleConversationTest"
#define MECOOP_MODULE_STARTCHECK "MECoopModuleStartCheck"
#define MECOOP_MODULE_PORTARMSLEADER "MECoopModulePortArmsLeader"
#define MECOOP_MODULE_ACTORHIDDEN "MECoopModuleActorHidden"
#define MECOOP_MODULE_LOADGAMERETURN "MECoopModuleLoadGameReturn"
#define MECOOP_MODULE_SQUADLOOP "MECoopModuleSquadLoop"
#define MECOOP_MODULE_PROFILESAVE "MECoopModuleProfileSave"
#define MECOOP_MODULE_GRENADETARGET "MECoopModuleGrenadeTarget"
#define MECOOP_MODULE_PROPERTYADD "MECoopModulePropertyAdd"
#define MECOOP_MODULE_ALLOWDESTROY "MECoopModuleAllowDestroy"
#define MECOOP_MODULE_GAMESTOPPED "MECoopModuleGameStopped"
#define MECOOP_MODULE_GAMEEXIT "MECoopModuleGameExit"
