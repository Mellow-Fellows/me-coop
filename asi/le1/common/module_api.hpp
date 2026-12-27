// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/module_api.hpp"
#include "core/base/story_api.hpp"

using MECoopModuleAimNodeFn = void(UObject* node, bool after);

using MECoopModuleLoadGameFn = void(wchar_t const* file, int device);

using MECoopModuleLoadingMovieFn = void(UObject* manager, uintptr_t callerRva, bool after, bool started);

using MECoopModuleMovieEventFn = bool(void* movie, void const* event);

using MECoopModuleClipEventFn = void(uint32_t eventId, bool after);

using MECoopModuleInPlaceLoadFn = void(wchar_t const* package, bool after);

using MECoopModuleResurrectFn = void(UObject* pawn);
using MECoopModuleAllowResurrectFn = bool(UObject* pawn, uintptr_t callerRva);

using MECoopModuleActorHiddenFn = void(UObject* actor, bool hidden);

using MECoopModuleLoadGameReturnFn = void(wchar_t const* file, int result);

using MECoopModulePortArmsLeaderFn = UObject*(UObject* pawn, UObject* leader);

enum class MECoopSquadLoop : int { ActionStateStep = 0, ActionStateConversationStart = 1, ConversationEnd = 2, ConversationEntry = 3 };
using MECoopModuleSquadLoopFn = void(MECoopSquadLoop loop, UObject* conversation, bool before);

using MECoopModuleGrenadeTargetFn = bool(UObject* active, float* point, float distance);

using MECoopModulePropertyAddFn = bool(UObject* manager, UObject* property, UObject* target, uintptr_t callerRva, bool before, bool remove);

using MECoopModuleProfileSaveFn = bool(int argument);

using MECoopModuleGameStoppedFn = void(char const* why);
#define MECOOP_GAME_STOPPED_EXCEPTION 0xE04D4353u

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
static_assert(offsetof(MECoopModStatus, role) == offsetof(MECoopModStatusHead, role) &&
              offsetof(MECoopModStatus, loadHold) == offsetof(MECoopModStatusHead, loadHold) &&
              offsetof(MECoopModStatus, mismatch) == sizeof(MECoopModStatusHead), "LE1's status begins with the core's head");
using MECoopModStatusFn = void(MECoopModStatus* status);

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

using MECoopLoaderSaveProfileFn = bool();

using MECoopLoaderSetMovieSkipBlockFn = void(bool block);
using MECoopLoaderMovieSkipsFn = void(uint32_t* blocked, uint32_t* passed);

using MECoopLoaderGrenadeTargetFn = uint32_t();

using MECoopLoaderMotionBlurScaleFn = uint32_t();

using MECoopLoaderPropertyAddFn = uint32_t();

#define MECOOP_LOADER_HOOKS "MECoopLoaderHooks"
#define MECOOP_LOADER_SAVEPROFILE "MECoopLoaderSaveProfile"
#define MECOOP_LOADER_SETMOVIESKIPBLOCK "MECoopLoaderSetMovieSkipBlock"
#define MECOOP_LOADER_MOVIESKIPS "MECoopLoaderMovieSkips"
#define MECOOP_LOADER_CLIPEVENTHOOKED "MECoopLoaderClipEventHooked"
#define MECOOP_LOADER_GRENADETARGET "MECoopLoaderGrenadeTarget"
#define MECOOP_LOADER_MOTIONBLURSCALE "MECoopLoaderMotionBlurScale"
#define MECOOP_LOADER_PROPERTYADD "MECoopLoaderPropertyAdd"

#define MECOOP_MODULE_AIMNODE "MECoopModuleAimNode"
#define MECOOP_MODULE_LOADGAME "MECoopModuleLoadGame"
#define MECOOP_MODULE_LOADINGMOVIE "MECoopModuleLoadingMovie"
#define MECOOP_MODULE_MOVIEEVENT "MECoopModuleMovieEvent"
#define MECOOP_MODULE_CLIPEVENT "MECoopModuleClipEvent"
#define MECOOP_MODULE_INPLACELOAD "MECoopModuleInPlaceLoad"
#define MECOOP_MODULE_RESURRECT "MECoopModuleResurrect"
#define MECOOP_MODULE_ALLOWRESURRECT "MECoopModuleAllowResurrect"
#define MECOOP_MODULE_PORTARMSLEADER "MECoopModulePortArmsLeader"
#define MECOOP_MODULE_ACTORHIDDEN "MECoopModuleActorHidden"
#define MECOOP_MODULE_LOADGAMERETURN "MECoopModuleLoadGameReturn"
#define MECOOP_MODULE_SQUADLOOP "MECoopModuleSquadLoop"
#define MECOOP_MODULE_PROFILESAVE "MECoopModuleProfileSave"
#define MECOOP_MODULE_GRENADETARGET "MECoopModuleGrenadeTarget"
#define MECOOP_MODULE_PROPERTYADD "MECoopModulePropertyAdd"
#define MECOOP_MODULE_GAMESTOPPED "MECoopModuleGameStopped"
