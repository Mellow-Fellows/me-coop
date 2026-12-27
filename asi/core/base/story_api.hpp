// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

class UObject;
struct FFrame;

using MECoopModuleActivateEventFn = bool(UObject* event, UObject* originator, UObject* instigator, void const* activateIndices,
                                         bool pushTop, bool fromQueued);

using MECoopModuleRandomVariableFn = void(UObject* variable, void* value);

using MECoopModuleRandFn = bool(uintptr_t callSiteRva, int* value);

using MECoopSequenceUpdateFn = uint32_t(UObject* sequence, float deltaSeconds);
using MECoopModuleSequenceUpdateFn = bool(UObject* sequence, float deltaSeconds, uint32_t depth, MECoopSequenceUpdateFn* original,
                                          uint32_t* done);

using MECoopModuleLevelVisibilityFn = void(UObject* world, UObject* streamingLevel, bool add, bool after);

using MECoopModuleGarbageCollectFn = void(uintptr_t callerRva, bool fullPurge, bool after);
using MECoopModuleAllowCollectFn = bool(uintptr_t callerRva, bool fullPurge);

using MECoopModuleAllowDestroyFn = bool(UObject* actor, uintptr_t callerRva);

using MECoopModuleProcessInternalEndFn = void(UObject* self, FFrame* stack);

enum class MECoopConversationPhase : int { BeforeStart = 0, AfterStart = 1, BeforeEnd = 2, AfterEnd = 3 };
using MECoopModuleConversationFn = bool(UObject* worldInfo, UObject* conversation, UObject* owner, UObject* target,
                                        MECoopConversationPhase phase);

using MECoopModuleConversationTargetFn = UObject*(UObject* worldInfo, UObject* conversation, UObject* owner, UObject* target);

using MECoopModulePlayerVariableFn = UObject*(UObject* variable, UObject* value);

using MECoopModuleFindByTagFn = bool(UObject* variable, int index, UObject*** answer);

using MECoopModuleConversationTestFn = bool(UObject* conversation, int32_t isEntry, int32_t index, uint32_t own, uint32_t* answer);

using MECoopModuleStartCheckFn = bool(UObject* behavior, bool before, uint32_t* answer);

using MECoopModuleStartReadyFn = bool(UObject* conversation, bool before, uint32_t* answer);

enum class MECoopConversationTransition : int { SelectReply, QueueReply, FinishSelectedReply, SkipNode, FinishEntryNode, SelectInterruption, Count };
using MECoopModuleConversationTransitionFn = bool(UObject* conversation, MECoopConversationTransition kind, int32_t arg, bool after, uint32_t* result);

using MECoopLoaderSetKismetClockFn = void(bool on, float timeSeconds);

using MECoopLoaderCollectGateFn = uint32_t();

using MECoopLoaderDestroyGateFn = uint32_t();

#define MECOOP_LOADER_SETKISMETCLOCK "MECoopLoaderSetKismetClock"
#define MECOOP_LOADER_COLLECTGATE "MECoopLoaderCollectGate"
#define MECOOP_LOADER_DESTROYGATE "MECoopLoaderDestroyGate"
#define MECOOP_MODULE_ACTIVATEEVENT "MECoopModuleActivateEvent"
#define MECOOP_MODULE_RANDOMVARIABLE "MECoopModuleRandomVariable"
#define MECOOP_MODULE_RAND "MECoopModuleRand"
#define MECOOP_MODULE_SEQUENCEUPDATE "MECoopModuleSequenceUpdate"
#define MECOOP_MODULE_LEVELVISIBILITY "MECoopModuleLevelVisibility"
#define MECOOP_MODULE_GARBAGECOLLECT "MECoopModuleGarbageCollect"
#define MECOOP_MODULE_ALLOWCOLLECT "MECoopModuleAllowCollect"
#define MECOOP_MODULE_ALLOWDESTROY "MECoopModuleAllowDestroy"
#define MECOOP_MODULE_PROCESSINTERNALEND "MECoopModuleProcessInternalEnd"
#define MECOOP_MODULE_CONVERSATION "MECoopModuleConversation"
#define MECOOP_MODULE_CONVERSATIONTARGET "MECoopModuleConversationTarget"
#define MECOOP_MODULE_CONVERSATIONTEST "MECoopModuleConversationTest"
#define MECOOP_MODULE_CONVERSATIONTRANSITION "MECoopModuleConversationTransition"
#define MECOOP_MODULE_STARTCHECK "MECoopModuleStartCheck"
#define MECOOP_MODULE_STARTREADY "MECoopModuleStartReady"
#define MECOOP_MODULE_PLAYERVARIABLE "MECoopModulePlayerVariable"
#define MECOOP_MODULE_FINDBYTAG "MECoopModuleFindByTag"
